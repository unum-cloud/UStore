/**
 *  @file include/ustore/utilities/vram_nvidia_device.hpp
 *  @author Ash Vardanian
 *  @date September 15, 2026
 *  @brief NVIDIA devices from the host: the driver opened at first use, the device listing, modules, events and the
 *      executor whose streams every call on a device queues through.
 *
 *  The library never links @c libcuda or the CUDA runtime: @c cuda_api_t::load opens the driver and resolves the entry
 *  points UStore calls into one table, which stays empty where the driver is absent, so NVIDIA then lists no devices
 *  and the binary still loads. The few driver types, constants and prototypes UStore calls are spelled here, copied
 *  from the driver's stable ABI, so any host compiler builds it. Kernels reach a device as fatbins compiled ahead of
 *  time and embedded in the library, loaded by @c cuda_module_t and launched by name.
 */

#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint32_t`, `std::uint64_t`, `std::uintptr_t`

#include <limits>      // `std::numeric_limits`
#include <span>        // `std::span`
#include <type_traits> // `std::type_identity`
#include <utility>     // `std::exchange`, `std::swap`

#include <forkunion/atomics.hpp>      // `fu::standard_atomic_ref`
#include <stringzilla/capabilities.h> // `sz_capability_t`

#include "ustore/utilities/blocking_files.hpp" // `shared_library_t`
#include "ustore/utilities/ram_buffers.hpp"    // `pinned_bounce`, `cuda_driver_arena_t`
#include "ustore/utilities/ram_device.hpp"     // `memory_domain_of_pci`
#include "ustore/utilities/types.hpp"          // `gpu_device_t`, `gpu_devices_capacity_k`, `status_t`

namespace unum::ustore::utilities {

#pragma region Driver ABI

/** The driver's status word, @c CUresult, naming the values UStore tells apart; any other is a failure. */
enum cuda_result_t : int {
    cuda_success_k = 0,
    cuda_error_not_initialized_k = 3,
    cuda_error_invalid_device_k = 101,
    cuda_error_not_ready_k = 600,
};

/** A device address, @c CUdeviceptr, which unified addressing shares with the host. */
using cuda_device_address_t = unsigned long long;

/** The driver's opaque handles: @c CUcontext, @c CUstream, @c CUevent, @c CUmodule and @c CUfunction. */
using cuda_context_handle_t = struct cuda_context_opaque_t*;
using cuda_stream_handle_t = struct cuda_stream_opaque_t*;
using cuda_event_handle_t = struct cuda_event_opaque_t*;
using cuda_module_handle_t = struct cuda_module_opaque_t*;
using cuda_function_handle_t = struct cuda_function_opaque_t*;

/** The driver's legacy and per-thread default streams, which no executor adopts. */
inline cuda_stream_handle_t const cuda_stream_legacy_handle_k = reinterpret_cast<cuda_stream_handle_t>(
    std::uintptr_t {0x1});
inline cuda_stream_handle_t const cuda_stream_per_thread_handle_k = reinterpret_cast<cuda_stream_handle_t>(
    std::uintptr_t {0x2});

/** The @c CUdevice_attribute values UStore queries. */
enum cuda_device_attribute_t : int {
    cuda_attribute_multiprocessor_count_k = 16,
    cuda_attribute_compute_capability_major_k = 75,
    cuda_attribute_compute_capability_minor_k = 76,
    cuda_attribute_shared_memory_per_block_optin_k = 97,
};

/** The @c CUmem_advise values the driver table spells, of which UStore gives none yet. */
enum cuda_memory_advice_t : int {
    cuda_advise_read_mostly_k = 1,
    cuda_advise_preferred_location_k = 3,
    cuda_advise_accessed_by_k = 5,
};

/** Where memory lives, @c CUmemLocation: a device ordinal, or the host. */
struct cuda_memory_location_t {
    inline static constexpr int device_k = 1, host_k = 2;
    int type = 0;
    int id = 0;
};

/** One pitched copy, @c CUDA_MEMCPY2D, naming both sides by unified address. */
struct cuda_copy_2d_t {
    inline static constexpr int unified_k = 4;
    std::size_t source_x_bytes = 0, source_y = 0;
    int source_memory_type = 0;
    void const* source_host = nullptr;
    cuda_device_address_t source_device = 0;
    void* source_array = nullptr;
    std::size_t source_pitch = 0;
    std::size_t destination_x_bytes = 0, destination_y = 0;
    int destination_memory_type = 0;
    void* destination_host = nullptr;
    cuda_device_address_t destination_device = 0;
    void* destination_array = nullptr;
    std::size_t destination_pitch = 0;
    std::size_t width_bytes = 0, height = 0;
};

/** One launch attribute, @c CUlaunchAttribute: its ID, then the driver's 64-byte value union. */
struct cuda_launch_attribute_t {
    int id = 0;
    alignas(8) int value[16] = {};
};

/** One launch's geometry, @c CUlaunchConfig, and the attributes it holds. */
struct cuda_launch_config_t {
    unsigned grid_x = 1, grid_y = 1, grid_z = 1;
    unsigned block_x = 1, block_y = 1, block_z = 1;
    unsigned shared_bytes = 0;
    cuda_stream_handle_t stream = nullptr;
    cuda_launch_attribute_t* attributes = nullptr;
    unsigned attributes_count = 0;
};

/** The flags UStore passes, @c CU_STREAM_NON_BLOCKING, @c CU_EVENT_BLOCKING_SYNC and
 *  @c CU_EVENT_DISABLE_TIMING, and the @c CUpointer_attribute values it reads. */
inline constexpr unsigned cuda_stream_non_blocking_k = 1;
inline constexpr unsigned cuda_event_blocking_sync_k = 1;
inline constexpr unsigned cuda_event_disable_timing_k = 2;
inline constexpr int cuda_pointer_memory_type_k = 2;
inline constexpr int cuda_pointer_is_managed_k = 8;
inline constexpr int cuda_pointer_device_ordinal_k = 9;
inline constexpr unsigned cuda_memory_type_device_k = 2;

/** The @c CU_MEM_ATTACH_GLOBAL flag of managed allocations, which any stream on any device reaches. */
inline constexpr unsigned cuda_attach_global_k = 1;

/** The @c CU_FUNC_ATTRIBUTE_MAX_DYNAMIC_SHARED_SIZE_BYTES of a kernel, the dynamic shared memory
 *  its launches take. */
inline constexpr int cuda_function_dynamic_shared_bytes_k = 8;

#pragma endregion Driver ABI

#pragma region Shared VRAM Driver

/** What the driver calls in stream order once the work queued before it finished, with that work's
 *  status and the pointer given beside it; it must make no driver call. */
using cuda_stream_callback_t = void (*)(cuda_stream_handle_t, cuda_result_t, void*);

/**
 *  @brief The driver entry points every engine calls, resolved from @c libcuda once per process.
 *
 *  Every entry is null when the driver is absent or lacks any of them, which leaves NVIDIA with no
 *  devices; each spells the prototype of the exported symbol it is resolved by, the @c _v2 one
 *  where @c <cuda.h> maps the name onto it. An engine's optional entries resolve apart from these,
 *  so a driver lacking one keeps this table whole.
 */
struct cuda_api_t {
    cuda_result_t (*init)(unsigned) = nullptr;
    cuda_result_t (*get_device_count)(int*) = nullptr;
    cuda_result_t (*get_device)(int*, int) = nullptr;
    cuda_result_t (*get_device_attribute)(int*, cuda_device_attribute_t, int) = nullptr;
    cuda_result_t (*get_device_name)(char*, int, int) = nullptr;
    cuda_result_t (*get_pci_bus_id)(char*, int, int) = nullptr;
    cuda_result_t (*get_device_memory)(std::size_t*, int) = nullptr;
    cuda_result_t (*can_access_peer)(int*, int, int) = nullptr;
    cuda_result_t (*get_primary_context_state)(int, unsigned*, int*) = nullptr;
    cuda_result_t (*retain_primary_context)(cuda_context_handle_t*, int) = nullptr;
    cuda_result_t (*release_primary_context)(int) = nullptr;
    cuda_result_t (*get_current_context)(cuda_context_handle_t*) = nullptr;
    cuda_result_t (*set_current_context)(cuda_context_handle_t) = nullptr;
    cuda_result_t (*pointer_attribute)(void*, int, cuda_device_address_t) = nullptr;
    cuda_result_t (*allocate_async)(cuda_device_address_t*, std::size_t, cuda_stream_handle_t) = nullptr;
    cuda_result_t (*free_async)(cuda_device_address_t, cuda_stream_handle_t) = nullptr;
    cuda_result_t (*allocate_managed)(cuda_device_address_t*, std::size_t, unsigned) = nullptr;
    cuda_result_t (*allocate)(cuda_device_address_t*, std::size_t) = nullptr;
    cuda_result_t (*memory_advise)(cuda_device_address_t, std::size_t, cuda_memory_advice_t,
                                   cuda_memory_location_t) = nullptr;
    cuda_result_t (*free)(cuda_device_address_t) = nullptr;
    cuda_result_t (*allocate_host)(void**, std::size_t, unsigned) = nullptr;
    cuda_result_t (*free_host)(void*) = nullptr;
    cuda_result_t (*register_host)(void const*, std::size_t, unsigned) = nullptr;
    cuda_result_t (*unregister_host)(void const*) = nullptr;
    cuda_result_t (*copy)(cuda_device_address_t, cuda_device_address_t, std::size_t) = nullptr;
    cuda_result_t (*copy_async)(cuda_device_address_t, cuda_device_address_t, std::size_t,
                                cuda_stream_handle_t) = nullptr;
    cuda_result_t (*copy_2d_async)(cuda_copy_2d_t const*, cuda_stream_handle_t) = nullptr;
    cuda_result_t (*fill)(cuda_device_address_t, unsigned char, std::size_t) = nullptr;
    cuda_result_t (*fill_async)(cuda_device_address_t, unsigned char, std::size_t, cuda_stream_handle_t) = nullptr;
    cuda_result_t (*fill_words_async)(cuda_device_address_t, unsigned, std::size_t, cuda_stream_handle_t) = nullptr;
    cuda_result_t (*stream_create)(cuda_stream_handle_t*, unsigned) = nullptr;
    cuda_result_t (*stream_destroy)(cuda_stream_handle_t) = nullptr;
    cuda_result_t (*stream_synchronize)(cuda_stream_handle_t) = nullptr;
    cuda_result_t (*stream_query)(cuda_stream_handle_t) = nullptr;
    cuda_result_t (*stream_get_context)(cuda_stream_handle_t, cuda_context_handle_t*) = nullptr;
    cuda_result_t (*stream_wait_event)(cuda_stream_handle_t, cuda_event_handle_t, unsigned) = nullptr;
    cuda_result_t (*stream_add_callback)(cuda_stream_handle_t, cuda_stream_callback_t, void*, unsigned) = nullptr;
    cuda_result_t (*event_create)(cuda_event_handle_t*, unsigned) = nullptr;
    cuda_result_t (*event_record)(cuda_event_handle_t, cuda_stream_handle_t) = nullptr;
    cuda_result_t (*event_query)(cuda_event_handle_t) = nullptr;
    cuda_result_t (*event_synchronize)(cuda_event_handle_t) = nullptr;
    cuda_result_t (*event_destroy)(cuda_event_handle_t) = nullptr;
    cuda_result_t (*module_load_data)(cuda_module_handle_t*, void const*) = nullptr;
    cuda_result_t (*module_unload)(cuda_module_handle_t) = nullptr;
    cuda_result_t (*module_get_function)(cuda_function_handle_t*, cuda_module_handle_t,
                                         char const*) = nullptr; // vendor-boundary
    cuda_result_t (*function_get_attribute)(int*, int, cuda_function_handle_t) = nullptr;
    cuda_result_t (*function_set_attribute)(cuda_function_handle_t, int, int) = nullptr;
    cuda_result_t (*launch_kernel)(cuda_launch_config_t const*, cuda_function_handle_t, void**, void**) = nullptr;

    /** Each device's primary context by ordinal, null until @ref retain_device opens it, then kept
     *  as long as the driver is; read through @ref cuda_primary_context. */
    cuda_context_handle_t primary_contexts[gpu_devices_capacity_k] = {};

    /** The memory domain nearest each listed device, where its pinned host bytes go, or
     *  @c no_memory_domain_k where none is known. */
    fu_memory_domain_id_t memory_domains[gpu_devices_capacity_k] = {};

    /** Whether the driver loaded and initialized with every entry resolved. */
    explicit operator bool() const noexcept { return launch_kernel != nullptr; }

    /** Opens device @p ordinal to this process by retaining its primary context the first time any
     *  executor or class probe names it, so a process holds memory only on the devices it uses. */
    cuda_result_t retain_device(int ordinal) noexcept {
        if (!*this) return cuda_error_not_initialized_k;
        if (ordinal < 0 || static_cast<std::size_t>(ordinal) >= gpu_devices_capacity_k)
            return cuda_error_invalid_device_k;
        fu::standard_atomic_ref<cuda_context_handle_t> const primary(primary_contexts[ordinal]);
        if (primary.load(std::memory_order_acquire)) return cuda_success_k;
        int device = 0;
        cuda_context_handle_t retained = nullptr;
        if (cuda_result_t const named = get_device(&device, ordinal); named != cuda_success_k) return named;
        if (cuda_result_t const opened = retain_primary_context(&retained, device); opened != cuda_success_k)
            return opened;
        // A racing first call stored the same context, so the later retain goes back.
        if (primary.exchange(retained, std::memory_order_acq_rel)) release_primary_context(device);
        return cuda_success_k;
    }

    /** Opens the driver, resolves every entry and initializes it, or answers the empty table. The
     *  library stays open for the life of the process, as the table points into it. */
    static cuda_api_t load() noexcept {
        // Each system names the driver its own way, and opening another's name merely fails.
        shared_library_t library;
        for (char const* name : {"libcuda.so.1", "nvcuda.dll"}) // vendor-boundary
            if ((library = shared_library_t::open(name))) break;
        if (!library) return {};
        cuda_api_t api;
        bool const resolved = //
            library.resolve("cuInit", api.init) && library.resolve("cuDeviceGetCount", api.get_device_count) &&
            library.resolve("cuDeviceGet", api.get_device) &&
            library.resolve("cuDeviceGetAttribute", api.get_device_attribute) &&
            library.resolve("cuDeviceGetName", api.get_device_name) &&
            library.resolve("cuDeviceGetPCIBusId", api.get_pci_bus_id) &&
            library.resolve("cuDeviceTotalMem_v2", api.get_device_memory) &&
            library.resolve("cuDeviceCanAccessPeer", api.can_access_peer) &&
            library.resolve("cuDevicePrimaryCtxGetState", api.get_primary_context_state) &&
            library.resolve("cuDevicePrimaryCtxRetain", api.retain_primary_context) &&
            library.resolve("cuDevicePrimaryCtxRelease_v2", api.release_primary_context) &&
            library.resolve("cuCtxGetCurrent", api.get_current_context) &&
            library.resolve("cuCtxSetCurrent", api.set_current_context) &&
            library.resolve("cuPointerGetAttribute", api.pointer_attribute) &&
            library.resolve("cuMemAllocAsync", api.allocate_async) &&
            library.resolve("cuMemFreeAsync", api.free_async) &&
            library.resolve("cuMemAllocManaged", api.allocate_managed) &&
            library.resolve("cuMemAlloc_v2", api.allocate) && library.resolve("cuMemAdvise_v2", api.memory_advise) &&
            library.resolve("cuMemFree_v2", api.free) && library.resolve("cuMemHostAlloc", api.allocate_host) &&
            library.resolve("cuMemFreeHost", api.free_host) &&
            library.resolve("cuMemHostRegister_v2", api.register_host) &&
            library.resolve("cuMemHostUnregister", api.unregister_host) && library.resolve("cuMemcpy", api.copy) &&
            library.resolve("cuMemcpyAsync", api.copy_async) &&
            library.resolve("cuMemcpy2DAsync_v2", api.copy_2d_async) && library.resolve("cuMemsetD8_v2", api.fill) &&
            library.resolve("cuMemsetD8Async", api.fill_async) &&
            library.resolve("cuMemsetD32Async", api.fill_words_async) &&
            library.resolve("cuStreamCreate", api.stream_create) &&
            library.resolve("cuStreamDestroy_v2", api.stream_destroy) &&
            library.resolve("cuStreamSynchronize", api.stream_synchronize) &&
            library.resolve("cuStreamQuery", api.stream_query) &&
            library.resolve("cuStreamGetCtx", api.stream_get_context) &&
            library.resolve("cuStreamWaitEvent", api.stream_wait_event) &&
            library.resolve("cuStreamAddCallback", api.stream_add_callback) &&
            library.resolve("cuEventCreate", api.event_create) && library.resolve("cuEventRecord", api.event_record) &&
            library.resolve("cuEventQuery", api.event_query) &&
            library.resolve("cuEventSynchronize", api.event_synchronize) &&
            library.resolve("cuEventDestroy_v2", api.event_destroy) &&
            library.resolve("cuModuleLoadData", api.module_load_data) &&
            library.resolve("cuModuleUnload", api.module_unload) &&
            library.resolve("cuModuleGetFunction", api.module_get_function) &&
            library.resolve("cuFuncGetAttribute", api.function_get_attribute) &&
            library.resolve("cuFuncSetAttribute", api.function_set_attribute) &&
            library.resolve("cuLaunchKernelEx", api.launch_kernel);
        // A driver without a usable GPU fails its initialization, which lists no devices either.
        if (!resolved || api.init(0) != cuda_success_k) return {};
        int devices_count = 0;
        if (api.get_device_count(&devices_count) != cuda_success_k) return {};
        for (int ordinal = 0; ordinal != devices_count && static_cast<std::size_t>(ordinal) != gpu_devices_capacity_k;
             ++ordinal) {
            int device = 0;
            api.memory_domains[ordinal] = no_memory_domain_k;
            if (api.get_device(&device, ordinal) != cuda_success_k) continue;
            // A bus that names no memory domain leaves the device's pinned bytes on the heap.
            char bus_id[32] = {};
            [[maybe_unused]] cuda_result_t const named = api.get_pci_bus_id(bus_id, sizeof(bus_id), device);
            api.memory_domains[ordinal] = memory_domain_of_pci(bus_id);
        }
        return api;
    }
};

/** The primary context of device @p ordinal, or null where @ref cuda_api_t::retain_device never
 *  opened it. */
inline cuda_context_handle_t cuda_primary_context(cuda_api_t const& api, std::size_t ordinal) noexcept {
    if (ordinal >= gpu_devices_capacity_k) return nullptr;
    return fu::standard_atomic_ref<cuda_context_handle_t const>(api.primary_contexts[ordinal])
        .load(std::memory_order_acquire);
}

/** Makes the primary context of device @p ordinal, which @ref cuda_api_t::retain_device opened,
 *  current on the calling thread: the driver twin of selecting a device, which every stream,
 *  allocation and launch after it runs on. Every entry asks again, as a caller may have switched
 *  to another device since. */
inline cuda_result_t cuda_set_device(cuda_api_t const& api, int ordinal) noexcept {
    if (!api) return cuda_error_not_initialized_k;
    cuda_context_handle_t const primary = ordinal < 0 ? nullptr
                                                      : cuda_primary_context(api, static_cast<std::size_t>(ordinal));
    if (!primary) return cuda_error_invalid_device_k;
    return api.set_current_context(primary);
}

/** The context the calling thread had current, none included, which is current again once this
 *  dies, so a call may select its own devices without moving its caller off theirs. */
class cuda_caller_context_t {
  public:
    explicit cuda_caller_context_t(cuda_api_t const& api) noexcept
        : api_(api && api.get_current_context(&context_) == cuda_success_k ? &api : nullptr) {}
    cuda_caller_context_t(cuda_caller_context_t const&) = delete;
    cuda_caller_context_t& operator=(cuda_caller_context_t const&) = delete;
    ~cuda_caller_context_t() noexcept {
        if (api_) api_->set_current_context(context_);
    }

  private:
    cuda_context_handle_t context_ = nullptr;
    cuda_api_t const* api_;
};

/** One device's ordering identity: the name of a stream somebody else keeps alive, or of the
 *  device's null legacy stream. Copyable, as it owns nothing. */
struct cuda_stream_t {

    /**
     *  @brief Checks that @p handle, a caller's stream, may be adopted as the stream of device
     *      @p ordinal, without taking the stream or opening a device the caller left closed.
     *
     *  @par Statuses:
     *  - @c device_k There is no driver, or the device could not be opened.
     *  - @c invalid_argument_k The @p handle is null or a default stream.
     *  - @c config_mismatch_k The driver knows no such stream, or it sits off the primary context
     *    of @p ordinal.
     */
    static status_t adoptable(cuda_api_t& api, std::size_t ordinal, void* handle) noexcept {
        if (!api) return {status_code_t::device_k, "No CUDA driver"};
        auto const stream = static_cast<cuda_stream_handle_t>(handle);
        if (!stream || stream == cuda_stream_legacy_handle_k || stream == cuda_stream_per_thread_handle_k)
            return {status_code_t::invalid_argument_k, "A default stream cannot be adopted"};
        cuda_context_handle_t context = nullptr;
        if (api.stream_get_context(stream, &context) != cuda_success_k)
            return {status_code_t::config_mismatch_k, "The driver knows no such stream"};
        int device = 0, open = 0;
        unsigned flags = 0;
        if (ordinal >= gpu_devices_capacity_k || api.get_device(&device, static_cast<int>(ordinal)) != cuda_success_k ||
            api.get_primary_context_state(device, &flags, &open) != cuda_success_k ||
            (open && api.retain_device(static_cast<int>(ordinal)) != cuda_success_k))
            return {status_code_t::device_k, "Device selection failed"};
        // A closed primary context holds no stream
        if (!open || context != cuda_primary_context(api, ordinal))
            return {status_code_t::config_mismatch_k, "A stream sits off its device's primary context"};
        return {};
    }

    cuda_stream_t() noexcept = default;
    explicit cuda_stream_t(cuda_api_t const& api, cuda_stream_handle_t handle) noexcept : api_(&api), handle_(handle) {}

    /** The driver table every call on this stream goes through. */
    cuda_api_t const& api() const noexcept { return *api_; }

    operator cuda_stream_handle_t() const noexcept { return handle_; }

  private:
    cuda_api_t const* api_ = nullptr;
    cuda_stream_handle_t handle_ = nullptr;
};

/** A non-blocking stream an executor opened, destroyed when it dies, after its record drained it;
 *  move-only, so that happens once. */
struct cuda_opened_stream_t {

    /**
     *  @brief Opens a non-blocking stream in the current context.
     *
     *  @par Statuses:
     *  - @c device_k The driver refused the stream.
     */
    static expected<cuda_opened_stream_t> open(cuda_api_t const& api) noexcept {
        cuda_stream_handle_t handle = nullptr;
        if (!api || api.stream_create(&handle, cuda_stream_non_blocking_k) != cuda_success_k)
            return {{}, {status_code_t::device_k, "Driver refused a stream"}};
        cuda_opened_stream_t opened;
        opened.stream_ = cuda_stream_t {api, handle};
        return {std::move(opened), status_code_t::success_k};
    }

    cuda_opened_stream_t() noexcept = default;
    cuda_opened_stream_t(cuda_opened_stream_t&& other) noexcept : stream_(std::exchange(other.stream_, {})) {}
    cuda_opened_stream_t(cuda_opened_stream_t const&) = delete;
    cuda_opened_stream_t& operator=(cuda_opened_stream_t const&) = delete;
    ~cuda_opened_stream_t() noexcept {
        if (stream_) stream_.api().stream_destroy(stream_);
    }

    /** The name work is queued by, good while this owner lives. */
    explicit operator cuda_stream_t() const noexcept { return stream_; }

  private:
    cuda_stream_t stream_;
};

/** Owned event, born in the current context, marking a point on a stream that the host polls or
 *  awaits. It blocks on sync, so a drain sleeps instead of spinning a core, and destroying it
 *  never waits for the work it marked. */
struct cuda_event_t {

    /** An empty event, which records nothing. */
    cuda_event_t() noexcept = default;

    explicit cuda_event_t(cuda_api_t const& api) noexcept : api_(&api) {
        if (api) api.event_create(&handle_, cuda_event_blocking_sync_k | cuda_event_disable_timing_k);
    }
    cuda_event_t(cuda_event_t&& other) noexcept : api_(other.api_), handle_(std::exchange(other.handle_, nullptr)) {}
    cuda_event_t& operator=(cuda_event_t&& other) noexcept {
        std::swap(api_, other.api_), std::swap(handle_, other.handle_);
        return *this;
    }
    cuda_event_t(cuda_event_t const&) = delete;
    cuda_event_t& operator=(cuda_event_t const&) = delete;
    ~cuda_event_t() noexcept {
        if (handle_) api_->event_destroy(handle_);
    }

    operator cuda_event_handle_t() const noexcept { return handle_; }

    /**
     *  @brief Marks everything queued on @p stream so far, which @ref finished and @ref wait
     *      then await in order.
     *
     *  @par Statuses:
     *  - @c device_k The event was never created.
     */
    status_t record(cuda_stream_handle_t stream) noexcept {
        if (!handle_ || api_->event_record(handle_, stream) != cuda_success_k)
            return {status_code_t::device_k, "The event recorded nothing"};
        return {};
    }

    /**
     *  @brief Polls the recorded work without blocking; nothing recorded has nothing to run.
     *
     *  @par Statuses:
     *  - @c deferred_k The recorded work still runs.
     *  - @c device_k The event was never created.
     */
    status_t finished() const noexcept {
        if (!handle_) return {status_code_t::device_k, "The event was never created"};
        cuda_result_t const queried = api_->event_query(handle_);
        if (queried == cuda_error_not_ready_k) return {status_code_t::deferred_k};
        if (queried != cuda_success_k) return {status_code_t::device_k, "The device failed the recorded work"};
        return {};
    }

    /**
     *  @brief Sleeps until the recorded work finishes and answers whether the device finished it.
     *
     *  @par Statuses:
     *  - @c device_k The event was never created.
     */
    status_t wait() noexcept {
        if (!handle_ || api_->event_synchronize(handle_) != cuda_success_k)
            return {status_code_t::device_k, "The device failed the recorded work"};
        return {};
    }

  private:
    cuda_api_t const* api_ = nullptr;
    cuda_event_handle_t handle_ = nullptr;
};

/** One fatbin loaded into one GPU's primary context and unloaded with this owner, both keeping
 *  the caller's current context; kernels are found by name. */
struct cuda_module_t {
    using function_t = cuda_function_handle_t;

    cuda_module_t() noexcept = default;
    cuda_module_t(cuda_module_t&& other) noexcept
        : api_(other.api_), handle_(std::exchange(other.handle_, nullptr)), device_(other.device_) {}
    cuda_module_t& operator=(cuda_module_t&& other) noexcept {
        std::swap(api_, other.api_), std::swap(handle_, other.handle_), std::swap(device_, other.device_);
        return *this;
    }
    cuda_module_t(cuda_module_t const&) = delete;
    cuda_module_t& operator=(cuda_module_t const&) = delete;
    ~cuda_module_t() noexcept {
        if (!handle_) return;
        cuda_caller_context_t const caller {*api_};
        if (cuda_set_device(*api_, device_) == cuda_success_k) api_->module_unload(handle_);
    }

    /**
     *  @brief Loads @p fatbin onto device @p device through @p api, binding it first, since
     *      a module loads into the current context; the driver picks the cubin matching the
     *      device, or JIT-compiles its PTX.
     *
     *  @par Statuses:
     *  - @c device_k The @p fatbin is empty, or the driver refused it.
     */
    static expected<cuda_module_t> load(cuda_api_t const& api, int device, bytes_view_t fatbin) noexcept {
        cuda_module_t module;
        module.api_ = &api;
        module.device_ = device;
        cuda_caller_context_t const caller {api};
        if (fatbin.empty() || cuda_set_device(api, device) != cuda_success_k ||
            api.module_load_data(&module.handle_, fatbin.data()) != cuda_success_k)
            return {{}, {status_code_t::device_k, "The driver refused a fatbin"}};
        return {std::move(module), status_code_t::success_k};
    }

    /** The driver table the fatbin was loaded through, which launches of its kernels go through. */
    cuda_api_t const& api() const noexcept { return *api_; }

    /** The kernel exported as @p name, or null when the fatbin has none. */
    function_t function(char const* name) const noexcept { // vendor-boundary
        function_t function = nullptr;
        return handle_ && api_->module_get_function(&function, handle_, name) == cuda_success_k ? function : nullptr;
    }

  private:
    cuda_api_t const* api_ = nullptr;
    cuda_module_handle_t handle_ = nullptr;
    int device_ = 0;
};

#pragma endregion Shared VRAM Driver

/** The ordinal of the NVIDIA device whose memory holds @p pointer, or -1 for host memory, pinned,
 *  managed or neither, which unified addressing tells apart through the driver. */
inline int cuda_device_of(cuda_api_t const& api, void const* pointer) noexcept {
    unsigned memory_type = 0;
    int managed = 0, ordinal = -1;
    cuda_device_address_t const address = static_cast<cuda_device_address_t>(reinterpret_cast<std::uintptr_t>(pointer));
    if (!api || !pointer ||
        api.pointer_attribute(&memory_type, cuda_pointer_memory_type_k, address) != cuda_success_k ||
        memory_type != cuda_memory_type_device_k ||
        api.pointer_attribute(&managed, cuda_pointer_is_managed_k, address) != cuda_success_k || managed ||
        api.pointer_attribute(&ordinal, cuda_pointer_device_ordinal_k, address) != cuda_success_k)
        return -1;
    return ordinal;
}

/** Pins @p bytes of host memory at @p pointer through @p api, answering whether the driver did. */
inline bool pin_host(cuda_api_t const& api, void* pointer, std::size_t bytes) noexcept {
    return api.register_host(pointer, bytes, 0) == cuda_success_k;
}

/** Unpins the host memory at @p pointer, which @c pin_host pinned, answering whether the driver
 *  did, as pages it kept must stay allocated. */
inline bool unpin_host(cuda_api_t const& api, void* pointer) noexcept {
    return api.unregister_host(pointer) == cuda_success_k;
}

inline void* allocate_memory(cuda_api_t const& api, int device, driver_memory_t memory, std::size_t bytes) noexcept {
    cuda_caller_context_t const caller {api};
    if (cuda_set_device(api, device) != cuda_success_k) return nullptr;
    cuda_device_address_t address = 0;
    void* pinned = nullptr;
    switch (memory) {
    case driver_memory_t::device_k:
        return api.allocate(&address, bytes) == cuda_success_k ? reinterpret_cast<void*>(address) : nullptr;
    case driver_memory_t::pinned_k: return api.allocate_host(&pinned, bytes, 0) == cuda_success_k ? pinned : nullptr;
    case driver_memory_t::unified_k:
        return api.allocate_managed(&address, bytes, cuda_attach_global_k) == cuda_success_k
                   ? reinterpret_cast<void*>(address)
                   : nullptr;
    }
    return nullptr;
}

inline bool free_memory(cuda_api_t const& api, int device, driver_memory_t memory, void* pointer) noexcept {
    cuda_caller_context_t const caller {api};
    if (cuda_set_device(api, device) != cuda_success_k) return false;
    if (memory == driver_memory_t::pinned_k) return api.free_host(pointer) == cuda_success_k;
    return api.free(reinterpret_cast<cuda_device_address_t>(pointer)) == cuda_success_k;
}

/** Writes every NVIDIA device @p api reaches into @p into, in CUDA ordinal order, as the driver
 *  reports it, and answers how many it wrote; none without a driver. */
inline std::size_t list_nvidia_gpu_devices(cuda_api_t const& api, std::span<gpu_device_t> into) noexcept {
    std::size_t count = 0;
    int devices_count = 0;
    if (!api || api.get_device_count(&devices_count) != cuda_success_k) return count;
    for (int ordinal = 0; ordinal != devices_count && count != into.size(); ++ordinal) {
        int handle = 0, major = 0, minor = 0, compute_units = 0, shared_memory_per_block = 0;
        std::size_t memory_bytes = 0;
        if (api.get_device(&handle, ordinal) != cuda_success_k ||
            api.get_device_attribute(&major, cuda_attribute_compute_capability_major_k, handle) != cuda_success_k ||
            api.get_device_attribute(&minor, cuda_attribute_compute_capability_minor_k, handle) != cuda_success_k ||
            api.get_device_attribute(&compute_units, cuda_attribute_multiprocessor_count_k, handle) != cuda_success_k ||
            api.get_device_attribute(&shared_memory_per_block, cuda_attribute_shared_memory_per_block_optin_k,
                                     handle) != cuda_success_k ||
            api.get_device_memory(&memory_bytes, handle) != cuda_success_k)
            continue;
        gpu_device_t& device = into[count++];
        device = {gpu_vendor_t::nvidia_k,
                  static_cast<std::uint32_t>(ordinal),
                  static_cast<std::uint32_t>(major),
                  static_cast<std::uint32_t>(minor),
                  static_cast<std::uint32_t>(compute_units),
                  static_cast<std::uint32_t>(shared_memory_per_block),
                  static_cast<std::uint64_t>(memory_bytes)};
        api.get_device_name(device.name, static_cast<int>(sizeof(device.name)), handle);
    }
    return count;
}

template <typename module_type_>
struct kernel_table;

/** The kernels a stream launches: the table of its device and the executor's class, which the GPU
 *  runtime keeps, or null when none loaded. */
using cuda_kernels_t = kernel_table<cuda_module_t> const*;

/** UStore's memory on one NVIDIA stream: the pinned bounce host verbs write into, the unified
 *  chunks a device match lays its engine state out in, the chunks it lays its pages out in, and
 *  the most each arena's chunks may span. */
struct cuda_scratch_t {

    /** The kernels the stream's device launches. */
    using function_t = cuda_function_handle_t;

    pinned_bounce<cuda_api_t> bounce;
    cuda_unified_arena_t unified {cuda_unified_allocator<> {}};
    cuda_driver_arena_t chunks {cuda_driver_allocator<> {}};

    /** Bytes one arena's chunks may span together, which the executor's arenas take too. */
    std::size_t limit = (std::numeric_limits<std::size_t>::max)();

    /** Opens on @p stream: its bounce on the device's memory domain, its kernels from the table
     *  @p kernels_of answers for the vendor's module and the stream's ordinal, and a ceiling of
     *  @p scratch_limit bytes, zero for none. */
    template <typename stream_type_, typename kernels_of_type_>
    status_t open(stream_type_& stream, kernels_of_type_& kernels_of, std::size_t& scratch_limit) noexcept {
        cuda_api_t const& api = stream.handle.api();
        bounce = pinned_bounce<cuda_api_t> {api, api.memory_domains[stream.ordinal]};
        stream.kernels = kernels_of(std::type_identity<cuda_module_t> {}, static_cast<int>(stream.ordinal));
        if (scratch_limit) limit = scratch_limit;
        int const device = static_cast<int>(stream.ordinal);
        unified = cuda_unified_arena_t {{api, device}, limit};
        chunks = cuda_driver_arena_t {{api, device}, limit};
        return {};
    }

    /** Frees the memory once @p stream drained, whose device is current. */
    template <typename stream_type_>
    void release([[maybe_unused]] stream_type_& stream) noexcept {
        bounce = {}, unified.reset(), chunks.reset();
    }

    /** Gives up the memory of a device that failed, as it may still write what nothing may free. */
    void abandon() noexcept { bounce.abandon(), unified.abandon(), chunks.abandon(); }
};

#pragma region Shared VRAM Executor

/**
 *  @brief The streams a call queues on, one per entry of the devices it was spawned over, in the
 *      caller's order, each with the event its waits sleep on, its kernels and the engine's memory.
 *
 *  Work is queued, never waited on, so one host thread drives every device. Each stream record is
 *  built in place on the heap and never moves, so the memory may point at its stream owner; it
 *  dies draining its stream, then releasing its memory with its device bound, then closing its
 *  event and its stream.
 */
struct cuda_executor_t {

    /** The engine's memory on one stream. */
    using scratch_t = cuda_scratch_t;

    /** One call's hold on the executor: the word it set, which it clears when it dies. Move-only,
     *  so exactly one owner releases the hold. */
    class claim_t {
      public:
        claim_t() noexcept = default;
        explicit claim_t(u32_t& held_word) noexcept : held_word_(&held_word) {}
        claim_t(claim_t&& other) noexcept : held_word_(std::exchange(other.held_word_, nullptr)) {}
        claim_t& operator=(claim_t&& other) noexcept {
            std::swap(held_word_, other.held_word_);
            return *this;
        }
        claim_t(claim_t const&) = delete;
        claim_t& operator=(claim_t const&) = delete;
        ~claim_t() noexcept {
            if (held_word_) fu::standard_atomic_ref<u32_t>(*held_word_).store(0, std::memory_order_release);
        }

      private:
        u32_t* held_word_ = nullptr;
    };

    inline static constexpr gpu_vendor_t vendor_k = gpu_vendor_t::nvidia_k;

    /** One device's stream: what it queues on, the event its waits sleep on, the kernels it
     *  launches, and the engine's memory, declared last so it dies first. */
    struct stream_t {

        /** The CUDA ordinal of the device this stream queues on, as the GPU runtime lists it. */
        std::size_t ordinal = 0;

        /** The stream this executor opened, destroyed after everything queued on it; empty for a
         *  caller's. */
        cuda_opened_stream_t opened;

        /** What it queues on: the stream above, the caller's, or the device's null legacy
         *  stream. */
        cuda_stream_t handle;

        /** What @ref wait records and sleeps on, so a wait frees its core. */
        cuda_event_t event;

        /** The kernels this stream launches, as the engine resolves them when the record opens. */
        cuda_kernels_t kernels = {};

        /** The engine's memory, safe to reuse only in this stream's queue order, opened once this
         *  record sits in the executor. */
        scratch_t memory;

        /** Queues on @p owned of device @p device, which is current, as the event is born there. */
        stream_t(std::size_t device, cuda_opened_stream_t&& owned) noexcept
            : ordinal(device), opened(std::move(owned)), handle(opened), event(handle.api()) {}

        /** Queues on the caller's @p named or the device's legacy stream, neither of them owned. */
        stream_t(std::size_t device, cuda_stream_t named) noexcept
            : ordinal(device), handle(named), event(handle.api()) {}
        stream_t(stream_t const&) = delete;
        stream_t& operator=(stream_t const&) = delete;

        /** Drains the stream, the caller's included, then releases the memory in its order with the
         *  device bound, or gives it up when the drain fails, and drains those frees too, so a
         *  caller may destroy theirs; the event and an opened stream close after. The device's
         *  legacy stream has nothing of this record's own to drain. */
        ~stream_t() noexcept {
            if (status_t const ready = handle ? wait() : bind(); ready.failed()) memory.abandon();
            else {
                memory.release(*this);
                if (handle) handle.api().stream_synchronize(handle);
            }
        }

        /**
         *  @brief Makes this stream's device current on the calling thread.
         *
         *  @par Statuses:
         *  - @c device_k The device could not be made current.
         */
        status_t bind() const noexcept {
            if (cuda_set_device(handle.api(), static_cast<int>(ordinal)) != cuda_success_k)
                return {status_code_t::device_k, "Device selection failed"};
            return {};
        }

        /**
         *  @brief Waits for everything queued on this stream so far, recording the event with the
         *      device bound and sleeping on it.
         *
         *  @par Statuses:
         *  - @c device_k The device could not be bound, or it failed the work.
         */
        status_t wait() noexcept {
            if (status_t const bound = bind(); bound.failed()) return bound;
            if (status_t const recorded = event.record(handle); recorded.failed()) return recorded;
            return event.wait();
        }

        /**
         *  @brief Queues on this stream a wait for everything @p other queued so far, marking it
         *      with its device bound, so work here follows work there without the host waiting;
         *      the two may sit on different devices.
         *
         *  @par Statuses:
         *  - @c device_k A device could not be bound, or the driver refused the mark or the wait.
         */
        status_t follow(stream_t& other) noexcept {
            if (status_t const bound = other.bind(); bound.failed()) return bound;
            if (status_t const recorded = other.event.record(other.handle); recorded.failed()) return recorded;
            if (status_t const bound = bind(); bound.failed()) return bound;
            if (handle.api().stream_wait_event(handle, other.event, 0) != cuda_success_k)
                return {status_code_t::device_k, "The stream refused to wait on the mark"};
            return {};
        }

        /**
         *  @brief Queues an allocation of @p bytes in this stream's order, its device current,
         *      answering its address.
         *
         *  @par Statuses:
         *  - @c out_of_memory_k The device refused the allocation.
         */
        expected<std::uintptr_t> allocate_async(std::size_t bytes) noexcept {
            cuda_device_address_t address = 0;
            if (handle.api().allocate_async(&address, bytes, handle) != cuda_success_k)
                return {0, {status_code_t::out_of_memory_k, "The device refused an allocation"}};
            return {static_cast<std::uintptr_t>(address), status_code_t::success_k};
        }

        /** Queues freeing @p address, which @ref allocate_async answered, in this stream's
         *  order. */
        void free_async(std::uintptr_t address) noexcept { handle.api().free_async(address, handle); }

        /**
         *  @brief Queues a copy of @p bytes from @p source to @p target, either side the host's
         *      or a device's, as unified addressing tells apart; the device is current.
         *
         *  @par Statuses:
         *  - @c device_k The driver refused the copy.
         */
        status_t copy_async(std::uintptr_t target, std::uintptr_t source, std::size_t bytes) noexcept {
            if (handle.api().copy_async(target, source, bytes, handle) != cuda_success_k)
                return {status_code_t::device_k, "The driver refused a copy"};
            return {};
        }

        /** Queues a copy of @p source into device memory at @p target, as @ref copy_async does. */
        status_t upload_async(std::uintptr_t target, bytes_view_t source) noexcept {
            return copy_async(target, reinterpret_cast<std::uintptr_t>(source.data()), source.size());
        }

        /** Queues a copy of device memory at @p source into @p target, as @ref copy_async does. */
        status_t download_async(bytes_span_t target, std::uintptr_t source) noexcept {
            return copy_async(reinterpret_cast<std::uintptr_t>(target.data()), source, target.size());
        }

        /**
         *  @brief Queues setting @p bytes at @p target to @p value; the device is current.
         *
         *  @par Statuses:
         *  - @c device_k The driver refused the fill.
         */
        status_t fill_async(std::uintptr_t target, byte_t value, std::size_t bytes) noexcept {
            if (handle.api().fill_async(target, static_cast<unsigned char>(value), bytes, handle) != cuda_success_k)
                return {status_code_t::device_k, "The driver refused a fill"};
            return {};
        }
    };

    cuda_executor_t() noexcept = default;
    cuda_executor_t(cuda_executor_t&& other) noexcept { swap(other); }
    cuda_executor_t& operator=(cuda_executor_t&& other) noexcept { return swap(other), *this; }
    cuda_executor_t(cuda_executor_t const&) = delete;
    cuda_executor_t& operator=(cuda_executor_t const&) = delete;
    ~cuda_executor_t() noexcept {
        if (!streams_count_) return;
        cuda_caller_context_t const caller {streams_[0]->handle.api()};
        for (auto& opened : streams_) opened.reset();
    }

    /** Exchanges the stream records, none of which moves in memory; the hold stays, since a move
     *  with a call in flight is misuse. */
    void swap(cuda_executor_t& other) noexcept {
        std::swap(streams_, other.streams_);
        std::swap(streams_count_, other.streams_count_);
    }

    /**
     *  @brief Claims the executor for one call, answering the hold, which releases it when it dies.
     *
     *  @par Statuses:
     *  - @c contended_k Another call holds the executor.
     */
    expected<claim_t> claim() noexcept {
        if (fu::standard_atomic_ref<u32_t>(held_).exchange(1, std::memory_order_acquire))
            return {{}, {status_code_t::contended_k, "Another call holds the executor"}};
        return {claim_t {held_}, status_code_t::success_k};
    }

    /**
     *  @brief Spawns one non-blocking stream per entry of @p devices through @p api, or adopts
     *      @p streams, one per entry and on it.
     *
     *  Each stream's memory and kernels open with @p memory_arguments. An adopted stream stays the
     *  caller's: the executor waits for it when it dies, and the caller destroys it after.
     *
     *  @par Statuses:
     *  - @c invalid_argument_k No device is named, more than a listing holds, the @p streams count
     *    differs from theirs, or a stream is null or a default one.
     *  - @c config_mismatch_k A stream sits off its device's primary context.
     *  - @c device_k There is no driver, or a device refused its stream or its event.
     *  - @c out_of_memory_k A stream record or its memory could not be allocated.
     */
    template <typename... memory_arguments_>
    static expected<cuda_executor_t> spawn(cuda_api_t& api, std::span<int const> devices,
                                           std::span<void* const> streams,
                                           memory_arguments_&... memory_arguments) noexcept {
        if (!streams.empty() && streams.size() != devices.size())
            return {{}, {status_code_t::invalid_argument_k, "One stream per device"}};
        for (std::size_t index = 0; index != streams.size(); ++index)
            if (status_t const checked = cuda_stream_t::adoptable(api, static_cast<std::size_t>(devices[index]),
                                                                  streams[index]);
                checked.failed())
                return {{}, checked};
        return build(api, devices, streams, memory_arguments...);
    }

    /** Waits for everything queued on every stream - the fleet's completion - keeping the first
     *  failure while every stream drains. */
    status_t wait() noexcept {
        if (!streams_count_) return {};
        cuda_caller_context_t const caller {streams_[0]->handle.api()};
        status_t first;
        for (std::size_t index = 0; index != streams_count_; ++index)
            if (status_t const drained = streams_[index]->wait(); drained.failed() && first.succeeded())
                first = drained;
        return first;
    }

    /** The stream at @p index, in the order the devices were named. */
    stream_t& stream(std::size_t index) noexcept { return *streams_[index]; }
    stream_t const& stream(std::size_t index) const noexcept { return *streams_[index]; }

    /** Streams this executor drives, one per device. */
    std::size_t size() const noexcept { return streams_count_; }

    /** Builds one stream record per entry of @p devices, with that device current, over its entry
     *  of @p streams, null for the legacy one, or over a stream it opens when they are empty, and
     *  opens the record's memory and kernels in place. */
    template <typename... memory_arguments_>
    static expected<cuda_executor_t> build(cuda_api_t& api, std::span<int const> devices,
                                           std::span<void* const> streams,
                                           memory_arguments_&... memory_arguments) noexcept {
        if (devices.empty() || devices.size() > gpu_devices_capacity_k)
            return {{}, {status_code_t::invalid_argument_k, "An executor names one to a listing's devices"}};
        cuda_caller_context_t const caller {api};
        cuda_executor_t executor;
        for (std::size_t index = 0; index != devices.size(); ++index) {
            int const device = devices[index];
            if (api.retain_device(device) != cuda_success_k || cuda_set_device(api, device) != cuda_success_k)
                return {{}, {status_code_t::device_k, "Device selection failed"}};
            allocated_pointer<stream_t, st::default_allocator_t>& record = executor.streams_[executor.streams_count_];
            std::size_t const ordinal = static_cast<std::size_t>(device);
            if (streams.empty()) {
                auto [opened, open_status] = cuda_opened_stream_t::open(api);
                if (open_status.failed()) return {{}, open_status};
                record = allocate_unique<stream_t>(st::default_allocator_t {}, ordinal, std::move(opened));
            }
            else {
                cuda_stream_t const named {api, static_cast<cuda_stream_handle_t>(streams[index])};
                record = allocate_unique<stream_t>(st::default_allocator_t {}, ordinal, named);
            }
            if (!record) return {{}, {status_code_t::out_of_memory_k, "No room for a stream record"}};
            ++executor.streams_count_;
            if (!record->event) return {{}, {status_code_t::device_k, "Driver refused a stream event"}};
            if (status_t const opened_memory = record->memory.open(*record, memory_arguments...);
                opened_memory.failed())
                return {{}, opened_memory};
        }
        return {std::move(executor), status_code_t::success_k};
    }

  private:
    /** One record per named entry, in the caller's order, each on the heap so it never moves. */
    allocated_pointer<stream_t, st::default_allocator_t> streams_[gpu_devices_capacity_k];
    std::size_t streams_count_ = 0;

    /** One while a caller drives the streams, set and cleared through the class's atomic
     *  reference; never swapped. */
    u32_t held_ = 0;
};

#pragma endregion Shared VRAM Executor

/** The ordinal of the NVIDIA device holding @p pointer, or -1 for memory the host reads. */
inline int device_of(cuda_executor_t::stream_t const& stream, void const* pointer) noexcept {
    return cuda_device_of(stream.handle.api(), pointer);
}

/** Shared memory one block on @p stream's device holds once its kernel opts in, as the listing
 *  reports it; zero where the driver refuses the query. */
inline std::uint32_t shared_memory_per_block_bytes(cuda_executor_t::stream_t const& stream) noexcept {
    int handle = 0, bytes = 0;
    cuda_api_t const& api = stream.handle.api();
    if (api.get_device(&handle, static_cast<int>(stream.ordinal)) != cuda_success_k ||
        api.get_device_attribute(&bytes, cuda_attribute_shared_memory_per_block_optin_k, handle) != cuda_success_k)
        return 0;
    return static_cast<std::uint32_t>(bytes);
}

} // namespace unum::ustore::utilities
