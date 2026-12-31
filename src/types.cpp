/**
 *  @file src/types.cpp
 *  @author Ash Vardanian
 *  @date September 27, 2026
 *  @brief Implements <tt>c/ustore/types.h</tt>: outcomes, the spelling of statuses and moods, the
 *      version, executors, and arenas.
 */

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint32_t`, `std::uint64_t`
#include <cstdio>  // `std::snprintf`
#include <cstring> // `std::memcpy`, `std::strcmp`

#include <algorithm>   // `std::any_of`, `std::find`
#include <charconv>    // `std::from_chars`
#include <limits>      // `std::numeric_limits`
#include <span>        // `std::span`
#include <string_view> // `std::string_view`
#include <utility>     // `std::exchange`, `std::move`, `std::to_underlying`
#include <variant>     // `std::variant`, `std::get_if`, `std::visit`

#include <forkunion/atomics.hpp>       // `fu::standard_atomic_ref`
#include <smashtable/basic_vector.hpp> // `st::vector`

#include "ustore/types.h" // `ustore_executor_for_ram_t`, `ustore_arena_init_t`, `ustore_version`, `USTORE_OS_LINUX_`

#if USTORE_OS_LINUX_
#include <dirent.h>        // `fdopendir`, `readdir`, `closedir`
#include <fcntl.h>         // `open`, `openat`, `O_DIRECTORY`
#include <sys/stat.h>      // `stat`, `S_ISBLK`
#include <sys/sysmacros.h> // `major`, `minor`
#include <unistd.h>        // `read`, `close`, `faccessat`
#endif

#include "ustore/utilities/blocking_files.hpp"       // `path_max_bytes_k`
#include "ustore/utilities/nvme_linux_spdk_disk.hpp" // `linux_spdk_environment`, `linux_spdk_pci_controller`
#include "ustore/utilities/nvme_volume.hpp"          // `parse_data_address`, `data_address_kind_t`

#include "lib.hpp" // `ustore_executor_handle_t`, `finish`, `take_idle_claim`, `release`, `runs_holding_call`, `enumerator_spelling`

namespace unum::ustore {

/** The canonical spelling of every status. */
constexpr enumerator_spelling<ustore_status_t> status_names_k[] {
    {ustore_status_success_k, "success"},
    {ustore_status_deferred_k, "deferred"},
    {ustore_status_out_of_memory_k, "out-of-memory"},
    {ustore_status_read_only_k, "read-only"},
    {ustore_status_io_k, "io"},
    {ustore_status_device_k, "device"},
    {ustore_status_malformed_k, "malformed"},
    {ustore_status_internal_k, "internal"},
    {ustore_status_overflow_k, "overflow"},
    {ustore_status_uninitialized_k, "uninitialized"},
    {ustore_status_config_mismatch_k, "config-mismatch"},
    {ustore_status_contended_k, "contended"},
    {ustore_status_cancelled_k, "cancelled"},
    {ustore_status_unsupported_k, "unsupported"},
    {ustore_status_invalid_argument_k, "invalid-argument"},
    {ustore_status_not_found_k, "not-found"},
    {ustore_status_already_exists_k, "already-exists"},
    {ustore_status_write_conflict_k, "write-conflict"},
    {ustore_status_read_conflict_k, "read-conflict"},
    {ustore_status_phantom_conflict_k, "phantom-conflict"},
    {ustore_status_capacity_exhausted_k, "capacity-exhausted"},
};

/** The canonical spelling of every phase a plan runs. */
constexpr enumerator_spelling<ustore_phase_t> phase_names_k[] {
    {ustore_phase_none_k, "none"},       {ustore_phase_flush_k, "flush"}, {ustore_phase_merge_k, "merge"},
    {ustore_phase_reclaim_k, "reclaim"}, {ustore_phase_done_k, "done"},
};

/** The canonical spelling of every pattern kind. */
constexpr enumerator_spelling<ustore_pattern_kind_t> pattern_kind_names_k[] {
    {ustore_pattern_kind_regex_k, "regex"},
    {ustore_pattern_kind_substrings_k, "substrings"},
};

/** The canonical spelling of every case sensitivity. */
constexpr enumerator_spelling<ustore_case_sensitivity_t> case_sensitivity_names_k[] {
    {ustore_case_sensitivity_cased_k, "cased"},
    {ustore_case_sensitivity_uncased_k, "uncased"},
};

/** The canonical spelling of every CPU class, as UCall spells its classes. */
constexpr enumerator_spelling<ustore_cpu_class_t> cpu_class_names_k[] {
    {ustore_cpu_class_unknown_k, "unknown"},
    {ustore_cpu_class_serial_k, "serial"},
    {ustore_cpu_class_monoversioned_k, "monoversioned"},
    {ustore_cpu_class_intel_haswell_k, "intel-haswell"},
    {ustore_cpu_class_intel_sierra_k, "intel-sierra"},
    {ustore_cpu_class_intel_skylake_k, "intel-skylake"},
    {ustore_cpu_class_intel_icelake_k, "intel-icelake"},
    {ustore_cpu_class_aws_g2_k, "aws-g2"},
    {ustore_cpu_class_apple_m2_k, "apple-m2"},
    {ustore_cpu_class_aws_g5_k, "aws-g5"},
    {ustore_cpu_class_alibaba_c930_k, "alibaba-c930"},
    {ustore_cpu_class_ibm_power10_k, "ibm-power10"},
};

/** The canonical spelling of every GPU vendor. */
constexpr enumerator_spelling<ustore_gpu_vendor_t> gpu_vendor_names_k[] {
    {ustore_gpu_vendor_unknown_k, "unknown"},
    {ustore_gpu_vendor_nvidia_k, "nvidia"},
    {ustore_gpu_vendor_amd_k, "amd"},
    {ustore_gpu_vendor_apple_k, "apple"},
};

/** The canonical spelling of every GPU class. */
constexpr enumerator_spelling<ustore_gpu_class_t> gpu_class_names_k[] {
    {ustore_gpu_class_unknown_k, "unknown"},
    {ustore_gpu_class_nvidia_ampere_k, "nvidia-ampere"},
    {ustore_gpu_class_nvidia_ada_k, "nvidia-ada"},
    {ustore_gpu_class_nvidia_hopper_k, "nvidia-hopper"},
    {ustore_gpu_class_nvidia_blackwell_k, "nvidia-blackwell"},
    {ustore_gpu_class_nvidia_blackwellrtx_k, "nvidia-blackwellrtx"},
    {ustore_gpu_class_nvidia_rubin_k, "nvidia-rubin"},
    {ustore_gpu_class_amd_cdna3_k, "amd-cdna3"},
    {ustore_gpu_class_amd_cdna4_k, "amd-cdna4"},
    {ustore_gpu_class_amd_cdna5_k, "amd-cdna5"},
    {ustore_gpu_class_apple_metal7_k, "apple-metal7"},
    {ustore_gpu_class_apple_metal9_k, "apple-metal9"},
    {ustore_gpu_class_apple_metal10_k, "apple-metal10"},
};

static_assert(std::to_underlying(gpu_class_t::amd_cdna5_k) == ustore_gpu_class_amd_cdna5_k);
static_assert(std::to_underlying(gpu_class_t::apple_metal10_k) == ustore_gpu_class_apple_metal10_k);
static_assert(std::to_underlying(gpu_vendor_t::amd_k) == ustore_gpu_vendor_amd_k);
static_assert(std::to_underlying(gpu_vendor_t::apple_k) == ustore_gpu_vendor_apple_k);

/** The canonical spelling of every NVMe class. */
constexpr enumerator_spelling<ustore_nvme_class_t> nvme_class_names_k[] {
    {ustore_nvme_class_unknown_k, "unknown"},         {ustore_nvme_class_posix_k, "posix"},
    {ustore_nvme_class_linux_uring_k, "linux-uring"}, {ustore_nvme_class_linux_aio_k, "linux-aio"},
    {ustore_nvme_class_linux_spdk_k, "linux-spdk"},
};

/** The canonical spelling of every GPUDirect Storage mode. */
constexpr enumerator_spelling<ustore_gds_t> gds_names_k[] {
    {ustore_gds_automatic_k, "automatic"},
    {ustore_gds_direct_k, "direct"},
    {ustore_gds_compatibility_k, "compatibility"},
};

/** The canonical spelling of every mood. */
constexpr enumerator_spelling<ustore_mood_t> mood_names_k[] {
    {ustore_mood_parked_k, "parked"},
    {ustore_mood_spinning_k, "spinning"},
};

/** The canonical spelling of every residency. */
constexpr enumerator_spelling<ustore_residency_t> residency_names_k[] {
    {ustore_residency_unknown_k, "unknown"},
    {ustore_residency_ram_k, "ram"},
    {ustore_residency_vram_k, "vram"},
};

/** The canonical spelling of every predicate cost. */
constexpr enumerator_spelling<ustore_predicate_cost_t> predicate_cost_names_k[] {
    {ustore_predicate_cost_cheap_k, "cheap"},
    {ustore_predicate_cost_expensive_k, "expensive"},
};

/** Whether this build spawns OS threads, without which a pool is only the one thread that spawns
 *  it, which it then counts as its worker rather than keeping it apart. */
bool spawns_threads() noexcept { return (fu_comptime_capabilities() & fu_capability_os_threads_k) != 0; }

/** Explains why an executor could not have its threads. */
util::status_t pool_failure(st::status_t status) noexcept {
    switch (status) {
    case st::status_t::out_of_memory_heap_k:
        return {util::status_code_t::out_of_memory_k, "No room for the pool threads"};
    case st::status_t::invalid_argument_k:
        return {util::status_code_t::invalid_argument_k, "The pool holds no threads"};
    case st::status_t::operation_not_permitted_k:
        return {util::status_code_t::unsupported_k, "The system refused to start the threads"};
    default: return {util::status_code_t::internal_k, "ForkUnion failed for an unknown reason"};
    }
}

/** Reads into @p domains the memory domains @p options name, refusing one @p topology lacks, or every domain the
 *  process may allocate on when they name none. */
util::status_t read_memory_domains(ustore_ram_options_t const& options, fu::topology_t const& topology,
                                   st::vector<fu_memory_domain_id_t>& domains) noexcept {
    if (options.memory_domains_count && !options.memory_domains)
        return {util::status_code_t::invalid_argument_k, "Memory domains with a count need their identifiers"};
    std::size_t const available = topology.memory_domains_count();
    bool const derived = !options.memory_domains_count;
    std::size_t const count = derived ? available : static_cast<std::size_t>(options.memory_domains_count);
    if (!count) return {util::status_code_t::unsupported_k, "The machine reports no memory domain"};
    if (st::failed(domains.resize(count)))
        return {util::status_code_t::out_of_memory_k, "No room for the memory domains"};
    for (std::size_t index = 0; index != count; ++index) {
        if (derived) {
            domains[index] = topology.memory_domain(index);
            continue;
        }
        fu_memory_domain_id_t const named = options.memory_domains[index];
        bool known = false;
        for (std::size_t candidate = 0; candidate != available && !known; ++candidate)
            known = topology.memory_domain(candidate) == named;
        if (!known) return {util::status_code_t::invalid_argument_k, "No memory domain holds the identifier"};
        domains[index] = named;
    }
    return {};
}

/** Whether @p domains hold @p domain. */
bool serves(std::span<fu_memory_domain_id_t const> domains, fu_memory_domain_id_t domain) noexcept {
    return std::find(domains.begin(), domains.end(), domain) != domains.end();
}

/** Counts the cores of the compute domains of @p topology local to any of @p domains. */
std::size_t cores_near(fu::topology_t const& topology, std::span<fu_memory_domain_id_t const> domains) noexcept {
    std::size_t cores = 0;
    for (std::size_t compute_domain = 0; compute_domain != topology.compute_domains_count(); ++compute_domain)
        if (serves(domains, topology.memory_domain_near(compute_domain))) cores += topology.cores_in(compute_domain);
    return cores;
}

/** What an NVMe executor spawns by: the fewest hardware queues of any disk under its paths, zero
 *  when none answers, and the memory domain every one of them sits nearest, or -1 when they differ
 *  or none is known. The shape of one disk also names the disk and the tags of its block queue. */
struct nvme_media_shape_t {
    std::size_t fewest_queues = 0;
    fu_memory_domain_id_t memory_domain = -1;

    /** What tells the one disk apart from every other, its sysfs node, or zero for none and for
     *  several. */
    std::uint64_t device = 0;

    /** The requests the one disk's block queue holds at once, its @c queue/nr_requests, or zero. */
    std::size_t tags = 0;
};

#if USTORE_OS_LINUX_

/** Hardware queues the disk at the sysfs directory @p disk spreads CPUs over: the entries of its
 *  @c mq/. */
std::size_t sysfs_hardware_queues(int disk) noexcept {
    int const listed = ::openat(disk, "mq", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (listed < 0) return 0;
    DIR* const entries = ::fdopendir(listed);
    if (!entries) return ::close(listed), 0u;
    std::size_t queues = 0;
    for (struct dirent const* entry = ::readdir(entries); entry; entry = ::readdir(entries))
        queues += entry->d_name[0] != '.';
    ::closedir(entries);
    return queues;
}

/** Requests the block queue of the disk at the sysfs directory @p disk holds at once: its
 *  @c queue/nr_requests, or zero when it answers none. */
std::size_t sysfs_queue_tags(int disk) noexcept {
    int const attribute = ::openat(disk, "queue/nr_requests", O_RDONLY | O_CLOEXEC);
    if (attribute < 0) return 0;
    char digits[24] = {};
    ssize_t const length = ::read(attribute, digits, sizeof(digits) - 1);
    ::close(attribute);
    std::size_t tags = 0;
    for (ssize_t position = 0; position < length && digits[position] >= '0' && digits[position] <= '9'; ++position)
        tags = tags * 10 + static_cast<std::size_t>(digits[position] - '0');
    return tags;
}

/** The memory domain nearest the PCI function behind the disk at the sysfs directory @p disk, as
 *  its controller's @c device/address names it; -1 off PCI or tied to no domain. */
fu_memory_domain_id_t sysfs_memory_domain(int disk) noexcept {
    int const attribute = ::openat(disk, "device/address", O_RDONLY | O_CLOEXEC);
    if (attribute < 0) return -1;
    char bus_id[32] = {};
    ssize_t const length = ::read(attribute, bus_id, sizeof(bus_id) - 1);
    ::close(attribute);
    if (length <= 0) return -1;
    if (bus_id[length - 1] == '\n') bus_id[length - 1] = 0;
    return fu::topology_t::memory_domain_of_pci(bus_id);
}

/** The shape of the whole disk under @p location, a directory, a file or a block device: a
 *  partition's parent or a file's disk through @c st_dev; zeros where no disk backs it. */
nvme_media_shape_t disk_shape_of(std::string_view location) noexcept {
    char path[util::path_max_bytes_k];
    if (location.size() >= sizeof(path)) return {};
    std::memcpy(path, location.data(), location.size());
    path[location.size()] = '\0';
    struct stat description;
    if (::stat(path, &description) != 0) return {};
    dev_t const device = S_ISBLK(description.st_mode) ? description.st_rdev : description.st_dev;
    // The longest path the root spells with 32-bit majors and minors
    char sysfs[sizeof("/sys/dev/block/4294967295:4294967295")];
    // The major and minor numbers in the 64-bit encoding every Linux C library shares
    std::uint64_t const bits = static_cast<std::uint64_t>(device);
    unsigned const device_major = static_cast<unsigned>(((bits >> 32) & 0xFFFFF000u) | ((bits >> 8) & 0xFFFu));
    unsigned const device_minor = static_cast<unsigned>(((bits >> 12) & 0xFFFFFF00u) | (bits & 0xFFu));
    std::snprintf(sysfs, sizeof(sysfs), "/sys/dev/block/%u:%u", device_major, device_minor);
    int disk = ::open(sysfs, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (disk >= 0 && ::faccessat(disk, "partition", F_OK, 0) == 0) {
        int const partition = std::exchange(disk, -1);
        disk = ::openat(partition, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        ::close(partition);
    }
    if (disk < 0) return {};
    // A partition reports its whole disk, whose sysfs node tells two paths on it from two disks
    struct stat node;
    std::uint64_t const whole_disk = ::fstat(disk, &node) == 0 ? static_cast<std::uint64_t>(node.st_ino) : 0;
    nvme_media_shape_t const shape {sysfs_hardware_queues(disk), sysfs_memory_domain(disk), whole_disk,
                                    sysfs_queue_tags(disk)};
    ::close(disk);
    return shape;
}

#else

/** Answers zeros, since only Linux reports the disk under a path. */
nvme_media_shape_t disk_shape_of(std::string_view) noexcept { return {}; }

#endif

/** The shape of the disk under @p path, a data directory, raw medium or SPDK namespace as a
 *  database's open names it; an SPDK controller reports its memory domain but no queues before
 *  the driver attaches it. */
nvme_media_shape_t disk_shape_of(ustore_bytes_view_t path) noexcept {
    if (!std::in_range<std::size_t>(path.length)) return {};
    std::string_view const named {reinterpret_cast<char const*>(path.data), static_cast<std::size_t>(path.length)};
    auto [address, parse_status] = util::parse_data_address(named);
    if (parse_status.failed()) return {};
    if (address.kind != util::data_address_kind_t::spdk_k) return disk_shape_of(address.location);
    nvme_media_shape_t disk;
    auto [bus_id, bus_id_status] = util::pci_address_parsed(address.location);
    if (bus_id_status.succeeded()) disk.memory_domain = fu::topology_t::memory_domain_of_pci(bus_id.text);
    return disk;
}

/** The shape of the media under @p paths, as @c disk_shape_of reads each. */
nvme_media_shape_t nvme_media_shape(std::span<ustore_bytes_view_t const> paths) noexcept {
    nvme_media_shape_t shape;
    for (std::size_t position = 0; position != paths.size(); ++position) {
        nvme_media_shape_t const disk = disk_shape_of(paths[position]);
        if (disk.fewest_queues && (!shape.fewest_queues || disk.fewest_queues < shape.fewest_queues))
            shape.fewest_queues = disk.fewest_queues;
        shape.memory_domain = !position || shape.memory_domain == disk.memory_domain ? disk.memory_domain : -1;
    }
    return shape;
}

/** The reads each of @p threads queues keeps in flight over the disks under @p paths without
 *  waiting on a tag: the sum over distinct disks of their tags divided by the threads sharing
 *  each hardware queue, as blk-mq spreads CPUs evenly over a disk's queues, or zero when no
 *  disk under the paths answers at all. */
std::size_t nvme_queue_depth(std::span<ustore_bytes_view_t const> paths, std::size_t threads) noexcept {
    // restated: USearch include/usearch/utilities/nvme_device.hpp:1256
    st::vector<std::uint64_t> counted;
    if (st::failed(counted.reserve(paths.size()))) return 0;
    std::size_t depth = 0;
    for (ustore_bytes_view_t const path : paths) {
        nvme_media_shape_t const disk = disk_shape_of(path);
        if (!disk.device || !disk.fewest_queues ||
            std::find(counted.begin(), counted.end(), disk.device) != counted.end())
            continue;
        [[maybe_unused]] st::status_t const noted = counted.push_back(st::assume_reserved, std::uint64_t {disk.device});
        depth += disk.tags / util::divide_round_up(threads, disk.fewest_queues);
    }
    return depth;
}

} // namespace unum::ustore

char const* ustore_status_name(ustore_status_t status) { return name_in(status_names_k, status); }
ustore_status_t ustore_status_from_name(ustore_bytes_view_t name, ustore_status_t* status) {
    return value_in(status_names_k, name, status);
}

ustore_status_t ustore_outcome_wait(ustore_outcome_t* outcome) { return host_verbs().wait(outcome); }

ustore_status_t ustore_outcome_status(ustore_outcome_t* outcome) { return host_verbs().load(outcome); }

char const* ustore_phase_name(ustore_phase_t phase) { return name_in(phase_names_k, phase); }
ustore_status_t ustore_phase_from_name(ustore_bytes_view_t name, ustore_phase_t* phase) {
    return value_in(phase_names_k, name, phase);
}
char const* ustore_pattern_kind_name(ustore_pattern_kind_t kind) { return name_in(pattern_kind_names_k, kind); }
ustore_status_t ustore_pattern_kind_from_name(ustore_bytes_view_t name, ustore_pattern_kind_t* kind) {
    return value_in(pattern_kind_names_k, name, kind);
}
char const* ustore_case_sensitivity_name(ustore_case_sensitivity_t sensitivity) {
    return name_in(case_sensitivity_names_k, sensitivity);
}
ustore_status_t ustore_case_sensitivity_from_name(ustore_bytes_view_t name, ustore_case_sensitivity_t* sensitivity) {
    return value_in(case_sensitivity_names_k, name, sensitivity);
}
char const* ustore_cpu_class_name(ustore_cpu_class_t cpu_class) { return name_in(cpu_class_names_k, cpu_class); }
ustore_status_t ustore_cpu_class_from_name(ustore_bytes_view_t name, ustore_cpu_class_t* cpu_class) {
    return value_in(cpu_class_names_k, name, cpu_class);
}
char const* ustore_gpu_vendor_name(ustore_gpu_vendor_t vendor) { return name_in(gpu_vendor_names_k, vendor); }
char const* ustore_gpu_class_name(ustore_gpu_class_t gpu_class) { return name_in(gpu_class_names_k, gpu_class); }
ustore_status_t ustore_gpu_class_from_name(ustore_bytes_view_t name, ustore_gpu_class_t* gpu_class) {
    return value_in(gpu_class_names_k, name, gpu_class);
}

void ustore_gpu_devices(ustore_gpu_devices_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    if (!arguments->devices_count)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an output for the count"});
    if (arguments->devices_capacity && !arguments->devices)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "A capacity needs an output for the devices"});
    std::span<gpu_device_t const> const devices = gpu_devices();
    std::size_t const copied = fu::min_of<std::size_t>(devices.size(), arguments->devices_capacity);
    for (std::size_t position = 0; position != copied; ++position) {
        gpu_device_t const& device = devices[position];
        gpu_class_mask_t const loaded = gpu_classes_loaded(position);
        ustore_gpu_device_t& listed = arguments->devices[position];
        listed = {static_cast<ustore_gpu_vendor_t>(device.vendor),
                  device.vendor_ordinal,
                  static_cast<ustore_gpu_class_t>(pick_gpu_class(device.vendor, loaded, gpu_class_t::unknown_k)),
                  device.compute_units,
                  device.memory_bytes,
                  {}};
        std::memcpy(listed.name, device.name, sizeof(listed.name));
    }
    *arguments->devices_count = devices.size();
    finish(outcome, {});
}

ustore_status_t ustore_device_from_name(ustore_bytes_view_t name, std::int32_t* device) {
    if (!device) return ustore_status_invalid_argument_k;
    std::string_view const text = util::chars_of(name);
    enumerator_spelling<gpu_vendor_t> const runtimes[] = {{gpu_vendor_t::nvidia_k, "cuda:"},
                                                          {gpu_vendor_t::amd_k, "rocm:"},
                                                          {gpu_vendor_t::apple_k, "metal:"}};
    for (auto const& [vendor, prefix] : runtimes) {
        if (!text.starts_with(prefix)) continue;
        char const *const digits = text.data() + prefix.size(), *const end = text.data() + text.size();
        std::uint32_t vendor_ordinal = 0;
        auto const [stopped, error] = std::from_chars(digits, end, vendor_ordinal);
        if (digits == end || stopped != end) return ustore_status_invalid_argument_k;
        if (error != std::errc {}) return ustore_status_device_k;
        std::span<gpu_device_t const> const devices = gpu_devices();
        for (std::size_t position = 0; position != devices.size(); ++position)
            if (devices[position].vendor == vendor && devices[position].vendor_ordinal == vendor_ordinal)
                return *device = static_cast<std::int32_t>(position), ustore_status_success_k;
        return ustore_status_device_k;
    }
    return ustore_status_invalid_argument_k;
}

char const* ustore_nvme_class_name(ustore_nvme_class_t nvme_class) { return name_in(nvme_class_names_k, nvme_class); }
ustore_status_t ustore_nvme_class_from_name(ustore_bytes_view_t name, ustore_nvme_class_t* nvme_class) {
    return value_in(nvme_class_names_k, name, nvme_class);
}

/** Makes in @p made the executor running calls on @p pool. Each pool thread's scratch lives on its
 *  local memory domain of @p topology when @p domains hold it, and on the first of them otherwise;
 *  the call's scratch and every arena the executor makes live where pool thread 0's does. */
static util::status_t make_executor(fu::pool_t pool, fu::topology_t const& topology,
                                    std::span<fu_memory_domain_id_t const> domains, std::size_t scratch_limit,
                                    ustore_executor_t& made) noexcept {
    std::size_t const bytes_limit = scratch_limit ? scratch_limit : scratch_limit_default_k;
    std::size_t const threads = pool.threads_count();
    util::allocated_pointer<ustore_executor_handle_t, st::default_allocator_t> executor =
        util::allocate_unique<ustore_executor_handle_t>(st::default_allocator_t {}, std::move(pool));
    if (!executor) return {util::status_code_t::out_of_memory_k, "No room for the executor"};
    if (st::failed(executor->scratches.resize(threads + 1)))
        return {util::status_code_t::out_of_memory_k, "No room for the thread scratches"};

    auto place_scratch = [&](fu::thread_in_domain_t pinned) noexcept {
        fu_memory_domain_id_t const local = topology.memory_domain_near(pinned.compute_domain);
        fu_memory_domain_id_t const placed = serves(domains, local) ? local : domains.front();
        executor->scratches[pinned.thread].memory = pageable_arena_t {.memory_domain = placed,
                                                                      .bytes_limit = bytes_limit};
    };
    if (fu::status_t const placed = executor->threads.for_threads(place_scratch); fu::failed(placed))
        return pool_failure(util::status_from_(placed));
    fu_memory_domain_id_t const first_thread_domain =
        util::pageable_arena_of(&executor->scratches.front())->memory_domain;
    executor->scratches.back().memory = pageable_arena_t {.memory_domain = first_thread_domain,
                                                          .bytes_limit = bytes_limit};
    executor->memory_domain = first_thread_domain;
    executor->threads.sleep(); // until the first call, which wakes them
    made = executor.release();
    return {};
}

void ustore_executor_for_ram(ustore_executor_for_ram_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    if (!arguments->executor)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an output for the executor"});
    *arguments->executor = nullptr;
    auto const [ceiling, pick_status] = pick_cpu_ceiling(arguments->cpu_class_ceiling);
    if (pick_status.failed()) return finish(outcome, pick_status);
    fu_capabilities_t const allowed = forkunion_allowed_of(ceiling);
    auto [topology, topology_status] = util::harvest_topology();
    if (st::failed(topology_status)) return finish(outcome, pool_failure(topology_status));
    st::vector<fu_memory_domain_id_t> domains;
    if (util::status_t const status = read_memory_domains(arguments->ram, topology, domains); status.failed())
        return finish(outcome, status);
    // ForkUnion spawns near one memory domain or across every one, so naming several but not all
    // takes the machine
    fu_memory_domain_id_t const near_domain = domains.size() == 1 ? domains[0] : util::no_memory_domain_k;
    std::size_t threads = arguments->threads;
    if (!threads)
        threads = spawns_threads() ? fu::default_threads_count(near_domain != util::no_memory_domain_k
                                                                   ? cores_near(topology, {&near_domain, 1})
                                                                   : topology.logical_cores_count())
                                   : 1;
    // ForkUnion refuses a caller-exclusive pool where it spawns no threads
    fu::caller_exclusivity_t const exclusivity = spawns_threads() ? fu::caller_exclusive_k : fu::caller_inclusive_k;
    auto [pool, pool_status] = util::spawn_pool<fu::pool_t>(topology, threads, exclusivity, allowed, near_domain);
    if (st::failed(pool_status)) return finish(outcome, pool_failure(pool_status));
    std::size_t const scratch_limit = util::saturating_narrow<std::size_t>(arguments->scratch_limit);
    finish(outcome, make_executor(std::move(pool), topology, domains, scratch_limit, *arguments->executor));
}

/** The queue set that @p options describe over the class @p named, one ring pair per entry of
 *  @p memory_domains there, probing an unknown class and sizing zeros by the engine's defaults. */
static util::expected<util::nvme_queues_t> make_nvme_queues(
    ustore_nvme_options_t const& options, ustore_nvme_class_t named,
    std::span<fu_memory_domain_id_t const> memory_domains) noexcept {
    using util::nvme_class_t;
    util::io_channel_config_t channels;
    bool const fits = take_unless_zero(channels.depth, options.queue_depth) &&
                      take_unless_zero(channels.request_buffer_bytes, options.request_buffer_bytes) &&
                      take_unless_zero(channels.request_buffers_count, options.request_buffers_count) &&
                      take_unless_zero(channels.stream_buffer_bytes, options.stream_buffer_bytes) &&
                      take_unless_zero(channels.stream_buffers_count, options.stream_buffers_count);
    if (!fits) return util::status_t {util::status_code_t::invalid_argument_k, "An NVMe option exceeds its range"};
    // An unnamed depth fits the disks under the paths, up to the request blocks a channel holds
    std::span<ustore_bytes_view_t const> const paths {options.paths, static_cast<std::size_t>(options.paths_count)};
    if (std::size_t const fitting = options.queue_depth ? 0 : nvme_queue_depth(paths, memory_domains.size()))
        channels.depth = static_cast<util::queue_depth_t>(
            fu::min_of<std::size_t>(fitting, channels.request_buffers_count));
    nvme_class_t wanted = nvme_class_t::unknown_k;
    switch (named) {
    case ustore_nvme_class_unknown_k: wanted = nvme_class_t::unknown_k; break;
    case ustore_nvme_class_posix_k: wanted = nvme_class_t::posix_k; break;
    case ustore_nvme_class_linux_uring_k: wanted = nvme_class_t::linux_uring_k; break;
    case ustore_nvme_class_linux_aio_k: wanted = nvme_class_t::linux_aio_k; break;
    case ustore_nvme_class_linux_spdk_k: wanted = nvme_class_t::linux_spdk_k; break;
    default: return util::status_t {util::status_code_t::invalid_argument_k, "Unknown NVMe class"};
    }
    using linux_uring_t = util::linux_uring_files_disk<fu::standard_atomic_ref, fu::standard_yield_t>;
    using linux_aio_t = util::linux_aio_files_disk<fu::standard_atomic_ref, fu::standard_yield_t>;
    auto [nvme_class, nvme_class_status] = util::probed_nvme_class(wanted, linux_uring_t::probe(),
                                                                   linux_aio_t::probe());
    if (nvme_class_status.failed()) return nvme_class_status;
    return util::nvme_queues_t::make(nvme_class, channels, memory_domains);
}

/** Reads into @p domains the memory domain of every scratch of @p executor, where a queue set
 *  places each thread's blocks. */
static util::status_t read_staging_domains(ustore_executor_handle_t& executor,
                                           st::vector<fu_memory_domain_id_t>& domains) noexcept {
    if (domains.resize(executor.scratches.size()) != st::status_t::success_k)
        return {util::status_code_t::out_of_memory_k, "No room for the thread memory domains"};
    for (std::size_t thread = 0; thread != executor.scratches.size(); ++thread)
        domains[thread] = util::pageable_arena_of(&executor.scratches[thread])->memory_domain;
    return {};
}

/** Starts this library's isolated SPDK copy over every PCIe controller @p paths name, so no
 *  database opened on the executor needs one its first start left out; fabric paths name none. */
static util::status_t start_spdk(std::span<ustore_bytes_view_t const> paths) noexcept {
    st::vector<util::pci_address_t> controllers;
    if (st::failed(controllers.reserve(paths.size())))
        return {util::status_code_t::out_of_memory_k, "No room for the SPDK controllers"};
    std::string_view first;
    for (ustore_bytes_view_t const path : paths) {
        auto [address, parse_status] = util::parse_data_address(util::chars_of(path));
        if (parse_status.failed() || address.kind != util::data_address_kind_t::spdk_k)
            return {util::status_code_t::invalid_argument_k, "An SPDK executor's paths are SPDK namespaces"};
        if (first.empty()) first = address.location;
        auto [controller, controller_status] = util::linux_spdk_pci_controller(address.location);
        bool const listed = std::any_of(controllers.begin(), controllers.end(), [&](util::pci_address_t const& seen) {
            return std::strcmp(seen.text, controller.text) == 0;
        });
        if (controller_status.succeeded() && !listed) [[maybe_unused]]
            st::status_t const kept = controllers.push_back(st::assume_reserved, std::move(controller));
    }
    if (first.empty()) return {};
    // A fabric path first in a mixed list would start the copy without its PCIe bus
    std::string_view const starting = controllers.empty() ? first : std::string_view {controllers.front().text};
    using environment_t = util::linux_spdk_environment<fu::standard_atomic_ref, fu::standard_yield_t>;
    [[maybe_unused]] auto [environment, environment_status] = environment_t::acquire(
        util::linux_spdk_environment_for(starting, controllers));
    return environment_status;
}

void ustore_executor_for_nvme(ustore_executor_for_nvme_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    if (!arguments->executor)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an output for the executor"});
    *arguments->executor = nullptr;
    if (util::past_last_enumerator(arguments->nvme_class, ustore_nvme_class_linux_spdk_k) ||
        std::string_view {ustore_nvme_class_name(arguments->nvme_class)} == "unrecognized")
        return finish(outcome, {util::status_code_t::invalid_argument_k, "Unknown NVMe class"});
    if (arguments->nvme.paths_count && !arguments->nvme.paths)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "Paths with a count need their views"});
    auto const [ceiling, pick_status] = pick_cpu_ceiling(arguments->cpu_class_ceiling);
    if (pick_status.failed()) return finish(outcome, pick_status);
    auto [topology, topology_status] = util::harvest_topology();
    if (st::failed(topology_status)) return finish(outcome, pool_failure(topology_status));
    st::vector<fu_memory_domain_id_t> domains;
    if (util::status_t const status = read_memory_domains(arguments->ram, topology, domains); status.failed())
        return finish(outcome, status);

    // Named domains win; else drives on one domain of several keep their threads and staging there
    std::span<ustore_bytes_view_t const> const paths {arguments->nvme.paths,
                                                      static_cast<std::size_t>(arguments->nvme.paths_count)};
    if (arguments->nvme_class == ustore_nvme_class_linux_spdk_k)
        if (util::status_t const started = start_spdk(paths); started.failed()) return finish(outcome, started);
    nvme_media_shape_t const shape = nvme_media_shape(paths);
    bool const named = arguments->ram.memory_domains_count != 0;
    fu_memory_domain_id_t const near_domain = named ? domains.front()
                                                    : util::memory_domain_near_drives(topology, shape.memory_domain);
    std::size_t threads = arguments->threads;
    fu::caller_exclusivity_t const exclusivity = spawns_threads() ? fu::caller_exclusive_k : fu::caller_inclusive_k;
    if (!threads && !spawns_threads()) threads = 1;
    else if (!threads) {
        std::size_t const cores = near_domain != util::no_memory_domain_k ? cores_near(topology, {&near_domain, 1})
                                                                          : topology.logical_cores_count();
        // Without queues to count, the count stays as low as a mount keeps, as each pins 12 MB
        threads = shape.fewest_queues ? fu::min_of(shape.fewest_queues, cores)
                                      : std::clamp<std::size_t>(cores / 2, 1, 8);
        threads = fu::max_of<std::size_t>(threads, 1);
    }
    fu_capabilities_t const allowed = forkunion_allowed_of(ceiling);
    auto [pool, pool_status] = util::spawn_pool<fu::pool_t>(topology, threads, exclusivity, allowed, near_domain);
    if (st::failed(pool_status)) return finish(outcome, pool_failure(pool_status));
    ustore_executor_t made = nullptr;
    std::size_t const scratch_limit = util::saturating_narrow<std::size_t>(arguments->scratch_limit);
    if (util::status_t const status = make_executor(std::move(pool), topology, domains, scratch_limit, made);
        status.failed())
        return finish(outcome, status);

    // A ring pair per pool thread and one for the holding call, each on its scratch's domain;
    // the queue set resolves an unknown NVMe class once, as a database open does
    st::vector<fu_memory_domain_id_t> staging_domains;
    if (util::status_t const read = read_staging_domains(*made, staging_domains); read.failed())
        return ustore_executor_free(made), finish(outcome, read);
    auto [queues, queues_status] = make_nvme_queues(arguments->nvme, arguments->nvme_class, staging_domains);
    if (queues_status.failed()) return ustore_executor_free(made), finish(outcome, queues_status);
    made->device.emplace<util::nvme_queues_t>(std::move(queues));
    *arguments->executor = made;
    finish(outcome, {});
}

char const* ustore_gds_name(ustore_gds_t gds) { return name_in(gds_names_k, gds); }
ustore_status_t ustore_gds_from_name(ustore_bytes_view_t name, ustore_gds_t* gds) {
    return value_in(gds_names_k, name, gds);
}

void ustore_executor_for_vram(ustore_executor_for_vram_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    if (!arguments->executor)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an output for the executor"});
    *arguments->executor = nullptr;
    ustore_vram_options_t const& vram = arguments->vram;
    if (vram.devices_count && !vram.devices)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "Devices with a count need their ordinals"});
    bool const named = vram.devices_count != 0;
    if (arguments->streams && !named)
        return finish(outcome,
                      {util::status_code_t::invalid_argument_k, "Streams pair with the devices named beside them"});
    if (util::past_last_enumerator(arguments->gds, ustore_gds_compatibility_k))
        return finish(outcome, {util::status_code_t::invalid_argument_k, "Unknown GPUDirect Storage mode"});
    if (util::past_last_enumerator(arguments->gpu_class_ceiling, ustore_gpu_class_apple_metal10_k) ||
        std::string_view {ustore_gpu_class_name(arguments->gpu_class_ceiling)} == "unrecognized")
        return finish(outcome, {util::status_code_t::invalid_argument_k, "Unknown GPU class ceiling"});
    std::span<gpu_device_t const> const devices = gpu_devices();
    gpu_runtime_t& runtime = gpu_runtime();
    // The devices the executor drives, each once: the named ones, or every listed device of the
    // first vendor whose class is known, each of a known class itself
    gpu_device_t picked[gpu_vendors_count_k * util::gpu_devices_capacity_k];
    std::size_t picked_count = 0;
    auto const holds = [&](gpu_device_t const& device) noexcept {
        for (std::size_t index = 0; index != picked_count; ++index)
            if (picked[index].vendor == device.vendor && picked[index].vendor_ordinal == device.vendor_ordinal)
                return true;
        return false;
    };
    // The classes every picked device loaded, from which one class serving them all is picked
    gpu_class_mask_t loaded_by_all = ~gpu_class_mask_t {0};
    // With none named, the first device with a class under the ceiling leads, and each later one
    // of its vendor joins while the classes they all loaded still hold one under it
    gpu_class_t const ceiling = static_cast<gpu_class_t>(arguments->gpu_class_ceiling);
    util::status_t none_picked {util::status_code_t::device_k, "No GPU holds a known class"};
    for (std::size_t position = 0; !named && position != devices.size(); ++position) {
        gpu_vendor_t const vendor = devices[position].vendor;
        if (picked_count && vendor != picked[0].vendor) continue;
        // A device of a vendor with no rung under the ceiling stays closed, as if it loaded any
        bool const reached = pick_gpu_class(vendor, loaded_by_all, ceiling) != gpu_class_t::unknown_k;
        gpu_class_mask_t const loaded = reached ? gpu_classes_loaded(position) : loaded_by_all;
        if (pick_gpu_class(vendor, loaded_by_all & loaded, ceiling) != gpu_class_t::unknown_k)
            picked[picked_count++] = devices[position], loaded_by_all &= loaded;
        else if (pick_gpu_class(vendor, loaded, gpu_class_t::unknown_k) != gpu_class_t::unknown_k)
            none_picked = {util::status_code_t::unsupported_k, "No GPU runs a class under the ceiling"};
    }
    for (std::size_t index = 0; named && index != vram.devices_count; ++index) {
        std::int32_t const ordinal = vram.devices[index];
        if (ordinal < 0 || static_cast<std::size_t>(ordinal) >= devices.size())
            return finish(outcome, {util::status_code_t::device_k, "No GPU holds the ordinal"});
        gpu_device_t const& device = devices[static_cast<std::size_t>(ordinal)];
        if (picked_count && device.vendor != picked[0].vendor)
            return finish(outcome, {util::status_code_t::config_mismatch_k, "The devices mix vendors"});
        gpu_class_mask_t const loaded = gpu_classes_loaded(static_cast<std::size_t>(ordinal));
        if (!loaded) return finish(outcome, {util::status_code_t::device_k, "Device selection failed"});
        loaded_by_all &= loaded;
        if (!holds(device)) picked[picked_count++] = device;
        else if (arguments->streams)
            return finish(outcome,
                          {util::status_code_t::invalid_argument_k, "Each adopted stream needs its own device"});
    }
    if (!picked_count) return finish(outcome, none_picked);
    if (picked[0].vendor != gpu_vendor_t::nvidia_k && arguments->gds == ustore_gds_direct_k)
        return finish(outcome, {util::status_code_t::device_k, "GPUDirect Storage reaches NVIDIA devices alone"});
    gpu_class_t const gpu_class = pick_gpu_class(picked[0].vendor, loaded_by_all, ceiling);
    if (gpu_class == gpu_class_t::unknown_k)
        return finish(outcome, {util::status_code_t::unsupported_k, "No compiled class fits every device"});
    // The caller is the one host thread: it stages, feeds every device and waits on them,
    // spawning no pool
    auto [topology, topology_status] = util::harvest_topology();
    if (st::failed(topology_status)) return finish(outcome, pool_failure(topology_status));
    st::vector<fu_memory_domain_id_t> domains;
    if (util::status_t const status = read_memory_domains({}, topology, domains); status.failed())
        return finish(outcome, status);
    ustore_executor_t made = nullptr;
    if (util::status_t const status = make_executor(fu::pool_t {}, topology, domains, 0, made); status.failed())
        return finish(outcome, status);
    // Drives reach the device's staging through blocking queues made once here, one per scratch
    st::vector<fu_memory_domain_id_t> staging_domains;
    if (util::status_t const read = read_staging_domains(*made, staging_domains); read.failed())
        return ustore_executor_free(made), finish(outcome, read);
    auto [queues, queues_status] = util::nvme_queues_t::make(util::nvme_class_t::posix_k,
                                                             util::blocking_queues_config_k, staging_domains);
    if (queues_status.failed()) return ustore_executor_free(made), finish(outcome, queues_status);
    made->blocking_queues = std::move(queues);
    std::span<void* const> const streams {arguments->streams, arguments->streams ? picked_count : 0};
    made->gpu_scratch_limit = arguments->scratch_limit ? util::saturating_narrow<std::size_t>(arguments->scratch_limit)
                                                       : (std::numeric_limits<std::size_t>::max)();
    if (util::status_t const status = spawn_vram_executor(runtime, {picked, picked_count}, gpu_class,
                                                          made->gpu_scratch_limit, streams, made->device);
        status.failed()) {
        ustore_executor_free(made);
        return finish(outcome, status);
    }
    made->gpu_class = gpu_class;
    made->gds = arguments->gds;
    made->first_device = picked[0];
    *arguments->executor = made;
    finish(outcome, {});
}

char const* ustore_mood_name(ustore_mood_t mood) { return name_in(mood_names_k, mood); }
ustore_status_t ustore_mood_from_name(ustore_bytes_view_t name, ustore_mood_t* mood) {
    return value_in(mood_names_k, name, mood);
}

void ustore_executor_drain(ustore_executor_drain_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    ustore_executor_handle_t* const executor = arguments->executor;
    if (util::past_last_enumerator(arguments->mood, ustore_mood_spinning_k))
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The mood is neither parked nor spinning"});
    if (!executor) return finish(outcome, {});
    if (runs_holding_call(*executor))
        return finish(outcome, {util::status_code_t::contended_k, "A callback cannot drain the executor running it"});
    if (!take_idle_claim(*executor))
        return finish(outcome, {util::status_code_t::uninitialized_k, "The executor is closed"});
    util::status_t const drained = std::visit(
        []<typename kind_type_>(kind_type_& kind) noexcept -> util::status_t {
            if constexpr (util::a_gpu_executor<kind_type_>) return kind.wait();
            else return {};
        },
        executor->device);
    // Every dispatch wakes a parked pool
    if (drained.succeeded() && arguments->mood == ustore_mood_parked_k) executor->threads.sleep();
    release(executor->holding_call.claim);
    finish(outcome, drained);
}

/** Takes the claim of @p executor once no call holds it, as a close resets the devices a stream
 *  lookup reads, refusing a @c NULL or closed executor and a callback of the call it runs, which
 *  would wait on itself. */
static util::status_t claim_when_idle(ustore_executor_handle_t* executor) noexcept {
    if (!executor) return {util::status_code_t::uninitialized_k, "The call needs an executor"};
    if (runs_holding_call(*executor)) return {util::status_code_t::contended_k, "A callback waits on its own executor"};
    if (!take_when_free(executor->holding_call.claim))
        return {util::status_code_t::uninitialized_k, "The executor is closed"};
    return {};
}

/** Visits the GPU executor @p executor, whose claim the caller holds, and its stream at
 *  @p position, refusing a host executor and a position past its streams. */
template <typename visitor_type_>
static util::status_t visit_executor_stream(ustore_executor_handle_t* executor, std::size_t position,
                                            visitor_type_&& visitor) noexcept {
    return std::visit(
        [&]<typename kind_type_>(kind_type_& kind) noexcept -> util::status_t {
            if constexpr (!util::a_gpu_executor<kind_type_>)
                return {util::status_code_t::unsupported_k, "A host executor drives no stream"};
            else if (position >= kind.size())
                return {util::status_code_t::invalid_argument_k, "No stream of the executor holds the position"};
            else return visitor(kind, kind.stream(position));
        },
        executor->device);
}

void ustore_executor_stream(ustore_executor_stream_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    if (!arguments->stream)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an output for the stream"});
    *arguments->stream = nullptr;
    ustore_executor_handle_t* const executor = arguments->executor;
    if (util::status_t const refused = claim_when_idle(executor); refused.failed()) return finish(outcome, refused);
    util::status_t const named = visit_executor_stream(
        executor, static_cast<std::size_t>(arguments->position),
        [&]<typename kind_type_>(kind_type_&, typename kind_type_::stream_t& stream) noexcept {
            if constexpr (std::is_same_v<kind_type_, util::metal_executor_t>)
                *arguments->stream = stream.handle.queue();
            else if constexpr (std::is_same_v<kind_type_, util::cuda_executor_t>)
                *arguments->stream = static_cast<util::cuda_stream_handle_t>(stream.handle);
            else *arguments->stream = static_cast<util::hip_stream_handle_t>(stream.handle);
            return util::status_t {};
        });
    release(executor->holding_call.claim);
    finish(outcome, named);
}

/** Answers whether the foreign stream @p foreign sits on the device @p stream queues on. The null,
 *  legacy and per-thread handles name the default streams of whichever device is current, which a
 *  consumer means as this device's, so they pass without asking the driver. */
static util::status_t foreign_stream_on_device(util::cuda_executor_t::stream_t& stream, void* foreign) noexcept {
    if (reinterpret_cast<std::uintptr_t>(foreign) <= 2) return {};
    util::cuda_api_t const& api = stream.handle.api();
    util::cuda_context_handle_t context = nullptr;
    if (api.stream_get_context(static_cast<util::cuda_stream_handle_t>(foreign), &context) != util::cuda_success_k)
        return {util::status_code_t::device_k, "The driver could not name the stream's context"};
    if (context != util::cuda_primary_context(api, stream.ordinal))
        return {util::status_code_t::config_mismatch_k, "The stream sits on another device"};
    return {};
}

static util::status_t foreign_stream_on_device(util::hip_executor_t::stream_t& stream, void* foreign) noexcept {
    if (reinterpret_cast<std::uintptr_t>(foreign) <= 2) return {};
    int device = -1;
    if (stream.handle.api().stream_get_device(static_cast<util::hip_stream_handle_t>(foreign), &device) !=
        util::hip_success_k)
        return {util::status_code_t::device_k, "The runtime could not name the stream's device"};
    if (device < 0 || static_cast<std::size_t>(device) != stream.ordinal)
        return {util::status_code_t::config_mismatch_k, "The stream sits on another device"};
    return {};
}

/** Queues on @p stream a wait for the foreign event @p event points at, or for what the foreign
 *  @p foreign queued so far, through the stream's own event, its device bound, as @c follow_foreign
 *  asks it to; a null event behind @p event leaves nothing to wait for. */
template <typename stream_handle_type_, typename event_handle_type_, auto success_, util::a_gpu_stream stream_type_>
static util::status_t queue_foreign_wait(stream_type_& stream, void* event, void* foreign) noexcept {
    if (util::status_t const bound = stream.bind(); bound.failed()) return bound;
    event_handle_type_ awaited = nullptr;
    if (foreign) {
        // The mark is this stream's own event, which a driver records only on its device's streams
        if (util::status_t const placed = foreign_stream_on_device(stream, foreign); placed.failed()) return placed;
        if (stream.event.record(static_cast<stream_handle_type_>(foreign)).failed())
            return {util::status_code_t::device_k, "The foreign stream refused the mark"};
        awaited = static_cast<event_handle_type_>(stream.event);
    }
    else awaited = *static_cast<event_handle_type_ const*>(event);
    if (!awaited) return {}; // Arrow's producer had nothing left to wait for
    if (stream.handle.api().stream_wait_event(stream.handle, awaited, 0) != success_)
        return {util::status_code_t::device_k, "The stream refused the foreign wait"};
    return {};
}

static util::status_t follow_foreign(util::cuda_executor_t::stream_t& stream, void* event, void* foreign) noexcept {
    return queue_foreign_wait<util::cuda_stream_handle_t, util::cuda_event_handle_t, util::cuda_success_k>(
        stream, event, foreign);
}

static util::status_t follow_foreign(util::hip_executor_t::stream_t& stream, void* event, void* foreign) noexcept {
    return queue_foreign_wait<util::hip_stream_handle_t, util::hip_event_handle_t, util::hip_success_k>(stream, event,
                                                                                                        foreign);
}

void ustore_executor_follow(ustore_executor_follow_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    ustore_executor_handle_t* const executor = arguments->executor;
    if (!executor) return finish(outcome, {util::status_code_t::uninitialized_k, "The call needs an executor"});
    if (!arguments->event == !arguments->stream)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an event or a stream"});
    // The wait queues on a stream a call may drive, so it holds the executor as a call does
    if (!take(executor->holding_call.claim))
        return finish(outcome, closed(executor->holding_call.claim)
                                   ? util::status_t {util::status_code_t::uninitialized_k, "The executor is closed"}
                                   : util::status_t {util::status_code_t::contended_k, "A call holds the executor"});
    util::status_t const followed = visit_executor_stream(
        executor, static_cast<std::size_t>(arguments->position),
        [&]<typename kind_type_>(kind_type_& kind, typename kind_type_::stream_t& stream) noexcept -> util::status_t {
            if constexpr (std::is_same_v<kind_type_, util::metal_executor_t>)
                return {util::status_code_t::unsupported_k, "A Metal queue waits on no foreign mark"};
            else {
                auto [claim, claim_status] = kind.claim();
                if (claim_status.failed()) return claim_status;
                auto const caller = caller_of<kind_type_>();
                return follow_foreign(stream, arguments->event, arguments->stream);
            }
        });
    release(executor->holding_call.claim);
    finish(outcome, followed);
}

void ustore_executor_accepts(ustore_executor_accepts_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    ustore_executor_handle_t* const executor = arguments->executor;
    if (util::status_t const refused = claim_when_idle(executor); refused.failed()) return finish(outcome, refused);
    util::status_t const accepted = visit_executor_stream(
        executor, static_cast<std::size_t>(arguments->position),
        [&]<typename kind_type_>(kind_type_&, typename kind_type_::stream_t& stream) noexcept -> util::status_t {
            if constexpr (std::is_same_v<kind_type_, util::metal_executor_t>)
                return {util::status_code_t::unsupported_k, "A Metal queue names no foreign stream's device"};
            else return foreign_stream_on_device(stream, arguments->stream);
        });
    release(executor->holding_call.claim);
    finish(outcome, accepted);
}

/** Closes @p executor once no call holds it, unless it is closed already, and answers the first
 *  failure of a device draining its queued work, whose scratch then stays allocated. */
static util::status_t close_executor(ustore_executor_handle_t& executor) noexcept {
    if (!take_idle_claim(executor)) return {};
    util::status_t const drained = settle_streams(executor.device);
    executor.device = std::monostate {};
    executor.blocking_queues = {};
    executor.threads = fu::pool_t {};
    for (ustore_arena_handle_t& scratch : executor.scratches) util::arena_free_chunks(scratch);
    seal(executor.holding_call.claim);
    return drained;
}

void ustore_executor_close(ustore_executor_close_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    ustore_executor_handle_t* const executor = arguments->executor;
    if (!executor) return finish(outcome, {});
    if (runs_holding_call(*executor))
        return finish(outcome, {util::status_code_t::contended_k, "A callback cannot close the executor running it"});
    finish(outcome, close_executor(*executor));
}

void ustore_executor_free(ustore_executor_t executor) {
    if (!executor) return;
    [[maybe_unused]] util::status_t const closed = close_executor(*executor);
    util::allocated_pointer<ustore_executor_handle_t, st::default_allocator_t> {executor}.reset();
}

char const* ustore_residency_name(ustore_residency_t residency) { return name_in(residency_names_k, residency); }

void ustore_arena_init(ustore_arena_init_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    if (!arguments->arena)
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The call needs an output for the arena"});
    *arguments->arena = nullptr;
    ustore_executor_t const executor = arguments->executor;
    if (util::past_last_enumerator(arguments->residency, ustore_residency_vram_k) ||
        (executor && arguments->residency == ustore_residency_unknown_k))
        return finish(outcome, {util::status_code_t::invalid_argument_k, "The arena names neither RAM nor VRAM"});
    if (executor && closed(executor->holding_call.claim))
        return finish(outcome, {util::status_code_t::uninitialized_k, "The executor is closed"});
    bool const computes_on_device = residency_of(executor) != vendored_residency_t::host_k;
    if (!computes_on_device && arguments->residency == ustore_residency_vram_k)
        return finish(outcome, {util::status_code_t::device_k, "Only VRAM executors make device arenas"});
    util::allocated_pointer<ustore_arena_handle_t, st::default_allocator_t> arena =
        util::allocate_unique<ustore_arena_handle_t>(st::default_allocator_t {});
    if (!arena) return finish(outcome, {util::status_code_t::out_of_memory_k, "No room for the arena"});
    // Nothing is allocated until the first call writes, on the memory domain or the first device
    // its executor names, both fixed, so neither a busy executor nor a racing close is waited for
    arena->executor = executor;
    if (computes_on_device) {
        place_arena(*arena, executor->first_device, executor->gpu_scratch_limit, arguments->residency);
        arena->residency = arguments->residency;
    }
    else if (executor) arena->memory = pageable_arena_t {.memory_domain = executor->memory_domain};
    *arguments->arena = arena.release();
    finish(outcome, {});
}

void ustore_arena_close(ustore_arena_close_t* arguments) {
    ustore_outcome_t& outcome = *arguments->outcome;
    ustore_arena_t const arena = arguments->arena;
    if (!arena || !take_when_free(arena->claim)) return finish(outcome, {});
    if (floor_atomic_ref<std::uint32_t const> {arena->holds}.load(std::memory_order_seq_cst) != 0) {
        release(arena->claim);
        return finish(outcome, {util::status_code_t::contended_k, "The arena's outputs are in use"});
    }
    wait_named_calls(arena->named_calls);
    util::status_t const released = release_arena(*arena);
    // Sealed last, so a second close, waiting on the claim, returns only once the memory is gone
    seal(arena->claim);
    finish(outcome, released);
}

void ustore_arena_free(ustore_arena_t arena) {
    if (!arena) return;
    take_when_free(arena->claim);
    // Waited out even once closed, as a refused call lowers its count after its outcome is final
    wait_named_calls(arena->named_calls);
    [[maybe_unused]] util::status_t const released = release_arena(*arena);
    util::allocated_pointer<ustore_arena_handle_t, st::default_allocator_t> {arena}.reset();
}

void ustore_arena_hold_outputs(ustore_arena_hold_outputs_t* arguments) {
    finish(*arguments->outcome, hold_outputs(arguments->arena));
}

void ustore_arena_release_outputs(ustore_arena_t arena) {
    if (!arena) return;
    floor_atomic_ref<std::uint32_t> {arena->holds}.fetch_sub_if_at_least(1, 0, std::memory_order_release);
}

uint64_t ustore_arena_generation(ustore_arena_t arena) {
    if (!arena) return 0;
    return floor_atomic_ref<std::uint64_t const> {arena->generation}.load(std::memory_order_relaxed);
}

ustore_residency_t ustore_arena_residency(ustore_arena_t arena) {
    return arena ? arena->residency : ustore_residency_unknown_k;
}

ustore_residency_t ustore_executor_residency(ustore_executor_t executor) {
    // The class, unlike the devices, outlives a close
    return executor && executor->gpu_class != gpu_class_t::unknown_k ? ustore_residency_vram_k : ustore_residency_ram_k;
}

void ustore_version(int* major, int* minor, int* patch) {
    *major = USTORE_VERSION_MAJOR;
    *minor = USTORE_VERSION_MINOR;
    *patch = USTORE_VERSION_PATCH;
}

/** The first line of @c VERSION, pre-release suffix included, which CMake hands every unit as
 *  @c USTORE_VERSION. */
char const* ustore_version_name(void) { return USTORE_VERSION; }

ustore_size_t ustore_capabilities_compiled(char* names, ustore_size_t capacity) {
    return sz_capabilities_name(compiled_capabilities(cpu_ladder_t {}), names, capacity);
}

ustore_size_t ustore_capabilities_available(char* names, ustore_size_t capacity) {
    auto const [ceiling, status] = pick_cpu_ceiling(ustore_cpu_class_unknown_k);
    sz_capability_t const reached = status.succeeded() ? newest_capabilities(cpu_ladder_t {}, ceiling) : 0;
    return sz_capabilities_name(reached, names, capacity);
}

char const* ustore_predicate_cost_name(ustore_predicate_cost_t cost) { return name_in(predicate_cost_names_k, cost); }
ustore_status_t ustore_predicate_cost_from_name(ustore_bytes_view_t name, ustore_predicate_cost_t* cost) {
    return value_in(predicate_cost_names_k, name, cost);
}
