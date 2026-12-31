/**
 *  @file test/utilities/ram_buffers.cpp
 *  @author Ash Vardanian
 *  @date October 16, 2026
 *  @brief Unit tests of the arenas in @c ustore/utilities/ram_buffers.hpp: chunk growth, alignment,
 *      rewinding, the allocator SmashTable's containers take, the column of strings exported as a
 *      tape, the @c expected of a move-only value the GPU executors answer, and the memory they
 *      keep when a stand-in driver fails a wait or refuses an unpin.
 *
 *  The suite links no engine, only the header target and ForkUnion's allocator, so it checks the templates apart from
 *  any call routed through the C ABI.
 */
#undef NDEBUG // ! A test's oracle must stay live in every build

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint32_t`, `std::uintptr_t`
#include <cstdlib> // `std::malloc`, `std::free`
#include <cstring> // `std::memcmp`

#include <array>       // `std::array`
#include <filesystem>  // `std::filesystem::temp_directory_path`
#include <limits>      // `std::numeric_limits`
#include <span>        // `std::span`
#include <string_view> // `std::string_view`
#include <utility>     // `std::exchange`, `std::in_range`, `std::swap`

#include <smashtable/basic_vector.hpp> // `st::vector`

#include "ustore/blobs/vram_nvidia_compaction.cuh" // `stream_drain`
#include "ustore/utilities/blocking_files.hpp" // `open_native_file`, `close_native_file`, `read_native_file`, `write_native_file`, `truncate_native_file`, `join_path`
#include "ustore/utilities/ram_buffers.hpp" // `arena_allocate`, `arena_grow`, `arena_allocator`, `growing_strings`
#include "ustore/utilities/ram_device.hpp"  // `memory_domain_near_drives`, `no_memory_domain_k`
#include "ustore/utilities/types.hpp"       // `bytes_of`, `chars_of`, `expected`, `status_t`
#include "ustore/utilities/tapes.hpp"       // `assemble_tape`, `tape_source_t`
#include "ustore/utilities/vram_device.hpp" // `cuda_executor_t`, `hip_executor_t`, `cuda_driver_allocator`

#include "harness.hpp" // `run_test_case`, `expect_true`, `expect_equal`, `expect_status`

using namespace unum::ustore;
using namespace unum::ustore::test;

namespace unum::ustore::test {

/** An arena on the first memory domain, freed with every chunk it grew when the test ends. */
class scoped_arena_t {
    ustore_arena_t arena_ = util::allocate_unique<ustore_arena_handle_t>(st::default_allocator_t {}).release();

  public:
    scoped_arena_t() noexcept = default;
    scoped_arena_t(scoped_arena_t const&) = delete;
    scoped_arena_t& operator=(scoped_arena_t const&) = delete;
    ~scoped_arena_t() noexcept { util::arena_free(arena_); }

    operator ustore_arena_t() const noexcept { return arena_; }
    ustore_arena_handle_t* operator->() const noexcept { return arena_; }
};

/** How many chunks the chain of @p arena holds. */
std::size_t chunks_in(ustore_arena_t arena) noexcept {
    std::size_t count = 0;
    for (util::pageable_chunk_t const* chunk = util::pageable_arena_of(arena)->newest; chunk; chunk = chunk->previous)
        ++count;
    return count;
}

/** Sizes round at zero, at multiples and beside them, and within one divisor of the largest size,
 *  where adding the divisor first would wrap to a small one. */
void test_sizes_round_near_the_limit() {
    constexpr std::size_t limit = (std::numeric_limits<std::size_t>::max)();
    for (std::size_t const divisor : {1u, 7u, 8u, 64u}) {
        expect_equal(util::divide_round_up(std::size_t {0}, divisor), 0u);
        expect_equal(util::divide_round_up(3 * divisor, divisor), 3u);
        expect_equal(util::divide_round_up(3 * divisor + 1, divisor), 4u);
        expect_equal(util::divide_round_up(limit, divisor), limit / divisor + (limit % divisor != 0));
        expect_equal(util::round_up_to_multiple(std::size_t {0}, divisor), 0u);
        expect_equal(util::round_up_to_multiple(3 * divisor, divisor), 3 * divisor);
        expect_equal(util::round_up_to_multiple(3 * divisor + 1, divisor), 4 * divisor);
        expect_equal(util::round_down_to_multiple(4 * divisor - 1, divisor), 3 * divisor);
        expect_equal(util::round_down_to_multiple(limit, divisor), limit - limit % divisor);
        expect_equal(util::round_up_to_multiple(limit, divisor), limit - limit % divisor);
    }
    using aligned_t = util::aligned_allocator<std::uint32_t, 4096>;
    expect_equal(aligned_t::aligned_bytes(0), 0u);
    expect_equal(aligned_t::aligned_bytes(1), 4096u);
    expect_equal(aligned_t::aligned_bytes(1024), 4096u);
    expect_equal(aligned_t::aligned_bytes(1025), 8192u);
}

/** Every allocation lands aligned, the first chunk spans one page, and the empty and the arena-less
 *  requests stand apart. */
void test_arena_alignment() {
    scoped_arena_t arena;

    auto [nothing, nothing_status] = util::arena_allocate<std::uint32_t>(arena, 0);
    expect_status(nothing_status, util::status_code_t::success_k);
    expect_true(nothing.empty());
    expect_equal(chunks_in(arena), 0u);

    expect_status(util::arena_allocate<std::uint32_t>(nullptr, 1), util::status_code_t::invalid_argument_k);

    for (std::size_t count : {1u, 3u, 17u, 100u}) {
        auto [run, status] = util::arena_allocate<std::uint32_t>(arena, count);
        expect_status(status, util::status_code_t::success_k);
        expect_equal(run.size(), count);
        expect_equal(reinterpret_cast<std::uintptr_t>(run.data()) % util::arena_alignment_k, 0u);
    }
    expect_equal(chunks_in(arena), 1u);
    expect_equal(util::pageable_arena_of(arena)->newest->capacity, util::arena_page_bytes_k);

    auto [bits, bits_status] = util::arena_allocate_bits(arena, 13);
    expect_status(bits_status, util::status_code_t::success_k);
    expect_equal(bits.size(), 2u);
    expect_true(bits[0] == 0 && bits[1] == 0);
}

/** A request past the newest chunk opens one at least twice its size, and a rewind keeps only the
 *  newest chunk. */
void test_arena_growth_and_rewind() {
    scoped_arena_t arena;

    auto [first, first_status] = util::arena_allocate<util::byte_t>(arena, 100);
    expect_status(first_status, util::status_code_t::success_k);
    std::size_t const first_capacity = util::pageable_arena_of(arena)->newest->capacity;

    auto [large, large_status] = util::arena_allocate<util::byte_t>(arena, 3 * util::arena_page_bytes_k);
    expect_status(large_status, util::status_code_t::success_k);
    expect_equal(large.size(), 3 * util::arena_page_bytes_k);
    expect_equal(chunks_in(arena), 2u);
    expect_true(util::pageable_arena_of(arena)->newest->capacity >= 2 * first_capacity);
    expect_equal(util::pageable_arena_of(arena)->newest->capacity % util::arena_page_bytes_k, 0u);

    std::size_t const newest_capacity = util::pageable_arena_of(arena)->newest->capacity;
    util::arena_rewind(arena);
    expect_equal(chunks_in(arena), 1u);
    expect_equal(util::pageable_arena_of(arena)->newest->capacity, newest_capacity);
    expect_equal(util::pageable_arena_of(arena)->newest->used, sizeof(util::pageable_chunk_t));

    // Oversized counts and near-SIZE_MAX lengths must fail before allocating or wrapping.
    constexpr std::size_t max_size_k = (std::numeric_limits<std::size_t>::max)();
    expect_status(util::arena_allocate<std::uint64_t>(arena, max_size_k / sizeof(std::uint64_t) + 1),
                  util::status_code_t::out_of_memory_k);
    expect_status(util::arena_allocate<util::byte_t>(arena, max_size_k - 16), util::status_code_t::out_of_memory_k);
    expect_status(util::arena_allocate<util::byte_t>(arena, max_size_k), util::status_code_t::out_of_memory_k);
    expect_equal(chunks_in(arena), 1u);
}

/** Growing the newest allocation extends it in place, while growing an older one copies it to the end. */
void test_arena_grow_in_place() {
    scoped_arena_t arena;

    auto [older, older_status] = util::arena_allocate<std::uint32_t>(arena, 4);
    expect_status(older_status, util::status_code_t::success_k);
    for (std::size_t index = 0; index != older.size(); ++index) older[index] = static_cast<std::uint32_t>(index);

    auto [newest, newest_status] = util::arena_allocate<std::uint32_t>(arena, 4);
    expect_status(newest_status, util::status_code_t::success_k);
    auto [extended, extended_status] = util::arena_grow(arena, newest, 4);
    expect_status(extended_status, util::status_code_t::success_k);
    expect_true(extended.data() == newest.data());
    expect_equal(extended.size(), 8u);

    std::size_t const used_before = util::pageable_arena_of(arena)->newest->used;
    constexpr std::size_t max_elements_k = (std::numeric_limits<std::size_t>::max)() / sizeof(std::uint32_t);
    auto [overflowed, overflow_status] = util::arena_grow(arena, extended, max_elements_k - extended.size() + 1);
    expect_status(overflow_status, util::status_code_t::out_of_memory_k);
    expect_equal(util::pageable_arena_of(arena)->newest->used, used_before);

    auto [moved, moved_status] = util::arena_grow(arena, older, 4);
    expect_status(moved_status, util::status_code_t::success_k);
    expect_true(moved.data() != older.data());
    expect_equal(moved.size(), 8u);
    for (std::size_t index = 0; index != older.size(); ++index)
        expect_equal(moved[index], static_cast<std::uint32_t>(index));

    std::array<std::uint32_t const, 3> const copied_values {7, 8, 9};
    auto [copied, copied_status] = util::arena_copy<std::uint32_t>(arena, copied_values);
    expect_status(copied_status, util::status_code_t::success_k);
    expect_true(std::memcmp(copied.data(), copied_values.data(), sizeof(copied_values)) == 0);
}

/** A SmashTable vector grows inside an arena through @c arena_allocator, and a null arena refuses to grow it. */
void test_arena_allocator_vector() {
    scoped_arena_t arena;

    st::vector<std::uint32_t, util::arena_allocator<std::uint32_t>> numbers {
        util::arena_allocator<std::uint32_t> {arena}};
    for (std::uint32_t number = 0; number != 5000; ++number)
        expect_status(util::growth_status(numbers.emplace_back(number)), util::status_code_t::success_k);
    expect_equal(numbers.size(), 5000u);
    for (std::uint32_t number = 0; number != 5000; ++number) expect_equal(numbers[number], number);
    expect_true(chunks_in(arena) > 1);

    st::vector<std::uint32_t, util::arena_allocator<std::uint32_t>> refused {util::arena_allocator<std::uint32_t> {}};
    expect_status(util::growth_status(refused.emplace_back(1u)), util::status_code_t::out_of_memory_k);
}

/** A column of strings keeps empty strings and embedded zeros, and exports into the arena as a 32-bit tape. */
void test_growing_strings_export() {
    scoped_arena_t scratch;
    scoped_arena_t outputs;

    std::array<std::string_view, 4> const texts {"alpha", "", std::string_view {"zero\0byte", 9}, "omega"};
    util::growing_strings<util::arena_allocator<util::byte_t>> column {util::arena_allocator<util::byte_t> {scratch}};
    expect_equal(column.size(), 0u);
    for (std::string_view text : texts)
        expect_status(column.push_back(util::bytes_of(text)), util::status_code_t::success_k);
    expect_equal(column.size(), texts.size());
    for (std::size_t index = 0; index != texts.size(); ++index)
        expect_true(util::chars_of(column[index]) == texts[index]);

    ustore_strings_view_t const tape = column.tape();
    expect_true(tape.layout == ustore_strings_layout_u64_tape_k);
    expect_equal(tape.data.u64_tape.offsets[texts.size()], 19u);

    ustore_strings_view_t exported {};
    expect_status(column.export_into(outputs, exported), util::status_code_t::success_k);
    expect_true(exported.layout == ustore_strings_layout_u32_tape_k);
    std::uint32_t const* const offsets = exported.data.u32_tape.offsets;
    for (std::size_t index = 0; index != texts.size(); ++index) {
        std::string_view const read {reinterpret_cast<char const*>(exported.data.u32_tape.data) + offsets[index],
                                     offsets[index + 1] - offsets[index]};
        expect_true(read == texts[index]);
    }

    ustore_strings_view_t untouched {};
    util::growing_strings<util::arena_allocator<util::byte_t>> empty {util::arena_allocator<util::byte_t> {scratch}};
    expect_status(empty.export_into(outputs, untouched), util::status_code_t::success_k);
    expect_true(untouched.data.u32_tape.offsets == nullptr);
}

/** A tape laid out of many strings, every third empty, holds every string at its offset, at either offset width, and
 *  a tape of no strings is its zero offset alone. */
void test_assemble_tape_lays_out_both_widths() {
    constexpr std::size_t count_k = 1000;
    std::array<util::byte_t, 64> pattern {};
    for (std::size_t index = 0; index != pattern.size(); ++index)
        pattern[index] = static_cast<util::byte_t>(index * 7 + 1);
    auto const length_of = [](std::size_t index) noexcept -> std::uint64_t { return index % 3 ? index % 61 + 1 : 0; };
    auto const sources = [&](std::size_t index) noexcept {
        return util::tape_source_t {length_of(index) ? pattern.data() + index % 3 : nullptr, length_of(index)};
    };
    std::uint64_t total = 0;
    for (std::size_t index = 0; index != count_k; ++index) total += length_of(index);

    st::vector<util::byte_t> bytes;
    st::vector<std::uint32_t> narrow;
    st::vector<std::uint64_t> wide;
    expect_true(bytes.resize(static_cast<std::size_t>(total)) == st::status_t::success_k);
    expect_true(narrow.resize(count_k + 1) == st::status_t::success_k);
    if (!expect_true(wide.resize(count_k + 1) == st::status_t::success_k)) return;

    util::assemble_tape(count_k, sources, std::span<std::uint64_t> {wide}, std::span<util::byte_t> {bytes});
    std::size_t misplaced = 0;
    std::uint64_t expected_offset = 0;
    for (std::size_t index = 0; index != count_k; ++index) {
        misplaced += wide[index] != expected_offset;
        misplaced += std::memcmp(bytes.data() + wide[index], pattern.data() + index % 3,
                                 static_cast<std::size_t>(length_of(index))) != 0;
        expected_offset += length_of(index);
    }
    expect_equal(misplaced, std::size_t {0});
    expect_equal(wide[count_k], total);

    st::vector<util::byte_t> narrow_bytes;
    if (!expect_true(narrow_bytes.resize(static_cast<std::size_t>(total)) == st::status_t::success_k)) return;
    util::assemble_tape(count_k, sources, std::span<std::uint32_t> {narrow}, std::span<util::byte_t> {narrow_bytes});
    std::size_t differing = 0;
    for (std::size_t index = 0; index <= count_k; ++index) differing += narrow[index] != wide[index];
    expect_equal(differing, std::size_t {0});
    expect_true(std::memcmp(narrow_bytes.data(), bytes.data(), bytes.size()) == 0);

    std::array<std::uint32_t, 1> none {7};
    util::assemble_tape(0, sources, std::span<std::uint32_t> {none}, std::span<util::byte_t> {});
    expect_equal(none[0], 0u);
}

/** A move-only value with no state but whether it holds anything, as a claim on an executor is. */
class move_only_hold_t {
  public:
    move_only_hold_t() noexcept = default;
    explicit move_only_hold_t(std::uint32_t word) noexcept : word_(word) {}
    move_only_hold_t(move_only_hold_t&& other) noexcept : word_(std::exchange(other.word_, 0u)) {}
    move_only_hold_t& operator=(move_only_hold_t&& other) noexcept {
        std::swap(word_, other.word_);
        return *this;
    }
    move_only_hold_t(move_only_hold_t const&) = delete;
    move_only_hold_t& operator=(move_only_hold_t const&) = delete;
    std::uint32_t word() const noexcept { return word_; }

  private:
    std::uint32_t word_ = 0;
};

/** Answers a hold on success or a refusal, in the two forms the shared VRAM text returns. */
util::expected<move_only_hold_t> hold_or_refuse(std::uint32_t word) noexcept {
    if (!word) return {{}, {util::status_code_t::contended_k, "Another call holds the word"}};
    return {move_only_hold_t {word}, util::status_code_t::success_k};
}

/** An expected of a move-only value builds from a value and a status, keeps the value only on
 *  success, and binds as @c auto @c [value, status]. */
void test_expected_binds_move_only_values() {
    auto [held, held_status] = hold_or_refuse(7);
    expect_true(held_status.succeeded());
    expect_equal(held.word(), 7u);
    auto [refused, refused_status] = hold_or_refuse(0);
    expect_true(refused_status == util::status_code_t::contended_k);
    expect_equal(refused.word(), 0u);
    util::status_t const forwarded {util::status_code_t::device_k, "A device refused"};
    util::expected<move_only_hold_t> const failure {{}, forwarded};
    expect_true(failure.code() == util::status_code_t::device_k);
}

/** Memory domains with the allowed cores on the first alone, as a cpuset leaves the harvest. */
struct allowed_on_first_domain_t {
    std::size_t memory_domains = 2;
    std::size_t memory_domains_count() const noexcept { return memory_domains; }
    std::size_t compute_domains_count() const noexcept { return 1; }
    fu_memory_domain_id_t memory_domain_near(std::size_t) const noexcept { return 0; }
    std::size_t cores_in(std::size_t) const noexcept { return 4; }
};

/** Drives on a domain no allowed core sits on, or on a one-domain host, spawn their threads
 *  anywhere, while drives on an allowed domain of several spawn near it. */
void test_near_drives_skips_domains_without_allowed_cores() {
    allowed_on_first_domain_t const two_domains {2};
    expect_equal(util::memory_domain_near_drives(two_domains, 1), util::no_memory_domain_k);
    expect_equal(util::memory_domain_near_drives(two_domains, 0), fu_memory_domain_id_t {0});
    expect_equal(util::memory_domain_near_drives(two_domains, util::no_memory_domain_k), util::no_memory_domain_k);
    allowed_on_first_domain_t const one_domain {1};
    expect_equal(util::memory_domain_near_drives(one_domain, 0), util::no_memory_domain_k);
}

/** Positioned native file I/O keeps 64-bit offsets on 32-bit Linux and Android, reads and writes a
 *  sparse file past 2 GiB, and refuses offsets outside @c off_t. */
void test_large_file_offsets() {
#if !USTORE_OS_WINDOWS_
    static_assert(sizeof(off_t) == 8, "Native file offsets must stay 64-bit");
#endif
#if USTORE_OS_POSIX_
    std::string const parent = test_run.settings.directory.empty() ? std::filesystem::temp_directory_path().string()
                                                                   : std::string(test_run.settings.directory);
    auto [directory, directory_status] = scratch_directory_t::make(parent);
    if (!expect_true(directory_status == st::status_t::success_k && directory.path() != nullptr)) return;
    char file_path[util::path_max_bytes_k];
    if (!expect_status(util::join_path(directory.path(), "sparse.bin", file_path), util::status_code_t::success_k))
        return;
    auto [file, open_status] = util::open_native_file(file_path, util::file_access_t::create_read_write_k,
                                                      util::file_buffering_t::buffered_k);
    if (!expect_true(open_status.succeeded())) return;
    constexpr std::uint64_t high_offset_k = (std::uint64_t {1} << 31) + 4096;
    std::array<util::byte_t, 8> const written {
        util::byte_t {0x55}, util::byte_t {0x53}, util::byte_t {0x54}, util::byte_t {0x4f},
        util::byte_t {0x52}, util::byte_t {0x45}, util::byte_t {0x36}, util::byte_t {0x34},
    };
    util::native_file_event_t const event {};
    auto [landed, write_status] = util::write_native_file(file, high_offset_k, written, event);
    expect_true(write_status.succeeded());
    expect_equal(landed, static_cast<std::uint64_t>(written.size()));
    std::array<util::byte_t, 8> read_back {};
    auto [arrived, read_status] = util::read_native_file(file, high_offset_k, read_back, event);
    expect_true(read_status.succeeded());
    expect_equal(arrived, static_cast<std::uint64_t>(read_back.size()));
    expect_equal(std::memcmp(written.data(), read_back.data(), written.size()), 0);
    constexpr std::uint64_t max_offset_k = static_cast<std::uint64_t>((std::numeric_limits<off_t>::max)());
    constexpr std::uint64_t overflow_offset_k = (std::numeric_limits<std::uint64_t>::max)();
    auto [ignored_read, read_overflow_status] = util::read_native_file(file, overflow_offset_k, read_back, event);
    expect_true(read_overflow_status == util::status_code_t::invalid_argument_k);
    auto [ignored_write, write_overflow_status] = util::write_native_file(file, overflow_offset_k, written, event);
    expect_true(write_overflow_status == util::status_code_t::invalid_argument_k);
    auto [ignored_straddle, straddle_status] = util::write_native_file(file, max_offset_k - 3, written, event);
    expect_true(straddle_status == util::status_code_t::invalid_argument_k);
    expect_status(util::truncate_native_file(file, overflow_offset_k), util::status_code_t::invalid_argument_k);
    constexpr std::uint64_t past_4gib_k = (std::numeric_limits<std::uint32_t>::max)() + std::uint64_t {2};
    expect_status(util::truncate_native_file(file, past_4gib_k), util::status_code_t::success_k);
    util::status_code_t const mapping = std::in_range<std::size_t>(past_4gib_k) ? util::status_code_t::success_k
                                                                                : util::status_code_t::overflow_k;
    expect_status(util::mapped_file_t::map(file_path), mapping);
    expect_status(util::close_native_file(file), util::status_code_t::success_k);
#endif
}

/** What a stand-in driver pinned, the most it pins at once, and the chunk it refuses to unpin. */
struct pins_t {
    std::size_t pinned = 0;
    std::size_t most = (std::numeric_limits<std::size_t>::max)();
    void const* stuck = nullptr;
};

/** The driver table a bounce pins through, over the counts of one case. */
struct pinning_api_t {
    pins_t* pins;
};
bool pin_host(pinning_api_t const& api, void*, std::size_t) noexcept {
    return api.pins->pinned != api.pins->most && ++api.pins->pinned;
}
bool unpin_host(pinning_api_t const& api, void* pointer) noexcept {
    return pointer != api.pins->stuck && (--api.pins->pinned, true);
}

/** Opens a chunk of @p arena past its newest one, and answers it. */
util::pageable_chunk_t* open_chunk(ustore_arena_t arena) noexcept {
    util::pageable_chunk_t const* const newest = util::pageable_arena_of(arena)->newest;
    expect_status(util::arena_allocate<util::byte_t>(arena, newest ? newest->capacity : 1),
                  util::status_code_t::success_k);
    return util::pageable_arena_of(arena)->newest;
}

/** A bounce frees only the chunks its driver let go of: one it refuses to unpin, on a rewind, on a
 *  failed pin or as the bounce dies, leaves the chain allocated, as does every chunk given up. */
void test_bounce_keeps_what_its_driver_holds() {
    using bounce_t = util::pinned_bounce<pinning_api_t>;
    // Freed here, so a chunk the bounce freed as well is a double free
    util::pageable_arena_t const heap {.newest = nullptr, .memory_domain = util::no_memory_domain_k};
    pins_t pins;
    pinning_api_t const api {&pins};
    {
        bounce_t bounce {api, util::no_memory_domain_k};
        open_chunk(bounce.arena());
        util::pageable_chunk_t* const middle = open_chunk(bounce.arena());
        util::pageable_chunk_t* const newest = open_chunk(bounce.arena());
        expect_status(bounce.pin(), util::status_code_t::success_k);
        pins.stuck = middle;
        bounce.rewind();
        expect_equal(pins.pinned, 2u);
        expect_true(util::pageable_arena_of(bounce.arena())->newest == newest && !newest->previous);
        util::free_chunk(heap, middle);
        pins.stuck = newest;
    }
    expect_equal(pins.pinned, 2u);
    util::free_chunk(heap, static_cast<util::pageable_chunk_t*>(const_cast<void*>(pins.stuck)));

    pins = {.most = 1};
    {
        bounce_t bounce {api, util::no_memory_domain_k};
        util::pageable_chunk_t* const oldest = open_chunk(bounce.arena());
        util::pageable_chunk_t* const newest = open_chunk(bounce.arena());
        pins.stuck = newest;
        expect_status(bounce.pin(), util::status_code_t::device_k);
        expect_true(util::pageable_arena_of(bounce.arena())->newest == oldest);
        util::free_chunk(heap, newest);
    }
    expect_equal(pins.pinned, 1u);

    pins = {};
    std::array<util::pageable_chunk_t*, 2> given_up {};
    {
        bounce_t bounce {api, util::no_memory_domain_k};
        for (std::size_t index = 0; index != given_up.size(); ++index) given_up[index] = open_chunk(bounce.arena());
        expect_status(bounce.pin(), util::status_code_t::success_k);
        bounce.abandon();
        expect_equal(chunks_in(bounce.arena()), 0u);
    }
    expect_equal(pins.pinned, 2u);
    for (util::pageable_chunk_t* const chunk : given_up) util::free_chunk(heap, chunk);
}

/** What a stand-in driver of two devices holds pinned and allocated, the waits asked of it, the
 *  copies queued since the last one it answered, the streams it destroyed, the calls naming a
 *  stream its caller destroyed, the context the thread has current, a device's number past one, the
 *  one refusing its waits, whether it refuses frees, and what a failed device keeps, so
 *  LeakSanitizer finds it reachable. */
static struct {
    std::size_t pinned = 0, allocated = 0, waits = 0, queued = 0, destroyed = 0, strays = 0;
    void const* gone_stream = nullptr;
    std::uintptr_t current_context = 0, refusing_waits = 0;
    bool refusing_frees = false;
    std::array<void const*, 8> kept {};
    std::size_t kept_count = 0;
} stand_in;

/** Counts a wait on @p handle, a stream or an event, and answers whether its device refuses it. */
static bool stand_in_refuses_wait(void* handle) noexcept {
    ++stand_in.waits;
    if (reinterpret_cast<std::uintptr_t>(handle) == stand_in.refusing_waits) return true;
    return stand_in.queued = 0, false;
}

/** Counts a call naming @p stream when its caller destroyed it. */
static void stand_in_names(void const* stream) noexcept { stand_in.strays += stream && stream == stand_in.gone_stream; }

/** An NVIDIA driver without a device, whose device memory is the heap. */
static util::cuda_api_t stand_in_driver() noexcept {
    using namespace util;
    cuda_api_t api;
    for (fu_memory_domain_id_t& domain : api.memory_domains) domain = no_memory_domain_k;
    api.get_device = [](int* device, int ordinal) { return *device = ordinal, cuda_success_k; };
    api.retain_primary_context = [](cuda_context_handle_t* context, int device) {
        return *context = reinterpret_cast<cuda_context_handle_t>(std::uintptr_t(device) + 1), cuda_success_k;
    };
    api.get_current_context = [](cuda_context_handle_t* context) {
        return *context = reinterpret_cast<cuda_context_handle_t>(stand_in.current_context), cuda_success_k;
    };
    api.set_current_context = [](cuda_context_handle_t context) {
        return stand_in.current_context = reinterpret_cast<std::uintptr_t>(context), cuda_success_k;
    };
    api.stream_create = [](cuda_stream_handle_t* stream, unsigned) {
        return *stream = reinterpret_cast<cuda_stream_handle_t>(stand_in.current_context), cuda_success_k;
    };
    api.stream_destroy = [](cuda_stream_handle_t) { return ++stand_in.destroyed, cuda_success_k; };
    api.stream_synchronize = [](cuda_stream_handle_t stream) {
        stand_in_names(stream);
        return stand_in_refuses_wait(stream) ? cuda_error_not_ready_k : cuda_success_k;
    };
    api.event_create = [](cuda_event_handle_t* event, unsigned) {
        return *event = reinterpret_cast<cuda_event_handle_t>(stand_in.current_context), cuda_success_k;
    };
    api.event_destroy = [](cuda_event_handle_t) { return cuda_success_k; };
    api.event_record = [](cuda_event_handle_t, cuda_stream_handle_t stream) {
        return stand_in_names(stream), cuda_success_k;
    };
    api.event_synchronize = [](cuda_event_handle_t event) {
        return stand_in_refuses_wait(event) ? cuda_error_not_ready_k : cuda_success_k;
    };
    api.register_host = [](void const*, std::size_t, unsigned) { return ++stand_in.pinned, cuda_success_k; };
    api.unregister_host = [](void const*) { return --stand_in.pinned, cuda_success_k; };
    api.allocate = [](cuda_device_address_t* address, std::size_t bytes) {
        *address = static_cast<cuda_device_address_t>(reinterpret_cast<std::uintptr_t>(std::malloc(bytes)));
        return ++stand_in.allocated, cuda_success_k;
    };
    api.free = [](cuda_device_address_t address) {
        if (stand_in.refusing_frees) return cuda_error_not_ready_k;
        return std::free(reinterpret_cast<void*>(address)), --stand_in.allocated, cuda_success_k;
    };
    api.copy_async = [](cuda_device_address_t, cuda_device_address_t, std::size_t, cuda_stream_handle_t stream) {
        return stand_in_names(stream), ++stand_in.queued, cuda_success_k;
    };
    api.launch_kernel = [](cuda_launch_config_t const*, cuda_function_handle_t, void**, void**) {
        return cuda_error_not_initialized_k;
    };
    return api;
}

/** The AMD twin of @c stand_in_driver, over the same counts. */
static util::hip_api_t stand_in_runtime() noexcept {
    using namespace util;
    hip_api_t api;
    for (fu_memory_domain_id_t& domain : api.memory_domains) domain = no_memory_domain_k;
    api.get_current_device = [](int* device) {
        return *device = static_cast<int>(stand_in.current_context) - 1, hip_success_k;
    };
    api.get_primary_context_state = [](int device, unsigned*, int* active) {
        return *active = device >= 0, hip_success_k;
    };
    api.set_device = [](int device) {
        return stand_in.current_context = static_cast<std::uintptr_t>(device) + 1, hip_success_k;
    };
    api.stream_create_with_flags = [](hip_stream_handle_t* stream, unsigned) {
        return *stream = reinterpret_cast<hip_stream_handle_t>(stand_in.current_context), hip_success_k;
    };
    api.stream_destroy = [](hip_stream_handle_t) { return ++stand_in.destroyed, hip_success_k; };
    api.stream_synchronize = [](hip_stream_handle_t stream) {
        stand_in_names(stream);
        return stand_in_refuses_wait(stream) ? hip_error_not_ready_k : hip_success_k;
    };
    api.event_create_with_flags = [](hip_event_handle_t* event, unsigned) {
        return *event = reinterpret_cast<hip_event_handle_t>(stand_in.current_context), hip_success_k;
    };
    api.event_destroy = [](hip_event_handle_t) { return hip_success_k; };
    api.event_record = [](hip_event_handle_t, hip_stream_handle_t stream) {
        return stand_in_names(stream), hip_success_k;
    };
    api.event_synchronize = [](hip_event_handle_t event) {
        return stand_in_refuses_wait(event) ? hip_error_not_ready_k : hip_success_k;
    };
    api.host_register = [](void*, std::size_t, unsigned) { return ++stand_in.pinned, hip_success_k; };
    api.host_unregister = [](void*) { return --stand_in.pinned, hip_success_k; };
    api.malloc = [](void** address, std::size_t bytes) {
        return *address = std::malloc(bytes), ++stand_in.allocated, hip_success_k;
    };
    api.free = [](void* address) {
        if (stand_in.refusing_frees) return hip_error_not_ready_k;
        return std::free(address), --stand_in.allocated, hip_success_k;
    };
    api.copy_async = [](void*, void const*, std::size_t, hip_copy_kind_t, hip_stream_handle_t stream) {
        return stand_in_names(stream), ++stand_in.queued, hip_success_k;
    };
    api.module_launch_kernel = [](hip_function_handle_t, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                                  unsigned, hip_stream_handle_t, void**,
                                  void**) { return hip_error_not_initialized_k; };
    return api;
}

/** Fails the waits of the first of two devices, and expects its memory kept, pinned as it was, and
 *  the other device waited on and freed. */
template <typename executor_type_>
void check_scratch_outlives_a_failed_wait(util::expected<executor_type_> spawned) noexcept {
    auto [executor, spawn_status] = std::move(spawned);
    if (!expect_true(!spawn_status.failed())) return;
    stand_in.pinned = stand_in.allocated = 0;
    for (std::size_t device : {0, 1}) {
        typename executor_type_::scratch_t& scratch = executor.stream(device).memory;
        void const* const bounced = open_chunk(scratch.bounce.arena());
        void const* const chunk = scratch.chunks.allocate(64, 1);
        if (!expect_true(chunk && !scratch.bounce.pin().failed())) return;
        if (!device) stand_in.kept[stand_in.kept_count++] = bounced, stand_in.kept[stand_in.kept_count++] = chunk;
    }
    std::size_t const waits = stand_in.waits;
    stand_in.refusing_waits = 1;
    expect_status(executor.wait(), util::status_code_t::device_k);
    expect_equal(stand_in.waits, waits + 2);
    executor = executor_type_ {};
    expect_equal(stand_in.pinned, 1u);
    expect_equal(stand_in.allocated, 1u);
    stand_in.refusing_waits = 0;
}

/** A failed wait frees and unpins nothing its device may still write, on either vendor. */
void test_scratch_outlives_failed_waits() {
    util::cuda_api_t cuda = stand_in_driver();
    util::hip_api_t hip = stand_in_runtime();
    auto const no_kernels = [](auto, int) noexcept { return nullptr; };
    std::size_t scratch_limit = 0;
    std::array<int, 2> const devices {0, 1};
    check_scratch_outlives_a_failed_wait(util::cuda_executor_t::spawn(cuda, devices, {}, no_kernels, scratch_limit));
    check_scratch_outlives_a_failed_wait(util::hip_executor_t::spawn(hip, devices, {}, no_kernels, scratch_limit));
}

/** Queues a copy from the bounce under a merge's drain, and expects it waited for as the drain
 *  dies, or, on a device failing the wait, the bounce and the merge's own chunks given up, so no
 *  later rewind frees what it uses. */
template <typename executor_type_>
void check_drain_outlives_a_failed_wait(util::expected<executor_type_> spawned) noexcept {
    auto [executor, spawn_status] = std::move(spawned);
    if (!expect_true(!spawn_status.failed())) return;
    stand_in.pinned = stand_in.allocated = stand_in.queued = 0;
    typename executor_type_::stream_t& stream = executor.stream(0);
    ustore_arena_t const bounce = stream.memory.bounce.arena();
    util::pageable_chunk_t* const bounced = open_chunk(bounce);
    auto merged = std::move(stream.memory.chunks);
    util::byte_t* const chunk = merged.allocate(64, 1);
    if (!expect_true(chunk && !stream.memory.bounce.pin().failed())) return;
    stand_in.kept[stand_in.kept_count++] = bounced, stand_in.kept[stand_in.kept_count++] = chunk;
    for (std::uintptr_t const refusing : {std::uintptr_t {0}, std::uintptr_t {1}}) {
        stand_in.refusing_waits = refusing;
        {
            blobs::stream_drain const drain {stream, merged};
            util::bytes_view_t const source {util::bytes_of(bounced, 1)};
            expect_status(stream.upload_async(reinterpret_cast<std::uintptr_t>(chunk), source),
                          util::status_code_t::success_k);
            expect_equal(stand_in.queued, 1u);
        }
        expect_equal(stand_in.queued, refusing ? 1u : 0u);
        expect_equal(chunks_in(bounce), refusing ? 0u : 1u);
        expect_equal(merged.capacity() != 0, refusing == 0);
    }
    stand_in.refusing_waits = 0;
    {
        blobs::stream_drain drain {stream, merged};
        expect_status(drain.finish(), util::status_code_t::success_k);
        expect_equal(stand_in.queued, 0u);
        util::bytes_view_t const source {util::bytes_of(bounced, 1)};
        expect_status(stream.upload_async(reinterpret_cast<std::uintptr_t>(chunk), source),
                      util::status_code_t::success_k);
    }
    expect_equal(stand_in.queued, 1u);
    executor = executor_type_ {};
    expect_equal(stand_in.pinned, 1u);
    expect_equal(stand_in.allocated, 1u);
}

/** A merge ending early leaves no copy reading memory a later call frees, on either vendor. */
void test_merge_drains_its_stream() {
    util::cuda_api_t cuda = stand_in_driver();
    util::hip_api_t hip = stand_in_runtime();
    auto const no_kernels = [](auto, int) noexcept { return nullptr; };
    std::size_t scratch_limit = 0;
    std::array<int, 1> const devices {0};
    check_drain_outlives_a_failed_wait(util::cuda_executor_t::spawn(cuda, devices, {}, no_kernels, scratch_limit));
    check_drain_outlives_a_failed_wait(util::hip_executor_t::spawn(hip, devices, {}, no_kernels, scratch_limit));
}

/** An allocator without room for anything, as a heap that ran out answers. */
template <typename value_type_>
struct refusing_allocator {
    using value_type = value_type_;

    refusing_allocator() noexcept = default;
    template <typename other_type_>
    refusing_allocator(refusing_allocator<other_type_> const&) noexcept {}
    value_type_* allocate(std::size_t) noexcept { return nullptr; }
    void deallocate(value_type_*, std::size_t) noexcept {}
};

/** Builds an executor over a stream it opens, then over its caller's own, beside an arena that
 *  outlives both, and expects either stream drained, only the opened one destroyed, once, and none
 *  named by the arena's one free after the caller destroyed theirs. A record that finds no room
 *  leaves the opened stream to its owner, which destroys it once too. */
template <typename executor_type_, typename opened_stream_type_, typename api_type_>
void check_arena_outlives_streams(api_type_& api) noexcept {
    using stream_t = typename executor_type_::stream_t;
    auto const no_kernels = [](auto, int) noexcept { return nullptr; };
    std::size_t scratch_limit = 0;
    int const device = 0;
    void* const callers_stream = &stand_in;
    for (bool const adopts : {false, true}) {
        stand_in.allocated = stand_in.queued = stand_in.destroyed = stand_in.strays = 0;
        std::span<void* const> const streams {&callers_stream, adopts ? 1u : 0u};
        util::vram_arena_t<stream_t> arena {{api, device}};
        {
            auto [executor, build_status] = executor_type_::build(api, {&device, 1}, streams, no_kernels,
                                                                  scratch_limit);
            if (!expect_status(build_status, util::status_code_t::success_k)) return;
            std::byte* const chunk = arena.allocate(64, 1);
            expect_status(
                executor.stream(0).upload_async(reinterpret_cast<std::uintptr_t>(chunk), util::bytes_of(&device, 1)),
                util::status_code_t::success_k);
        }
        expect_equal(stand_in.queued, 0u);
        stand_in.gone_stream = callers_stream;
        arena.reset();
        stand_in.gone_stream = nullptr;
        expect_equal(stand_in.destroyed, adopts ? 0u : 1u);
        expect_equal(stand_in.strays, 0u);
        expect_equal(stand_in.allocated, 0u);
    }
    stand_in.destroyed = 0;
    {
        auto [opened, open_status] = opened_stream_type_::open(api);
        expect_status(open_status, util::status_code_t::success_k);
        expect_true(
            !util::allocate_unique<stream_t>(refusing_allocator<std::byte> {}, std::size_t {0}, std::move(opened)));
        expect_equal(stand_in.destroyed, 0u);
    }
    expect_equal(stand_in.destroyed, 1u);
}

void test_arena_outlives_streams() {
    util::cuda_api_t cuda = stand_in_driver();
    util::hip_api_t hip = stand_in_runtime();
    check_arena_outlives_streams<util::cuda_executor_t, util::cuda_opened_stream_t>(cuda);
    check_arena_outlives_streams<util::hip_executor_t, util::hip_opened_stream_t>(hip);
}

/** An arena whose driver refuses a free says why, through the status its allocator names. */
template <typename allocator_type_, typename api_type_>
void check_refused_free_reported(api_type_& api) noexcept {
    util::status_t refused;
    allocator_type_ allocator {api, 0, &refused};
    util::byte_t* const block = allocator.allocate(64);
    stand_in.refusing_frees = true;
    allocator.deallocate(block, 64);
    expect_status(refused, util::status_code_t::device_k);
    stand_in.refusing_frees = false;
    refused = {};
    allocator.deallocate(block, 64);
    expect_status(refused, util::status_code_t::success_k);
}

void test_refused_free_reported() {
    util::cuda_api_t cuda = stand_in_driver();
    util::hip_api_t hip = stand_in_runtime();
    expect_true(cuda.retain_device(0) == util::cuda_success_k);
    check_refused_free_reported<util::cuda_driver_allocator<>>(std::as_const(cuda));
    check_refused_free_reported<util::hip_driver_allocator<>>(std::as_const(hip));
}

} // namespace unum::ustore::test

int main(int argc, char** argv) {
    start_test_run(argc, argv);

    run_test_case("test_sizes_round_near_the_limit", test_sizes_round_near_the_limit);
    run_test_case("test_arena_alignment", test_arena_alignment);
    run_test_case("test_arena_growth_and_rewind", test_arena_growth_and_rewind);
    run_test_case("test_arena_grow_in_place", test_arena_grow_in_place);
    run_test_case("test_arena_allocator_vector", test_arena_allocator_vector);
    run_test_case("test_growing_strings_export", test_growing_strings_export);
    run_test_case("test_assemble_tape_lays_out_both_widths", test_assemble_tape_lays_out_both_widths);
    run_test_case("test_expected_binds_move_only_values", test_expected_binds_move_only_values);
    run_test_case("test_near_drives_skips_domains_without_allowed_cores",
                  test_near_drives_skips_domains_without_allowed_cores);
    run_test_case("test_large_file_offsets", test_large_file_offsets);
    run_test_case("test_bounce_keeps_what_its_driver_holds", test_bounce_keeps_what_its_driver_holds);
    run_test_case("test_scratch_outlives_failed_waits", test_scratch_outlives_failed_waits);
    run_test_case("test_merge_drains_its_stream", test_merge_drains_its_stream);
    run_test_case("test_arena_outlives_streams", test_arena_outlives_streams);
    run_test_case("test_refused_free_reported", test_refused_free_reported);

    return finish_test_run();
}
