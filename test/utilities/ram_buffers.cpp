/**
 *  @file test/utilities/ram_buffers.cpp
 *  @author Ash Vardanian
 *  @date October 16, 2026
 *  @brief Unit tests of the arenas in @c ustore/utilities/ram_buffers.hpp: chunk growth, alignment,
 *      rewinding, the allocator SmashTable's containers take, the column of strings exported as a
 *      tape, and the @c expected of a move-only value the GPU executors answer.
 *
 *  The suite links no engine, only the header target and ForkUnion's allocator, so it checks the templates apart from
 *  any call routed through the C ABI.
 */
#undef NDEBUG // ! A test's oracle must stay live in every build

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint32_t`, `std::uintptr_t`
#include <cstring> // `std::memcmp`

#include <array>       // `std::array`
#include <filesystem>  // `std::filesystem::temp_directory_path`
#include <limits>      // `std::numeric_limits`
#include <span>        // `std::span`
#include <string_view> // `std::string_view`
#include <utility>     // `std::exchange`, `std::in_range`, `std::swap`

#include <smashtable/basic_vector.hpp> // `st::vector`

#include "ustore/utilities/blocking_files.hpp" // `open_native_file`, `close_native_file`, `read_native_file`, `write_native_file`, `truncate_native_file`, `join_path`
#include "ustore/utilities/ram_buffers.hpp" // `arena_allocate`, `arena_grow`, `arena_allocator`, `growing_strings`
#include "ustore/utilities/ram_device.hpp"  // `memory_domain_near_drives`, `no_memory_domain_k`
#include "ustore/utilities/types.hpp"       // `bytes_of`, `chars_of`, `expected`, `status_t`
#include "ustore/utilities/tapes.hpp"       // `assemble_tape`, `tape_source_t`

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
    expect_true(tape.layout == ustore_strings_u64_tape_k);
    expect_equal(tape.data.u64_tape.offsets[texts.size()], 19u);

    ustore_strings_view_t exported {};
    expect_status(column.export_into(outputs, exported), util::status_code_t::success_k);
    expect_true(exported.layout == ustore_strings_u32_tape_k);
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

    return finish_test_run();
}
