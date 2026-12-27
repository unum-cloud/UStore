/**
 *  @file include/ustore/utilities/ram_buffers.hpp
 *  @author Ash Vardanian
 *  @date January 11, 2023
 *  @brief Growing arenas behind @c ustore_arena_t and behind the scratch calls work in, whose host
 *      chunks ForkUnion places on a memory domain.
 *
 *  It holds the allocator SmashTable's containers take over those chunks, the aligned and budgeted
 *  allocators of unbuffered I/O with the buffers they grow, and the column of strings grown there
 *  until it is exported.
 */

#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::int32_t`, `std::uint32_t`, `std::uint64_t`, `std::uintptr_t`
#include <cstdlib> // `std::aligned_alloc`, `std::free`
#include <cstring> // `std::memcpy`, `std::memset`

#include "ustore/types.h" // `USTORE_OS_WINDOWS_`

#if USTORE_OS_WINDOWS_
#include <malloc.h> // `_aligned_malloc`, `_aligned_free`
#endif

#include <array>       // `std::array`
#include <concepts>    // `std::convertible_to`
#include <limits>      // `std::numeric_limits`
#include <memory>      // `std::allocator_traits`
#include <new>         // placement `new`
#include <span>        // `std::span`
#include <type_traits> // `std::true_type`, `std::is_same_v`, `std::type_identity`
#include <utility>     // `std::exchange`
#include <variant>     // `std::variant`, `std::get_if`

#include <forkunion/atomics.hpp> // `std::memory_order_acquire`, `std::memory_order_release`
#include <forkunion/forkunion.h>
#include <smashtable/basic_vector.hpp> // `st::vector`
#include <smashtable/shared.hpp>       // `st::default_allocator`, `st::assume_uninitialized`
#include <stringzilla/capabilities.h>  // `sz_capability_t`, `sz_cap_serial_k`
#include <stringzilla/find.h>          // `sz_find_byteset_serial`
#include <stringzilla/hash.h>          // `sz_hash_serial`
#include <stringzilla/sort.h>          // `sz_sort_order_serial`
#include <stringzilla/strings.h>       // `sz_strings_unescape_serial`, `sz_strings_escape_serial`
#include <stringzilla/types.h>         // `sz_allocator_t`
#include <stringzilla/utf8_runes.h>    // `sz_utf8_count_strings_serial`

#include "ustore/utilities/ram_device.hpp" // `claim_t`, `no_memory_domain_k`
#include "ustore/utilities/types.hpp"      // `expected`, `status_t`, `round_up_to_multiple`, `u32_tape`, `u64_tape`
#include "ustore/utilities/tapes.hpp"      // `assemble_tape`, `tape_source_t`

/** An arena made by @c ustore_arena_init: the memory where its executor computes, and the words its calls synchronize
 *  on. */
struct ustore_arena_handle_t {

    /** One chunk of a host arena, which bump-allocates past this header. */
    struct pageable_chunk_t {

        /** Older and smaller chunk of the chain, or null for the first one. */
        pageable_chunk_t* previous;

        /** Bytes the chunk spans, its header included. */
        std::size_t capacity;

        /** Bytes handed out so far, the header included. */
        std::size_t used;
    };

    /** The memory of an arena on host pages: its chain of chunks, newest first, on one memory
     *  domain, zeroed until the executor making the arena names its domain. */
    struct pageable_arena_t {

        /** The newest and largest chunk, or null until a call writes. */
        pageable_chunk_t* newest;

        /** The memory domain every chunk lives on: one its executor serves, or zero for calls on
         *  the calling thread. */
        fu_memory_domain_id_t memory_domain;

        /** Bytes every chunk may span together, which an executor's scratch takes from its
         *  @c scratch_limit, or zero for no bound, as every other arena keeps. */
        std::size_t bytes_limit;
    };

    /** One chunk of device memory, which the host bumps without touching it. */
    struct address_chunk_t {
        std::uintptr_t address;
        std::size_t capacity;
    };

    /** The memory of an arena on one device: its chunks listed on the host, oldest first, of which
     *  only the newest is bumped, so every older one is full. */
    struct chunked_arena_t {

        /** Chunks an arena lists at most, as each at least doubles the one before it from a
         *  page. */
        static constexpr std::size_t chunks_capacity_k = 32;

        /** How many of @c chunks are listed. */
        std::uint32_t count = 0;

        /** Bytes handed out of the newest chunk. */
        std::size_t used = 0;

        std::array<address_chunk_t, chunks_capacity_k> chunks {};
    };

    /** The memory of an arena on one NVIDIA device, which a VRAM executor makes and its towers carve. */
    struct cuda_device_arena_t {

        /** The CUDA ordinal of the device every chunk lives on. */
        std::int32_t device = 0;

        chunked_arena_t chunks;
    };

    /** The memory of an arena on one AMD device, which a VRAM executor makes and its towers carve. */
    struct hip_device_arena_t {

        /** The HIP ordinal of the device every chunk lives on. */
        std::int32_t device = 0;

        chunked_arena_t chunks;
    };

    /** The memory of an arena on one Apple device, which a VRAM executor makes and its towers
     *  carve; every chunk is unified memory, addressed by its host address. */
    struct metal_unified_arena_t {

        /** The Apple ordinal of the device every chunk lives on. */
        std::int32_t device = 0;

        chunked_arena_t chunks;
    };

    /** Whether a call fills the arena, so a second call naming it finds it contended. */
    claim_t claim = claim_t::free_k;

    /** Calls that took the arena and found no export open, each advancing it once before it
     *  writes, through the floor class's reference; @c ustore_arena_generation reads it. */
    std::uint64_t generation = 0;

    /** Executor calls naming the arena that have not ended, through the floor class's reference. */
    std::uint32_t named_calls = 0;

    /** Views of the arena's outputs handed to consumers and not yet closed, through the floor
     *  class's reference; while any is open, no call rewinds the arena and it is not freed. */
    std::uint32_t exports = 0;

    /** The executor that made the arena, which outlives it, or null for the calling thread. */
    ustore_executor_t executor = nullptr;

    /** Host pages for the calls of a host executor, or one device's memory for those of a VRAM executor. */
    std::variant<pageable_arena_t, cuda_device_arena_t, hip_device_arena_t, metal_unified_arena_t> memory;
};

namespace unum::ustore::utilities {

/** One chunk of a host arena. */
using pageable_chunk_t = ustore_arena_handle_t::pageable_chunk_t;

/** The memory of an arena on host pages. */
using pageable_arena_t = ustore_arena_handle_t::pageable_arena_t;

/** One chunk of device memory. */
using address_chunk_t = ustore_arena_handle_t::address_chunk_t;

/** The chunks of device memory an arena or an executor bumps. */
using chunked_arena_t = ustore_arena_handle_t::chunked_arena_t;

/** The memory of an arena on one CUDA device. */
using cuda_device_arena_t = ustore_arena_handle_t::cuda_device_arena_t;

/** The memory of an arena on one AMD device. */
using hip_device_arena_t = ustore_arena_handle_t::hip_device_arena_t;

/** The memory of an arena on one Apple device. */
using metal_unified_arena_t = ustore_arena_handle_t::metal_unified_arena_t;

/** Where every allocation in an arena starts, as Apache Arrow aligns its buffers, so typed outputs read in place. */
constexpr std::size_t arena_alignment_k = 64;

/** Bytes of the smallest page a supported system maps, which every chunk spans a multiple of. */
constexpr std::size_t arena_page_bytes_k = 4096;

/** How many times larger each chunk is than the one before it, at least. */
constexpr std::size_t arena_growth_factor_k = 2ul;

/** Bumps @p length bytes aligned to @p alignment off @p chunk, or answers null when they do not
 *  fit. */
inline void* arena_bump(pageable_chunk_t& chunk, std::size_t length, std::size_t alignment) noexcept {
    auto const begin = reinterpret_cast<std::uintptr_t>(&chunk);
    std::size_t const remainder = static_cast<std::size_t>((begin + chunk.used) % alignment);
    std::size_t const padding = remainder ? alignment - remainder : 0;
    if (padding > chunk.capacity - chunk.used || length > chunk.capacity - chunk.used - padding) return nullptr;
    std::uintptr_t const start = begin + chunk.used + padding;
    chunk.used += padding + length;
    return reinterpret_cast<void*>(start);
}

/** One chunk of @p capacity bytes for @p pageable on its memory domain, or on heap pages where
 *  they name none, or null without room. */
inline void* allocate_chunk(pageable_arena_t const& pageable, std::size_t capacity) noexcept {
    if (pageable.memory_domain == no_memory_domain_k)
        return ::operator new(capacity, std::align_val_t {arena_page_bytes_k}, std::nothrow);
    void* memory = nullptr;
    return fu_allocate_on_domain_id(pageable.memory_domain, capacity, &memory) == fu_success_k ? memory : nullptr;
}

/** Frees @p chunk, which @c allocate_chunk opened for @p pageable. */
inline void free_chunk(pageable_arena_t const& pageable, pageable_chunk_t* chunk) noexcept {
    if (pageable.memory_domain == no_memory_domain_k) ::operator delete(chunk, std::align_val_t {arena_page_bytes_k});
    else fu_free_on_domain_id(pageable.memory_domain, chunk, chunk->capacity);
}

/** Carves @p count uninitialized elements off @p pageable at a multiple of @p alignment, opening a
 *  chunk once the newest one is full: the first spans the allocation rounded up to a page, so a
 *  one-off arena of a small call takes one page, and every later one at least doubles the newest,
 *  refusing a chunk that would make the chain span more than its @c bytes_limit in all. */
template <typename element_type_>
expected<std::span<element_type_>> carve(pageable_arena_t& pageable, std::size_t count,
                                         std::size_t alignment = arena_alignment_k) noexcept {
    if (!count) return std::span<element_type_> {};
    constexpr std::size_t max_size_k = (std::numeric_limits<std::size_t>::max)();
    if (count > max_size_k / sizeof(element_type_))
        return status_t {status_code_t::out_of_memory_k, "The allocation outgrows the address space"};
    std::size_t const length = sizeof(element_type_) * count;
    pageable_chunk_t* const newest = pageable.newest;
    if (void* const bytes = newest ? arena_bump(*newest, length, alignment) : nullptr)
        return std::span<element_type_> {static_cast<element_type_*>(bytes), count};
    if (alignment > max_size_k - sizeof(pageable_chunk_t) || length > max_size_k - sizeof(pageable_chunk_t) - alignment)
        return status_t {status_code_t::out_of_memory_k, "The allocation outgrows the address space"};
    std::size_t const needed = length + alignment + sizeof(pageable_chunk_t);
    std::size_t const grown = newest ? (newest->capacity <= max_size_k / arena_growth_factor_k
                                            ? newest->capacity * arena_growth_factor_k
                                            : max_size_k)
                                     : 0;
    std::size_t const requested = fu::max_of(grown, needed);
    if (requested > max_size_k - (arena_page_bytes_k - 1))
        return status_t {status_code_t::out_of_memory_k, "The allocation outgrows the address space"};
    std::size_t const capacity = round_up_to_multiple(requested, arena_page_bytes_k);
    if (pageable.bytes_limit) {
        std::size_t remaining = pageable.bytes_limit;
        for (pageable_chunk_t const* chunk = newest; chunk; chunk = chunk->previous) {
            if (chunk->capacity > remaining)
                return status_t {status_code_t::out_of_memory_k, "The scratch would outgrow its limit"};
            remaining -= chunk->capacity;
        }
        if (capacity > remaining)
            return status_t {status_code_t::out_of_memory_k, "The scratch would outgrow its limit"};
    }
    void* const memory = allocate_chunk(pageable, capacity);
    if (!memory) return status_t {status_code_t::out_of_memory_k, "No room for the arena pages"};
    pageable.newest = new (memory) pageable_chunk_t {newest, capacity, sizeof(pageable_chunk_t)};
    void* const bytes = arena_bump(*pageable.newest, length, alignment);
    return std::span<element_type_> {static_cast<element_type_*>(bytes), count};
}

/** Chunks of unified memory, which the host and one device both reach, as StringZilla's device
 *  engines read what the host lays out. */
struct unified_arena_t {
    chunked_arena_t chunks;
};

/** Bumps @p padded bytes, a multiple of @c arena_alignment_k, off the newest chunk of @p arena,
 *  answering zero when they do not fit; the caller's driver opens the next chunk. */
inline std::uintptr_t bump(chunked_arena_t& arena, std::size_t padded) noexcept {
    if (!arena.count) return 0;
    address_chunk_t const& newest = arena.chunks[arena.count - 1];
    if (newest.capacity - arena.used < padded) return 0;
    std::uintptr_t const address = newest.address + arena.used;
    arena.used += padded;
    return address;
}

/** Bytes of the chunk to open for @p padded bytes that do not fit the newest of @p arena: the
 *  request rounded up to a page, and at least double the newest chunk. */
inline std::size_t grown_capacity(chunked_arena_t const& arena, std::size_t padded) noexcept {
    std::size_t const grown = arena.count ? arena.chunks[arena.count - 1].capacity * arena_growth_factor_k : 0;
    return round_up_to_multiple(fu::max_of(grown, padded), arena_page_bytes_k);
}

/** The host chunks of @p arena, or null for an arena on a device. */
inline pageable_arena_t* pageable_arena_of(ustore_arena_t arena) noexcept {
    return arena ? std::get_if<pageable_arena_t>(&arena->memory) : nullptr;
}

/** Allocates @p count uninitialized elements of host memory in @p arena, as @c carve does, refusing a null arena and
 *  one on a device. */
template <typename element_type_>
expected<std::span<element_type_>> arena_allocate(ustore_arena_t arena, std::size_t count,
                                                  std::size_t alignment = arena_alignment_k) noexcept {
    if (!count) return std::span<element_type_> {};
    if (!arena) return status_t {status_code_t::invalid_argument_k, "The call needs an arena for its outputs"};
    pageable_arena_t* const pageable = pageable_arena_of(arena);
    if (!pageable) return status_t {status_code_t::device_k, "The arena lives in device memory"};
    return carve<element_type_>(*pageable, count, alignment);
}

/** Allocates @p count bits in @p arena, every one unset, as presence and validity bitmaps start. */
inline expected<std::span<ustore_octet_t>> arena_allocate_bits(ustore_arena_t arena, std::size_t count) noexcept {
    auto [bits, status] = arena_allocate<ustore_octet_t>(arena, divide_round_up(count, bits_in_byte_k));
    if (status.failed()) return status;
    // An empty span may hold a null pointer, which `memset` must not receive even for zero bytes
    if (!bits.empty()) std::memset(bits.data(), 0, bits.size());
    return bits;
}

/** Grows @p elements of @p arena by @p additional elements, in place when they end its newest chunk
 *  and it has room, and as a copy otherwise, which leaves the old elements behind: only scratch
 *  grows, and outputs are copied in once with @c arena_copy. */
template <typename element_type_>
expected<std::span<element_type_>> arena_grow(ustore_arena_t arena, std::span<element_type_> elements,
                                              std::size_t additional,
                                              std::size_t alignment = arena_alignment_k) noexcept {
    constexpr std::size_t max_elements_k = (std::numeric_limits<std::size_t>::max)() / sizeof(element_type_);
    if (elements.size() > max_elements_k || additional > max_elements_k - elements.size())
        return status_t {status_code_t::out_of_memory_k, "The arena ran out of memory"};
    pageable_arena_t* const pageable = pageable_arena_of(arena);
    pageable_chunk_t* const chunk = pageable ? pageable->newest : nullptr;
    std::size_t const extension = sizeof(element_type_) * additional;
    bool const ends_chunk = chunk && static_cast<void const*>(elements.data() + elements.size()) ==
                                         reinterpret_cast<char const*>(chunk) + chunk->used;
    if (ends_chunk && chunk->capacity - chunk->used >= extension) {
        chunk->used += extension;
        return std::span<element_type_> {elements.data(), elements.size() + additional};
    }

    auto [grown, status] = arena_allocate<element_type_>(arena, elements.size() + additional, alignment);
    if (status.failed()) return status;
    std::memcpy(grown.data(), elements.data(), elements.size_bytes());
    return grown;
}

/** Copies @p elements into @p arena at their final length, as every output reaches the arena of its call once. */
template <typename element_type_>
expected<std::span<element_type_>> arena_copy(ustore_arena_t arena, std::span<element_type_ const> elements) noexcept {
    auto [copied, status] = arena_allocate<element_type_>(arena, elements.size());
    if (status.failed()) return status;
    if (!copied.empty()) std::memcpy(copied.data(), elements.data(), elements.size_bytes());
    return copied;
}

/** Frees every chunk of @p pageable but the newest, the largest, and empties that one, so it keeps
 *  its high-water mark. */
inline void rewind(pageable_arena_t& pageable) noexcept {
    pageable_chunk_t* const newest = pageable.newest;
    if (!newest) return;
    for (pageable_chunk_t* older = std::exchange(newest->previous, nullptr); older;) {
        pageable_chunk_t* const freed = std::exchange(older, older->previous);
        free_chunk(pageable, freed);
    }
    newest->used = sizeof(pageable_chunk_t);
}

/** Whether @p pointer lies inside a host chunk of @p arena, as an earlier call's output does. */
inline bool arena_holds(ustore_arena_t arena, void const* pointer) noexcept {
    pageable_arena_t const* const pageable = pageable_arena_of(arena);
    if (!pageable || !pointer) return false;
    auto const address = reinterpret_cast<std::uintptr_t>(pointer);
    for (pageable_chunk_t const* chunk = pageable->newest; chunk; chunk = chunk->previous) {
        auto const begin = reinterpret_cast<std::uintptr_t>(chunk);
        if (address >= begin && address < begin + chunk->capacity) return true;
    }
    return false;
}

/** Rewinds @p pageable and seeds its newest chunk at @p bytes at least, so a call carving that much
 *  opens no chunk, answering out_of_memory when the seed would pass its @c bytes_limit. */
inline status_t reserve(pageable_arena_t& pageable, std::size_t bytes) noexcept {
    rewind(pageable);
    pageable_chunk_t const* const newest = pageable.newest;
    if (!bytes || (newest && newest->capacity - newest->used >= bytes)) return {};
    auto [seeded, status] = carve<byte_t>(pageable, bytes, arena_alignment_k);
    if (status.failed()) return status;
    // The older chunks stay until the next rewind, as the oldest may be a page the caller owns
    pageable.newest->used = sizeof(pageable_chunk_t);
    return {};
}

/** Rewinds the host memory of @p arena, leaving device chunks to their executor, which frees them
 *  in stream order. */
inline void arena_rewind(ustore_arena_t arena) noexcept {
    if (pageable_arena_t* const pageable = pageable_arena_of(arena)) rewind(*pageable);
}

/** Frees every chunk of @p pageable newer than @p viewed, its first chunk when the caller owns it,
 *  leaving it empty, as a scratch is freed with the executor or the call keeping it. */
inline void free_chunks(pageable_arena_t& pageable, pageable_chunk_t const* viewed = nullptr) noexcept {
    for (pageable_chunk_t* chunk = std::exchange(pageable.newest, nullptr); chunk != viewed;) {
        pageable_chunk_t* const freed = std::exchange(chunk, chunk->previous);
        free_chunk(pageable, freed);
    }
}

/** Frees every chunk of @p arena through @p free, called with each chunk's address, leaving it
 *  empty. */
template <typename free_type_>
void free_chunks(chunked_arena_t& arena, free_type_&& free) noexcept {
    for (std::uint32_t chunk = 0; chunk != arena.count; ++chunk) free(arena.chunks[chunk].address);
    arena.count = 0, arena.used = 0;
}

/** Frees every host chunk of @p arena newer than @p viewed, leaving it empty; a device arena's
 *  chunks are freed through their vendor's driver, which the host library never reaches. */
inline void arena_free_chunks(ustore_arena_handle_t& arena, pageable_chunk_t const* viewed = nullptr) noexcept {
    if (pageable_arena_t* const pageable = std::get_if<pageable_arena_t>(&arena.memory)) free_chunks(*pageable, viewed);
}

/**
 *  @brief The host arena a device executor's copies leave from and land in, whose chunks are pinned
 *      through the driver table @p api_type_ as they grow, so those copies run asynchronously.
 *
 *  The vendor's @c pin_host and @c unpin_host take and drop each pin, and the context or device the
 *  pins were taken under stays current until the bounce dies.
 */
template <typename api_type_>
class pinned_bounce {
  public:
    pinned_bounce() noexcept = default;

    /** A bounce pinning through @p api, which outlives it, its chunks on @p memory_domain. */
    pinned_bounce(api_type_ const& api, fu_memory_domain_id_t memory_domain) noexcept : api_(&api) {
        arena_.memory = pageable_arena_t {.newest = nullptr, .memory_domain = memory_domain};
    }

    pinned_bounce(pinned_bounce&& other) noexcept { swap(other); }
    pinned_bounce& operator=(pinned_bounce&& other) noexcept {
        swap(other);
        return *this;
    }
    pinned_bounce(pinned_bounce const&) = delete;
    pinned_bounce& operator=(pinned_bounce const&) = delete;
    ~pinned_bounce() noexcept {
        unpin(nullptr);
        arena_free_chunks(arena_);
    }

    /** The arena host verbs write into and copies leave from. */
    ustore_arena_t arena() noexcept { return &arena_; }

    /** Rewinds the arena to its newest chunk, unpinning every older one before it is freed. */
    void rewind() noexcept {
        pageable_arena_t& pageable = std::get<pageable_arena_t>(arena_.memory);
        unpin(pageable.newest);
        util::rewind(pageable);
    }

    /** Pins every chunk grown since the last pin. */
    status_t pin() noexcept {
        pageable_arena_t& pageable = std::get<pageable_arena_t>(arena_.memory);
        for (pageable_chunk_t* chunk = pageable.newest; chunk != pinned_; chunk = chunk->previous)
            if (!pin_host(*api_, chunk, chunk->capacity)) {
                for (pageable_chunk_t* pinned = pageable.newest; pinned != chunk; pinned = pinned->previous)
                    unpin_host(*api_, pinned);
                return {status_code_t::device_k, "The driver refused to pin the bounce"};
            }
        pinned_ = pageable.newest;
        return {};
    }

  private:

    /** Unpins every pinned chunk but @p kept, which stays pinned if it was. */
    void unpin(pageable_chunk_t const* kept) noexcept {
        for (pageable_chunk_t* chunk = pinned_; chunk; chunk = chunk->previous)
            if (chunk != kept) unpin_host(*api_, chunk);
        if (pinned_ != kept) pinned_ = nullptr;
    }

    void swap(pinned_bounce& other) noexcept {
        std::swap(api_, other.api_), std::swap(arena_, other.arena_), std::swap(pinned_, other.pinned_);
    }

    api_type_ const* api_ = nullptr;
    ustore_arena_handle_t arena_ {};

    /** The newest chunk registered with the driver, every older one registered too, or null. */
    pageable_chunk_t* pinned_ = nullptr;
};

/** Frees every chunk of @p arena, which lives on host pages, and the arena itself, where null is
 *  safe. */
inline void arena_free(ustore_arena_t arena) noexcept {
    if (!arena) return;
    arena_free_chunks(*arena);
    allocated_pointer<ustore_arena_handle_t, st::default_allocator_t> {arena}.reset();
}

/** Allocates from an arena, which reclaims every chunk when it rewinds, so deallocation does
 *  nothing. */
template <typename value_type_>
struct arena_allocator {
    using value_type = value_type_;
    using propagate_on_container_move_assignment = std::true_type;

    /** The arena every rebound copy shares; null refuses every request. */
    ustore_arena_t arena = nullptr;

    arena_allocator(ustore_arena_t arena = nullptr) noexcept : arena(arena) {}

    /** The rebinding conversion @c std::allocator_traits performs, sharing the arena. */
    template <typename other_type_>
    arena_allocator(arena_allocator<other_type_> const& other) noexcept : arena(other.arena) {}

    value_type_* allocate(std::size_t count) noexcept {
        auto [run, status] = arena_allocate<value_type_>(arena, count);
        return status.failed() ? nullptr : run.data();
    }
    void deallocate(value_type_*, std::size_t) noexcept {}

    /** Whether both allocate from one arena, so either frees what the other allocated. */
    template <typename other_type_>
    bool operator==(arena_allocator<other_type_> const& other) const noexcept {
        return arena == other.arena;
    }
};

#pragma region Aligned Allocator

/**
 *  @brief Places every allocation on an @p alignment_ boundary, and rounds its size up to one.
 *
 *  Unbuffered reads and writes accept a buffer only when its address and its length are both
 *  multiples of the device's block size, which is what this allocator guarantees for every count.
 *  Exhaustion answers @c nullptr, as every allocator here does.
 */
template <typename value_type_, std::size_t alignment_>
class aligned_allocator {
  public:
    using value_type = value_type_;
    using propagate_on_container_move_assignment = std::true_type;
    using is_always_equal = std::true_type;

    /** The boundary every allocation starts on, and the multiple its size is rounded up to. */
    static constexpr std::size_t alignment_k = alignment_;

    static_assert(alignment_k != 0 && (alignment_k & (alignment_k - 1)) == 0,
                  "An alignment is a power of two, as every block size is");

    constexpr aligned_allocator() noexcept = default;

    /** The rebinding conversion @c std::allocator_traits performs; the alignment is fixed. */
    template <typename other_type_>
    constexpr aligned_allocator(aligned_allocator<other_type_, alignment_> const&) noexcept {}

    /** Allocates room for @p count values on an aligned boundary, or answers @c nullptr. */
    [[nodiscard]] value_type_* allocate(std::size_t count) noexcept {
        if (count == 0 || count > max_count_k) return nullptr;
#if USTORE_OS_WINDOWS_
        return static_cast<value_type_*>(::_aligned_malloc(aligned_bytes(count), alignment_k));
#else
        return static_cast<value_type_*>(std::aligned_alloc(alignment_k, aligned_bytes(count)));
#endif
    }

    /** Releases @p pointer, which must come from @c allocate. */
    void deallocate(value_type_* pointer, std::size_t) noexcept {
#if USTORE_OS_WINDOWS_
        ::_aligned_free(pointer);
#else
        std::free(pointer);
#endif
    }

    /** The bytes @p count values occupy once rounded up to the alignment. */
    static constexpr std::size_t aligned_bytes(std::size_t count) noexcept {
        return round_up_to_multiple(count * sizeof(value_type_), alignment_k);
    }

    template <typename other_type_>
    constexpr bool operator==(aligned_allocator<other_type_, alignment_> const&) const noexcept {
        return true;
    }

  private:

    /** The largest count whose aligned byte size still fits a @c std::size_t. */
    static constexpr std::size_t max_count_k = ((std::numeric_limits<std::size_t>::max)() - alignment_k) /
                                               sizeof(value_type_);
};

#pragma endregion Aligned Allocator

#pragma region Constrained Allocator

/** A budget with no limit, which every allocation fits inside. */
inline constexpr std::size_t unlimited_resource_k = static_cast<std::size_t>(-1);

/**
 *  @brief The bytes one named part of the engine may hold, and the bytes it holds now.
 *
 *  A budget is acquired and released in bytes by however many threads share it, each acquisition
 *  bounded so the budget can never be overdrawn and an exhausted one refuses instead of waiting.
 *  Whoever owns the budget outlives every allocator charging it.
 *
 *  @tparam atomic_reference_ The reference the available bytes are owned through, for one operation
 *      at a time.
 */
template <template <typename> typename atomic_reference_>
class resource_constraint {
  public:

    /** A budget of @p capacity bytes, all of them available. */
    explicit resource_constraint(std::size_t capacity = unlimited_resource_k) noexcept
        : capacity_(capacity), available_(capacity) {}

    resource_constraint(resource_constraint const&) = delete;
    resource_constraint& operator=(resource_constraint const&) = delete;

    /** The bytes the budget allows in total. */
    std::size_t capacity() const noexcept { return capacity_; }

    /** The bytes the budget still allows. */
    std::size_t available() const noexcept {
        return atomic_reference_<std::size_t const> {available_}.load(std::memory_order_acquire);
    }

    /** The bytes the budget currently holds. */
    std::size_t used() const noexcept { return capacity_ - available(); }

    /** Whether @p bytes fit now, which a later acquisition may change. */
    bool has_more(std::size_t bytes) const noexcept { return bytes <= available(); }

    /** Charges @p bytes to the budget, answering whether they fit. */
    bool acquire(std::size_t bytes) noexcept {
        atomic_reference_<std::size_t> const reference {available_};
        std::size_t const observed = reference.fetch_sub_if_at_least(bytes, 0, std::memory_order_acquire);
        return observed >= bytes;
    }

    /** Returns @p bytes to the budget, answering whether they had been charged to it. */
    bool release(std::size_t bytes) noexcept {
        atomic_reference_<std::size_t> const reference {available_};
        std::size_t const observed = reference.fetch_add_if_at_most(bytes, capacity_, std::memory_order_release);
        return observed + bytes <= capacity_;
    }

  private:

    /** The bytes the budget allows in total, fixed when it is named. */
    std::size_t capacity_;

    /** The bytes the budget still allows, which every acquisition and release moves. */
    std::size_t available_;
};

/**
 *  @brief An allocator that charges a named budget, and refuses once the budget is spent.
 *
 *  Exhaustion answers @c nullptr, which is what every container here already checks, so a budget
 *  reaches a caller as a status rather than as an exception. The budget is viewed, never owned.
 *
 *  @tparam atomic_reference_ The reference the budget owns its word through.
 */
template <typename value_type_, template <typename> typename atomic_reference_,
          typename base_allocator_type_ = st::default_allocator<value_type_>>
class constrained_allocator {
  public:
    using value_type = value_type_;
    using base_allocator_t = base_allocator_type_;

    /** The budget every allocation is charged to. */
    using constraint_t = resource_constraint<atomic_reference_>;

    /** A moved container keeps charging the budget its allocator named. */
    using propagate_on_container_move_assignment = std::true_type;

    /** The same budget over values of @p other_type_, drawn from the base
     *  allocator rebound alike. */
    template <typename other_type_>
    struct rebind {
        using other =
            constrained_allocator<other_type_, atomic_reference_,
                                  typename std::allocator_traits<base_allocator_t>::template rebind_alloc<other_type_>>;
    };

    /** An allocator naming no budget, which refuses every allocation until a named
     *  one replaces it. */
    constrained_allocator() noexcept : base_(), constraint_(nullptr) {}

    /** An allocator charging @p constraint, which must outlive it. */
    explicit constrained_allocator(constraint_t& constraint, base_allocator_t base = {}) noexcept
        : base_(base), constraint_(&constraint) {}

    /** The rebinding conversion @c std::allocator_traits performs; the budget travels with it. */
    template <typename other_type_, typename other_base_type_>
    constrained_allocator(constrained_allocator<other_type_, atomic_reference_, other_base_type_> const& other) noexcept
        : base_(other.base()), constraint_(other.constraint_pointer()) {}

    /** Charges room for @p count values, or answers @c nullptr when the budget refuses them. */
    [[nodiscard]] value_type_* allocate(std::size_t count) noexcept {
        // A count whose byte size wraps would charge the budget for a small block that
        // reads as valid.
        if (count > (std::numeric_limits<std::size_t>::max)() / sizeof(value_type_)) return nullptr;
        std::size_t const bytes = count * sizeof(value_type_);
        if (!constraint_ || !constraint_->acquire(bytes)) return nullptr;
        value_type_* const memory = base_.allocate(count);
        if (!memory) { [[maybe_unused]] bool const returned = constraint_->release(bytes); }
        return memory;
    }

    /** Releases @p pointer and returns its bytes to the budget. */
    void deallocate(value_type_* pointer, std::size_t count) noexcept {
        base_.deallocate(pointer, count);
        if (constraint_) { [[maybe_unused]] bool const returned = constraint_->release(count * sizeof(value_type_)); }
    }

    /** The budget this allocator charges. */
    constraint_t& constraint() const noexcept { return *constraint_; }

    /** The budget this allocator charges, or null while it names none. */
    constraint_t* constraint_pointer() const noexcept { return constraint_; }

    /** The allocator the charged bytes come from, which a rebinding conversion holds over. */
    base_allocator_t const& base() const noexcept { return base_; }

    template <typename other_type_, typename other_base_type_>
    bool operator==(
        constrained_allocator<other_type_, atomic_reference_, other_base_type_> const& other) const noexcept {
        return constraint_ == other.constraint_pointer();
    }

  private:

    /** The allocator the charged bytes actually come from. */
    base_allocator_t base_;

    /** The budget every allocation is charged to, owned by whoever named it. */
    constraint_t* constraint_;
};

#pragma endregion Constrained Allocator

#pragma region Buffers

/** Alignment and size multiple of buffers used for direct I/O. */
inline constexpr std::size_t buffer_alignment_k = 4096;

/** The allocator every unbudgeted container reaches, which answers null instead of throwing. */
template <typename value_type_>
using heap_allocator = st::default_allocator<value_type_>;

/** The allocator of buffers unbuffered reads and writes accept. */
template <typename value_type_>
using direct_io_allocator = aligned_allocator<value_type_, buffer_alignment_k>;

/** Bytes charged to no budget, with no alignment beyond the heap's own. */
using buffer_t = st::vector<byte_t>;

/** Bytes of a buffer unbuffered I/O accepts, charged to no budget. */
using aligned_buffer_t = st::vector<byte_t, direct_io_allocator<byte_t>>;

/** Bytes charged to a named budget. */
template <template <typename> typename atomic_reference_>
using constrained_buffer = st::vector<byte_t, constrained_allocator<byte_t, atomic_reference_>>;

/** Bytes of a buffer unbuffered I/O accepts, charged to a named budget. */
template <template <typename> typename atomic_reference_>
using constrained_aligned_buffer =
    st::vector<byte_t, constrained_allocator<byte_t, atomic_reference_, direct_io_allocator<byte_t>>>;

/** Host bytes unbuffered I/O accepts, placed on one memory domain, and freed with the size and
 *  the page they were granted on. */
class domain_block_t {
  public:
    domain_block_t() noexcept = default;
    domain_block_t(domain_block_t&& other) noexcept
        : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)),
          granted_bytes_(std::exchange(other.granted_bytes_, 0)), page_bytes_(std::exchange(other.page_bytes_, 0)),
          memory_domain_(std::exchange(other.memory_domain_, -1)) {}
    domain_block_t& operator=(domain_block_t&& other) noexcept {
        std::swap(data_, other.data_);
        std::swap(size_, other.size_);
        std::swap(granted_bytes_, other.granted_bytes_);
        std::swap(page_bytes_, other.page_bytes_);
        std::swap(memory_domain_, other.memory_domain_);
        return *this;
    }
    domain_block_t(domain_block_t const&) = delete;
    domain_block_t& operator=(domain_block_t const&) = delete;
    ~domain_block_t() noexcept { release_(); }

    /** First byte, aligned to @c buffer_alignment_k, or null when empty. */
    [[nodiscard]] byte_t* data() const noexcept { return data_; }

    /** Bytes asked for, which the granted run may exceed. */
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    [[nodiscard]] byte_t* begin() const noexcept { return data_; }
    [[nodiscard]] byte_t* end() const noexcept { return data_ + size_; }

    /** The page the system backed the bytes with, a huge one where the domain had one free. */
    [[nodiscard]] std::size_t page_bytes() const noexcept { return page_bytes_; }

  private:
    friend expected<domain_block_t> allocate_domain_block(fu_memory_domain_id_t, std::size_t) noexcept;

    void release_() noexcept {
        if (!data_) return;
        if (memory_domain_ < 0) direct_io_allocator<byte_t> {}.deallocate(data_, granted_bytes_);
        else fu_free_on_domain_id(memory_domain_, data_, granted_bytes_);
        data_ = nullptr;
    }

    byte_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t granted_bytes_ = 0;
    std::size_t page_bytes_ = 0;
    fu_memory_domain_id_t memory_domain_ = -1;
};

/** Allocates at least @p bytes on @p memory_domain, through ForkUnion so a free huge page backs
 *  them, or on @c buffer_alignment_k heap pages where the domain is -1 or nothing is placed. */
inline expected<domain_block_t> allocate_domain_block(fu_memory_domain_id_t memory_domain, std::size_t bytes) noexcept {
    domain_block_t block;
    block.size_ = bytes;
    if (memory_domain >= 0) {
        void* memory = nullptr;
        std::size_t granted = 0, page = 0;
        if (fu_allocate_at_least_on_domain_id(memory_domain, bytes, &granted, &page, &memory) != fu_success_k ||
            !memory)
            return status_t {status_code_t::out_of_memory_k, "The memory domain refused the bytes"};
        block.data_ = static_cast<byte_t*>(memory);
        block.granted_bytes_ = granted;
        block.page_bytes_ = page;
        block.memory_domain_ = memory_domain;
        // Without placement the platform answers cache-line-aligned heap, which O_DIRECT refuses
        if (reinterpret_cast<std::uintptr_t>(memory) % buffer_alignment_k == 0) return block;
        block.release_();
        block.memory_domain_ = -1;
    }
    std::size_t const granted = round_up_to_multiple(bytes, buffer_alignment_k);
    block.data_ = direct_io_allocator<byte_t> {}.allocate(granted);
    if (!block.data_) return status_t {status_code_t::out_of_memory_k, "No room for the bytes"};
    block.granted_bytes_ = granted;
    block.page_bytes_ = buffer_alignment_k;
    return block;
}

#pragma endregion Buffers

/** An arena one call keeps on its own stack, on the calling thread's memory, freeing every chunk it
 *  grew when it dies, as a fold's scratch is. */
class local_arena_t {
  public:
    local_arena_t() noexcept = default;
    local_arena_t(local_arena_t const&) = delete;
    local_arena_t& operator=(local_arena_t const&) = delete;
    ~local_arena_t() noexcept { arena_free_chunks(handle_); }

    /** An allocator drawing from this arena, valid while it lives. */
    [[nodiscard]] arena_allocator<byte_t> allocator() noexcept { return arena_allocator<byte_t> {&handle_}; }

  private:

    /** The chain of chunks, empty until something allocates. */
    ustore_arena_handle_t handle_ {};
};

/** The status of growing a SmashTable container, which fails only when its allocator runs out of memory. */
inline status_t growth_status(st::status_t status) noexcept {
    if (st::succeeded(status)) return {};
    return {status_code_t::out_of_memory_k, "No room to grow the container"};
}

/**
 *  @brief Copies the @p count strings @p strings answers by index, @p total bytes in all,
 *      into @p arena as the output @p tape: their offsets, then their bytes, as every ragged
 *      output is written.
 *
 *  The offsets take 32 bits while the bytes fit in 4 GiB and 64 bits beyond, so the common tape costs half the
 *  offsets. A tape of no strings stays zeroed, as an output with nothing to report does.
 */
template <typename strings_type_>
status_t export_strings(ustore_arena_t arena, std::size_t count, std::size_t total, strings_type_ const& strings,
                        ustore_strings_view_t& tape) noexcept {
    if (!count) return {};
    auto const export_as = [&]<typename offset_type_>(std::type_identity<offset_type_>) noexcept {
        auto [offsets, offsets_status] = arena_allocate<offset_type_>(arena, count + 1);
        if (offsets_status.failed()) return offsets_status;
        auto [bytes, bytes_status] = arena_allocate<byte_t>(arena, total);
        if (bytes_status.failed()) return bytes_status;
        assemble_tape(
            count,
            [&](std::size_t index) noexcept {
                ustore_bytes_view_t const string = strings(index);
                return tape_source_t {bytes_of(string.data, string.length).data(), string.length};
            },
            offsets, bytes);
        if constexpr (std::is_same_v<offset_type_, std::uint32_t>) tape = u32_tape(bytes.data(), offsets.data());
        else tape = u64_tape(bytes.data(), offsets.data());
        return status_t {};
    };
    if (total <= (std::numeric_limits<std::uint32_t>::max)()) return export_as(std::type_identity<std::uint32_t> {});
    return export_as(std::type_identity<std::uint64_t> {});
}

/** Whether an appended string ends where its bytes do, or after a null byte the string then spans
 *  too. */
enum class string_end_t : bool { bare_k, null_terminated_k };

/** A column of strings that grows by appending, behind 64-bit offsets, until it is exported as a narrower tape. */
template <typename allocator_type_>
class growing_strings {
    using traits_t = std::allocator_traits<allocator_type_>;
    st::vector<ustore_length_t, typename traits_t::template rebind_alloc<ustore_length_t>> offsets_;
    st::vector<byte_t, typename traits_t::template rebind_alloc<byte_t>> bytes_;

  public:
    growing_strings() noexcept = default;
    explicit growing_strings(allocator_type_ const& allocator) noexcept : offsets_(allocator), bytes_(allocator) {}

    /** Makes room for @p count more strings of @p bytes in all, so appending them moves nothing. */
    status_t reserve(std::size_t count, std::size_t bytes) noexcept {
        std::size_t const offsets = offsets_.empty() ? count + 1 : offsets_.size() + count;
        if (status_t const status = growth_status(offsets_.reserve(offsets)); status.failed()) return status;
        return growth_status(bytes_.reserve(bytes_.size() + bytes));
    }

    /** Appends a copy of @p string, which moves with the bytes as the column grows. */
    status_t push_back(ustore_bytes_view_t string) noexcept {
        if (offsets_.empty())
            if (status_t const status = growth_status(offsets_.emplace_back(ustore_length_t {0})); status.failed())
                return status;
        std::size_t const offset = bytes_.size();
        // The copy below writes every new byte, so the growth leaves them unwritten
        if (status_t const status = growth_status(bytes_.resize(st::assume_uninitialized, offset + string.length));
            status.failed())
            return status;
        if (string.length) std::memcpy(bytes_.data() + offset, string.data, string.length);
        return growth_status(offsets_.emplace_back(static_cast<ustore_length_t>(bytes_.size())));
    }

    /** Appends a copy of @p string, followed by a null byte the string then spans when @p end
     *  asks for one. */
    status_t push_back(ustore_bytes_view_t string, string_end_t end) noexcept {
        if (status_t const status = push_back(string); status.failed() || end == string_end_t::bare_k) return status;
        if (status_t const status = growth_status(bytes_.push_back(byte_t {0})); status.failed()) return status;
        offsets_[offsets_.size() - 1] = static_cast<ustore_length_t>(bytes_.size());
        return {};
    }

    /** How many strings the column holds. */
    std::size_t size() const noexcept { return offsets_.empty() ? 0 : offsets_.size() - 1; }

    /** The string at @p index, viewing bytes the next append may move. */
    ustore_bytes_view_t operator[](std::size_t index) const noexcept {
        ustore_length_t const begin = offsets_[index];
        return {reinterpret_cast<ustore_byte_t const*>(bytes_.data()) + begin, offsets_[index + 1] - begin};
    }

    /** The column as a u64 tape over its own bytes, which the C ABI reads in place until the next append. */
    ustore_strings_view_t tape() const noexcept { return u64_tape(bytes_.data(), offsets_.data()); }

    /** Copies the column into @p arena as a u32 or u64 tape, as narrow as its bytes allow. */
    status_t export_into(ustore_arena_t arena, ustore_strings_view_t& exported) const noexcept {
        auto const strings = [this](std::size_t index) noexcept { return (*this)[index]; };
        return export_strings(arena, size(), bytes_.size(), strings, exported);
    }
};

/** Serves @p bytes from the arena behind @p handle, as a StringZilla allocator does. */
inline void* stringzilla_allocate(sz_size_t bytes, void* handle, sz_stream_t) noexcept {
    auto [block, status] = arena_allocate<byte_t>(static_cast<ustore_arena_t>(handle), bytes,
                                                  alignof(std::max_align_t));
    return status.failed() ? nullptr : block.data();
}

/** Grows the block at @p pointer in place where the arena allows, as a StringZilla allocator does. */
inline void* stringzilla_reallocate(void* pointer, sz_size_t old_bytes, sz_size_t new_bytes, void* handle,
                                    sz_stream_t) noexcept {
    if (new_bytes <= old_bytes) return pointer;
    std::span<byte_t> const old_block {static_cast<byte_t*>(pointer), old_bytes};
    auto [block, status] = arena_grow(static_cast<ustore_arena_t>(handle), old_block, new_bytes - old_bytes,
                                      alignof(std::max_align_t));
    return status.failed() ? nullptr : block.data();
}

/** Arena memory is released with the arena, never one block at a time. */
inline void stringzilla_free(void*, sz_size_t, void*, sz_stream_t) noexcept {}

/** A StringZilla allocator serving every block from @p arena, which frees them all when it rewinds. */
inline sz_allocator_t stringzilla_allocator(ustore_arena_t arena) noexcept {
    return {stringzilla_allocate, stringzilla_reallocate, stringzilla_free, arena};
}

/** Most bytes one string of @p bytes takes once escaped as @p kind, which every CPU class bounds
 *  alike. */
inline expected<std::size_t> escaped_capacity(std::size_t bytes, sz_escape_kind_t kind) noexcept {
    sz_size_t capacity = 0;
    sz_workspace_t workspace {};
    if (sz_status_t const sized = sz_strings_escape_workspace_serial(1, bytes, kind, &capacity, &workspace, nullptr);
        sized != sz_success_k)
        return stringzilla_refusal(sized, status_code_t::internal_k, "The string sized no escape");
    return static_cast<std::size_t>(capacity);
}

/** The workspace @p sizes asks for, in @p arena, at least a byte, as the kernels refuse a null
 *  one. */
inline expected<std::span<byte_t>> stringzilla_workspace(ustore_arena_t arena, sz_workspace_t const& sizes) noexcept {
    return arena_allocate<byte_t>(arena, fu::max_of<std::size_t>(sizes.device.fastest_bytes, 1),
                                  sz_default_alignment_k);
}

/** The StringZilla host kernels one CPU tier calls; a tier this build left out is a stub of
 *  @c capability_k and @c compiled_k. Each slot is the widest tier at or below the kit's
 *  that StringZilla ships. */
struct serial_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_serial_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_serial;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_serial;
    static constexpr auto find_byteset = sz_find_byteset_serial;
    static constexpr auto strings_unescape = sz_strings_unescape_serial;
    static constexpr auto strings_escape = sz_strings_escape_serial;
    static constexpr auto hash = sz_hash_serial;
    static constexpr auto sha256_state_init = sz_sha256_state_init_serial;
    static constexpr auto sha256_state_update = sz_sha256_state_update_serial;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_serial;
};

#if STRINGZILLA_TARGET_HASWELL && STRINGZILLA_TARGET_WESTMERE
struct haswell_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_haswell_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_haswell;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_serial;
    static constexpr auto find_byteset = sz_find_byteset_haswell;
    static constexpr auto strings_unescape = sz_strings_unescape_haswell;
    static constexpr auto strings_escape = sz_strings_escape_haswell;
    static constexpr auto hash = sz_hash_westmere;
    static constexpr auto sha256_state_init = sz_sha256_state_init_serial;
    static constexpr auto sha256_state_update = sz_sha256_state_update_serial;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_serial;
};
#else
struct haswell_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_haswell_k;
    static constexpr bool compiled_k = false;
};
#endif

#if STRINGZILLA_TARGET_SKYLAKE && STRINGZILLA_TARGET_HASWELL && STRINGZILLA_TARGET_WESTMERE
struct skylake_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_skylake_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_skylake;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_serial;
    static constexpr auto find_byteset = sz_find_byteset_haswell;
    static constexpr auto strings_unescape = sz_strings_unescape_haswell;
    static constexpr auto strings_escape = sz_strings_escape_haswell;
    static constexpr auto hash = sz_hash_skylake;
    static constexpr auto sha256_state_init = sz_sha256_state_init_serial;
    static constexpr auto sha256_state_update = sz_sha256_state_update_serial;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_serial;
};
#else
struct skylake_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_skylake_k;
    static constexpr bool compiled_k = false;
};
#endif

#if STRINGZILLA_TARGET_ICELAKE && STRINGZILLA_TARGET_SKYLAKE && STRINGZILLA_TARGET_GOLDMONT
struct icelake_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_icelake_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_skylake;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_icelake;
    static constexpr auto find_byteset = sz_find_byteset_icelake;
    static constexpr auto strings_unescape = sz_strings_unescape_icelake;
    static constexpr auto strings_escape = sz_strings_escape_icelake;
    static constexpr auto hash = sz_hash_icelake;
    static constexpr auto sha256_state_init = sz_sha256_state_init_goldmont;
    static constexpr auto sha256_state_update = sz_sha256_state_update_goldmont;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_goldmont;
};
#else
struct icelake_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_icelake_k;
    static constexpr bool compiled_k = false;
};
#endif

#if STRINGZILLA_TARGET_NEON && STRINGZILLA_TARGET_NEONAES
struct neon_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_neon_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_neon;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_neon;
    static constexpr auto find_byteset = sz_find_byteset_neon;
    static constexpr auto strings_unescape = sz_strings_unescape_neon;
    static constexpr auto strings_escape = sz_strings_escape_neon;
    static constexpr auto hash = sz_hash_neonaes;
    static constexpr auto sha256_state_init = sz_sha256_state_init_serial;
    static constexpr auto sha256_state_update = sz_sha256_state_update_serial;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_serial;
};
#else
struct neon_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_neon_k;
    static constexpr bool compiled_k = false;
};
#endif

#if STRINGZILLA_TARGET_RVV
struct rvv_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_rvv_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_rvv;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_serial;
    static constexpr auto find_byteset = sz_find_byteset_rvv;
    static constexpr auto strings_unescape = sz_strings_unescape_rvv;
    static constexpr auto strings_escape = sz_strings_escape_rvv;
    static constexpr auto hash = sz_hash_rvv;
    static constexpr auto sha256_state_init = sz_sha256_state_init_rvv;
    static constexpr auto sha256_state_update = sz_sha256_state_update_rvv;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_rvv;
};
#else
struct rvv_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_rvv_k;
    static constexpr bool compiled_k = false;
};
#endif

#if STRINGZILLA_TARGET_POWERVSX
struct powervsx_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_powervsx_k;
    static constexpr bool compiled_k = true;
    static constexpr auto sort_order = sz_sort_order_serial;
    static constexpr auto utf8_count_strings = sz_utf8_count_strings_serial;
    static constexpr auto find_byteset = sz_find_byteset_powervsx;
    static constexpr auto strings_unescape = sz_strings_unescape_powervsx;
    static constexpr auto strings_escape = sz_strings_escape_powervsx;
    static constexpr auto hash = sz_hash_powervsx;
    static constexpr auto sha256_state_init = sz_sha256_state_init_powervsx;
    static constexpr auto sha256_state_update = sz_sha256_state_update_powervsx;
    static constexpr auto sha256_state_digest = sz_sha256_state_digest_powervsx;
};
#else
struct powervsx_strings_kit_t {
    static constexpr sz_capability_t capability_k = sz_cap_powervsx_k;
    static constexpr bool compiled_k = false;
};
#endif

/** Names the six slots every strings kit holds. */
template <typename strings_kit_type_>
concept a_strings_kit = requires {
    { strings_kit_type_::capability_k } -> std::convertible_to<sz_capability_t>;
    strings_kit_type_::sort_order;
    strings_kit_type_::utf8_count_strings;
    strings_kit_type_::find_byteset;
    strings_kit_type_::strings_unescape;
    strings_kit_type_::strings_escape;
    strings_kit_type_::hash;
};

/** Steps a SHA-256 state through the kernels of @p strings_kit_type_, as an archive hashes every
 *  run it saves. */
template <typename strings_kit_type_>
struct strings_kit_sha256 {

    void init(sz_sha256_state_t& state) const noexcept {
        [[maybe_unused]] sz_status_t const started = strings_kit_type_::sha256_state_init(&state, nullptr);
    }

    void update(sz_sha256_state_t& state, std::span<byte_t const> bytes) const noexcept {
        [[maybe_unused]] sz_status_t const stepped = strings_kit_type_::sha256_state_update(
            &state, reinterpret_cast<sz_cptr_t>(bytes.data()), bytes.size(), nullptr);
    }

    [[nodiscard]] sha256_t digest(sz_sha256_state_t const& state) const noexcept {
        sha256_t digest;
        [[maybe_unused]] sz_status_t const finished = strings_kit_type_::sha256_state_digest(&state, digest.bytes,
                                                                                             nullptr);
        return digest;
    }
};

/** The widest strings kit this build compiled in among the tiers @p capabilities_ admits, newest
 *  first. */
template <sz_capability_t capabilities_>
    requires((capabilities_ & sz_cap_cpus_k) != 0)
struct strings_ladder {
    using strings_kit_t = typename highest_strings_kit<capabilities_, serial_strings_kit_t, icelake_strings_kit_t,
                                                       skylake_strings_kit_t, haswell_strings_kit_t, neon_strings_kit_t,
                                                       rvv_strings_kit_t, powervsx_strings_kit_t>::type;
};

} // namespace unum::ustore::utilities
