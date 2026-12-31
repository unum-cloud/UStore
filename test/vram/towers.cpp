/**
 *  @file test/vram/towers.cpp
 *  @author Ash Vardanian
 *  @date October 29, 2026
 *  @brief Every read verb on a VRAM executor of each listed GPU against the same verb on the host:
 *      listings, device arenas, input staging with its cross-vendor refusal, the upload tower's
 *      copies, and tapes the device assembles.
 *
 *  The suite keeps an executor of its own on every device, through the same driver tables the library uses, to place
 *  inputs on the device and fetch outputs back. With the HIP stand-in on @c LD_LIBRARY_PATH it also counts what one
 *  call costs: copies, fills, waits and allocations, cold and warm.
 */
#undef NDEBUG // ! A test's oracle must stay live in every build

#include <cstddef> // `std::size_t`, `std::byte`, `std::to_integer`
#include <cstdint> // `std::uint32_t`, `std::uintptr_t`
#include <cstring> // `std::memcmp`

#include <algorithm>       // `std::find_if`
#include <array>           // `std::array`
#include <chrono>          // `std::chrono::milliseconds`
#include <limits>          // `std::numeric_limits`
#include <span>            // `std::span`, `std::as_bytes`, `std::as_writable_bytes`
#include <string>          // `std::string`, `std::to_string`
#include <string_view>     // `std::string_view`
#include <source_location> // `std::source_location`
#include <thread>          // `std::this_thread::sleep_for`
#include <utility>         // `std::exchange`
#include <variant>         // `std::variant`, `std::visit`
#include <vector>          // `std::vector`

#include <fmt/format.h>

#include <forkunion/forkunion.hpp> // `fu::topology_t`, `fu::pool_t`
#include <forkunion/topology.hpp>  // `fu::allowed_cores_count`

#include "ustore/ustore.h"
#include "ustore/utilities/blocking_files.hpp" // `shared_library_t`
#include "ustore/utilities/ram_device.hpp"     // `spawn_pool`
#include "ustore/utilities/vram_device.hpp"    // `gpu_drivers_t`, `assemble_tape`

#include "harness.hpp"      // `run_test_case`, `expect_true`, `expect_success`, `scratch_directory_t`
#include "lib.hpp"          // `spawn_vram_executor`, `gpu_runtime`
#include "vram/classes.hpp" // `gpu_class_bundle`, `loaded_gpu_classes`

using namespace unum::ustore;
using namespace unum::ustore::test;

namespace unum::ustore::test {

/** Entries every collection holds, enough for a tape and a bitmap to span several bytes and blocks. */
constexpr std::size_t entries_k = 96;

/** The reason a case counting what a call costs reports without the HIP stand-in. */
constexpr char const* needs_hip_stand_in_k = "needs the HIP stand-in";

/** A tape of strings the suite owns, written as the C ABI reads one. */
struct tape_t {
    std::string bytes;
    std::vector<std::uint32_t> offsets {0};

    void push(std::string_view text) {
        bytes.append(text);
        offsets.push_back(static_cast<std::uint32_t>(bytes.size()));
    }
    std::size_t size() const noexcept { return offsets.size() - 1; }
    ustore_strings_view_t view() const noexcept { return util::u32_tape(bytes.data(), offsets.data()); }
};

/** What the HIP stand-in counted, read through the library the runtime opened. */
struct fake_hip_counters_t {
    std::size_t allocations, frees, managed_allocations, fills, uploads, downloads, registrations, unregistrations,
        waits, pointer_queries, stream_creations, stream_destructions, callbacks, selections, stray_streams;
};

/** The stand-in's counters, or null when the real runtime or none is loaded. */
fake_hip_counters_t const* fake_hip_counters() noexcept {
    fake_hip_counters_t const* counters = nullptr;
    util::shared_library_t::open("libamdhip64.so").resolve("fake_hip_counters", counters);
    return counters;
}

/** The Arrow device type exports of outputs at @p residency on the GPU @p listed name. */
ArrowDeviceType export_type_of(ustore_gpu_device_t const& listed, ustore_residency_t residency) noexcept {
    bool const in_ram = residency == ustore_residency_ram_k;
    if (listed.vendor == ustore_gpu_vendor_amd_k) return in_ram ? ARROW_DEVICE_ROCM_HOST : ARROW_DEVICE_ROCM;
    if (listed.vendor == ustore_gpu_vendor_apple_k) return in_ram ? ARROW_DEVICE_CPU : ARROW_DEVICE_METAL;
    return in_ram ? ARROW_DEVICE_CUDA_HOST : ARROW_DEVICE_CUDA;
}

/** Whether @p arena answers @p residency and exports as such memory of the GPU @p listed. */
bool lives_on(ustore_arena_t arena, ustore_gpu_device_t const& listed, ustore_residency_t residency) noexcept {
    std::int32_t device_type = 0;
    std::int64_t device_id = 0;
    ustore_arena_device(arena, &device_type, &device_id);
    ArrowDeviceType const expected = export_type_of(listed, residency);
    return ustore_arena_residency(arena) == residency && device_type == expected &&
           device_id == (expected == ARROW_DEVICE_CPU ? -1 : static_cast<std::int64_t>(listed.vendor_ordinal));
}

/** Hands @p body the one device of the executor a mover holds, of any vendor, and nothing for
 *  none. */
template <typename body_type_>
struct device_visitor {
    body_type_& body;
    void operator()(std::monostate) const noexcept {}
    void operator()(util::cuda_executor_t& executor) const noexcept { body(executor.stream(0)); }
    void operator()(util::hip_executor_t& executor) const noexcept { body(executor.stream(0)); }
    void operator()(util::metal_executor_t& executor) const noexcept { body(executor.stream(0)); }
};

/** The suite's own executor on one listed device, which places inputs there, fetches outputs back
 *  and launches the kernels the library loads there. */
class mover_t {
  public:
    util::status_t open(ustore_gpu_device_t const& listed) noexcept {
        util::gpu_device_t device;
        device.vendor = static_cast<util::gpu_vendor_t>(listed.vendor);
        device.vendor_ordinal = listed.vendor_ordinal;
        return spawn_vram_executor(gpu_runtime(), {&device, 1}, static_cast<gpu_class_t>(listed.gpu_class), 0, {},
                                   executor_);
    }

    ~mover_t() noexcept {
        visit([&](auto& executor) noexcept {
            if (executor.bind().failed()) return;
            for (std::uintptr_t address : placed_) executor.free_async(address);
            [[maybe_unused]] util::status_t const waited = executor.wait();
        });
    }

    /** Copies @p count elements at @p device back to the host, or reads them in place when the
     *  calls under test write into RAM. */
    template <typename element_type_>
    std::vector<element_type_> fetch(element_type_ const* device, std::size_t count) noexcept {
        if (device && outputs_residency_ == ustore_residency_ram_k) return {device, device + count};
        std::vector<element_type_> host(count);
        if (!count || !device) return host;
        copy([&](auto& executor) noexcept {
            std::span<element_type_> const target {host};
            return executor.download_async(std::as_writable_bytes(target), reinterpret_cast<std::uintptr_t>(device));
        });
        return host;
    }

    /** Copies @p host onto the device, freed with the mover. */
    template <typename element_type_>
    element_type_* place(std::span<element_type_ const> host) noexcept {
        std::uintptr_t address = 0;
        copy([&](auto& executor) noexcept {
            auto [allocated, allocate_status] = executor.allocate_async(host.size_bytes());
            if (allocate_status.failed()) return allocate_status;
            address = allocated;
            placed_.push_back(address);
            return executor.upload_async(address, std::as_bytes(host));
        });
        return reinterpret_cast<element_type_*>(address);
    }

    /** Names @p arena, which the calls under test write into, and the residency and the GPU it must
     *  live on, as every output check reads it. */
    void lands_in(ustore_arena_t arena, ustore_gpu_device_t const& listed, ustore_residency_t residency) noexcept {
        outputs_arena_ = arena;
        outputs_device_ = listed;
        outputs_residency_ = residency;
    }

    /** Whether the arena the calls write into lives on the expected device, or in RAM page-locked
     *  for it. */
    bool outputs_landed() const noexcept { return lives_on(outputs_arena_, outputs_device_, outputs_residency_); }

    /** The first failure of a copy, sticky until the mover dies. */
    util::status_t status() const noexcept { return status_; }

    /** Runs @p body's work on the device and waits for it, keeping the first failure. */
    template <typename body_type_>
    void copy(body_type_&& body) noexcept {
        visit([&](auto& executor) noexcept {
            if (status_.failed() || (status_ = executor.bind()).failed() || (status_ = body(executor)).failed()) return;
            status_ = executor.wait();
        });
    }

    /** Whether the device loaded the library's kernels. */
    bool launches() noexcept {
        bool loaded = false;
        visit([&](auto& executor) noexcept { loaded = executor.kernels != nullptr; });
        return loaded;
    }

  private:
    template <typename body_type_>
    void visit(body_type_&& body) noexcept {
        std::visit(device_visitor<body_type_> {body}, executor_);
    }

    ustore_arena_t outputs_arena_ = nullptr;
    ustore_gpu_device_t outputs_device_ {};
    ustore_residency_t outputs_residency_ = ustore_residency_vram_k;
    util::gpu_executor_t executor_;
    std::vector<std::uintptr_t> placed_;
    util::status_t status_;
};

/** Whether the library embeds kernels for the class of @p listed. */
bool embeds_kernels(ustore_gpu_device_t const& listed) {
    return !gpu_class_bundle(static_cast<gpu_class_t>(listed.gpu_class)).empty();
}

/** Every listed GPU. */
std::vector<ustore_gpu_device_t> listed_devices() noexcept {
    ustore_outcome_t outcome {};
    ustore_size_t count = 0;
    std::vector<ustore_gpu_device_t> devices(64);
    ustore_gpu_devices_t listing {.outcome = &outcome,
                                  .devices = devices.data(),
                                  .devices_capacity = devices.size(),
                                  .devices_count = &count};
    ustore_gpu_devices(&listing);
    devices.resize(outcome.status == ustore_status_success_k ? static_cast<std::size_t>(count) : 0);
    return devices;
}

/** A VRAM executor on the devices at @p ordinals and an arena at @p residency, freed together. */
struct device_call_t {
    ustore_executor_t executor = nullptr;
    ustore_arena_t arena = nullptr;
    util::status_t status;

    device_call_t(std::span<std::int32_t const> ordinals, ustore_residency_t residency) noexcept {
        ustore_outcome_t outcome {};
        ustore_executor_for_vram_t spawn {.executor = &executor,
                                          .outcome = &outcome,
                                          .vram = {.devices = ordinals.data(), .devices_count = ordinals.size()}};
        ustore_executor_for_vram(&spawn);
        if ((status = status_of(outcome)).failed()) return;
        ustore_arena_init_t init {.arena = &arena, .executor = executor, .residency = residency, .outcome = &outcome};
        ustore_arena_init(&init);
        status = status_of(outcome);
    }
    device_call_t(std::size_t ordinal, ustore_residency_t residency) noexcept
        : device_call_t(std::array {static_cast<std::int32_t>(ordinal)}, residency) {}
    ~device_call_t() noexcept {
        ustore_arena_free(arena);
        ustore_executor_free(executor);
    }
};

/** A host arena for the reference call. */
struct host_arena_t {
    ustore_arena_t arena = nullptr;
    host_arena_t() noexcept {
        ustore_outcome_t outcome {};
        ustore_arena_init_t init {.arena = &arena, .outcome = &outcome};
        ustore_arena_init(&init);
    }
    ~host_arena_t() noexcept { ustore_arena_free(arena); }
};

/** One collection of every modality, filled with @c entries_k entries each. */
struct fixture_t {
    ustore_database_t database = nullptr;
    ustore_collection_id_t blobs {}, strings {}, docs {}, graph {}, pages {};
    std::vector<ustore_key_t> keys;
    tape_t values, texts, documents, renderings;

    /** Whether the database opened and every write landed, so a case may read what it holds. */
    bool filled = true;

    /** Fills a fresh database of @p config's engine, persisted under @p name inside its directory when it has one. */
    fixture_t(config_t const& config, char const* name) noexcept {
        std::string const subdirectory = fmt::format("{}/{}", config.directory() ? config.directory() : "", name);
        config_t const fresh {config.options(), config.directory() ? subdirectory.c_str() : nullptr};
        if (config.directory()) filled = expect_true(scratch_directory_t::recreate(subdirectory.c_str()));
        if (!filled) return;
        auto [opened, open_status] = open_raw(fresh);
        filled = expect_status(open_status, util::status_code_t::success_k);
        if (!filled) return;
        database = opened;
        for (std::size_t index = 0; index != entries_k; ++index) {
            keys.push_back(util::key_from_integer(index + 1));
            std::string const number = std::to_string(index + 1);
            values.push(std::string(index % 7, 'v') + number);
            texts.push("text:" + number);
            documents.push(fmt::format(R"({{"id":{},"name":"n{}","score":{}.5}})", index + 1, number, index));
            renderings.push("<p><b>" + number + "</b></p>");
        }
        ustore_keys_view_t const strided {keys.data(), sizeof(ustore_key_t)};
        blobs = create("blobs", ustore_modality_blobs_k);
        strings = create("strings", ustore_modality_strings_k);
        docs = create("docs", ustore_modality_docs_k);
        graph = create("graph", ustore_modality_graph_k);
        pages = create("pages", ustore_modality_pages_k);

        ustore_outcome_t outcome {};
        ustore_blobs_write_t blobs_write {.database = database, .outcome = &outcome, .count = entries_k};
        blobs_write.collections = {&blobs, 0}, blobs_write.keys = strided, blobs_write.values = values.view();
        ustore_blobs_write(&blobs_write);
        filled = expect_success(outcome) && filled;
        ustore_strings_write_t strings_write {.database = database, .outcome = &outcome, .count = entries_k};
        strings_write.collections = {&strings, 0}, strings_write.strings = texts.view(), strings_write.values = strided;
        ustore_strings_write(&strings_write);
        filled = expect_success(outcome) && filled;
        ustore_docs_write_t docs_write {.database = database, .outcome = &outcome, .count = entries_k};
        docs_write.collections = {&docs, 0}, docs_write.keys = strided, docs_write.values = documents.view();
        ustore_docs_write(&docs_write);
        filled = expect_success(outcome) && filled;
        // Edge `i` joins vertex `i` to vertex `i + 1`, so every vertex but the ends has degree two
        std::vector<ustore_key_t> targets(keys.begin() + 1, keys.end());
        targets.push_back(keys.front());
        ustore_graph_write_edges_t edges_write {.database = database, .outcome = &outcome, .count = entries_k};
        edges_write.collections = {&graph, 0}, edges_write.edges = strided, edges_write.sources = strided;
        edges_write.targets = {targets.data(), sizeof(ustore_key_t)};
        ustore_graph_write_edges(&edges_write);
        filled = expect_success(outcome) && filled;
        ustore_pages_import_t pages_import {.database = database, .outcome = &outcome, .count = entries_k};
        pages_import.collections = {&pages, 0}, pages_import.keys = strided, pages_import.values = renderings.view();
        pages_import.encoding = ustore_page_encoding_xml_k;
        ustore_pages_import(&pages_import);
        filled = expect_success(outcome) && filled;
    }
    ~fixture_t() noexcept { ustore_database_free(database); }

    ustore_collection_id_t create(std::string_view name, ustore_modality_t modality) noexcept {
        ustore_collection_id_t created {};
        ustore_outcome_t outcome {};
        ustore_collection_create_t create {.database = database,
                                           .outcome = &outcome,
                                           .name = util::bytes_of(name),
                                           .modality = modality,
                                           .collection = &created};
        ustore_collection_create(&create);
        filled = expect_success(outcome) && filled;
        return created;
    }
};

/** Holds when the @p count elements at device @p device equal those at host @p host, and the arena
 *  @p mover names describes as its device; otherwise fails a check at the caller's line. */
template <typename element_type_>
bool expect_column(mover_t& mover, element_type_ const* host, element_type_ const* device, std::size_t count,
                   std::source_location const where = std::source_location::current()) {
    if (!count || (!host && !device)) return true;
    located_format<> one_sided {"one side has no column"};
    one_sided.location = where; // a consteval constructor cannot take the caller's runtime location
    if (!expect_true(host && device, one_sided)) return false;
    std::vector<element_type_> const fetched = mover.fetch(device, count);
    std::span<std::byte const> const fetched_bytes = std::as_bytes(std::span<element_type_ const> {fetched});
    std::span<std::byte const> const host_bytes = std::as_bytes(std::span<element_type_ const> {host, count});
    std::size_t differing = 0;
    while (differing != host_bytes.size() && fetched_bytes[differing] == host_bytes[differing]) ++differing;
    bool const same = differing == host_bytes.size();
    unsigned const device_byte = same ? 0 : std::to_integer<unsigned>(fetched_bytes[differing]);
    unsigned const host_byte = same ? 0 : std::to_integer<unsigned>(host_bytes[differing]);
    bool const on_device = expect_true(mover.outputs_landed(), where);
    bool const fetched_whole = expect_true(mover.status().succeeded(), where);
    located_format<std::size_t, std::size_t, unsigned, unsigned> unequal {
        "byte {} of {} is {:#x} on the device, {:#x} on the host"};
    unequal.location = where;
    bool const equal = expect_true(same, unequal, differing, host_bytes.size(), device_byte, host_byte);
    return on_device && fetched_whole && equal;
}

/** Holds when the device tape of @p count strings equals the host one; otherwise fails a check. */
bool expect_tape(mover_t& mover, ustore_strings_view_t const& host, ustore_strings_view_t const& device,
                 std::size_t count) {
    if (!count) return true;
    if (!expect_true(host.layout == device.layout)) return false;
    if (host.layout == ustore_strings_layout_u64_tape_k) {
        bool const offsets = expect_column(mover, host.data.u64_tape.offsets, device.data.u64_tape.offsets, count + 1);
        std::size_t const bytes = host.data.u64_tape.offsets ? host.data.u64_tape.offsets[count] : 0;
        return expect_column(mover, host.data.u64_tape.data, device.data.u64_tape.data, bytes) && offsets;
    }
    bool const offsets = expect_column(mover, host.data.u32_tape.offsets, device.data.u32_tape.offsets, count + 1);
    std::size_t const bytes = host.data.u32_tape.offsets ? host.data.u32_tape.offsets[count] : 0;
    return expect_column(mover, host.data.u32_tape.data, device.data.u32_tape.data, bytes) && offsets;
}

#pragma region Cases

/** Both memories a VRAM executor's calls write into. */
constexpr std::array residencies_k {ustore_residency_vram_k, ustore_residency_ram_k};

/** What spawning an executor over @p positions under @p gpu_class_ceiling answers. */
ustore_status_t spawned_over(std::span<std::int32_t const> positions,
                             ustore_gpu_class_t gpu_class_ceiling = ustore_gpu_class_unknown_k) noexcept {
    ustore_outcome_t outcome {};
    ustore_executor_t executor = nullptr;
    ustore_executor_for_vram_t spawn {.executor = &executor,
                                      .outcome = &outcome,
                                      .vram = {.devices = positions.data(), .devices_count = positions.size()},
                                      .gpu_class_ceiling = gpu_class_ceiling};
    ustore_executor_for_vram(&spawn);
    ustore_executor_free(executor);
    return outcome.status;
}

/** The position @p name stands for among the listed devices, or -1 when @p expected refuses it. */
std::int32_t position_named(std::string_view name, ustore_status_t expected = ustore_status_success_k) noexcept {
    std::int32_t position = -1;
    expect_true(ustore_device_from_name(util::bytes_of(name), &position) == expected);
    return position;
}

/** Before any case opens a device, refusing a name and counting devices leave every one closed: an
 *  NVIDIA one's primary context stays inactive, and nothing selects a HIP one. */
case_result_t test_vram_refused_name_opens_nothing() {
    util::cuda_api_t const cuda = util::cuda_api_t::load();
    fake_hip_counters_t const* const counters = fake_hip_counters();
    if (!cuda && !counters) return case_result_t::skipped(no_gpu_device_k);
    std::size_t const selected = counters ? counters->selections : 0;
    position_named("cuda:63", ustore_status_device_k), position_named("rocm:63", ustore_status_device_k);
    ustore_outcome_t outcome {};
    ustore_size_t count = 0;
    ustore_gpu_devices_t counting {.outcome = &outcome, .devices_count = &count};
    ustore_gpu_devices(&counting);
    expect_true(outcome.status == ustore_status_success_k && count != 0);
    int devices_count = 0;
    int (*get_state)(int, unsigned*, int*) = nullptr;
    if (cuda &&
        expect_true(util::shared_library_t::open("libcuda.so.1").resolve("cuDevicePrimaryCtxGetState", get_state)))
        cuda.get_device_count(&devices_count);
    for (int device = 0; device != devices_count; ++device) {
        unsigned flags = 0;
        int active = 1;
        expect_true(get_state(device, &flags, &active) == 0 && !active);
    }
    if (counters) expect_equal(counters->selections, selected);
    return {};
}

/** An executor naming only the second HIP device leaves the first closed, though a thread that
 *  never picked a device reads as on it. */
case_result_t test_vram_unnamed_device_stays_closed() {
    int (*get_state)(int, unsigned*, int*) = nullptr;
    if (!fake_hip_counters() ||
        !util::shared_library_t::open("libamdhip64.so").resolve("hipDevicePrimaryCtxGetState", get_state))
        return case_result_t::skipped(needs_hip_stand_in_k);
    expect_true(spawned_over(std::array {position_named("rocm:1")}) == ustore_status_success_k);
    unsigned flags = 0;
    int active = 1;
    expect_true(get_state(0, &flags, &active) == 0 && !active);
    return {};
}

/** A device that will not open is refused as such, alone or as the last one left, and asked again
 *  later, without another being opened; one loading no bundle is told apart, and so probed once. */
case_result_t test_vram_refused_device() {
    unsigned *refused = nullptr, *classless = nullptr;
    util::shared_library_t const runtime = util::shared_library_t::open("libamdhip64.so");
    if (!runtime.resolve("fake_hip_refused_devices", refused) ||
        !runtime.resolve("fake_hip_classless_devices", classless))
        return case_result_t::skipped(needs_hip_stand_in_k);
    std::array const second {position_named("rocm:1")};
    *refused = 0b11;
    expect_true(spawned_over(second) == ustore_status_device_k);
    // Another vendor's device listed first would serve an executor naming none
    if (position_named("rocm:0") == 0)
        expect_true(spawned_over({}, ustore_gpu_class_amd_cdna3_k) == ustore_status_device_k);
    *refused = 0b01;
    expect_true(spawned_over(second) == ustore_status_success_k);
    util::gpu_drivers_t drivers;
    std::array<util::gpu_device_t, 2> devices;
    if (!expect_true(util::list_amd_gpu_devices(drivers.hip, devices) == devices.size())) return {};
    expect_true(loaded_gpu_classes(drivers, devices[0]) == 0);
    *refused = 0, *classless = 0b01;
    gpu_class_mask_t const probed = loaded_gpu_classes(drivers, devices[0]);
    expect_true(probed && pick_gpu_class(devices[0].vendor, probed, gpu_class_t::unknown_k) == gpu_class_t::unknown_k);
    *classless = 0;
    return {};
}

/** Every call that selects a device leaves the calling thread the HIP device it chose, and off any
 *  CUDA context, and one of another vendor selects no HIP device at all. */
case_result_t test_vram_keeps_callers_device(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    util::cuda_api_t const cuda = util::cuda_api_t::load();
    util::hip_api_t const hip = util::hip_api_t::load();
    int chosen = 0;
    if (cuda) cuda.set_current_context(nullptr);
    if (hip) hip.set_device(listed.vendor_ordinal == 0), hip.get_current_device(&chosen);
    auto const expect_kept = [&](std::source_location const where = std::source_location::current()) {
        util::cuda_context_handle_t context = nullptr;
        int device = chosen;
        if (cuda) cuda.get_current_context(&context);
        if (hip) hip.get_current_device(&device);
        expect_true(!context && device == chosen, where);
    };
    listed_devices(), expect_kept();
    fake_hip_counters_t const* const counters = fake_hip_counters();
    std::size_t const selected = counters ? counters->selections : 0;
    fixture_t fixture {config, "keeps_callers_device"};
    if (!fixture.filled) return {};
    for (ustore_residency_t const residency : residencies_k) {
        {
            device_call_t call {ordinal, residency};
            if (!expect_true(call.status.succeeded())) return {};
            expect_kept();
            ustore_strings_view_t values {};
            ustore_outcome_t outcome {};
            ustore_blobs_read_t read {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
            read.count = 1, read.collections = {&fixture.blobs, 0}, read.keys = {fixture.keys.data(), 0};
            read.values = &values, read.arena = call.arena;
            ustore_blobs_read(&read);
            expect_success(outcome), expect_kept();
            ArrowSchema schema {};
            ArrowDeviceArray exported {};
            ustore_strings_layout_t const other = values.layout == ustore_strings_layout_u64_tape_k
                                                      ? ustore_strings_layout_u32_tape_k
                                                      : ustore_strings_layout_u64_tape_k;
            expect_true(ustore_strings_view_to_arrow(values, 1, other, call.arena, &schema, &exported) ==
                        ustore_status_success_k);
            expect_kept();
            exported.array.release(&exported.array), schema.release(&schema);
            if (listed.vendor != ustore_gpu_vendor_apple_k) {
                void* own = nullptr;
                ustore_executor_stream_t named {.executor = call.executor, .outcome = &outcome, .stream = &own};
                ustore_executor_stream(&named);
                ustore_executor_follow_t follow {.executor = call.executor, .stream = own, .outcome = &outcome};
                ustore_executor_follow(&follow);
                expect_success(outcome), expect_kept();
            }
            ustore_executor_drain_t drain {.executor = call.executor,
                                           .outcome = &outcome,
                                           .mood = ustore_mood_parked_k};
            ustore_executor_drain(&drain);
            expect_success(outcome), expect_kept();
            ustore_arena_free(std::exchange(call.arena, nullptr));
            expect_kept();
        }
        expect_kept();
    }
    if (counters && listed.vendor != ustore_gpu_vendor_amd_k) expect_equal(counters->selections, selected);
    return {};
}

void test_vram_listing(std::size_t ordinal, ustore_gpu_device_t listed) {
    expect_true(listed.vendor != ustore_gpu_vendor_unknown_k);
    expect_true(listed.gpu_class != ustore_gpu_class_unknown_k);
    if (listed.vendor == ustore_gpu_vendor_amd_k && fake_hip_counters())
        expect_true(listed.gpu_class == ustore_gpu_class_amd_cdna3_k);
    char const* runtime = nullptr;
    switch (listed.vendor) {
    case ustore_gpu_vendor_nvidia_k: runtime = "cuda"; break;
    case ustore_gpu_vendor_amd_k: runtime = "rocm"; break;
    case ustore_gpu_vendor_apple_k: runtime = "metal"; break;
    default: return;
    }
    std::string const name = fmt::format("{}:{}", runtime, listed.vendor_ordinal);
    std::int32_t position = -1;
    ustore_bytes_view_t const spelled {reinterpret_cast<ustore_octet_t const*>(name.data()), name.size()};
    expect_true(ustore_device_from_name(spelled, &position) == ustore_status_success_k);
    expect_true(position == static_cast<std::int32_t>(ordinal));
}

/** The GPU class ceiling caps the class the device loads: its own class serves, one of the other
 *  vendor's ladder leaves it nothing to load and is unsupported, and a value no class takes is
 *  refused as an invalid argument before either. */
void test_vram_class_ceiling(std::size_t ordinal, ustore_gpu_device_t listed) {
    auto spawned_under = [ordinal](ustore_gpu_class_t gpu_class_ceiling) noexcept {
        return spawned_over(std::array {static_cast<std::int32_t>(ordinal)}, gpu_class_ceiling);
    };
    expect_true(spawned_under(listed.gpu_class) == ustore_status_success_k);
    ustore_gpu_class_t const foreign = listed.vendor == ustore_gpu_vendor_amd_k ? ustore_gpu_class_nvidia_blackwell_k
                                                                                : ustore_gpu_class_amd_cdna5_k;
    expect_true(spawned_under(foreign) == ustore_status_unsupported_k);
    expect_true(spawned_under(static_cast<ustore_gpu_class_t>(13)) == ustore_status_invalid_argument_k);
}

case_result_t test_vram_arenas(std::size_t ordinal, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    // A VRAM executor runs on its creator, so neither making nor freeing it pins that thread
    std::size_t const cpus = fu::allowed_cores_count();
    {
        device_call_t const made {ordinal, ustore_residency_vram_k};
        expect_true(made.status.succeeded() && fu::allowed_cores_count() == cpus);
    }
    expect_true(fu::allowed_cores_count() == cpus);
    device_call_t call {ordinal, ustore_residency_vram_k};
    if (!expect_true(call.status.succeeded())) return {};
    fixture_t fixture {config, "arenas"};
    if (!fixture.filled) return {};
    ustore_key_t const key = fixture.keys.front();
    ustore_strings_view_t values {};
    ustore_outcome_t outcome {};
    ustore_blobs_read_t read {.database = fixture.database, .outcome = &outcome, .count = 1};
    read.collections = {&fixture.blobs, 0}, read.keys = {&key, 0}, read.values = &values;
    // A host arena on a VRAM executor and a device arena on the calling thread are both refused
    // before the call changes them
    host_arena_t const host;
    read.executor = call.executor, read.arena = host.arena;
    ustore_blobs_read(&read);
    expect_true(outcome.status == ustore_status_device_k && !ustore_arena_generation(host.arena));
    outcome = {};
    read.executor = nullptr, read.arena = call.arena;
    ustore_blobs_read(&read);
    expect_true(outcome.status == ustore_status_device_k && !ustore_arena_generation(call.arena));
    // Only its executor's device fills an arena in RAM too, which the host reads
    device_call_t const landing {ordinal, ustore_residency_ram_k};
    outcome = {};
    read.arena = landing.arena;
    ustore_blobs_read(&read);
    expect_true(outcome.status == ustore_status_device_k && !ustore_arena_generation(landing.arena));
    read.arena = call.arena;
    outcome = {};
    read.executor = call.executor;
    ustore_blobs_read(&read);
    expect_success(outcome);
    return {};
}

/** A read's outputs export as Arrow columns living on their device, or in the host memory
 *  page-locked for it, in place and with their offsets converted to the other width, which counts
 *  the same bytes either way. */
case_result_t test_vram_exports(std::size_t ordinal, ustore_gpu_device_t listed, config_t config,
                                ustore_residency_t residency) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    device_call_t call {ordinal, residency};
    if (!expect_true(call.status.succeeded())) return {};
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    mover.lands_in(call.arena, listed, residency);
    fixture_t fixture {config, "exports"};
    if (!fixture.filled) return {};
    ustore_key_t const key = fixture.keys.front();
    ustore_strings_view_t values {};
    ustore_outcome_t outcome {};
    ustore_blobs_read_t read {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
    read.count = 1, read.collections = {&fixture.blobs, 0}, read.keys = {&key, 0}, read.values = &values;
    read.arena = call.arena;
    ustore_blobs_read(&read);
    if (!expect_success(outcome)) return {};

    ArrowSchema schema {};
    ArrowDeviceArray array {};
    expect_true(ustore_strings_view_to_arrow(values, 1, values.layout, call.arena, &schema, &array) ==
                ustore_status_success_k);
    ArrowDeviceType const vendor = export_type_of(listed, residency);
    expect_true(array.device_type == vendor);
    expect_true(array.device_id ==
                (vendor == ARROW_DEVICE_CPU ? -1 : static_cast<std::int64_t>(listed.vendor_ordinal)));
    expect_true(array.sync_event == nullptr);
    // The two offsets of the one value, of either width, fetched from the device
    auto const offsets_of = [&](ArrowDeviceArray const& exported, ustore_strings_layout_t layout) noexcept {
        if (layout == ustore_strings_layout_u64_tape_k)
            return mover.fetch(static_cast<std::uint64_t const*>(exported.array.buffers[1]), 2);
        std::vector<std::uint32_t> const narrow = mover.fetch(
            static_cast<std::uint32_t const*>(exported.array.buffers[1]), 2);
        return std::vector<std::uint64_t> {narrow.begin(), narrow.end()};
    };
    std::vector<std::uint64_t> const in_place = offsets_of(array, values.layout);
    if (array.array.release) array.array.release(&array.array);
    if (schema.release) schema.release(&schema);

    ustore_strings_layout_t const other = values.layout == ustore_strings_layout_u64_tape_k
                                              ? ustore_strings_layout_u32_tape_k
                                              : ustore_strings_layout_u64_tape_k;
    expect_true(ustore_strings_view_to_arrow(values, 1, other, call.arena, &schema, &array) == ustore_status_success_k);
    expect_true(array.device_type == vendor);
    std::vector<std::uint64_t> const converted = offsets_of(array, other);
    expect_true(mover.status().succeeded());
    expect_true(converted[0] == 0 && converted[1] == in_place[1] - in_place[0]);
    if (array.array.release) array.array.release(&array.array);
    if (schema.release) schema.release(&schema);

    // A buffer of no bytes names a host address only where the host reads the arena
    bool const host_reads = vendor != ARROW_DEVICE_CUDA && vendor != ARROW_DEVICE_ROCM;
    ArrowDeviceArray empty {};
    auto const expect_empty = [&](ustore_status_t exported) noexcept {
        if (!expect_true(exported == ustore_status_success_k)) return;
        expect_true(empty.device_type == vendor && empty.array.length == 0);
        for (std::int64_t buffer = 1; buffer != empty.array.n_buffers; ++buffer)
            expect_true((empty.array.buffers[buffer] != nullptr) == host_reads);
        empty.array.release(&empty.array), schema.release(&schema);
    };
    expect_empty(ustore_keys_view_to_arrow({}, 0, call.arena, &schema, &empty));
    expect_empty(ustore_strings_view_to_arrow({}, 0, ustore_strings_layout_u32_tape_k, call.arena, &schema, &empty));
    ustore_docs_column_view_t const column {};
    for (ustore_docs_field_type_t const type : {ustore_docs_field_type_i64_k, ustore_docs_field_type_string_k})
        expect_empty(ustore_docs_column_view_to_arrow(&column, 0, type, call.arena, &schema, &empty));
    return {};
}

/** A document gather into RAM, whose columns the kernels write where the host reads them, matches
 *  the same gather into VRAM: texts, numbers, printed numbers, an absent field and absent rows. */
case_result_t test_vram_gathers_match(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    device_call_t const vram {ordinal, ustore_residency_vram_k}, ram {ordinal, ustore_residency_ram_k};
    fixture_t fixture {config, "gathers_match"};
    if (!expect_true(vram.status.succeeded() && ram.status.succeeded()) || !fixture.filled) return {};
    mover.lands_in(vram.arena, listed, ustore_residency_vram_k);
    std::vector<ustore_key_t> keys = fixture.keys;
    keys.push_back(util::key_from_integer(1000));
    std::array const types {ustore_docs_field_type_string_k, ustore_docs_field_type_string_k,
                            ustore_docs_field_type_f64_k, ustore_docs_field_type_i64_k};
    std::array<std::size_t, types.size()> const widths {0, 0, sizeof(double), sizeof(std::int64_t)};
    tape_t fields;
    fields.push("name"), fields.push("score"), fields.push("score"), fields.push("absent");
    auto const gathered = [&](device_call_t const& call) noexcept {
        ustore_docs_column_view_t const* columns = nullptr;
        ustore_outcome_t outcome {};
        ustore_docs_gather_t gather {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
        gather.count = keys.size(), gather.collections = {&fixture.docs, 0};
        gather.keys = {keys.data(), sizeof(ustore_key_t)}, gather.fields_count = types.size();
        gather.fields = fields.view(), gather.outputs_types = types.data();
        gather.columns = &columns, gather.arena = call.arena;
        ustore_docs_gather(&gather);
        expect_success(outcome);
        return columns;
    };
    ustore_docs_column_view_t const* const in_ram = gathered(ram);
    std::vector<ustore_docs_column_view_t> const in_vram = mover.fetch(gathered(vram), types.size());
    if (!expect_true(in_ram && lives_on(ram.arena, listed, ustore_residency_ram_k))) return {};
    std::size_t const bitmap = util::divide_round_up(keys.size(), util::bits_in_byte_k);
    for (std::size_t field = 0; field != types.size(); ++field) {
        expect_column(mover, in_ram[field].validities, in_vram[field].validities, bitmap);
        expect_column(mover, in_ram[field].conversions, in_vram[field].conversions, bitmap);
        expect_column(mover, in_ram[field].collisions, in_vram[field].collisions, bitmap);
        expect_column(mover, in_ram[field].scalars, in_vram[field].scalars, keys.size() * widths[field]);
        expect_tape(mover, in_ram[field].strings, in_vram[field].strings, widths[field] ? 0 : keys.size());
    }
    return {};
}

/** A device cursor walks on its device, its keys and values landing in an arena of either residency
 *  as a host cursor's land in host pages. */
case_result_t test_vram_cursors(std::size_t ordinal, ustore_gpu_device_t listed, config_t config,
                                ustore_residency_t residency) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    device_call_t call {ordinal, residency};
    if (!expect_true(call.status.succeeded())) return {};
    mover.lands_in(call.arena, listed, residency);
    fixture_t fixture {config, "cursors"};
    if (!fixture.filled) return {};
    ustore_outcome_t outcome {};
    ustore_blobs_cursor_t cursor = nullptr;
    ustore_blobs_cursor_init_t opened {.cursor = &cursor, .database = fixture.database, .outcome = &outcome};
    opened.collection = fixture.blobs, opened.start_key = fixture.keys.front();
    ustore_blobs_cursor_init(&opened);
    if (!expect_success(outcome)) return {};
    ustore_blobs_cursor_t on_device = nullptr;
    ustore_blobs_cursor_init_t device_opened = opened;
    device_opened.cursor = &on_device, device_opened.executor = call.executor;
    ustore_blobs_cursor_init(&device_opened);
    if (!expect_success(outcome)) return {};
    ustore_key_t const *host_keys = nullptr, *device_keys = nullptr;
    ustore_strings_view_t host_values {}, device_values {};
    ustore_size_t host_written = 0, device_written = 0;
    host_arena_t const reference;
    ustore_blobs_cursor_next_t host_pull {.database = fixture.database, .outcome = &outcome};
    host_pull.cursor = cursor, host_pull.keys = &host_keys, host_pull.values = &host_values;
    host_pull.written = &host_written, host_pull.arena = reference.arena, host_pull.wanted = entries_k / 2;
    ustore_blobs_cursor_next(&host_pull);
    expect_success(outcome);
    ustore_blobs_cursor_next_t device_pull = host_pull;
    device_pull.executor = call.executor, device_pull.cursor = on_device, device_pull.keys = &device_keys;
    device_pull.values = &device_values, device_pull.written = &device_written, device_pull.arena = call.arena;
    ustore_blobs_cursor_next(&device_pull);
    expect_success(outcome);
    expect_equal(device_written, host_written);
    expect_column(mover, host_keys, device_keys, host_written);
    expect_tape(mover, host_values, device_values, host_written);
    ustore_blobs_cursor_free(on_device);
    ustore_blobs_cursor_free(cursor);

    // A cursor holds the engine of one kind of executor, so a pull on the other finds none to run
    auto const refused_off_its_side = [&]<typename init_type_, typename cursor_type_, typename next_type_>(
                                          void (*open)(init_type_*), void (*next)(next_type_*),
                                          void (*free)(cursor_type_), ustore_collection_id_t collection) {
        for (ustore_executor_t const opener : {call.executor, static_cast<ustore_executor_t>(nullptr)}) {
            cursor_type_ walk = nullptr;
            init_type_ init {.cursor = &walk, .database = fixture.database, .executor = opener, .outcome = &outcome};
            init.collection = collection;
            open(&init);
            if (!expect_success(outcome)) continue;
            next_type_ pull {.database = fixture.database, .outcome = &outcome};
            pull.cursor = walk, pull.wanted = 1;
            pull.executor = opener ? nullptr : call.executor;
            pull.arena = opener ? reference.arena : call.arena;
            next(&pull);
            expect_true(outcome.status == ustore_status_device_k);
            free(walk);
        }
    };
    refused_off_its_side(&ustore_blobs_cursor_init, &ustore_blobs_cursor_next, &ustore_blobs_cursor_free,
                         fixture.blobs);
    refused_off_its_side(&ustore_strings_cursor_init, &ustore_strings_cursor_next, &ustore_strings_cursor_free,
                         fixture.strings);
    refused_off_its_side(&ustore_docs_cursor_init, &ustore_docs_cursor_next, &ustore_docs_cursor_free, fixture.docs);
    refused_off_its_side(&ustore_pages_cursor_init, &ustore_pages_cursor_next, &ustore_pages_cursor_free,
                         fixture.pages);
    refused_off_its_side(&ustore_graph_vertices_cursor_init, &ustore_graph_vertices_cursor_next,
                         &ustore_graph_vertices_cursor_free, fixture.graph);
    return {};
}

/** What a listing verb answers: a scan from the first key, or a sample whose draw is random. */
enum class listing_kind_t : bool { scan_k, sample_k };

case_result_t test_vram_reads(std::size_t ordinal, ustore_gpu_device_t listed, config_t config,
                              ustore_residency_t residency) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    device_call_t call {ordinal, residency};
    if (!expect_true(call.status.succeeded())) return {};
    mover.lands_in(call.arena, listed, residency);
    fixture_t fixture {config, "reads"};
    if (!fixture.filled) return {};
    std::size_t const count = entries_k + 4;
    std::vector<ustore_key_t> asked = fixture.keys;
    for (std::size_t extra = 0; extra != 4; ++extra) asked.push_back(util::key_from_integer(1000 + extra));
    ustore_keys_view_t const keys {asked.data(), sizeof(ustore_key_t)};
    host_arena_t const kept;

    {
        ustore_octet_t const *host_presences = nullptr, *device_presences = nullptr;
        ustore_length_t const *host_lengths = nullptr, *device_lengths = nullptr;
        ustore_strings_view_t host_values {}, device_values {};
        ustore_blobs_read_t arguments {.database = fixture.database, .count = count};
        arguments.collections = {&fixture.blobs, 0}, arguments.keys = keys;
        ustore_blobs_read_t host = arguments, device = arguments;
        host.presences = &host_presences, host.lengths = &host_lengths, host.values = &host_values;
        device.presences = &device_presences, device.lengths = &device_lengths, device.values = &device_values;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host.outcome = &host_outcome, host.arena = kept.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_blobs_read(&host), ustore_blobs_read(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_presences, device_presences, util::divide_round_up(count, util::bits_in_byte_k));
        expect_column(mover, host_lengths, device_lengths, count);
        expect_tape(mover, host_values, device_values, count);
        // Every carve is padded to 64 zeroed bytes, as Arrow reads a validity bitmap whole
        std::vector<ustore_octet_t> const padded = mover.fetch(device_presences, 64);
        bool tail_zeroed = true;
        for (std::size_t index = util::divide_round_up(count, util::bits_in_byte_k); index < padded.size(); ++index)
            tail_zeroed &= padded[index] == 0;
        expect_true(tail_zeroed);
    }
    // Every listing verb: one scan from the first key, and a sample, whose draw is random, compared by its offsets
    auto const listing = [&]<typename arguments_type_>(void (*verb)(arguments_type_*), ustore_collection_id_t& from,
                                                       listing_kind_t kind) {
        ustore_length_t const *host_offsets = nullptr, *device_offsets = nullptr;
        ustore_key_t const *host_keys = nullptr, *device_keys = nullptr;
        arguments_type_ host {.database = fixture.database, .count = 1}, device = host;
        host.collections = device.collections = {&from, 0};
        host.wanted = device.wanted = entries_k / 2;
        host.offsets = &host_offsets, host.keys = &host_keys;
        device.offsets = &device_offsets, device.keys = &device_keys;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        verb(&host), verb(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_offsets, device_offsets, 2);
        if (kind == listing_kind_t::scan_k && host_offsets)
            expect_column(mover, host_keys, device_keys, host_offsets[1]);
    };
    listing(&ustore_blobs_scan, fixture.blobs, listing_kind_t::scan_k);
    {
        // The keys one call lists feed the next from where they landed
        ustore_key_t const* listed_keys = nullptr;
        ustore_length_t const *offsets = nullptr, *lengths = nullptr;
        ustore_outcome_t outcome {};
        ustore_blobs_scan_t scan {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
        scan.count = 1, scan.collections = {&fixture.blobs, 0}, scan.wanted = entries_k;
        scan.arena = call.arena, scan.offsets = &offsets, scan.keys = &listed_keys;
        ustore_blobs_scan(&scan);
        expect_success(outcome);
        ustore_arena_t next = nullptr;
        ustore_arena_init_t init {.arena = &next,
                                  .executor = call.executor,
                                  .residency = residency,
                                  .outcome = &outcome};
        ustore_arena_init(&init);
        expect_success(outcome);
        ustore_blobs_read_t read {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
        read.count = entries_k, read.collections = {&fixture.blobs, 0}, read.arena = next;
        read.keys = {listed_keys, sizeof(ustore_key_t)}, read.lengths = &lengths;
        ustore_blobs_read(&read);
        expect_success(outcome);
        std::vector<ustore_length_t> expected;
        for (std::size_t index = 0; index != entries_k; ++index)
            expected.push_back(fixture.values.offsets[index + 1] - fixture.values.offsets[index]);
        expect_column(mover, expected.data(), lengths, entries_k);
        ustore_arena_free(next);
    }
    listing(&ustore_blobs_sample, fixture.blobs, listing_kind_t::sample_k);
    listing(&ustore_docs_scan, fixture.docs, listing_kind_t::scan_k);
    listing(&ustore_docs_sample, fixture.docs, listing_kind_t::sample_k);
    listing(&ustore_graph_scan_vertices, fixture.graph, listing_kind_t::scan_k);
    listing(&ustore_pages_scan, fixture.pages, listing_kind_t::scan_k);

    {
        ustore_octet_t const *host_presences = nullptr, *device_presences = nullptr;
        ustore_key_t const *host_values = nullptr, *device_values = nullptr;
        ustore_strings_read_t host {.database = fixture.database, .count = entries_k}, device = host;
        host.collections = device.collections = {&fixture.strings, 0};
        host.strings = device.strings = fixture.texts.view();
        host.presences = &host_presences, host.values = &host_values;
        device.presences = &device_presences, device.values = &device_values;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host.outcome = &host_outcome, host.arena = kept.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_strings_read(&host), ustore_strings_read(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_presences, device_presences, util::divide_round_up(entries_k, util::bits_in_byte_k));
        expect_column(mover, host_values, device_values, entries_k);
    }
    {
        ustore_length_t const *host_offsets = nullptr, *device_offsets = nullptr;
        ustore_strings_view_t host_strings {}, device_strings {};
        std::string_view const prefix = "text:1";
        tape_t prefixes;
        prefixes.push(prefix);
        ustore_strings_scan_t host {.database = fixture.database, .count = 1}, device = host;
        host.collections = device.collections = {&fixture.strings, 0};
        host.prefixes = device.prefixes = prefixes.view();
        host.wanted = device.wanted = entries_k;
        host.offsets = &host_offsets, host.strings = &host_strings;
        device.offsets = &device_offsets, device.strings = &device_strings;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_strings_scan(&host), ustore_strings_scan(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_offsets, device_offsets, 2);
        if (host_offsets) expect_tape(mover, host_strings, device_strings, host_offsets[1]);
    }
    // Whole documents and pages, then one field of every document
    auto const rendering = [&]<typename arguments_type_>(void (*verb)(arguments_type_*), ustore_collection_id_t& from,
                                                         ustore_strings_view_t fields) {
        ustore_octet_t const *host_presences = nullptr, *device_presences = nullptr;
        ustore_length_t const *host_lengths = nullptr, *device_lengths = nullptr;
        ustore_strings_view_t host_values {}, device_values {};
        arguments_type_ host {.database = fixture.database, .count = count}, device = host;
        host.collections = device.collections = {&from, 0};
        host.keys = device.keys = keys;
        if constexpr (requires { host.fields; }) host.fields = device.fields = fields;
        if constexpr (requires { host.outputs_encoding; })
            host.outputs_encoding = device.outputs_encoding = ustore_page_encoding_xml_k;
        host.presences = &host_presences, host.lengths = &host_lengths, host.values = &host_values;
        device.presences = &device_presences, device.lengths = &device_lengths, device.values = &device_values;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        verb(&host), verb(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_presences, device_presences, util::divide_round_up(count, util::bits_in_byte_k));
        expect_column(mover, host_lengths, device_lengths, count);
        expect_tape(mover, host_values, device_values, count);
    };
    tape_t names;
    for (std::size_t index = 0; index != count; ++index) names.push("name");
    rendering(&ustore_docs_read, fixture.docs, {});
    rendering(&ustore_docs_read, fixture.docs, names.view());
    rendering(&ustore_pages_read, fixture.pages, {});
    auto const gathering = [&] {
        tape_t fields;
        fields.push("name"), fields.push("score"), fields.push("id");
        ustore_docs_field_type_t const types[3] = {ustore_docs_field_type_string_k, ustore_docs_field_type_f64_k,
                                                   ustore_docs_field_type_i64_k};
        std::size_t const widths[3] = {0, sizeof(double), sizeof(std::int64_t)};
        ustore_docs_column_view_t const *host_columns = nullptr, *device_columns = nullptr;
        ustore_docs_gather_t host {.database = fixture.database, .count = count}, device = host;
        host.collections = device.collections = {&fixture.docs, 0};
        host.keys = device.keys = keys;
        host.fields_count = device.fields_count = 3;
        host.fields = device.fields = fields.view();
        host.outputs_types = device.outputs_types = types;
        host.columns = &host_columns, device.columns = &device_columns;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host.outcome = &host_outcome, host.arena = kept.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        device.completion = ustore_completion_deferred_k;
        ustore_docs_gather(&host), ustore_docs_gather(&device);
        expect_true(ustore_outcome_wait(&device_outcome) == ustore_status_success_k);
        expect_success(host_outcome);
        expect_success(device_outcome);
        if (host_columns && expect_true(device_columns && mover.outputs_landed())) {
            std::vector<ustore_docs_column_view_t> const columns = mover.fetch(device_columns, 3);
            for (std::size_t field = 0; field != 3; ++field) {
                ustore_docs_column_view_t const &on_host = host_columns[field], &on_device = columns[field];
                std::size_t const bitmap = util::divide_round_up(count, util::bits_in_byte_k);
                expect_column(mover, on_host.validities, on_device.validities, bitmap);
                expect_column(mover, on_host.conversions, on_device.conversions, bitmap);
                expect_column(mover, on_host.collisions, on_device.collisions, bitmap);
                expect_column(mover, on_host.scalars, on_device.scalars, count * widths[field]);
                expect_tape(mover, on_host.strings, on_device.strings, widths[field] ? 0 : count);
            }
        }
        else expect_true(!host_columns);
    };
    gathering();
    // Only the host rounds a decimal longer than a double holds, so it serves the whole call
    {
        tape_t documents;
        documents.push(R"({"id":7,"name":"long","score":0.12345678901234567890123})");
        ustore_outcome_t outcome {};
        ustore_docs_write_t write {.database = fixture.database, .outcome = &outcome, .count = 1};
        write.collections = {&fixture.docs, 0}, write.keys = {&asked.back(), 0}, write.values = documents.view();
        ustore_docs_write(&write);
        expect_success(outcome);
    }
    gathering();
    {
        ustore_vertex_degree_t const *host_degrees = nullptr, *device_degrees = nullptr;
        ustore_length_t const *host_offsets = nullptr, *device_offsets = nullptr;
        ustore_key_t const *host_edges = nullptr, *device_edges = nullptr;
        ustore_graph_read_edges_t host {.database = fixture.database, .count = count}, device = host;
        host.collections = device.collections = {&fixture.graph, 0};
        host.vertices = device.vertices = keys;
        host.degrees_per_vertex = &host_degrees, host.edges_offsets = &host_offsets,
        host.edges_per_vertex = &host_edges;
        device.degrees_per_vertex = &device_degrees, device.edges_offsets = &device_offsets;
        device.edges_per_vertex = &device_edges;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host.outcome = &host_outcome, host.arena = kept.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_graph_read_edges(&host), ustore_graph_read_edges(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_degrees, device_degrees, count);
        expect_column(mover, host_offsets, device_offsets, count + 1);
        if (host_offsets) expect_column(mover, host_edges, device_edges, 3 * host_offsets[count]);
    }
    return {};
}

case_result_t test_vram_staging(std::size_t ordinal, ustore_gpu_device_t listed,
                                std::vector<ustore_gpu_device_t> others, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    device_call_t call {ordinal, ustore_residency_vram_k};
    if (!expect_true(call.status.succeeded())) return {};
    mover.lands_in(call.arena, listed, ustore_residency_vram_k);
    fixture_t fixture {config, "staging"};
    if (!fixture.filled) return {};
    host_arena_t const kept;

    // Keys and a tape of strings on the executor's own device are downloaded once and read as the host's
    ustore_key_t const* const placed_keys = mover.place(std::span<ustore_key_t const> {fixture.keys});
    ustore_byte_t const* const placed_bytes = mover.place(std::span<ustore_byte_t const> {
        reinterpret_cast<ustore_byte_t const*>(fixture.texts.bytes.data()), fixture.texts.bytes.size()});
    std::uint32_t const* const placed_offsets = mover.place(std::span<std::uint32_t const> {fixture.texts.offsets});
    if (!expect_true(mover.status().succeeded())) return {};
    {
        ustore_strings_view_t host_values {}, device_values {};
        ustore_blobs_read_t host {.database = fixture.database, .count = entries_k}, device = host;
        host.collections = device.collections = {&fixture.blobs, 0};
        host.keys = {fixture.keys.data(), sizeof(ustore_key_t)};
        device.keys = {placed_keys, sizeof(ustore_key_t)};
        host.values = &host_values, device.values = &device_values;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host.outcome = &host_outcome, host.arena = kept.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_blobs_read(&host), ustore_blobs_read(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_tape(mover, host_values, device_values, entries_k);
    }
    {
        ustore_key_t const *host_values = nullptr, *device_values = nullptr;
        ustore_strings_read_t host {.database = fixture.database, .count = entries_k}, device = host;
        host.collections = device.collections = {&fixture.strings, 0};
        host.strings = fixture.texts.view();
        device.strings = util::u32_tape(placed_bytes, placed_offsets);
        host.values = &host_values, device.values = &device_values;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_strings_read(&host), ustore_strings_read(&device);
        expect_success(host_outcome);
        expect_success(device_outcome);
        expect_column(mover, host_values, device_values, entries_k);
    }
    // Keys on another vendor's device are refused, never read as host memory
    for (ustore_gpu_device_t const& other : others) {
        if (other.vendor == listed.vendor) continue;
        mover_t foreign;
        if (!expect_true(foreign.open(other).succeeded())) return {};
        ustore_key_t const* const foreign_keys = foreign.place(std::span<ustore_key_t const> {fixture.keys});
        if (!expect_true(foreign.status().succeeded())) return {};
        ustore_strings_view_t values {};
        ustore_outcome_t outcome {};
        ustore_blobs_read_t read {.database = fixture.database,
                                  .executor = call.executor,
                                  .outcome = &outcome,
                                  .count = entries_k};
        read.collections = {&fixture.blobs, 0}, read.keys = {foreign_keys, sizeof(ustore_key_t)};
        read.values = &values, read.arena = call.arena;
        ustore_blobs_read(&read);
        expect_true(outcome.status == ustore_status_device_k);
        expect_true(values.data.u32_tape.offsets == nullptr);
    }
    return {};
}

/** What the HIP stand-in counted over one call. */
fake_hip_counters_t counted_since(fake_hip_counters_t const& before, fake_hip_counters_t const& after) noexcept {
    return {after.allocations - before.allocations,
            after.frees - before.frees,
            after.managed_allocations - before.managed_allocations,
            after.fills - before.fills,
            after.uploads - before.uploads,
            after.downloads - before.downloads,
            after.registrations - before.registrations,
            after.unregistrations - before.unregistrations,
            after.waits - before.waits,
            after.pointer_queries - before.pointer_queries,
            after.stream_creations - before.stream_creations,
            after.stream_destructions - before.stream_destructions,
            after.callbacks - before.callbacks};
}

void print_counted(char const* label, fake_hip_counters_t const& counted) {
    fmt::println("  {}: {} uploads, {} downloads, {} fills, {} waits, {} allocations, {} frees, {} pins, {} queries",
                 label, counted.uploads, counted.downloads, counted.fills, counted.waits, counted.allocations,
                 counted.frees, counted.registrations, counted.pointer_queries);
}

case_result_t test_vram_warm_calls(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    // Without the stand-in the calls still run, one cold and three warm, for a driver trace to count
    fake_hip_counters_t const* const counters = listed.vendor == ustore_gpu_vendor_amd_k ? fake_hip_counters()
                                                                                         : nullptr;
    fake_hip_counters_t const unused {};
    fake_hip_counters_t const& counted = counters ? *counters : unused;
    device_call_t call {ordinal, ustore_residency_vram_k};
    if (!expect_true(call.status.succeeded())) return {};
    fixture_t fixture {config, "warm_calls"};
    if (!fixture.filled) return {};
    ustore_octet_t const* presences = nullptr;
    ustore_length_t const* lengths = nullptr;
    ustore_strings_view_t values {};
    ustore_outcome_t outcome {};
    ustore_blobs_read_t read {.database = fixture.database,
                              .executor = call.executor,
                              .outcome = &outcome,
                              .count = entries_k};
    read.collections = {&fixture.blobs, 0}, read.keys = {fixture.keys.data(), sizeof(ustore_key_t)};
    read.presences = &presences, read.lengths = &lengths, read.values = &values, read.arena = call.arena;
    fake_hip_counters_t const before_cold = counted;
    ustore_blobs_read(&read);
    expect_success(outcome);
    fake_hip_counters_t const cold = counted_since(before_cold, counted);
    for (std::size_t repeat = 0; repeat != 3; ++repeat) {
        fake_hip_counters_t const before_warm = counted;
        ustore_blobs_read(&read);
        expect_success(outcome);
        fake_hip_counters_t const warm = counted_since(before_warm, counted);
        if (!counters) continue;
        if (repeat == 0) print_counted("cold blobs.read", cold), print_counted("warm blobs.read", warm);
        expect_true(warm.uploads == 4);
        // The stream ends the call through its callback, so the host waits on no stream
        expect_true(warm.waits == 0 && warm.callbacks == 1);
        expect_true(warm.allocations == 0);
        expect_true(warm.registrations == 0);
        expect_true(warm.frees == 0);
        expect_true(warm.downloads == 0);
    }
    if (!counters) return case_result_t::skipped(needs_hip_stand_in_k);
    expect_true(cold.uploads == 4);
    expect_true(cold.waits == 0 && cold.callbacks == 1);
    expect_true(cold.allocations >= 1);
    return {};
}

/** A deferred read served through the host verb is still deferred once submitted, while the
 *  stream holds the callback ending it, and final once the stream drains: failed with its outputs
 *  null and its arena's memory given up when the queued work fails, and otherwise holding the
 *  values, after which its executor is closed at once, as nothing of the call touches it past its
 *  end. The stand-in's device memory is the host's, so the outputs read in place. */
case_result_t test_vram_streams_end_deferred_reads(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    using hold_t = void (*)(int);
    using drain_t = void (*)(int);
    hold_t hold = nullptr;
    drain_t drain = nullptr;
    unsigned* refused_waits = nullptr;
    util::shared_library_t const runtime = util::shared_library_t::open("libamdhip64.so");
    if (listed.vendor != ustore_gpu_vendor_amd_k || !runtime.resolve("fake_hip_hold_callbacks", hold) ||
        !runtime.resolve("fake_hip_drain", drain) || !runtime.resolve("fake_hip_refused_waits", refused_waits))
        return case_result_t::skipped(needs_hip_stand_in_k);
    fixture_t fixture {config, "streams_end_deferred_reads"};
    if (!fixture.filled) return {};
    std::array<std::int32_t, 1> const named {static_cast<std::int32_t>(ordinal)};
    ustore_executor_t executor = nullptr;
    ustore_arena_t arena = nullptr;
    ustore_outcome_t outcome {};
    ustore_executor_for_vram_t spawn {.executor = &executor,
                                      .outcome = &outcome,
                                      .vram = {.devices = named.data(), .devices_count = named.size()}};
    ustore_executor_for_vram(&spawn);
    if (!expect_success(outcome)) return {};
    ustore_arena_init_t init {.arena = &arena,
                              .executor = executor,
                              .residency = ustore_residency_vram_k,
                              .outcome = &outcome};
    ustore_arena_init(&init);
    if (!expect_success(outcome)) return ustore_executor_free(executor), case_result_t {};
    ustore_octet_t const* presences = nullptr;
    ustore_length_t const* lengths = nullptr;
    ustore_strings_view_t values {};
    ustore_blobs_read_t read {.database = fixture.database,
                              .executor = executor,
                              .outcome = &outcome,
                              .completion = ustore_completion_deferred_k,
                              .count = entries_k};
    read.collections = {&fixture.blobs, 0}, read.keys = {fixture.keys.data(), sizeof(ustore_key_t)};
    read.presences = &presences, read.lengths = &lengths, read.values = &values, read.arena = arena;
    constexpr int failed_k = 1;
    hold(1);
    ustore_blobs_read(&read);
    expect_true(ustore_outcome_status(&outcome) == ustore_status_deferred_k);
    // The call in flight keeps no arena and no cursor of the executor waiting
    ustore_outcome_t placed {};
    ustore_arena_t beside = nullptr;
    init.arena = &beside, init.outcome = &placed;
    ustore_arena_init(&init);
    if (expect_success(placed)) expect_true(lives_on(beside, listed, ustore_residency_vram_k));
    ustore_arena_free(beside);
    ustore_blobs_cursor_t cursor = nullptr;
    ustore_blobs_cursor_init_t opened {.cursor = &cursor,
                                       .database = fixture.database,
                                       .executor = executor,
                                       .outcome = &placed,
                                       .collection = fixture.blobs};
    ustore_blobs_cursor_init(&opened);
    expect_success(placed);
    ustore_blobs_cursor_free(cursor);
    expect_true(ustore_outcome_status(&outcome) == ustore_status_deferred_k);
    drain(failed_k);
    expect_true(ustore_outcome_status(&outcome) == ustore_status_device_k);
    expect_true(presences == nullptr && lengths == nullptr && values.data.u32_tape.offsets == nullptr);

    // The next call asks the failed stream to drain, and serves from new scratch when it cannot
    *refused_waits = 1;
    ustore_blobs_read(&read);
    expect_true(!*refused_waits && ustore_outcome_status(&outcome) == ustore_status_deferred_k);
    drain(0);
    hold(0);
    if (expect_success(outcome) && expect_true(presences && lengths))
        for (std::size_t index = 0; index != entries_k; ++index) {
            std::string const expected = std::string(index % 7, 'v') + std::to_string(index + 1);
            bool const wide = values.layout == ustore_strings_layout_u64_tape_k;
            std::uint64_t const offset = wide ? values.data.u64_tape.offsets[index]
                                              : values.data.u32_tape.offsets[index];
            ustore_byte_t const* const data = wide ? values.data.u64_tape.data : values.data.u32_tape.data;
            expect_true((presences[index / 8] >> (index % 8)) & 1);
            expect_true(lengths[index] == expected.size());
            expect_true(std::string_view {reinterpret_cast<char const*>(data + offset), expected.size()} == expected);
        }
    // The failed read gave up its chunks, which the close reports
    expect_true(answer_of(ustore_arena_close, arena) == ustore_status_device_k);
    ustore_arena_free(arena);
    expect_true(answer_of(ustore_executor_close, executor) == ustore_status_success_k);
    expect_true(ustore_executor_residency(executor) == ustore_residency_vram_k);
    ustore_blobs_cursor_init(&opened);
    expect_true(placed.status == ustore_status_uninitialized_k && !cursor);
    ustore_executor_free(executor);
    return {};
}

/** An arena outlives its executor's close: a view holding its outputs since before still names the
 *  GPU and reads them, the caller destroys its own streams right after it, one per device at
 *  @p ordinals, and the arena then gives every chunk back without naming a stream. Another executor
 *  plays the caller, as its streams go with it. */
case_result_t test_vram_arena_outlives_executor(std::vector<std::int32_t> ordinals, ustore_gpu_device_t listed,
                                                config_t config) {
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    fixture_t fixture {config, "arena_outlives_executor"};
    if (!fixture.filled) return {};
    fake_hip_counters_t const* const counters = listed.vendor == ustore_gpu_vendor_amd_k ? fake_hip_counters()
                                                                                         : nullptr;
    std::size_t (*live)() = nullptr;
    if (counters) util::shared_library_t::open("libamdhip64.so").resolve("fake_hip_live_ranges", live);
    std::size_t const ranges_before = live ? live() : 0, strays_before = counters ? counters->stray_streams : 0;

    ustore_outcome_t outcome {};
    host_arena_t const reference;
    ustore_length_t const* host_offsets = nullptr;
    ustore_key_t const* host_keys = nullptr;
    ustore_blobs_scan_t scan {.database = fixture.database, .outcome = &outcome, .count = 1, .wanted = entries_k};
    scan.collections = {&fixture.blobs, 0};
    // A filter runs the library's kernels on every device, which the stand-in cannot
    std::array<std::uint32_t, 2> const pattern_offsets {0, 3};
    if (embeds_kernels(listed) && !counters)
        scan.patterns = {.patterns = util::u32_tape("vvv", pattern_offsets.data()),
                         .count = 1,
                         .kind = ustore_pattern_kind_substrings_k};
    scan.offsets = &host_offsets, scan.keys = &host_keys, scan.arena = reference.arena;
    ustore_blobs_scan(&scan);
    if (!expect_success(outcome) || !expect_true(host_offsets && host_offsets[1])) return {};

    for (ustore_residency_t const residency : residencies_k) {
        ustore_executor_t caller = nullptr, executor = nullptr;
        ustore_executor_for_vram_t spawn {.executor = &caller,
                                          .outcome = &outcome,
                                          .vram = {.devices = ordinals.data(), .devices_count = ordinals.size()}};
        ustore_executor_for_vram(&spawn);
        if (!expect_success(outcome)) return {};
        std::vector<void*> callers_streams(ordinals.size());
        for (std::size_t position = 0; position != ordinals.size(); ++position) {
            ustore_executor_stream_t named {.executor = caller, .position = position, .outcome = &outcome};
            named.stream = &callers_streams[position];
            ustore_executor_stream(&named);
            expect_success(outcome);
        }
        spawn.executor = &executor, spawn.streams = callers_streams.data();
        ustore_executor_for_vram(&spawn);
        ustore_arena_t arena = nullptr;
        ustore_arena_init_t init {.arena = &arena, .executor = executor, .residency = residency, .outcome = &outcome};
        if (expect_success(outcome)) ustore_arena_init(&init);
        if (!expect_success(outcome)) return {};
        ustore_length_t const* offsets = nullptr;
        ustore_key_t const* keys = nullptr;
        scan.executor = executor, scan.offsets = &offsets, scan.keys = &keys, scan.arena = arena;
        ustore_blobs_scan(&scan);
        expect_success(outcome);
        expect_true(answer_of(ustore_arena_hold_outputs, arena) == ustore_status_success_k);

        expect_true(answer_of(ustore_executor_close, executor) == ustore_status_success_k);
        ustore_executor_free(caller);
        // Only the closed executor could copy keys of another stride
        ArrowSchema schema {};
        ArrowDeviceArray column {};
        expect_true(ustore_keys_view_to_arrow({keys, 2 * sizeof(ustore_key_t)}, host_offsets[1] / 2, arena, &schema,
                                              &column) == ustore_status_uninitialized_k);
        mover.lands_in(arena, listed, residency);
        expect_column(mover, host_offsets, offsets, 2);
        expect_column(mover, host_keys, keys, host_offsets[1]);
        expect_true(answer_of(ustore_arena_close, arena) == ustore_status_contended_k);
        ustore_arena_release_outputs(arena);
        expect_true(answer_of(ustore_arena_close, arena) == ustore_status_success_k);
        ustore_arena_free(arena);
        ustore_executor_free(executor);
        if (live) expect_equal(live(), ranges_before);
    }
    if (counters) expect_equal(counters->stray_streams, strays_before);
    return {};
}

/** What the wait of one executor's close sees of another close of the same executor. */
struct executor_closing_t {
    ustore_executor_t executor = nullptr;
    std::uint32_t closing = 0, returned = 0;
    bool drained = false;
    bool returned_early = false;
};

/** Two threads closing one executor both return only after it drained, the winner paused in its
 *  wait until the other is at its close. */
case_result_t test_vram_closed_twice_at_once(std::size_t ordinal, ustore_gpu_device_t listed) {
    void (**handler)(void*) = nullptr;
    void** state = nullptr;
    util::shared_library_t const runtime = util::shared_library_t::open("libamdhip64.so");
    if (listed.vendor != ustore_gpu_vendor_amd_k || !runtime.resolve("fake_hip_wait_handler", handler) ||
        !runtime.resolve("fake_hip_wait_state", state))
        return case_result_t::skipped(needs_hip_stand_in_k);
    device_call_t call {ordinal, ustore_residency_vram_k};
    fu::topology_t topology;
    if (!expect_true(call.status.succeeded() && fu::succeeded(topology.harvest()))) return {};
    auto [closing_threads, threads_status] = util::spawn_pool<fu::pool_t>(topology, 2, fu::caller_exclusive_k);
    if (!expect_true(st::succeeded(threads_status))) return {};
    std::size_t const destroyed_before = fake_hip_counters()->stream_destructions;
    executor_closing_t closed {.executor = call.executor};
    *state = &closed;
    *handler = [](void* seen) noexcept {
        executor_closing_t& closes = *static_cast<executor_closing_t*>(seen);
        fu::standard_atomic_ref<std::uint32_t> const closing {closes.closing}, returned {closes.returned};
        expect_true(spin_until([&closing]() noexcept { return closing.load(std::memory_order_acquire) == 2; }));
        for (std::size_t turn = 0; turn != 100 && !closes.returned_early; ++turn) {
            std::this_thread::yield();
            closes.returned_early = returned.load(std::memory_order_acquire) != 0;
        }
        closes.drained = true;
    };
    auto const close = [&closed](fu::thread_in_domain_t) noexcept {
        fu::standard_atomic_ref<std::uint32_t> {closed.closing}.fetch_add(1, std::memory_order_release);
        expect_true(answer_of(ustore_executor_close, closed.executor) == ustore_status_success_k);
        fu::standard_atomic_ref<std::uint32_t> {closed.returned}.fetch_add(1, std::memory_order_release);
    };
    expect_true(!fu::failed(closing_threads.for_threads(close)));
    *handler = nullptr;
    expect_true(closed.drained && !closed.returned_early && closed.returned == 2);
    expect_equal(fake_hip_counters()->stream_destructions - destroyed_before, std::size_t {1});
    return {};
}

case_result_t test_vram_frees_everything(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    if (listed.vendor != ustore_gpu_vendor_amd_k || !fake_hip_counters())
        return case_result_t::skipped(needs_hip_stand_in_k);
    using live_ranges_t = std::size_t (*)();
    live_ranges_t live = nullptr;
    util::shared_library_t::open("libamdhip64.so").resolve("fake_hip_live_ranges", live);
    std::size_t const before = live();
    for (ustore_residency_t const residency : residencies_k) {
        device_call_t call {ordinal, residency};
        if (!expect_true(call.status.succeeded())) return {};
        fixture_t fixture {config, "frees_everything"};
        if (!fixture.filled) return {};
        // A request past the first run grows the arena, and the next call frees the older run
        for (std::size_t width : {std::size_t {1}, entries_k}) {
            ustore_strings_view_t values {};
            ustore_outcome_t outcome {};
            ustore_blobs_read_t read {.database = fixture.database,
                                      .executor = call.executor,
                                      .outcome = &outcome,
                                      .count = width};
            read.collections = {&fixture.blobs, 0}, read.keys = {fixture.keys.data(), sizeof(ustore_key_t)};
            read.values = &values, read.arena = call.arena;
            ustore_blobs_read(&read);
            if (!expect_success(outcome)) return {};
        }
    }
    expect_true(live() == before);
    return {};
}

/** A call whose arena's older page-locked chunk the driver refuses to free still lands its outputs,
 *  and the arena's close reports the chunk that stays allocated. */
case_result_t test_vram_refused_free(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    unsigned* refused = nullptr;
    if (listed.vendor != ustore_gpu_vendor_amd_k ||
        !util::shared_library_t::open("libamdhip64.so").resolve("fake_hip_refused_host_frees", refused))
        return case_result_t::skipped(needs_hip_stand_in_k);
    device_call_t call {ordinal, ustore_residency_ram_k};
    fixture_t fixture {config, "refused_free"};
    if (!expect_true(call.status.succeeded()) || !fixture.filled) return {};
    auto const read_repeated = [&](std::size_t count) noexcept {
        ustore_strings_view_t values {};
        ustore_outcome_t outcome {};
        ustore_blobs_read_t read {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
        read.count = count, read.collections = {&fixture.blobs, 0}, read.values = &values, read.arena = call.arena;
        read.keys = {fixture.keys.data(), 0};
        ustore_blobs_read(&read);
        return outcome.status;
    };
    // The second read outgrows the first chunk, so the third is the one to free it
    expect_true(read_repeated(1) == ustore_status_success_k && read_repeated(4096) == ustore_status_success_k);
    *refused = 1;
    expect_true(read_repeated(1) == ustore_status_success_k && !*refused);
    expect_true(answer_of(ustore_arena_close, call.arena) == ustore_status_device_k);
    expect_true(answer_of(ustore_arena_close, call.arena) == ustore_status_success_k);
    return {};
}

/** A call whose device fails gives up the arena it may still be writing, of either residency, which
 *  the call and the arena's close both report, though the executor closed first and every wait
 *  after the failed one succeeds. */
case_result_t test_vram_failed_wait(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    unsigned* refused = nullptr;
    std::size_t (*live)() = nullptr;
    util::shared_library_t const runtime = util::shared_library_t::open("libamdhip64.so");
    if (listed.vendor != ustore_gpu_vendor_amd_k || !runtime.resolve("fake_hip_refused_waits", refused) ||
        !runtime.resolve("fake_hip_live_ranges", live))
        return case_result_t::skipped(needs_hip_stand_in_k);
    fixture_t fixture {config, "failed_wait"};
    if (!fixture.filled) return {};
    for (ustore_residency_t const residency : residencies_k) {
        device_call_t call {ordinal, residency};
        if (!expect_true(call.status.succeeded())) return {};
        ustore_blobs_cursor_t cursor = nullptr;
        ustore_outcome_t outcome {};
        ustore_blobs_cursor_init_t opened {.cursor = &cursor, .database = fixture.database, .outcome = &outcome};
        opened.executor = call.executor, opened.collection = fixture.blobs, opened.start_key = fixture.keys.front();
        ustore_blobs_cursor_init(&opened);
        if (!expect_success(outcome)) return {};
        ustore_key_t const* keys = nullptr;
        ustore_size_t written = 0;
        ustore_blobs_cursor_next_t pull {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
        pull.cursor = cursor, pull.keys = &keys, pull.written = &written, pull.arena = call.arena, pull.wanted = 1;
        *refused = 1;
        ustore_blobs_cursor_next(&pull);
        expect_true(outcome.status == ustore_status_device_k && !keys && !*refused);
        std::size_t const kept = live();
        expect_true(answer_of(ustore_executor_close, call.executor) == ustore_status_success_k);
        expect_true(answer_of(ustore_arena_close, call.arena) == ustore_status_device_k);
        expect_equal(live(), kept);
        ustore_blobs_cursor_free(cursor);
    }
    return {};
}

/** An executor naming no device drives every listed device of the first vendor with a known class,
 *  its arenas live on the @p first of them, and a drain waits for them all when the first fails,
 *  which its close reports too. */
case_result_t test_vram_every_device(ustore_gpu_device_t first) {
    ustore_outcome_t outcome {};
    ustore_executor_t executor = nullptr;
    ustore_executor_for_vram_t spawn {.executor = &executor, .outcome = &outcome};
    ustore_executor_for_vram(&spawn);
    if (!expect_success(outcome)) return {};
    ustore_arena_t arena = nullptr;
    ustore_arena_init_t init {.arena = &arena,
                              .executor = executor,
                              .residency = ustore_residency_vram_k,
                              .outcome = &outcome};
    ustore_arena_init(&init);
    if (expect_success(outcome)) expect_true(lives_on(arena, first, ustore_residency_vram_k));
    fake_hip_counters_t const* const counters = fake_hip_counters();
    unsigned* refused = nullptr;
    if (first.vendor == ustore_gpu_vendor_amd_k && counters &&
        util::shared_library_t::open("libamdhip64.so").resolve("fake_hip_refused_waits", refused)) {
        std::size_t const waited = counters->waits;
        *refused = 1;
        ustore_executor_drain_t drain {.executor = executor, .outcome = &outcome};
        ustore_executor_drain(&drain);
        expect_true(outcome.status == ustore_status_device_k);
        expect_equal(counters->waits - waited, 2u);
        // The close reports a device it could not drain, and is done all the same
        *refused = 1;
        expect_true(answer_of(ustore_executor_close, executor) == ustore_status_device_k);
        expect_true(answer_of(ustore_executor_close, executor) == ustore_status_success_k);
    }
    ustore_arena_free(arena);
    ustore_executor_free(executor);
    return {};
}

/** The executor adopts a HIP stream per named device, waits for it when freed and leaves it to the
 *  caller, and refuses a null or default stream, a device named twice beside streams, and streams
 *  beside no named device as malformed, and a stream off its entry's device as mismatched. */
case_result_t test_vram_adopted_streams(std::vector<std::int32_t> ordinals, std::vector<ustore_gpu_device_t> devices) {
    using set_device_t = int (*)(int);
    using create_stream_t = int (*)(void**, unsigned);
    using use_stream_t = int (*)(void*);
    util::shared_library_t const runtime = util::shared_library_t::open("libamdhip64.so");
    set_device_t set_device = nullptr;
    create_stream_t create_stream = nullptr;
    use_stream_t synchronize_stream = nullptr, destroy_stream = nullptr;
    if (!expect_true(runtime.resolve("hipSetDevice", set_device) &&
                     runtime.resolve("hipStreamCreateWithFlags", create_stream) &&
                     runtime.resolve("hipStreamSynchronize", synchronize_stream) &&
                     runtime.resolve("hipStreamDestroy", destroy_stream)))
        return {};
    auto const stream_on = [&](std::int32_t ordinal) noexcept {
        void* stream = nullptr;
        if (set_device(static_cast<int>(devices[static_cast<std::size_t>(ordinal)].vendor_ordinal)) != 0 ||
            create_stream(&stream, 1) != 0)
            return static_cast<void*>(nullptr);
        return stream;
    };
    auto const spawned = [](std::span<std::int32_t const> named, std::span<void* const> streams) noexcept {
        ustore_outcome_t outcome {};
        ustore_executor_t executor = nullptr;
        ustore_executor_for_vram_t spawn {.executor = &executor,
                                          .outcome = &outcome,
                                          .vram = {.devices = named.data(), .devices_count = named.size()},
                                          .streams = streams.empty() ? nullptr : streams.data()};
        ustore_executor_for_vram(&spawn);
        ustore_executor_free(executor);
        return outcome.status;
    };
    std::int32_t const first = ordinals[0], second = ordinals[1];
    std::array<std::int32_t, 1> const alone {first};
    std::array<std::int32_t, 2> const both {first, second}, twice {first, first};

    // The stand-in counts streams, so none of the caller's is seen destroyed by the library
    fake_hip_counters_t const* const counters = fake_hip_counters();
    auto const destroyed = [counters]() noexcept { return counters ? counters->stream_destructions : 0; };
    std::size_t const created_before = counters ? counters->stream_creations : 0;
    std::size_t const destroyed_before = destroyed();

    // Adopted streams outlive the executor and still take work
    std::array<void*, 1> const adopted {stream_on(first)};
    expect_true(spawned(alone, adopted) == ustore_status_success_k);
    std::array<void*, 2> const adopted_both {stream_on(first), stream_on(second)};
    expect_true(spawned(both, adopted_both) == ustore_status_success_k);
    if (counters) expect_equal(destroyed(), destroyed_before);
    for (void* const stream : {adopted[0], adopted_both[0], adopted_both[1]})
        expect_true(synchronize_stream(stream) == 0 && destroy_stream(stream) == 0);

    // Default streams belong to no caller
    for (std::uintptr_t const handle : {std::uintptr_t {0}, std::uintptr_t {1}, std::uintptr_t {2}}) {
        std::array<void*, 1> const default_stream {reinterpret_cast<void*>(handle)};
        expect_true(spawned(alone, default_stream) == ustore_status_invalid_argument_k);
    }
    std::array<void*, 1> const elsewhere {stream_on(second)};
    expect_true(spawned(alone, elsewhere) == ustore_status_config_mismatch_k);
    std::array<void*, 2> const repeated {stream_on(first), stream_on(first)};
    expect_true(spawned(twice, repeated) == ustore_status_invalid_argument_k);
    std::array<void*, 1> const unnamed {stream_on(first)};
    expect_true(spawned({}, unnamed) == ustore_status_invalid_argument_k);
    if (counters) expect_equal(destroyed() - destroyed_before, std::size_t {3});
    for (void* const stream : {elsewhere[0], repeated[0], repeated[1], unnamed[0]})
        expect_true(destroy_stream(stream) == 0);
    // Every stream the case and its executors made is gone, each once
    if (counters) expect_equal(counters->stream_creations - created_before, destroyed() - destroyed_before);
    return {};
}

/** The executor names its HIP stream, accepts it back and refuses one on another device, and
 *  queues waits on a foreign stream and a foreign event, refusing a wait naming neither or both
 *  and a position past its streams. */
case_result_t test_vram_names_streams(std::vector<std::int32_t> ordinals, std::vector<ustore_gpu_device_t> devices) {
    using set_device_t = int (*)(int);
    using create_t = int (*)(void**, unsigned);
    using destroy_t = int (*)(void*);
    util::shared_library_t const runtime = util::shared_library_t::open("libamdhip64.so");
    set_device_t set_device = nullptr;
    create_t create_stream = nullptr, create_event = nullptr;
    destroy_t destroy_stream = nullptr, destroy_event = nullptr;
    if (!expect_true(runtime.resolve("hipSetDevice", set_device) &&
                     runtime.resolve("hipStreamCreateWithFlags", create_stream) &&
                     runtime.resolve("hipStreamDestroy", destroy_stream) &&
                     runtime.resolve("hipEventCreateWithFlags", create_event) &&
                     runtime.resolve("hipEventDestroy", destroy_event)))
        return {};
    auto const stream_on = [&](std::int32_t ordinal) noexcept {
        void* stream = nullptr;
        if (set_device(static_cast<int>(devices[static_cast<std::size_t>(ordinal)].vendor_ordinal)) != 0 ||
            create_stream(&stream, 1) != 0)
            return static_cast<void*>(nullptr);
        return stream;
    };
    device_call_t call {static_cast<std::size_t>(ordinals[0]), ustore_residency_vram_k};
    if (!expect_true(call.status.succeeded())) return {};
    ustore_outcome_t outcome {};

    // The executor's own stream is named, and sits on its own device
    void* own = nullptr;
    ustore_executor_stream_t named {.executor = call.executor, .outcome = &outcome, .stream = &own};
    ustore_executor_stream(&named);
    expect_success(outcome);
    expect_true(own != nullptr);
    void* past = &outcome;
    named.position = 1, named.stream = &past;
    ustore_executor_stream(&named);
    expect_true(outcome.status == ustore_status_invalid_argument_k && past == nullptr);
    ustore_executor_accepts_t accepts {.executor = call.executor, .stream = own, .outcome = &outcome};
    ustore_executor_accepts(&accepts);
    expect_success(outcome);
    void* const elsewhere = stream_on(ordinals[1]);
    accepts.stream = elsewhere;
    ustore_executor_accepts(&accepts);
    expect_true(outcome.status == ustore_status_config_mismatch_k);
    // The null and per-thread handles name the current device's default streams, meaning this one's
    for (std::uintptr_t const special : {std::uintptr_t {0}, std::uintptr_t {2}}) {
        accepts.stream = reinterpret_cast<void*>(special);
        ustore_executor_accepts(&accepts);
        expect_success(outcome);
    }

    // A foreign stream or event on the same device is followed without the host waiting
    void* const foreign = stream_on(ordinals[0]);
    void* event = nullptr;
    expect_true(create_event(&event, 0) == 0);
    ustore_executor_follow_t follow {.executor = call.executor, .stream = foreign, .outcome = &outcome};
    ustore_executor_follow(&follow);
    expect_success(outcome);
    // The event is passed as Arrow's `sync_event` holds it, through a pointer, where a null one
    // leaves nothing to wait for
    follow.stream = nullptr, follow.event = &event;
    ustore_executor_follow(&follow);
    expect_success(outcome);
    void* no_event = nullptr;
    follow.event = &no_event;
    ustore_executor_follow(&follow);
    expect_success(outcome);
    follow.event = &event, follow.stream = foreign;
    ustore_executor_follow(&follow);
    expect_true(outcome.status == ustore_status_invalid_argument_k);
    // A stream on another device can't take this stream's mark, though its events can be followed
    follow.event = nullptr, follow.stream = elsewhere;
    ustore_executor_follow(&follow);
    expect_true(outcome.status == ustore_status_config_mismatch_k);
    follow.stream = nullptr, follow.event = &event, follow.position = 1;
    ustore_executor_follow(&follow);
    expect_true(outcome.status == ustore_status_invalid_argument_k);
    for (void* const stream : {elsewhere, foreign}) expect_true(destroy_stream(stream) == 0);
    expect_true(destroy_event(event) == 0);
    return {};
}

/** Admits the keys spelling even integers, at either predicate cost. */
void admit_even_keys(ustore_key_t const* keys, ustore_admission_t* admissions, ustore_size_t count, void*) {
    for (std::size_t index = 0; index != count; ++index)
        admissions[index] = keys[index].uuid.bytes[15] % 2 == 0 ? ustore_admit_k : ustore_reject_k;
}

/** An engine whose chunks outgrow the 32-bit offsets a device walk keeps inside one never reaches
 *  the device, from the first pattern too long. The case sets that length by hand, as such patterns
 *  take 512 MiB. */
void test_vram_refused_long_patterns(ustore_gpu_device_t listed) {
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return;
    std::array<byte_t, 64> tables {};
    mover.copy([&]<typename stream_type_>(stream_type_& stream) noexcept {
        sz_substrings_engine_t engine {};
        engine.tables.host = tables.data(), engine.tables.bytes = tables.size();
        engine.max_source_match_bytes = sz_substrings_gpu_chunk_bytes_max_k / 4;
        compiled_match<vendored_residency_of<stream_type_>> match;
        match.matcher = &engine;
        expect_status(rebase_on_device(match, stream), util::status_code_t::success_k);
        ++engine.max_source_match_bytes;
        expect_status(rebase_on_device(match, stream), util::status_code_t::overflow_k);
        return util::status_t {};
    });
    expect_true(mover.status().succeeded());
}

/** Whether the device serves a call, or refuses it as unsupported. */
enum class device_service_t : bool { unsupported_k, served_k };

/** Filtered scans on an executor over the UStore @p ordinals, @p listed the first, keep what the
 *  host keeps, however many devices the pages are dealt across. */
case_result_t test_vram_matching(std::vector<std::int32_t> ordinals, ustore_gpu_device_t listed, config_t config,
                                 ustore_residency_t residency) {
    if (!modalities_compiled(
            {ustore_modality_docs_k, ustore_modality_graph_k, ustore_modality_pages_k, ustore_modality_strings_k}))
        return case_result_t::skipped("built without the docs, graph, pages or strings modality");
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    device_call_t call {ordinals, residency};
    if (!expect_true(call.status.succeeded())) return {};
    mover.lands_in(call.arena, listed, residency);
    fixture_t fixture {config, "matching"};
    if (!fixture.filled) return {};
    // Every device matches values through the library's kernels, but the stand-in HIP driver
    // loads no bundle
    bool const loads_bundle = embeds_kernels(listed) &&
                              (listed.vendor == ustore_gpu_vendor_nvidia_k || !fake_hip_counters());
    device_service_t const matches_values = loads_bundle ? device_service_t::served_k : device_service_t::unsupported_k;
    ustore_predicate_t const even_cheap {.callback = &admit_even_keys, .cost = ustore_predicate_cost_cheap_k};
    ustore_predicate_t const even_expensive {.callback = &admit_even_keys, .cost = ustore_predicate_cost_expensive_k};

    // Every filtered listing wants a quarter of the collection, so a sparse filter pages through it several times
    auto const filtered = [&]<typename arguments_type_, typename narrow_type_>(
                              void (*verb)(arguments_type_*), ustore_collection_id_t& from, narrow_type_ const& narrow,
                              device_service_t service, std::size_t least, std::size_t most) {
        ustore_length_t const *host_offsets = nullptr, *device_offsets = nullptr;
        ustore_key_t const *host_keys = nullptr, *device_keys = nullptr;
        float const *host_scores = nullptr, *device_scores = nullptr;
        arguments_type_ host {.database = fixture.database, .count = 1};
        narrow(host);
        arguments_type_ device = host;
        host.collections = device.collections = {&from, 0};
        host.wanted = device.wanted = entries_k / 4;
        host.offsets = &host_offsets, host.keys = &host_keys;
        device.offsets = &device_offsets, device.keys = &device_keys;
        if constexpr (requires { host.scores; })
            if (host.patterns.weights) host.scores = &host_scores, device.scores = &device_scores;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        verb(&host), verb(&device);
        if (!expect_success(host_outcome) || !expect_true(host_offsets != nullptr)) return;
        expect_true(host_offsets[1] >= least && host_offsets[1] <= most);
        if (service == device_service_t::unsupported_k) {
            expect_true(device_outcome.status == ustore_status_unsupported_k);
            return;
        }
        expect_success(device_outcome);
        expect_column(mover, host_offsets, device_offsets, 2);
        expect_column(mover, host_keys, device_keys, host_offsets[1]);
        expect_column(mover, host_scores, device_scores, host_offsets[1]);
    };
    std::array<std::uint32_t, 2> pattern_offsets {};
    auto const patterns_of = [&](std::string_view text, ustore_pattern_kind_t kind) {
        pattern_offsets = {0, static_cast<std::uint32_t>(text.size())};
        return ustore_patterns_t {.patterns = util::u32_tape(text.data(), pattern_offsets.data()),
                                  .count = 1,
                                  .kind = kind};
    };
    std::size_t const wanted = entries_k / 4;
    float const weight = 2.0f;

    // Values of three `v` before their number, one in seven
    filtered(
        &ustore_blobs_scan, fixture.blobs,
        [&](ustore_blobs_scan_t& scan) { scan.patterns = patterns_of("^vvv[0-9]", ustore_pattern_kind_regex_k); },
        matches_values, 1, wanted - 1);
    // Three or more `v` from a start key on the device, which staging moves into the bounce every page rewinds
    ustore_key_t const* const placed_start = mover.place(
        std::span<ustore_key_t const> {&fixture.keys[entries_k / 2], 1});
    if (!expect_true(mover.status().succeeded())) return {};
    {
        ustore_length_t const *host_offsets = nullptr, *device_offsets = nullptr;
        ustore_key_t const *host_keys = nullptr, *device_keys = nullptr;
        ustore_blobs_scan_t host {.database = fixture.database, .count = 1};
        host.patterns = patterns_of("vvv", ustore_pattern_kind_substrings_k);
        ustore_blobs_scan_t device = host;
        host.collections = device.collections = {&fixture.blobs, 0};
        host.start_keys = {&fixture.keys[entries_k / 2], 0}, device.start_keys = {placed_start, 0};
        host.wanted = device.wanted = entries_k / 4;
        host.offsets = &host_offsets, host.keys = &host_keys;
        device.offsets = &device_offsets, device.keys = &device_keys;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_blobs_scan(&host), ustore_blobs_scan(&device);
        expect_success(host_outcome);
        expect_true(host_offsets && host_offsets[1] > 0);
        if (matches_values == device_service_t::unsupported_k)
            expect_true(device_outcome.status == ustore_status_unsupported_k);
        else if (host_offsets) {
            expect_success(device_outcome);
            expect_column(mover, host_offsets, device_offsets, 2);
            expect_column(mover, host_keys, device_keys, host_offsets[1]);
        }
    }
    // Five or six `v`, scored, and only even keys among them, asked before the values are read
    filtered(
        &ustore_blobs_scan, fixture.blobs,
        [&](ustore_blobs_scan_t& scan) {
            scan.patterns = patterns_of("vvvvv", ustore_pattern_kind_substrings_k);
            scan.patterns.weights = &weight;
            scan.predicate = even_cheap;
        },
        matches_values, 1, wanted - 1);
    // A predicate alone reads no values, so every vendor serves it
    filtered(
        &ustore_blobs_scan, fixture.blobs, [&](ustore_blobs_scan_t& scan) { scan.predicate = even_expensive; },
        device_service_t::served_k, wanted, wanted);
    filtered(
        &ustore_graph_scan_vertices, fixture.graph,
        [&](ustore_graph_scan_vertices_t& scan) { scan.predicate = even_cheap; }, device_service_t::served_k, wanted,
        wanted);
    // Documents with a member past 40, their even keys asked after the values matched, and a path none holds
    filtered(
        &ustore_docs_scan, fixture.docs,
        [&](ustore_docs_scan_t& scan) {
            scan.filter = util::bytes_of("$[?@ > 40]");
            scan.predicate = even_expensive;
        },
        matches_values, wanted, wanted);
    filtered(
        &ustore_docs_scan, fixture.docs, [&](ustore_docs_scan_t& scan) { scan.filter = util::bytes_of("$.missing"); },
        matches_values, 0, 0);
    // A filter the kernels do not walk matches on the host, so every device serving
    // matches serves it
    filtered(
        &ustore_docs_scan, fixture.docs,
        [&](ustore_docs_scan_t& scan) { scan.filter = util::bytes_of("?@.score > 40"); }, matches_values, wanted,
        wanted);
    // Every page holds a bold element, and none an italic one
    filtered(
        &ustore_pages_scan, fixture.pages, [&](ustore_pages_scan_t& scan) { scan.filter = util::bytes_of("//b"); },
        matches_values, wanted, wanted);
    filtered(
        &ustore_pages_scan, fixture.pages, [&](ustore_pages_scan_t& scan) { scan.filter = util::bytes_of("//i"); },
        matches_values, 0, 0);

    // Strings holding a 7, whose keys the predicate sees
    {
        ustore_length_t const *host_offsets = nullptr, *device_offsets = nullptr;
        ustore_strings_view_t host_strings {}, device_strings {};
        ustore_strings_scan_t host {.database = fixture.database, .count = 1}, device = host;
        host.collections = device.collections = {&fixture.strings, 0};
        host.patterns = device.patterns = patterns_of("7", ustore_pattern_kind_substrings_k);
        host.predicate = device.predicate = even_expensive;
        host.wanted = device.wanted = entries_k;
        host.offsets = &host_offsets, host.strings = &host_strings;
        device.offsets = &device_offsets, device.strings = &device_strings;
        ustore_outcome_t host_outcome {}, device_outcome {};
        host_arena_t const reference;
        host.outcome = &host_outcome, host.arena = reference.arena;
        device.outcome = &device_outcome, device.executor = call.executor, device.arena = call.arena;
        ustore_strings_scan(&host), ustore_strings_scan(&device);
        expect_success(host_outcome);
        expect_true(host_offsets && host_offsets[1] > 0);
        if (matches_values == device_service_t::unsupported_k)
            expect_true(device_outcome.status == ustore_status_unsupported_k);
        else if (host_offsets) {
            expect_success(device_outcome);
            expect_column(mover, host_offsets, device_offsets, 2);
            expect_tape(mover, host_strings, device_strings, host_offsets[1]);
        }
    }
    return {};
}

/** Holds when @p call leaves nothing queued on the stream of @p executor. An NVIDIA one is put to
 *  sleep first, so whatever the call queues and does not wait for is still behind that sleep, and
 *  the HIP stand-in counts the waits of a call that must make one. */
template <typename call_type_>
void expect_drained(ustore_executor_t executor, ustore_gpu_device_t const& listed, call_type_&& call,
                    std::source_location const where = std::source_location::current()) {
    if (listed.vendor == ustore_gpu_vendor_amd_k) {
        fake_hip_counters_t const* const counters = fake_hip_counters();
        std::size_t const waited = counters->waits;
        call();
        expect_true(counters->waits != waited, where);
        return;
    }
    util::cuda_api_t cuda = util::cuda_api_t::load();
    int const device = static_cast<int>(listed.vendor_ordinal);
    if (!expect_true(cuda && cuda.retain_device(device) == util::cuda_success_k &&
                         util::cuda_set_device(cuda, device) == util::cuda_success_k,
                     where))
        return;
    void* own = nullptr;
    ustore_outcome_t outcome {};
    ustore_executor_stream_t named {.executor = executor, .outcome = &outcome, .stream = &own};
    ustore_executor_stream(&named);
    util::cuda_stream_handle_t const stream = static_cast<util::cuda_stream_handle_t>(own);
    auto const sleep = [](util::cuda_stream_handle_t, util::cuda_result_t, void*) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    };
    expect_true(cuda.stream_add_callback(stream, sleep, nullptr, 0) == util::cuda_success_k, where);
    call();
    expect_true(cuda.stream_query(stream) == util::cuda_success_k, where);
}

/** A filtered scan refused after its patterns compiled still waits for the tables it copied. */
case_result_t test_vram_waits_for_unused_tables(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    device_call_t call {ordinal, ustore_residency_ram_k};
    fixture_t fixture {config, "waits_for_unused_tables"};
    if (!expect_true(call.status.succeeded()) || !fixture.filled) return {};
    std::string_view const pattern = "vvv";
    std::array<std::uint32_t, 2> const pattern_offsets {0, static_cast<std::uint32_t>(pattern.size())};
    ustore_length_t const* offsets = nullptr;
    ustore_key_t const* keys = nullptr;
    ustore_outcome_t outcome {};
    ustore_blobs_scan_t scan {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
    scan.count = 1, scan.collections = {&fixture.blobs, 0}, scan.wanted = entries_k, scan.arena = call.arena;
    scan.patterns = {.patterns = util::u32_tape(pattern.data(), pattern_offsets.data()), .count = 1};
    scan.offsets = &offsets, scan.keys = &keys, scan.mode = static_cast<ustore_scan_mode_t>(7);
    expect_drained(call.executor, listed, [&] { ustore_blobs_scan(&scan); });
    expect_true(outcome.status == ustore_status_invalid_argument_k);
    return {};
}

/** A call refused for one input still waits for the inputs it was already downloading. */
case_result_t test_vram_waits_for_staged_inputs(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    mover_t mover;
    device_call_t call {ordinal, ustore_residency_ram_k};
    fixture_t fixture {config, "waits_for_staged_inputs"};
    if (!expect_true(mover.open(listed).succeeded() && call.status.succeeded()) || !fixture.filled) return {};
    ustore_collection_id_t const* const placed_blobs = mover.place(
        std::span<ustore_collection_id_t const> {&fixture.blobs, 1});
    ustore_key_t const* const placed_keys = mover.place(std::span<ustore_key_t const> {fixture.keys});
    if (!expect_true(mover.status().succeeded())) return {};
    ustore_strings_view_t values {};
    ustore_outcome_t outcome {};
    ustore_blobs_read_t read {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
    read.count = 2, read.collections = {placed_blobs, 0}, read.values = &values, read.arena = call.arena;
    // No bounce holds keys this far apart, so staging gives up with the collections on their way
    read.keys = {placed_keys, (std::numeric_limits<ustore_size_t>::max)() - 2 * sizeof(ustore_key_t)};
    expect_drained(call.executor, listed, [&] { ustore_blobs_read(&read); });
    expect_true(outcome.status == ustore_status_out_of_memory_k);
    return {};
}

/** Leaves the calling thread no CUDA context and the second HIP device, as a callback driving a
 *  GPU of its own may. */
void leave_device() noexcept {
    if (util::cuda_api_t const cuda = util::cuda_api_t::load()) cuda.set_current_context(nullptr);
    if (util::hip_api_t const hip = util::hip_api_t::load()) hip.set_device(1);
}

/** A progress callback, a predicate and the accessors of patterns and fields that move the calling
 *  thread off the executor's device leave the memory, copies and kernels of their call there. */
case_result_t test_vram_outlives_moved_context(std::size_t ordinal, ustore_gpu_device_t listed, config_t config) {
    device_call_t call {ordinal, ustore_residency_vram_k};
    fixture_t fixture {config, "outlives_moved_context"};
    if (!expect_true(call.status.succeeded()) || !fixture.filled) return {};
    ustore_length_t const* offsets = nullptr;
    ustore_key_t const* keys = nullptr;
    ustore_outcome_t outcome {};
    std::size_t steps = 0;
    ustore_blobs_scan_t scan {.database = fixture.database, .executor = call.executor, .outcome = &outcome};
    scan.count = 1, scan.collections = {&fixture.blobs, 0}, scan.wanted = entries_k, scan.arena = call.arena;
    scan.offsets = &offsets, scan.keys = &keys, scan.progress.state = &steps;
    scan.progress.callback = [](ustore_size_t, ustore_size_t, void* state) {
        ++*static_cast<std::size_t*>(state), leave_device();
        return ustore_continue_k;
    };
    ustore_blobs_scan(&scan);
    expect_success(outcome), expect_true(steps != 0);
    if (listed.vendor == ustore_gpu_vendor_amd_k) {
        // The stand-in runs no kernels for the filter below, yet knows which device holds the keys
        expect_equal(util::hip_device_of(util::hip_api_t::load(), keys), static_cast<int>(listed.vendor_ordinal));
        return {};
    }
    // Each executor is new, as one that called before may have pinned all the memory it needs
    device_call_t weighing {ordinal, ustore_residency_vram_k}, asking {ordinal, ustore_residency_vram_k},
        gathering {ordinal, ustore_residency_vram_k};
    mover_t mover;
    if (!expect_true(weighing.status.succeeded() && asking.status.succeeded() && gathering.status.succeeded() &&
                     mover.open(listed).succeeded()))
        return {};
    // Weights ask the accessor again after the engine is compiled, right before the key is staged
    scan.executor = weighing.executor, scan.arena = weighing.arena;
    scan.start_keys = {mover.place(std::span<ustore_key_t const> {fixture.keys}.first(1)), 0};
    if (!expect_true(mover.status().succeeded())) return {};
    float const weight = 1;
    scan.patterns = {.count = 1, .kind = ustore_pattern_kind_substrings_k, .weights = &weight};
    scan.patterns.patterns.layout = ustore_strings_layout_accessor_k;
    scan.patterns.patterns.data.accessor.get = [](void const*, ustore_size_t const*, ustore_size_t,
                                                  ustore_bytes_view_t* patterns) {
        *patterns = util::bytes_of("v"), leave_device();
    };
    scan.progress = {};
    ustore_blobs_scan(&scan);
    expect_success(outcome);
    // A cheap predicate is asked once its page is listed, right before the device matches it
    scan.executor = asking.executor, scan.arena = asking.arena, scan.start_keys = {};
    scan.predicate = {.callback = [](ustore_key_t const* asked, ustore_admission_t* admissions, ustore_size_t count,
                                     void*) { admit_even_keys(asked, admissions, count, nullptr), leave_device(); },
                      .cost = ustore_predicate_cost_cheap_k};
    ustore_blobs_scan(&scan);
    expect_success(outcome);
    ustore_docs_field_type_t const type = ustore_docs_field_type_i64_k;
    ustore_docs_column_view_t const* columns = nullptr;
    ustore_docs_gather_t gather {.database = fixture.database, .executor = gathering.executor, .outcome = &outcome};
    gather.count = 1, gather.collections = {&fixture.docs, 0}, gather.keys = {fixture.keys.data(), 0};
    gather.fields_count = 1, gather.outputs_types = &type, gather.columns = &columns, gather.arena = gathering.arena;
    gather.fields.layout = ustore_strings_layout_accessor_k;
    gather.fields.data.accessor.get = [](void const*, ustore_size_t const*, ustore_size_t, ustore_bytes_view_t* names) {
        *names = util::bytes_of("id"), leave_device();
    };
    ustore_docs_gather(&gather);
    expect_success(outcome);
    return {};
}

/** A tape the device assembles from strings it holds lays out byte for byte as the
 *  host's @c assemble_tape lays it, across several blocks of the offsets scan and
 *  segments of the gather, empty strings among them. */
case_result_t test_vram_tapes(ustore_gpu_device_t listed) {
    mover_t mover;
    if (!expect_true(mover.open(listed).succeeded())) return {};
    if (!mover.launches()) return case_result_t::skipped("needs library kernels for the device");
    std::vector<std::string> strings;
    for (std::size_t index = 0; index != 3 * util::tape_block_threads_k + 5; ++index)
        strings.push_back(std::string(index % 11, static_cast<char>('a' + index % 26)));
    std::string joined;
    for (std::string const& string : strings) joined += string;
    char const* const placed = mover.place(std::span<char const> {joined});
    std::vector<util::tape_source_t> host_sources, device_sources;
    std::size_t offset = 0;
    for (std::string const& string : strings) {
        host_sources.push_back({reinterpret_cast<std::byte const*>(string.data()), string.size()});
        device_sources.push_back({reinterpret_cast<std::byte const*>(placed + offset), string.size()});
        offset += string.size();
    }

    std::vector<std::uint32_t> host_offsets(strings.size() + 1);
    std::vector<std::byte> host_bytes(joined.size());
    util::assemble_tape<std::uint32_t>(
        strings.size(), [&](std::size_t index) noexcept { return host_sources[index]; },
        std::span<std::uint32_t> {host_offsets}, std::span<std::byte> {host_bytes});

    // The outputs start poisoned, so every byte the device leaves unwritten shows
    std::vector<std::uint32_t> const poisoned_offsets(host_offsets.size(), ~std::uint32_t {0});
    std::vector<std::byte> const poisoned_bytes(host_bytes.size(), std::byte {0xFF});
    util::tape_source_t const* const sources = mover.place(std::span<util::tape_source_t const> {device_sources});
    std::uint32_t* const offsets = mover.place(std::span {poisoned_offsets});
    std::byte* const bytes = mover.place(std::span {poisoned_bytes});
    mover.copy([&](auto& executor) noexcept {
        return util::assemble_tape<std::uint32_t>(
            executor, std::span<util::tape_source_t const> {sources, strings.size()},
            std::span<std::uint32_t> {offsets, host_offsets.size()}, std::span<std::byte> {bytes, host_bytes.size()});
    });
    expect_true(mover.status().succeeded());
    expect_true(mover.fetch(offsets, host_offsets.size()) == host_offsets);
    expect_true(mover.fetch(bytes, host_bytes.size()) == host_bytes);
    return {};
}

#pragma endregion Cases

/** The reason a device of a vendor this build compiled no class for reports. */
constexpr char const* needs_gpu_class_k = "needs a GPU class this build compiled for the device";

} // namespace unum::ustore::test

int main(int argc, char** argv) {
    start_test_run(argc, argv);
    auto [directory, directory_status] = scratch_directory_t::make(test_run.settings.directory);
    if (st::failed(directory_status)) {
        fmt::println(stderr, "Cannot create a unique directory under {}", test_run.settings.directory);
        return 1;
    }
    config_t const config {test_run.settings.engine, directory.path()};

    run_test_case("test_vram_refused_name_opens_nothing", test_vram_refused_name_opens_nothing);
    run_test_case("test_vram_unnamed_device_stays_closed", test_vram_unnamed_device_stays_closed);
    run_test_case("test_vram_refused_device", test_vram_refused_device);
    std::vector<ustore_gpu_device_t> const devices = listed_devices();
    if (devices.empty())
        run_test_case("test_vram_devices_listed", [] { return case_result_t::skipped(no_gpu_device_k); });
    for (std::size_t ordinal = 0; ordinal != devices.size(); ++ordinal) {
        ustore_gpu_device_t const& listed = devices[ordinal];
        fmt::println("device {}: {}, vendor ordinal {}", ordinal, listed.name, listed.vendor_ordinal);
        std::string const prefix = fmt::format("test_vram_{}{}_", ustore_gpu_vendor_name(listed.vendor), ordinal);
        // A device of a class this build left out still lists, and every executor on it is refused
        if (listed.gpu_class == ustore_gpu_class_unknown_k) {
            run_test_case((prefix + "classes").c_str(), [] { return case_result_t::skipped(needs_gpu_class_k); });
            continue;
        }
        run_test_case((prefix + "listing").c_str(), test_vram_listing, ordinal, listed);
        run_test_case((prefix + "class_ceiling").c_str(), test_vram_class_ceiling, ordinal, listed);
        run_test_case((prefix + "keeps_callers_device").c_str(), test_vram_keeps_callers_device, ordinal, listed,
                      config);
        run_test_case((prefix + "arenas").c_str(), test_vram_arenas, ordinal, config);
        for (ustore_residency_t const residency : residencies_k) {
            std::string const landing = fmt::format("{}{}_", prefix, ustore_residency_name(residency));
            run_test_case((landing + "cursors").c_str(), test_vram_cursors, ordinal, listed, config, residency);
            run_test_case((landing + "exports").c_str(), test_vram_exports, ordinal, listed, config, residency);
            run_test_case((landing + "reads").c_str(), test_vram_reads, ordinal, listed, config, residency);
            run_test_case((landing + "matching").c_str(), test_vram_matching,
                          std::vector<std::int32_t> {static_cast<std::int32_t>(ordinal)}, listed, config, residency);
        }
        run_test_case((prefix + "gathers_match").c_str(), test_vram_gathers_match, ordinal, listed, config);
        run_test_case((prefix + "staging").c_str(), test_vram_staging, ordinal, listed, devices, config);
        run_test_case((prefix + "warm_calls").c_str(), test_vram_warm_calls, ordinal, listed, config);
        run_test_case((prefix + "refused_long_patterns").c_str(), test_vram_refused_long_patterns, listed);
        run_test_case((prefix + "streams_end_deferred_reads").c_str(), test_vram_streams_end_deferred_reads, ordinal,
                      listed, config);
        run_test_case((prefix + "arena_outlives_executor").c_str(), test_vram_arena_outlives_executor,
                      std::vector<std::int32_t> {static_cast<std::int32_t>(ordinal)}, listed, config);
        run_test_case((prefix + "closed_twice_at_once").c_str(), test_vram_closed_twice_at_once, ordinal, listed);
        run_test_case((prefix + "frees_everything").c_str(), test_vram_frees_everything, ordinal, listed, config);
        run_test_case((prefix + "refused_free").c_str(), test_vram_refused_free, ordinal, listed, config);
        run_test_case((prefix + "failed_wait").c_str(), test_vram_failed_wait, ordinal, listed, config);
        // Tapes launch kernels, which neither a build embedding none nor the HIP stand-in can run
        if (embeds_kernels(listed) && (listed.vendor != ustore_gpu_vendor_amd_k || !fake_hip_counters()))
            run_test_case((prefix + "tapes").c_str(), test_vram_tapes, listed);
        // NVIDIA's driver shows what a call left queued, the HIP stand-in how often it waited
        bool const queries = listed.vendor == ustore_gpu_vendor_nvidia_k && embeds_kernels(listed);
        if (queries || (listed.vendor == ustore_gpu_vendor_amd_k && fake_hip_counters())) {
            run_test_case((prefix + "outlives_moved_context").c_str(), test_vram_outlives_moved_context, ordinal,
                          listed, config);
            run_test_case((prefix + "waits_for_staged_inputs").c_str(), test_vram_waits_for_staged_inputs, ordinal,
                          listed, config);
        }
        if (queries)
            run_test_case((prefix + "waits_for_unused_tables").c_str(), test_vram_waits_for_unused_tables, ordinal,
                          listed, config);
    }
    // Every vendor listing several devices of a known class has one executor drive them all
    std::size_t const first_known = static_cast<std::size_t>(
        std::find_if(devices.begin(), devices.end(),
                     [](ustore_gpu_device_t const& listed) { return listed.gpu_class != ustore_gpu_class_unknown_k; }) -
        devices.begin());
    for (ustore_gpu_vendor_t const vendor :
         {ustore_gpu_vendor_nvidia_k, ustore_gpu_vendor_amd_k, ustore_gpu_vendor_apple_k}) {
        std::vector<std::int32_t> ordinals;
        for (std::size_t ordinal = 0; ordinal != devices.size(); ++ordinal)
            if (devices[ordinal].vendor == vendor && devices[ordinal].gpu_class != ustore_gpu_class_unknown_k)
                ordinals.push_back(static_cast<std::int32_t>(ordinal));
        if (ordinals.size() < 2) continue;
        std::string const prefix = fmt::format("test_vram_{}_", ustore_gpu_vendor_name(vendor));
        ustore_gpu_device_t const& first = devices[static_cast<std::size_t>(ordinals.front())];
        if (static_cast<std::size_t>(ordinals.front()) == first_known)
            run_test_case((prefix + "every_device").c_str(), test_vram_every_device, first);
        if (vendor == ustore_gpu_vendor_amd_k) {
            run_test_case((prefix + "adopted_streams").c_str(), test_vram_adopted_streams, ordinals, devices);
            run_test_case((prefix + "names_streams").c_str(), test_vram_names_streams, ordinals, devices);
        }
        run_test_case((prefix + "arena_outlives_executor_across_devices").c_str(), test_vram_arena_outlives_executor,
                      ordinals, first, config);
        for (ustore_residency_t const residency : residencies_k)
            run_test_case(fmt::format("{}{}_matching_across_devices", prefix, ustore_residency_name(residency)).c_str(),
                          test_vram_matching, ordinals, first, config, residency);
    }
    return finish_test_run();
}
