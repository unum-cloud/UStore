/**
 *  @file include/ustore/utilities/ram_device.hpp
 *  @author Ash Vardanian
 *  @date September 15, 2026
 *  @brief The host vocabulary of threads and topology, over ForkUnion's C ABI.
 *
 *  Engines, tools, tests and benchmarks dispatch through a ForkUnion pool, which @c spawn_pool
 *  fills in units that include ForkUnion's SDK and which runs on the calling thread while empty;
 *  besides it only the arenas of @c utilities/ram_buffers.hpp call @c fu_* directly.
 */
#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint8_t`, `std::uint32_t`

#include <forkunion/forkunion.h>
#include <forkunion/types.hpp> // `fu::status_t`

#include <smashtable/shared.hpp>

#include "ustore/utilities/types.hpp" // `st::status_t`, `st::expected`

/** Whether one call holds a word that every other call finds contended, global like the arena
 *  handle holding it. */
enum class claim_t : std::uint32_t {

    /** No call holds the word, so the next take wins it. */
    free_k,

    /** One call holds the word until it releases it. */
    held_k,

    /** Set by the close of an executor or an arena, after which no call takes the word again. */
    closed_k,
};

/** Where an executor computes, and so where the arenas it makes live, global like the arena handle
 *  holding it. */
enum class residency_t : std::uint8_t {

    /** Host threads over host pages, as every executor of the RAM, RocksDB, LevelDB and NVMe engines computes. */
    host_k,

    /** Host threads driving CUDA devices, as a VRAM executor computes, where no engine places a database yet. */
    vram_k,
};

namespace unum::ustore::utilities {

#pragma region Executor

/** Translates a ForkUnion failure into the status every UStore container reports. */
constexpr st::status_t status_from_(fu::status_t status) noexcept {
    using st::status_t;
    switch (status) {
    case fu::status_t::success_k: return status_t::success_k;
    case fu::status_t::bad_alloc_k: return status_t::out_of_memory_heap_k;
    case fu::status_t::capacity_exhausted_k: return status_t::capacity_exhausted_k;
    case fu::status_t::invalid_argument_k: return status_t::invalid_argument_k;
    case fu::status_t::thread_refused_k:
    case fu::status_t::unsupported_k:
    case fu::status_t::permission_denied_k: return status_t::operation_not_permitted_k;
    case fu::status_t::contended_k: return status_t::operation_would_block_k;
    default: return status_t::unknown_k;
    }
}

/** The memory domain naming none, where an allocation takes the plain heap. */
inline constexpr fu_memory_domain_id_t no_memory_domain_k = -1;

/** The memory domain nearest the PCI function at @p bus_id, or @c no_memory_domain_k where the
 *  topology names none. */
inline fu_memory_domain_id_t memory_domain_of_pci(char const* bus_id) noexcept {
    fu_memory_domain_id_t domain = no_memory_domain_k;
    return fu_memory_domain_id_of_pci(bus_id, &domain) == fu_success_k ? domain : no_memory_domain_k;
}

/** The memory domain an executor over drives nearest @p drives_domain spawns near: that one where
 *  @p topology holds several and the caller may run on a core of it, else @c no_memory_domain_k. */
template <typename topology_type_>
fu_memory_domain_id_t memory_domain_near_drives(topology_type_ const& topology,
                                                fu_memory_domain_id_t drives_domain) noexcept {
    // The harvest counts every online node but emits compute domains only for the allowed cores
    if (topology.memory_domains_count() <= 1 || drives_domain == no_memory_domain_k) return no_memory_domain_k;
    for (std::size_t compute_domain = 0; compute_domain != topology.compute_domains_count(); ++compute_domain)
        if (topology.memory_domain_near(compute_domain) == drives_domain && topology.cores_in(compute_domain))
            return drives_domain;
    return no_memory_domain_k;
}

/** The label the threads of every pool UStore spawns hold in the OS. */
inline constexpr char const pool_name_k[] = "ustore";

/**
 *  @brief Spawns @p threads threads of a @p threads_type_ pool over @p topology, the caller among
 *      them when inclusive, using only the ForkUnion capabilities in @p allowed.
 *  @param[in] topology The cores and memory domains the threads are pinned across.
 *  @param[in] threads How many threads the pool holds, the caller counted when inclusive.
 *  @param[in] exclusivity Whether the calling thread is one of the pool's threads.
 *  @param[in] allowed The ForkUnion capabilities the pool may use.
 *  @param[in] near_domain The memory domain whose local compute domains run the threads, or
 *      @c no_memory_domain_k for every one.
 */
template <typename threads_type_, typename topology_type_>
[[nodiscard]] st::expected<threads_type_> spawn_pool(topology_type_ const& topology, std::size_t threads,
                                                     fu::caller_exclusivity_t exclusivity,
                                                     fu_capabilities_t allowed = fu_capabilities_all_k,
                                                     fu_memory_domain_id_t near_domain = no_memory_domain_k) noexcept {
    threads_type_ pool;
    fu::status_t const spawned = near_domain == no_memory_domain_k
                                     ? pool.spawn(topology, threads, exclusivity, allowed, pool_name_k)
                                     : pool.spawn_near(topology, near_domain, threads, exclusivity, allowed,
                                                       pool_name_k);
    if (fu::failed(spawned)) return status_from_(spawned);
    return pool;
}

#pragma endregion Executor

} // namespace unum::ustore::utilities
