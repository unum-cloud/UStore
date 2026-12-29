/**
 *  @file include/ustore/utilities/arenas.hpp
 *  @author Ash Vardanian
 *  @date December 27, 2026
 *  @brief The growing buffer and arena USearch shares, the allocators placing their chunks through
 *      each vendor's driver, and the chain of host pages an arena starts as.
 */
#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint8_t`, `std::uintptr_t`
#include <cstring> // `std::memset`

#include <array>       // `std::array`
#include <bit>         // `std::bit_ceil`
#include <concepts>    // `std::same_as`
#include <limits>      // `std::numeric_limits`
#include <memory>      // `std::allocator`, `std::allocator_traits`
#include <new>         // placement `new`
#include <type_traits> // `std::is_trivially_copyable`
#include <utility>     // `std::exchange`, `std::move`, `std::swap`
#include <variant>     // `std::variant`

#include <forkunion/forkunion.h> // `fu_memory_domain_id_t`

#include "ustore/utilities/types.hpp" // `byte_t`, `max_of`, `status_t`

namespace unum::ustore::utilities {

using fu::max_of;
using std::exchange;

/** Whether @p status names a failure. */
constexpr bool failed(status_t const& status) noexcept { return status.failed(); }

/** Names the process-wide allocator for a buffer or an arena no other allocator places. */
struct global_allocator_t {};

/** The smallest power of two no less than @p value, or zero for zero and for one past the last. */
constexpr std::size_t ceil2(std::size_t value) noexcept {
    constexpr std::size_t last_k = ~((std::numeric_limits<std::size_t>::max)() >> 1);
    return value && value <= last_k ? std::bit_ceil(value) : 0;
}

/** The entries a fresh reservation of @p capacity rounds up to: a power of two, at least 16. */
constexpr std::size_t reserved_capacity(std::size_t capacity) noexcept {
    return max_of<std::size_t>(ceil2(capacity), 16u);
}

/** The allocator surface growing buffers use, as none of them constructs or destroys through it. */
template <typename allocator_>
concept a_buffer_allocator = requires(allocator_ allocator, typename allocator_::value_type* pointer,
                                      std::size_t count) {
    typename allocator_::value_type;
    { allocator.allocate(count) } -> std::same_as<typename allocator_::value_type*>;
    allocator.deallocate(pointer, count);
};

/** Marks nothing for the address sanitizer, as drivers place every buffer here and it shadows no
 *  device memory. */
inline void annotate_container(void const*, void const*, void const*, void const*) noexcept {}

#pragma region Shared Growing Buffer

/**
 *  @brief Exception-free flat dynamic array: the unsorted sibling of @c sorted_buffer,
 *      serving both trivial per-thread scratch and arrays of heavier objects, as long as
 *      moves & destruction never throw.
 *
 *  Two roles share one type, and the @c _reserved suffix is what tells them apart. The
 *  @b sized-once role - @c resize, @c resize_uninitialized, @c reserve, @c reserve_exactly
 *  and @c push_back - allocates and answers a @c status_t. The @b scratch role -
 *  @c resize_reserved, @c push_back_reserved, @c pop_back and @c clear - never allocates,
 *  never fails, and never touches capacity, so a hot loop refills a buffer it reserved once.
 *
 *  @c reserve rounds up to a power of two and at least doubles, which amortizes a growing
 *  loop but over-allocates a table whose extent is known; @c reserve_exactly is the sizing
 *  form for those, and @c resize is built on it.
 */
template <                                                              //
    typename element_type_,                                             //
    a_buffer_allocator allocator_type_ = std::allocator<element_type_>> //
class growing_buffer {
  public:
    using element_t = element_type_;
    using allocator_t = typename std::allocator_traits<allocator_type_>::template rebind_alloc<element_type_>;

    static_assert(std::is_nothrow_move_constructible<element_t>() && std::is_nothrow_destructible<element_t>(),
                  "Elements relocate on growth and die in `reset`, so neither may throw");

    using value_type = element_t;

  private:
    element_t* elements_;
    std::size_t size_;
    std::size_t capacity_;
    [[no_unique_address]] allocator_t allocator_;

  public:

    /** Every buffer names its allocator; nothing is placed by default. */
    growing_buffer() = delete;

    /** The process-wide allocator, for a buffer no arena or domain owns. */
    explicit growing_buffer(global_allocator_t) noexcept
        requires std::default_initializable<allocator_type_>
        : growing_buffer(allocator_type_ {}) {}

    /** Takes the caller's allocator in its own element type; the rebind to @c element_t
     *  happens here, so no consumer spells @c allocator_traits itself. */
    explicit growing_buffer(allocator_type_ const& allocator) noexcept
        : elements_(nullptr), size_(0), capacity_(0), allocator_(allocator) {}

    /** Qualified, since an element type from @c std drags @c std::exchange into the
     *  overload set through argument-dependent lookup and makes the call ambiguous. */
    growing_buffer(growing_buffer&& other) noexcept
        : elements_(util::exchange(other.elements_, nullptr)), size_(util::exchange(other.size_, 0)),
          capacity_(util::exchange(other.capacity_, 0)), allocator_(std::move(other.allocator_)) {}

    growing_buffer& operator=(growing_buffer&& other) noexcept {
        std::swap(elements_, other.elements_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
        std::swap(allocator_, other.allocator_);
        return *this;
    }

    growing_buffer(growing_buffer const&) = delete;
    growing_buffer& operator=(growing_buffer const&) = delete;

    ~growing_buffer() noexcept { reset(); }

    /** Bytes this buffer currently occupies. */
    std::size_t memory_usage() const noexcept { return capacity_ * sizeof(element_t); }

    void reset() noexcept {
        clear();
        // The annotation contract: full addressability returns before the storage does.
        annotate_container(elements_, elements_ + capacity_, elements_, elements_ + capacity_);
        if (elements_) allocator_.deallocate(elements_, capacity_);
        elements_ = nullptr;
        capacity_ = 0;
    }

    /** Forgets the storage without destroying its elements or calling the allocator, for memory
     *  whose device was lost. */
    void abandon() noexcept {
        annotate_container(elements_, elements_ + capacity_, elements_ + size_, elements_ + capacity_);
        elements_ = nullptr;
        size_ = 0;
        capacity_ = 0;
    }

    inline void clear() noexcept {
        if constexpr (!std::is_trivially_destructible<element_t>())
            for (std::size_t position = 0; position != size_; ++position) elements_[position].~element_t();
        annotate_container(elements_, elements_ + capacity_, elements_ + size_, elements_);
        size_ = 0;
    }

    inline bool empty() const noexcept { return !size_; }
    inline std::size_t size() const noexcept { return size_; }
    inline std::size_t capacity() const noexcept { return capacity_; }

    inline element_t& operator[](std::size_t position) noexcept { return elements_[position]; }
    inline element_t const& operator[](std::size_t position) const noexcept { return elements_[position]; }
    inline element_t& front() noexcept { return elements_[0]; }
    inline element_t const& front() const noexcept { return elements_[0]; }
    inline element_t& back() noexcept { return elements_[size_ - 1]; }
    inline element_t const& back() const noexcept { return elements_[size_ - 1]; }
    inline element_t* begin() noexcept { return elements_; }
    inline element_t* end() noexcept { return elements_ + size_; }
    inline element_t const* begin() const noexcept { return elements_; }
    inline element_t const* end() const noexcept { return elements_ + size_; }
    inline element_t* data() noexcept { return elements_; }
    inline element_t const* data() const noexcept { return elements_; }

    /**
     *  @brief Grows capacity to at least @p new_capacity, rounding up to a power of two and
     *      at least doubling, so a repeatedly-growing loop amortizes. Live elements survive.
     *
     *  @par Statuses:
     *  - @c overflow_k The rounded capacity wraps.
     */
    status_t reserve(std::size_t new_capacity) noexcept {
        if (new_capacity <= capacity_) return status_code_t::success_k;

        if (ceil2(new_capacity) == 0) return status_code_t::overflow_k;
        return reserve_exactly(max_of<std::size_t>(reserved_capacity(new_capacity), capacity_ * 2u));
    }

    /** Grows capacity to exactly @p new_capacity, without the rounding @ref reserve applies -
     *  the sizing form for a table whose extent the caller already knows and then freezes. */
    status_t reserve_exactly(std::size_t new_capacity) noexcept {
        if (new_capacity <= capacity_) return status_code_t::success_k;
        if (wraps_on_multiply(new_capacity, sizeof(element_t))) return status_code_t::overflow_k;
        auto new_elements = allocator_.allocate(new_capacity);
        if (!new_elements) return status_code_t::out_of_memory_k;

        // A fresh region arrives fully addressable, so poison its slack first; the used
        // prefix stays open for the relocating constructions below.
        annotate_container(new_elements, new_elements + new_capacity, new_elements + new_capacity,
                           new_elements + size_);
        for (std::size_t position = 0; position != size_; ++position) {
            new (new_elements + position) element_t(std::move(elements_[position]));
            elements_[position].~element_t();
        }
        annotate_container(elements_, elements_ + capacity_, elements_ + size_, elements_ + capacity_);
        if (elements_) allocator_.deallocate(elements_, capacity_);

        elements_ = new_elements;
        capacity_ = new_capacity;
        return status_code_t::success_k;
    }

    /** Sizes to exactly @p count value-initialized elements, discarding any prior contents and
     *  growing past the current capacity only. One @c memset zero-fills trivial elements. */
    status_t resize(std::size_t count) noexcept {
        clear();
        if (count == 0) return status_code_t::success_k;
        if (status_t const sized = reserve_exactly(count); failed(sized)) return sized;
        annotate_container(elements_, elements_ + capacity_, elements_ + size_, elements_ + count);
        if constexpr (std::is_trivially_default_constructible<element_t>())
            std::memset(static_cast<void*>(elements_), 0, count * sizeof(element_t));
        else
            for (std::size_t position = 0; position != count; ++position) new (elements_ + position) element_t();
        size_ = count;
        return status_code_t::success_k;
    }

    /**
     *  @brief Like @ref resize, but skips the zero fill so the caller owns the first touch.
     *  @note Implicit-lifetime element types only - nothing is constructed, so every element must
     *      be written before it is read.
     */
    status_t resize_uninitialized(std::size_t count) noexcept {
        clear();
        if (count == 0) return status_code_t::success_k;
        if (status_t const sized = reserve_exactly(count); failed(sized)) return sized;
        extend_uninitialized(count);
        return status_code_t::success_k;
    }

    /** Moves the fill to @p count within reserved capacity, leaving the bytes untouched -
     *  never allocates, never fails. This is the slice an arena hands out, where value-
     *  constructing the run would cost a pass over every slice handed out. */
    inline void extend_uninitialized(std::size_t count) noexcept {
        // Trivially copyable types begin their lifetime with the first write, even NumKong's
        // scalars, whose default constructor zeroes.
        static_assert(std::is_trivially_copyable<element_t>(),
                      "Uninitialized storage is only safe for implicit-lifetime element types");
        annotate_container(elements_, elements_ + capacity_, elements_ + size_, elements_ + count);
        size_ = count;
    }

    /** Appends @p element into pre-reserved capacity - the hot-path form. */
    inline void push_back_reserved(element_t element) noexcept {
        annotate_container(elements_, elements_ + capacity_, elements_ + size_, elements_ + size_ + 1);
        new (elements_ + size_) element_t(std::move(element));
        ++size_;
    }

    /**
     *  @brief Appends @p element, doubling capacity when full. @ref push_back_reserved is the form
     *      for a loop that reserved its whole extent up front.
     *
     *  @par Statuses:
     *  - @c overflow_k The rounded capacity wraps.
     */
    inline status_t push_back(element_t element) noexcept {
        if (size_ == capacity_)
            if (status_t const grown = reserve(size_ + 1); failed(grown)) return grown;
        push_back_reserved(std::move(element));
        return status_code_t::success_k;
    }

    inline element_t pop_back() noexcept {
        element_t popped = std::move(elements_[--size_]);
        elements_[size_].~element_t();
        annotate_container(elements_, elements_ + capacity_, elements_ + size_ + 1, elements_ + size_);
        return popped;
    }

    /** Moves the live fill to @p count within reserved capacity, value-constructing
     *  growth and destroying shrinkage; never allocates. Instantiates only for
     *  default-constructible elements. */
    inline void resize_reserved(std::size_t count) noexcept {
        std::size_t const previous = size_;
        for (; size_ > count; --size_) elements_[size_ - 1].~element_t();
        annotate_container(elements_, elements_ + capacity_, elements_ + previous, elements_ + count);
        for (; size_ < count; ++size_) new (elements_ + size_) element_t();
    }
};

#pragma endregion Shared Growing Buffer

#pragma region Shared Growing Arena

/** Per-thread bump arena: reservations bump inside the newest chunk, and one that cannot fit them
 *  stays alive under its slices while a chunk at least twice as wide opens - so addresses never
 *  move and slices outlive growth. The rewind keeps the widest chunk and drops the ones it outgrew;
 *  releasing a slice does nothing, the rewind is the release. The live chunks never span more than
 *  the arena's limit together. */
template <a_buffer_allocator upstream_allocator_ = std::allocator<byte_t>>
class growing_arena {
    using upstream_t = typename std::allocator_traits<upstream_allocator_>::template rebind_alloc<std::byte>;
    using chunk_t = growing_buffer<std::byte, upstream_t>;

    /** Each chunk at least doubles the one it outgrew, so no more are alive at once than a byte
     *  count has bits. */
    static constexpr std::size_t max_chunks_k = std::numeric_limits<std::size_t>::digits;

    /** The first @c chunks_count_ are live, oldest first, and reservations bump the last of them.
     *  The rest hold nothing, so no chunk takes a record from any heap. */
    std::array<chunk_t, max_chunks_k> chunks_;

    /** How many of @c chunks_ hold a chunk. */
    std::size_t chunks_count_ = 0;

    /** Places every chunk - the thread's memory domain. */
    [[no_unique_address]] upstream_t upstream_;

    /** Bytes the live chunks may span together, past which growth is refused. */
    std::size_t limit_ = (std::numeric_limits<std::size_t>::max)();

  public:

    /** Every arena names its upstream allocator; nothing is placed by default. */
    growing_arena() = delete;

    /** The process-wide allocator, for an arena no memory domain owns. */
    explicit growing_arena(global_allocator_t) noexcept
        requires std::default_initializable<upstream_t>
        : growing_arena(upstream_t {}) {}
    explicit growing_arena(upstream_t upstream, std::size_t limit = (std::numeric_limits<std::size_t>::max)()) noexcept
        : chunks_(empty_chunks_(upstream, std::make_index_sequence<max_chunks_k> {})), upstream_(upstream),
          limit_(limit) {}

    /** The allocator every chunk of this arena comes from. */
    upstream_t const& upstream() const noexcept { return upstream_; }
    growing_arena(growing_arena&& other) noexcept
        : chunks_(std::move(other.chunks_)), chunks_count_(util::exchange(other.chunks_count_, 0)),
          upstream_(other.upstream_), limit_(other.limit_) {}
    growing_arena& operator=(growing_arena&& other) noexcept {
        std::swap(chunks_, other.chunks_);
        std::swap(chunks_count_, other.chunks_count_);
        std::swap(upstream_, other.upstream_);
        std::swap(limit_, other.limit_);
        return *this;
    }

    /** Bytes across chunks. */
    std::size_t capacity() const noexcept {
        std::size_t bytes = 0;
        for (std::size_t chunk = 0; chunk != chunks_count_; ++chunk) bytes += chunks_[chunk].capacity();
        return bytes;
    }

    /** Bytes handed out across chunks, the padding before every slice included. */
    std::size_t size() const noexcept {
        std::size_t bytes = 0;
        for (std::size_t chunk = 0; chunk != chunks_count_; ++chunk) bytes += chunks_[chunk].size();
        return bytes;
    }

    /** Opens the seed chunk at @p bytes, the width every later chunk doubles from; a
     *  seeded arena answers in one compare. */
    status_t reserve_exactly(std::size_t bytes) noexcept {
        if (chunks_count_) return status_code_t::success_k;
        return grow_(bytes);
    }

    /**
     *  @brief Makes room for @p bytes in one chunk, so allocations whose sizes and paddings sum to
     *      no more than that never grow the arena.
     *
     *  With nothing handed out, it frees what it holds and takes exactly @p bytes. With live slices
     *  it keeps their chunks and opens one at least twice as wide as the last, and wide enough for
     *  everything handed out since the rewind plus @p bytes. So a call repeated with the same
     *  reservations allocates nothing from its third run on, and its rewind keeps less than twice
     *  what the call reserved. A reservation of zero bytes never allocates.
     *
     *  @par Statuses:
     *  - @c out_of_memory_k The limit, tested before anything is freed, or the upstream refused.
     */
    status_t reserve(std::size_t bytes) noexcept {
        if (chunks_count_) {
            chunk_t const& newest = chunks_[chunks_count_ - 1];
            if (newest.capacity() - newest.size() >= bytes) return status_code_t::success_k;
        }
        if (!bytes) return status_code_t::success_k;
        std::size_t const kept = size() ? capacity() : 0;
        if (bytes > limit_ - kept) return {status_code_t::out_of_memory_k, "Arena would pass its scratch limit"};
        if (!kept) reset();
        std::size_t const last_width = chunks_count_ ? chunks_[chunks_count_ - 1].capacity() : 0;
        std::size_t const available = limit_ - capacity(), live = size();
        std::size_t const doubled = last_width > available / 2 ? available : last_width * 2;
        std::size_t const whole = live > available - bytes ? available : live + bytes;
        return grow_(max_of(doubled, whole));
    }

    /** Hands out @p bytes on an @p alignment boundary from the newest chunk, growing by one at
     *  least twice as wide, or as wide as the limit leaves, when it cannot fit them; null when the
     *  limit or the upstream refuses. */
    std::byte* allocate(std::size_t bytes, std::size_t alignment) noexcept {
        if (!alignment) return nullptr;
        if (chunks_count_)
            if (std::byte* const slice = slice_(chunks_[chunks_count_ - 1], bytes, alignment)) return slice;
        std::size_t const last_width = chunks_count_ ? chunks_[chunks_count_ - 1].capacity() : 0;
        std::size_t const available = limit_ - capacity(), padding = alignment - 1;
        if (bytes > available || padding > available - bytes) return nullptr;
        std::size_t const doubled = last_width > available / 2 ? available : last_width * 2;
        if (failed(grow_(max_of(doubled, max_of<std::size_t>(bytes + padding, 1))))) return nullptr;
        return slice_(chunks_[chunks_count_ - 1], bytes, alignment);
    }

    /** Rewinds the newest chunk and drops the ones it outgrew, so the next call starts at
     *  the high-water mark. */
    void clear() noexcept {
        if (!chunks_count_) return;
        if (chunks_count_ > 1) std::swap(chunks_[0], chunks_[chunks_count_ - 1]);
        for (std::size_t chunk = 1; chunk != chunks_count_; ++chunk) chunks_[chunk].reset();
        chunks_count_ = 1;
        chunks_[0].clear();
    }

    /** Releases every chunk. */
    void reset() noexcept {
        for (std::size_t chunk = 0; chunk != chunks_count_; ++chunk) chunks_[chunk].reset();
        chunks_count_ = 0;
    }

    /** Forgets every chunk without returning it upstream, for memory whose device was lost. The
     *  arena is then empty as after a reset, with its limit and upstream as they were. */
    void abandon() noexcept {
        for (std::size_t chunk = 0; chunk != chunks_count_; ++chunk) chunks_[chunk].abandon();
        chunks_count_ = 0;
    }

    /** Whether @p pointer lies inside any chunk, which the next rewind reuses or frees. */
    bool contains(void const* pointer) const noexcept {
        std::uintptr_t const address = reinterpret_cast<std::uintptr_t>(pointer);
        for (std::size_t chunk = 0; chunk != chunks_count_; ++chunk) {
            std::uintptr_t const first = reinterpret_cast<std::uintptr_t>(chunks_[chunk].data());
            if (address >= first && address < first + chunks_[chunk].capacity()) return true;
        }
        return false;
    }

  private:

    /** Every chunk empty over @p upstream, one per index. */
    template <std::size_t... indices_>
    static std::array<chunk_t, max_chunks_k> empty_chunks_(upstream_t const& upstream,
                                                           std::index_sequence<indices_...>) noexcept {
        return {{(static_cast<void>(indices_), chunk_t {upstream})...}};
    }

    /** Grows by a chunk of @p width bytes, the newest from now on, the old ones kept behind. */
    status_t grow_(std::size_t width) noexcept {
        if (chunks_count_ == max_chunks_k) return status_code_t::out_of_memory_k;
        if (width > limit_ - capacity()) return {status_code_t::out_of_memory_k, "Arena would pass its scratch limit"};
        if (status_t const sized = chunks_[chunks_count_].reserve_exactly(width); failed(sized)) return sized;
        ++chunks_count_;
        return status_code_t::success_k;
    }

    /** The address-aligned slice at the end of @p chunk, or null when it cannot fit @p bytes. */
    static std::byte* slice_(chunk_t& chunk, std::size_t bytes, std::size_t alignment) noexcept {
        // Aligned by address, not by offset: the upstream only promises what `malloc` does.
        std::uintptr_t const cursor = reinterpret_cast<std::uintptr_t>(chunk.data() + chunk.size());
        std::size_t const remainder = cursor % alignment;
        std::size_t const padding = remainder ? alignment - remainder : 0;
        std::size_t const available = chunk.capacity() - chunk.size();
        if (padding > available || bytes > available - padding) return nullptr;
        chunk.extend_uninitialized(chunk.size() + padding + bytes);
        return chunk.data() + chunk.size() - bytes;
    }
};

#pragma endregion Shared Growing Arena

#pragma region Driver Allocators

struct cuda_api_t;
struct hip_api_t;
struct metal_context_t;

/** The memory a driver allocator places its blocks in. */
enum class driver_memory_t : std::uint8_t {

    /** The memory of one device. */
    device_k,

    /** Host memory the driver page-locks for one device. */
    pinned_k,

    /** Memory the host and the device both reach. */
    unified_k,
};

/** Allocates @p bytes of @p memory on @p device through its driver, ordered on no stream, or
 *  answers null. What the calling thread had current stays as it was, and the vendors' headers
 *  define the function. */
inline void* allocate_memory(cuda_api_t const& api, int device, driver_memory_t memory, std::size_t bytes) noexcept;

/** Allocates as the overload for NVIDIA does, through AMD's runtime. */
inline void* allocate_memory(hip_api_t const& api, int device, driver_memory_t memory, std::size_t bytes) noexcept;

/** Allocates as the overload for NVIDIA does, through Apple's Metal. */
inline void* allocate_memory(metal_context_t& context, int device, driver_memory_t memory, std::size_t bytes) noexcept;

/** Frees @p pointer, which @c allocate_memory answered for the same @p device and @p memory and
 *  nothing queued uses, answering whether the driver did. */
inline bool free_memory(cuda_api_t const& api, int device, driver_memory_t memory, void* pointer) noexcept;

/** Frees as the overload for NVIDIA does, through AMD's runtime. */
inline bool free_memory(hip_api_t const& api, int device, driver_memory_t memory, void* pointer) noexcept;

/** Frees as the overload for NVIDIA does, through Apple's Metal. */
inline bool free_memory(metal_context_t& context, int device, driver_memory_t memory, void* pointer) noexcept;

/** Allocates @p memory_ of one device through its driver, which outlives every executor, so an
 *  arena frees its chunks after the executor that made it closed. */
template <typename value_type_, typename driver_type_, driver_memory_t memory_>
struct driver_allocator {
    using value_type = value_type_;

    template <typename other_type_>
    struct rebind {
        using other = driver_allocator<other_type_, driver_type_, memory_>;
    };

    /** The vendor's driver table, or Apple's device context, or null to refuse every request. */
    driver_type_* driver = nullptr;

    /** The vendor's ordinal of the device. */
    int device = 0;

    /** Where a refused free is reported, or null for nowhere. */
    status_t* refused = nullptr;

    driver_allocator() noexcept = default;
    driver_allocator(driver_type_& driver, int device, status_t* refused = nullptr) noexcept
        : driver(&driver), device(device), refused(refused) {}

    /** The rebinding @c std::allocator_traits performs, over the same driver and device. */
    template <typename other_type_>
    driver_allocator(driver_allocator<other_type_, driver_type_, memory_> const& other) noexcept
        : driver(other.driver), device(other.device), refused(other.refused) {}

    value_type_* allocate(std::size_t count) noexcept {
        if (!driver) return nullptr;
        return static_cast<value_type_*>(allocate_memory(*driver, device, memory_, count * sizeof(value_type_)));
    }
    void deallocate(value_type_* pointer, std::size_t) noexcept {
        if (!free_memory(*driver, device, memory_, pointer) && refused)
            *refused = {status_code_t::device_k, "The driver refused to free a chunk"};
    }
};

template <typename value_type_ = byte_t>
using cuda_driver_allocator = driver_allocator<value_type_, cuda_api_t const, driver_memory_t::device_k>;
template <typename value_type_ = byte_t>
using cuda_pinned_allocator = driver_allocator<value_type_, cuda_api_t const, driver_memory_t::pinned_k>;
template <typename value_type_ = byte_t>
using cuda_unified_allocator = driver_allocator<value_type_, cuda_api_t const, driver_memory_t::unified_k>;
template <typename value_type_ = byte_t>
using hip_driver_allocator = driver_allocator<value_type_, hip_api_t const, driver_memory_t::device_k>;
template <typename value_type_ = byte_t>
using hip_pinned_allocator = driver_allocator<value_type_, hip_api_t const, driver_memory_t::pinned_k>;
template <typename value_type_ = byte_t>
using hip_unified_allocator = driver_allocator<value_type_, hip_api_t const, driver_memory_t::unified_k>;
template <typename value_type_ = byte_t>
using metal_unified_allocator = driver_allocator<value_type_, metal_context_t, driver_memory_t::unified_k>;

/** The memory of an arena on one NVIDIA device. */
using cuda_driver_arena_t = growing_arena<cuda_driver_allocator<>>;

/** Host memory NVIDIA's driver page-locks for one device, whose copies and kernels reach it. */
using cuda_pinned_arena_t = growing_arena<cuda_pinned_allocator<>>;

/** Memory the host and one NVIDIA device both reach, as StringZilla's device engines read what the
 *  host lays out. */
using cuda_unified_arena_t = growing_arena<cuda_unified_allocator<>>;

/** The memory of an arena on one AMD device. */
using hip_driver_arena_t = growing_arena<hip_driver_allocator<>>;

/** Host memory AMD's runtime page-locks for one device, whose copies and kernels reach it. */
using hip_pinned_arena_t = growing_arena<hip_pinned_allocator<>>;

/** Memory the host and one AMD device both reach, as StringZilla's device engines read what the
 *  host lays out. */
using hip_unified_arena_t = growing_arena<hip_unified_allocator<>>;

/** The memory of an arena on one Apple device, all of it unified. */
using metal_unified_arena_t = growing_arena<metal_unified_allocator<>>;

#pragma endregion Driver Allocators

#pragma region Host Pages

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

#pragma endregion Host Pages

/** All an arena may be, host pages until an executor places it. */
using arena_memory_t = std::variant<pageable_arena_t, cuda_driver_arena_t, hip_driver_arena_t, metal_unified_arena_t,
                                    cuda_pinned_arena_t, hip_pinned_arena_t>;

} // namespace unum::ustore::utilities
