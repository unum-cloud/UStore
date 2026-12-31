/**
 *  @file include/ustore/blobs/vram_nvidia_compaction.hpp
 *  @author Ash Vardanian
 *  @date November 1, 2026
 *  @brief The host face of the NVIDIA device compactor: what a database makes once at open over a
 *      CUDA executor and hands every merge the tree sends to the device, whose kernels
 *      @c vram_nvidia_compaction.cuh launches.
 */

#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint64_t`

#include <span>        // `std::span`
#include <type_traits> // `std::type_identity_t`
#include <utility>     // `std::exchange`, `std::move`, `std::swap`

#include <smashtable/basic_vector.hpp> // `st::vector`
#include <smashtable/shared.hpp>       // `st::status_t`

#include "ustore/blobs/nvme_compaction.hpp"        // `compaction_output`, `merge_pack_regions`
#include "ustore/utilities/folds.hpp"              // `a_fold`
#include "ustore/utilities/ram_buffers.hpp"        // `cuda_driver_arena_t`
#include "ustore/utilities/types.hpp"              // `expected`
#include "ustore/utilities/vram_nvidia_device.hpp" // `cuda_executor_t`

namespace unum::ustore::blobs {

/**
 *  @brief The device compactor a database's merges run on an NVIDIA device, made once at open over
 *      a CUDA executor the database owns.
 *
 *  Every merge queues on the executor's stream and carves its regions off device chunks the
 *  compactor owns, rewound per merge to the newest and largest, while the host buffers its copies
 *  leave from and land in are carved out of the executor's pinned bounce, rewound per merge, so a
 *  warm compactor allocates nothing. Run sections read by extent through its sections reader where
 *  one reaches the volumes, and upload from the runs' memory otherwise. Its kernels live in the
 *  library's bundles, launched through the driver from @c vram_nvidia_compaction.cuh.
 */
class cuda_compactor_t {
  public:

    /** Binds a compactor to @p executor, which outlives it, reading run sections
     *  through @p sections; refused with @c unsupported_k where the executor's device
     *  loaded no bundle of the library's kernels. */
    static expected<cuda_compactor_t> make(util::cuda_executor_t& executor,
                                           device_sections_reader_t sections = {}) noexcept;

    /** Holds nothing, as a moved-from compactor does. */
    cuda_compactor_t() noexcept = default;
    cuda_compactor_t(cuda_compactor_t&& other) noexcept
        : executor_(other.executor_), sections_(other.sections_), chunks_(std::move(other.chunks_)),
          chunk_bytes_(std::exchange(other.chunk_bytes_, 0)),
          device_allocations_(std::exchange(other.device_allocations_, 0)), reads_(std::move(other.reads_)) {}
    cuda_compactor_t& operator=(cuda_compactor_t&& other) noexcept {
        std::swap(executor_, other.executor_), std::swap(sections_, other.sections_);
        std::swap(chunks_, other.chunks_), std::swap(chunk_bytes_, other.chunk_bytes_);
        std::swap(device_allocations_, other.device_allocations_), std::swap(reads_, other.reads_);
        return *this;
    }
    cuda_compactor_t(cuda_compactor_t const&) = delete;
    cuda_compactor_t& operator=(cuda_compactor_t const&) = delete;
    ~cuda_compactor_t() noexcept;

    /**
     *  @brief Does what @c host_compactor_t::compact does with identical output, composing the
     *      chains of changes alone through @p device_fold and applying the rest on the host
     *      through @p fold.
     *
     *  The host applies every chain that reaches a write, a removal or the bottom
     *  level's empty base.
     *
     *  The @p extents of every run, @p upper ones first, say where its sections sit on its volume
     *  and which stamp an ingest gave it. With @c no_device_fold_t the host folds every chain
     *  through @p fold, and with no change to fold the folds and @p read_value go unused. A merge
     *  whose scratch would pass the executor's limit, or whose planned runs outgrow what the
     *  merge leaves free, refuses with @c out_of_memory_heap_k, so the tree merges on the host.
     */
    template <typename key_slot_type_, util::a_fold fold_type_, typename device_fold_type_, typename allocator_type_>
        requires a_compactable_key_slot<key_slot_type_>
    st::status_t compact(compaction_kind_t kind, std::span<sorted_run_index_view<key_slot_type_> const> upper,
                         std::span<sorted_run_index_view<key_slot_type_> const> lower,
                         std::span<sorted_run_extents_t const> extents, sorted_run_bounds_t const& bounds,
                         compaction_stamps_t const& stamps, fold_type_ const& fold,
                         device_fold_type_ const& device_fold,
                         std::type_identity_t<located_value_reader<key_slot_type_>> read_value,
                         compaction_output<key_slot_type_, allocator_type_>& output) noexcept;

    /**
     *  @brief Lists the versions of @p runs that survive their merge, in merged order, as the
     *      host's key unions and @c survives list them, ranked on the device by head and tape,
     *      where the survivors pack, so they alone come back.
     *  @param[in] kind Whether the upper LSM level overlaps, and whether removals drop.
     *  @param[in] runs The upper runs, oldest first, then the lower runs, ascending.
     *  @param[in] upper_runs How many of @p runs are upper ones.
     *  @param[in] stamps Which older versions survive and which versions drop.
     *  @param[out] survivors The surviving versions in merged order, replacing what it held.
     *  @return Success, or @c invalid_argument_k where the device loaded no kernels or a run
     *      outgrows what a version names, and @c out_of_memory_heap_k where the merge outgrows the
     *      scratch, both of which the host takes over.
     */
    st::status_t merge_strings(compaction_kind_t kind, std::span<strings_run_view const> runs, std::uint32_t upper_runs,
                               compaction_stamps_t const& stamps, st::vector<strings_version_t>& survivors) noexcept;

    /** Device allocations the compactor made, which stop once its scratch holds the largest
     *  merge it serves. */
    std::uint64_t device_allocations() const noexcept { return device_allocations_; }

  private:
    /** As @c compact, for a key slot the bundles export merge kernels for. */
    template <typename key_slot_type_, util::a_fold fold_type_, typename device_fold_type_, typename allocator_type_>
        requires a_compactable_key_slot<key_slot_type_>
    st::status_t compact_on_device_(compaction_kind_t kind,
                                    std::span<sorted_run_index_view<key_slot_type_> const> upper,
                                    std::span<sorted_run_index_view<key_slot_type_> const> lower,
                                    std::span<sorted_run_extents_t const> extents, sorted_run_bounds_t const& bounds,
                                    compaction_stamps_t const& stamps, fold_type_ const& fold,
                                    device_fold_type_ const& device_fold,
                                    std::type_identity_t<located_value_reader<key_slot_type_>> read_value,
                                    compaction_output<key_slot_type_, allocator_type_>& output) noexcept;

    /** Queues the pack of kernel @p name over @p regions in one launch chaining its scan across
     *  blocks, answering the device word the survivors' count lands in. */
    template <typename record_type_>
    st::expected<packed_counts_t> pack_(char const* name, merge_pack_regions<record_type_> const& regions) noexcept;

    cuda_compactor_t(util::cuda_executor_t& executor, device_sections_reader_t sections) noexcept
        : executor_(&executor), sections_(sections),
          chunks_(executor.stream(0).memory.chunks.upstream(), executor.stream(0).memory.limit) {}

    /** The stream every merge queues on, the executor's first. */
    util::cuda_executor_t::stream_t& stream_() const noexcept { return executor_->stream(0); }

    /**
     *  @brief Rewinds the device chunks once the stream drained, as a merge that failed leaves work
     *      queued on them, and makes room for @p bytes in the one it keeps.
     *
     *  The sections reader forgets the chunk it registered before that one is freed.
     *
     *  @return Success, or @c unknown_k where the device failed, whose chunks are given up, and
     *      @c out_of_memory_heap_k where @p bytes outgrow the scratch.
     */
    st::status_t rewind_(std::size_t bytes) noexcept;

    /** Carves @p count elements off the compactor's device chunks, counting the chunks it opens,
     *  null when it cannot. */
    template <typename element_type_>
    element_type_* carve_(std::size_t count) noexcept;

    /** The caller's executor, which every merge queues on and allocates through, valid until
     *  the compactor is destroyed. */
    util::cuda_executor_t* executor_ = nullptr;

    /** The NVMe class run sections read through, empty where every run uploads from its memory. */
    device_sections_reader_t sections_;

    /** The device chunks every merge carves its regions from, owned, rewound per merge to the
     *  newest and largest. */
    util::cuda_driver_arena_t chunks_ {util::cuda_driver_allocator<> {}};

    /** Bytes of the one chunk the last rewind kept, which @c sections_ may have registered; chunks
     *  spanning more hold others too. */
    std::size_t chunk_bytes_ = 0;

    /** Device allocations the chunks made. */
    std::uint64_t device_allocations_ = 0;

    /** The sections the merge reads through @c sections_. */
    st::vector<device_section_read_t> reads_;
};

} // namespace unum::ustore::blobs
