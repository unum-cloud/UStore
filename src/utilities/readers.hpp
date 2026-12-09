/**
 *  @file src/utilities/readers.hpp
 *  @author Ash Vardanian
 *  @date November 24, 2026
 *  @brief The count of a database's open snapshots and transactions, and the mark a collection drop
 *      holds on it so that no reader opens while the drop runs.
 */

#pragma once

#include <cstddef> // `std::size_t`

#include <utility> // `std::exchange`

#include "engine.hpp" // `cpu_class_t`, `atomic_ref_of`

namespace unum::ustore::utilities {

/** Holds @c open_readers of one database at the dropping mark for the life of the guard, when no
 *  reader is open, so no snapshot or transaction opens while a drop runs. */
template <cpu_class_t cpu_class_>
class dropping_guard {
    std::size_t* open_readers_ = nullptr;

  public:
    /** The high bit, which no count of readers reaches. */
    static constexpr std::size_t dropping_k = std::size_t {1} << (sizeof(std::size_t) * 8 - 1);

    /** Holds no mark, for a call that drops nothing. */
    dropping_guard() noexcept = default;

    explicit dropping_guard(std::size_t& open_readers) noexcept {
        std::size_t expected_open = 0;
        if (atomic_ref_of<cpu_class_, std::size_t> {open_readers}.compare_exchange_strong(
                expected_open, dropping_k, std::memory_order_acquire, std::memory_order_relaxed))
            open_readers_ = &open_readers;
    }
    dropping_guard(dropping_guard&& other) noexcept : open_readers_(std::exchange(other.open_readers_, nullptr)) {}
    dropping_guard(dropping_guard const&) = delete;
    dropping_guard& operator=(dropping_guard const&) = delete;
    dropping_guard& operator=(dropping_guard&&) = delete;

    /** Clears the mark, keeping the counts of readers that found it and are backing out. */
    ~dropping_guard() noexcept {
        if (open_readers_)
            atomic_ref_of<cpu_class_, std::size_t> {*open_readers_}.fetch_sub(dropping_k, std::memory_order_release);
    }

    /** Whether the guard holds the mark, so the drop may proceed. */
    explicit operator bool() const noexcept { return open_readers_ != nullptr; }
};

/** Counts a reader open on @p open_readers before its stamp is pinned, backing out and answering
 *  false while a collection drop holds the mark. */
template <cpu_class_t cpu_class_>
[[nodiscard]] bool open_reader(std::size_t& open_readers) noexcept {
    atomic_ref_of<cpu_class_, std::size_t> const readers {open_readers};
    if ((readers.fetch_add(1, std::memory_order_acq_rel) & dropping_guard<cpu_class_>::dropping_k) == 0) return true;
    readers.fetch_sub(1, std::memory_order_release);
    return false;
}

} // namespace unum::ustore::utilities
