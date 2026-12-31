/**
 *  @file test/abi/fixture.hpp
 *  @author Ash Vardanian
 *  @date November 1, 2026
 *  @brief The calls, held scans, cursor pulls and samples the C ABI suites share.
 */
#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint32_t`, `std::uint64_t`

#include <algorithm>   // `std::find`
#include <array>       // `std::array`
#include <chrono>      // `std::chrono::milliseconds`
#include <span>        // `std::span`
#include <string_view> // `std::string_view`
#include <thread>      // `std::this_thread::sleep_for`, `std::this_thread::yield`
#include <utility>     // `std::move`

#include <yyjson.h> // `yyjson_read`, `yyjson_equals`, `yyjson_doc_get_root`, `yyjson_doc_free`

#include <forkunion/atomics.hpp> // `fu::standard_atomic_ref`

#include "ustore/ustore.hpp"

#include "engine.hpp"  // `engine_t`, `ustore_database_handle_t`, `view_t`, `database_verbs_t`, `blobs_verbs`
#include "harness.hpp" // `expect_true`, `expect_equal`, `expect_success`, `spin_until`

namespace unum::ustore::test::abi {

#pragma region Write And Read Calls

/** The value every deferred write stores under each of its keys, in static storage, since a
 *  deferred call views what its struct points to until final. */
constexpr std::string_view stored_value_k = "value";
strided_strings<std::string_view> const stored_values_k {{&stored_value_k, 0}};

/** Writes @p text under every key of @p keys in @p collection, joining @p transaction when
 *  one is given. */
inline bool write_text(ustore_database_t database, ustore_collection_id_t const& collection,
                       std::span<ustore_key_t const> keys, std::string_view text,
                       ustore_transaction_t transaction = nullptr) {
    strided_strings<std::string_view> const repeated {{&text, 0}};
    ustore_outcome_t outcome {};
    ustore_blobs_write_t write {};
    write.database = database;
    write.outcome = &outcome;
    write.transaction = transaction;
    write.count = keys.size();
    write.collections = {&collection, 0};
    write.keys = {keys.data(), sizeof(ustore_key_t)};
    write.values = repeated.view();
    ustore_blobs_write(&write);
    return expect_success(outcome);
}

/** Submits one deferred write of @c stored_value_k per key of @p keys in @p collection to @p
 *  executor, each into its own outcome, viewing @p collection until every write is final. */
inline void submit_writes(ustore_database_t database, ustore_collection_id_t const& collection,
                          ustore_executor_t executor, std::span<ustore_key_t const> keys,
                          std::span<ustore_outcome_t> outcomes) noexcept {
    for (std::size_t index = 0; index != keys.size(); ++index) {
        ustore_blobs_write_t write {};
        write.database = database;
        write.executor = executor;
        write.outcome = &outcomes[index];
        write.completion = ustore_completion_deferred_k;
        write.count = 1;
        write.collections = {&collection, 0};
        write.keys = {&keys[index], 0};
        write.values = stored_values_k.view();
        ustore_blobs_write(&write);
    }
}

/** An executor of @p threads threads, each keeping at most @p scratch_limit bytes of scratch, zero
 *  for the default, of the kind the engine under test takes: NVMe queues moving bytes as the
 *  suite's NVMe class names on NVMe, host threads on every other engine. */
expected<ustore_executor_t> spawn_executor(std::size_t threads = 2, std::size_t scratch_limit = 0) noexcept {
    engine_names_t names;
    if (unnamed_flag_t const unnamed = read_engine_names(test_run.settings.engine, names); !unnamed.flag.empty())
        return {{}, status_t {status_code_t::invalid_argument_k, "The suite's engine has no such name"}};
    ustore_executor_t executor = nullptr;
    ustore_outcome_t outcome {};
    if (names.engine == ustore_engine_nvme_k) {
        ustore_executor_for_nvme_t spawn {.executor = &executor,
                                          .outcome = &outcome,
                                          .threads = threads,
                                          .nvme_class = names.nvme_class,
                                          .scratch_limit = scratch_limit};
        ustore_executor_for_nvme(&spawn);
    }
    else {
        ustore_executor_for_ram_t spawn {.executor = &executor,
                                         .outcome = &outcome,
                                         .threads = threads,
                                         .scratch_limit = scratch_limit};
        ustore_executor_for_ram(&spawn);
    }
    if (outcome.status != ustore_status_success_k) return {{}, status_of<status_t, status_code_t>(outcome)};
    return {executor};
}

/** The collection @p name names at the head of @p database, of any modality, refusing a missing
 *  one. */
inline expected<ustore_collection_id_t> collection_named(ustore_database_t database, std::string_view name) noexcept {
    auto [arena, arena_status] = arena_t::make();
    if (arena_status.failed()) return {{}, arena_status};
    std::array<std::uint64_t, 2> const offsets {0, name.size()};
    ustore_octet_t const* presences = nullptr;
    ustore_collection_id_t const* collections = nullptr;
    ustore_outcome_t outcome {};
    ustore_collection_find_t find {.database = database,
                                   .outcome = &outcome,
                                   .count = 1,
                                   .names = u64_tape(name.data(), offsets.data()),
                                   .presences = &presences,
                                   .collections = &collections,
                                   .arena = arena.handle()};
    ustore_collection_find(&find);
    if (outcome.status != ustore_status_success_k) return {{}, status_of<status_t, status_code_t>(outcome)};
    if (!(presences[0] & 1)) return {{}, status_t {status_code_t::not_found_k, "No such collection"}};
    return {collections[0]};
}

/** The C++ handle of an executor of two threads of the kind the engine under test takes, moving
 *  bytes as the suite's NVMe class names on NVMe. */
inline expected<executor_t> spawn_executor_handle() noexcept {
    engine_names_t names;
    if (unnamed_flag_t const unnamed = read_engine_names(test_run.settings.engine, names); !unnamed.flag.empty())
        return {{}, status_t {status_code_t::invalid_argument_k, "The suite's engine has no such name"}};
    if (names.engine != ustore_engine_nvme_k) return executor_t::for_ram({.threads = 2});
    return executor_t::for_nvme({.threads = 2, .nvme_class = names.nvme_class});
}

/** Creates a collection named @p name, which holds @p modality. */
expected<ustore_collection_id_t> create_collection(ustore_database_t database, std::string_view name,
                                                   ustore_modality_t modality) noexcept {
    ustore_collection_id_t created {};
    ustore_outcome_t outcome {};
    ustore_collection_create_t create {.database = database,
                                       .outcome = &outcome,
                                       .name = ustore::bytes_view(name),
                                       .modality = modality,
                                       .collection = &created};
    ustore_collection_create(&create);
    if (outcome.status != ustore_status_success_k) return {{}, status_of<status_t, status_code_t>(outcome)};
    return {std::move(created)};
}

/** Whether a call wrote the output @p tape, whose offsets stay null until it does. */
inline bool tape_written(ustore_strings_view_t const& tape) noexcept {
    return tape.layout == ustore_strings_layout_u64_tape_k ? tape.data.u64_tape.offsets != nullptr
                                                           : tape.data.u32_tape.offsets != nullptr;
}

/** The columns one read writes into its arena, each null until the read reports it. */
struct read_columns_t {
    ustore_octet_t const* presences = nullptr;
    ustore_strings_view_t values {};

    /** The value of task @p index, empty for a missing key. */
    std::string_view value(std::size_t index) const noexcept {
        return util::chars_of(util::tape_string(values, index));
    }
};

/** A blocking read of @p keys from @p collection into @p columns inside @p arena, finishing
 *  into @p outcome. */
inline ustore_blobs_read_t read_of(ustore_database_t database, ustore_collection_id_t const& collection,
                                   std::span<ustore_key_t const> keys, read_columns_t& columns, ustore_arena_t arena,
                                   ustore_outcome_t& outcome) noexcept {
    ustore_blobs_read_t read {};
    read.database = database;
    read.outcome = &outcome;
    read.count = keys.size();
    read.collections = {&collection, 0};
    read.keys = {keys.data(), sizeof(ustore_key_t)};
    read.presences = &columns.presences;
    read.values = &columns.values;
    read.arena = arena;
    return read;
}

#pragma endregion Write And Read Calls

#pragma region Held Scans

/** Reports progress once and answers, standing in for a long scan whose progress callback a
 *  case holds open. */
inline util::status_t scan_reporting_progress(ustore_blobs_scan_t const& arguments, view_t const&) noexcept {
    if (arguments.progress.callback && arguments.progress.callback(0, 1, arguments.progress.state) == ustore_cancel_k)
        return {util::status_code_t::cancelled_k, "The progress callback stopped the scan"};
    return {};
}

/** Leaves the stand-in database to the case holding it. */
inline util::status_t leave_database(ustore_database_t) noexcept { return {}; }

/** The stand-in engine's only database verb, which leaves the database to the case. */
database_verbs_t const progress_database_verbs_k {.database_close = &leave_database};

/** The stand-in engine's only blobs verb, a scan reporting its progress once. */
blobs_verbs<vendored_residency_t::host_k> const progress_blobs_verbs_k {.scan = &scan_reporting_progress};

/** An engine serving only scans, each reporting its progress once, so a call stays unfinished while
 *  a case needs. */
engine_t const progress_engine_k {.database = &progress_database_verbs_k, .host = {.blobs = &progress_blobs_verbs_k}};

/** How far a scan held inside its progress callback got. */
enum class hold_stage_t : std::uint32_t {
    submitted_k,
    entered_k,
    released_k,
    returned_k,
};

/** A deferred scan on the stand-in engine, its callback holding it until the case releases it, with
 *  what a drain and a close of its own executor answered from inside that callback. */
struct held_scan_t {
    ustore_database_handle_t database {&progress_engine_k};
    ustore_executor_t executor = nullptr;
    hold_stage_t stage = hold_stage_t::submitted_k;
    ustore_status_t drained = ustore_status_success_k;
    ustore_status_t closed = ustore_status_success_k;
    ustore_outcome_t outcome {};
    ustore_key_t start_key {};
    ustore_collection_id_t collection {};
    arena_t arena;
    ustore_blobs_scan_t scan {};
};

/** Drains and closes its own executor, then holds the scan until released, lingering so a waiter is
 *  waiting when it finishes. */
inline ustore_continuation_t hold_until_released(ustore_size_t, ustore_size_t, void* state) noexcept {
    held_scan_t& held = *static_cast<held_scan_t*>(state);
    ustore_outcome_t drained {};
    ustore_executor_drain_t drain {.executor = held.executor, .outcome = &drained};
    ustore_executor_drain(&drain);
    held.drained = drained.status;
    held.closed = answer_of(ustore_executor_close, held.executor);

    fu::standard_atomic_ref<hold_stage_t> const stage {held.stage};
    stage.store(hold_stage_t::entered_k, std::memory_order_release);
    while (stage.load(std::memory_order_acquire) == hold_stage_t::entered_k) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    stage.store(hold_stage_t::returned_k, std::memory_order_release);
    return ustore_continue_k;
}

/** Readies @p held for @p executor with @p completion, reading through @p view, its callback
 *  holding the scan once submitted, so the executor, the arena and the view stay claimed. The
 *  arena is host pages no executor counts, so a case frees its executor while the arena lives. */
inline bool arm_held(held_scan_t& held, ustore_executor_t executor, ustore_view_t view,
                     ustore_completion_t completion) noexcept {
    auto [arena, arena_status] = arena_t::make();
    if (!expect_true(!arena_status.failed())) return false;
    held.arena = std::move(arena);
    held.executor = executor;
    held.scan = {
        .database = &held.database,
        .executor = executor,
        .outcome = &held.outcome,
        .completion = completion,
        .view = view,
        .count = 1,
        .collections = {&held.collection, 0},
        .start_keys = {&held.start_key, 0},
        .arena = held.arena.handle(),
        .progress = {.callback = &hold_until_released, .state = &held},
    };
    return true;
}

/** Waits until the callback of @p held holds its scan. */
inline bool wait_held(held_scan_t& held) noexcept {
    fu::standard_atomic_ref<hold_stage_t> const stage {held.stage};
    return expect_true(
        spin_until([&stage]() noexcept { return stage.load(std::memory_order_acquire) == hold_stage_t::entered_k; }));
}

/** Submits @p held to @p executor as a deferred call reading through @p view, and waits until the
 *  callback holds the scan. */
inline bool submit_held(held_scan_t& held, ustore_executor_t executor, ustore_view_t view = nullptr) noexcept {
    if (!arm_held(held, executor, view, ustore_completion_deferred_k)) return false;
    ustore_blobs_scan(&held.scan);
    return wait_held(held);
}

/** Lets the callback of @p held return, and waits until the scan finishes. */
inline bool release_held(held_scan_t& held) noexcept {
    fu::standard_atomic_ref<hold_stage_t> {held.stage}.store(hold_stage_t::released_k, std::memory_order_release);
    ustore_outcome_wait(&held.outcome);
    return expect_success(held.outcome);
}

#pragma endregion Held Scans

#pragma region Cursor Pulls

/** The columns one pull of a blobs cursor writes into its arena, each null until the
 *  pull reports it. */
struct pulled_keys_t {
    ustore_key_t const* keys = nullptr;
    ustore_strings_view_t values {};
    ustore_size_t written = 0;

    /** The value of key @p index. */
    std::string_view value(std::size_t index) const noexcept {
        return util::chars_of(util::tape_string(values, index));
    }
};

/** A blocking pull of up to @p wanted keys and their values from @p cursor into @p pulled
 *  inside @p arena. */
inline ustore_blobs_cursor_next_t pull_of(ustore_database_t database, ustore_blobs_cursor_t cursor,
                                          pulled_keys_t& pulled, ustore_arena_t arena, ustore_size_t wanted,
                                          ustore_outcome_t& outcome) noexcept {
    return {.cursor = cursor,
            .database = database,
            .outcome = &outcome,
            .keys = &pulled.keys,
            .values = &pulled.values,
            .written = &pulled.written,
            .arena = arena,
            .wanted = wanted};
}

/** Opens a cursor over @p collection of @p database from its first key, at what @p view sees. */
expected<ustore_blobs_cursor_t> open_cursor(ustore_database_t database, ustore_collection_id_t collection,
                                            ustore_view_t view = nullptr) noexcept {
    ustore_blobs_cursor_t cursor = nullptr;
    ustore_outcome_t outcome {};
    ustore_blobs_cursor_init_t init {.cursor = &cursor,
                                     .database = database,
                                     .outcome = &outcome,
                                     .view = view,
                                     .collection = collection};
    ustore_blobs_cursor_init(&init);
    if (outcome.status != ustore_status_success_k) return {{}, status_of<status_t, status_code_t>(outcome)};
    return {std::move(cursor)};
}

/** Fails a check for every key of the page @p pulled that is not @p wanted in order, or reads
 *  another value. */
inline void expect_page(pulled_keys_t const& pulled, std::span<ustore_key_t const> wanted, std::string_view value) {
    if (!expect_equal(pulled.written, wanted.size())) return;
    for (std::size_t index = 0; index != wanted.size(); ++index) {
        expect_equal(pulled.keys[index], wanted[index]);
        expect_equal(pulled.value(index), value);
    }
}

#pragma endregion Cursor Pulls

#pragma region Wrapper Round Trips

/** Whether @p result holds a value equal to @p wanted, so a failure answers nothing. */
template <typename value_type_, typename wanted_type_>
bool answers(expected<value_type_> result, wanted_type_ const& wanted) noexcept {
    auto [value, status] = std::move(result);
    return !status.failed() && value == wanted;
}

/** Whether @p result holds a value of @p count elements, so a failure has no size. */
template <typename value_type_>
bool sized(expected<value_type_> result, std::size_t count) noexcept {
    auto [value, status] = std::move(result);
    return !status.failed() && value.size() == count;
}

/** Checks that every key @p reference names holds a value of @p expected_length, or is missing. */
template <typename reference_type_>
void check_length(reference_type_& reference, ustore_length_t expected_length) {
    bool const expects_missing = expected_length == missing_length_k;
    using extractor_t = places_arg_extractor<typename reference_type_::locations_plain_t>;
    ustore_size_t const count = extractor_t {}.count(reference.locations());

    auto [retrieved, retrieve_status] = reference.value();
    if (!expect_true(!retrieve_status.failed())) return;
    expect_equal(retrieved.size(), count);

    auto iterator = retrieved.begin();
    for (std::size_t index = 0; index != count; ++index, ++iterator)
        expect_equal((*iterator).size(), expects_missing ? 0 : expected_length);

    auto [lengths, lengths_status] = reference.length();
    expect_true(!lengths_status.failed());
    for (std::size_t index = 0; !lengths_status.failed() && index != count; ++index)
        expect_equal(lengths[index], expected_length);

    auto [indicators, indicators_status] = reference.present();
    expect_true(!indicators_status.failed());
    for (std::size_t index = 0; !indicators_status.failed() && index != count; ++index)
        expect_true(static_cast<bool>(indicators.view().at(index)) == !expects_missing);
}

/** Checks that the keys @p reference names hold @p values, byte for byte. */
template <typename reference_type_>
void check_equalities(reference_type_& reference, std::span<value_view_t const> values) {
    using extractor_t = places_arg_extractor<typename reference_type_::locations_plain_t>;
    ustore_size_t const count = extractor_t {}.count(reference.locations());

    auto [retrieved, retrieve_status] = reference.value();
    if (!expect_true(!retrieve_status.failed())) return;
    expect_equal(retrieved.size(), count);

    auto iterator = retrieved.begin();
    for (std::size_t index = 0; index != count; ++index, ++iterator) {
        value_view_t const retrieved_view = *iterator;
        expect_equal(retrieved_view.size(), values[index].size());
        expect_true(retrieved_view == values[index]);
    }
}

/** Assigns @p values through @p reference and checks they read back as @p expected. */
template <typename locations_type_, typename values_type_>
void round_trip(blobs_ref<locations_type_>& reference, values_type_ const& values,
                std::span<value_view_t const> expected) {
    expect_true(!reference.assign(values).failed());
    check_equalities(reference, expected);
}

/** Three one-byte values under three keys, exposed in each layout a batch of strings takes. */
struct triplet_t {
    static constexpr std::size_t value_size_k = sizeof(char);

    std::array<ustore_key_t, 3> keys {key_from_integer('a'), key_from_integer('b'), key_from_integer('c')};
    std::array<char, 3> values {'A', 'B', 'C'};
    std::array<std::uint32_t, 4> narrow_offsets {0, 1, 2, 3};
    std::array<std::uint64_t, 4> wide_offsets {0, 1, 2, 3};

    /** The values as a tape of 32-bit offsets. */
    ustore_strings_view_t u32_layout() const noexcept { return util::u32_tape(values.data(), narrow_offsets.data()); }

    /** The values as a tape of 64-bit offsets. */
    ustore_strings_view_t u64_layout() const noexcept { return u64_tape(values.data(), wide_offsets.data()); }

    /** The values one view each, which a write reads through an accessor. */
    std::array<value_view_t, 3> views() const noexcept {
        return {value_view_t {&values[0], 1}, value_view_t {&values[1], 1}, value_view_t {&values[2], 1}};
    }
};

/** Round-trips @p triplet through @p reference as a tape of either offset width and
 *  through an accessor. */
template <typename locations_type_>
void round_trip(blobs_ref<locations_type_>& reference, triplet_t const& triplet) {
    std::array<value_view_t, 3> const views = triplet.views();
    round_trip(reference, triplet.u32_layout(), views);
    round_trip(reference, triplet.u64_layout(), views);
    round_trip(reference, views, views);
}

/** Checks that @p reference holds @p triplet. */
template <typename reference_type_>
void check_equalities(reference_type_& reference, triplet_t const& triplet) {
    check_equalities(reference, triplet.views());
}

#pragma endregion Wrapper Round Trips

#pragma region Modality Samples

/** Views the bytes of @p value as text. */
inline std::string_view as_text(value_view_t value) noexcept {
    return std::string_view(reinterpret_cast<char const*>(value.begin()), value.size());
}

/** Whether two JSON texts parse to equal documents; a text that does not parse equals nothing. */
inline bool json_equal(std::string_view first, std::string_view second) noexcept {
    yyjson_doc* const first_document = yyjson_read(first.data(), first.size(), 0);
    yyjson_doc* const second_document = yyjson_read(second.data(), second.size(), 0);
    bool const equal = first_document && second_document &&
                       yyjson_equals(yyjson_doc_get_root(first_document), yyjson_doc_get_root(second_document));
    yyjson_doc_free(first_document);
    yyjson_doc_free(second_document);
    return equal;
}

/** Flat documents in the compact, key-sorted form the database writes back byte for byte. */
constexpr std::array<char const*, 3> flat_documents_k {
    R"({"age":24,"person":"Alice"})",
    R"({"age":25,"person":"Bob"})",
    R"({"age":26,"person":"Carl"})",
};

/** The edge from @p source to @p target named @p id, each spelled as the key of that integer. */
constexpr edge_t edge_of(std::uint64_t source, std::uint64_t target, std::uint64_t id) noexcept {
    return {key_from_integer(source), key_from_integer(target), key_from_integer(id)};
}

#pragma endregion Modality Samples

#pragma region Ranges Against The Reference

/** Opens the reference RAM database a case checks the engine under test against with identical
 *  writes: in a fresh directory beside the one @p config works in, or in memory when the suite
 *  runs without one. */
template <typename database_type_>
util::expected<database_type_> open_reference(config_t const& config) noexcept {
    engine_options_t const ram;
    if (!config.directory()) return open_database<database_type_>(config_t {ram, nullptr});
    std::string const directory = fmt::format("{}/{}", config.directory(), "reference");
    if (!scratch_directory_t::recreate(directory.c_str()))
        return util::status_t {util::status_code_t::io_k, "Cannot empty the directory of the reference database"};
    return open_database<database_type_>(config_t {ram, directory.c_str()});
}

/** One fresh collection of the engine under test and one of the reference beside it,
 *  holding the same modality, which a case writes alike and compares, the engine under test
 *  first in every array. */
struct compared_collections_t {
    std::array<database_t, 2> databases;
    std::array<ustore_collection_id_t, 2> collections {};
    std::array<arena_t, 2> arenas;
};

/** Opens the engine @p config names and the reference, each with an empty @p modality one. */
inline expected<compared_collections_t> open_compared(config_t const& config, ustore_modality_t modality) noexcept {
    compared_collections_t compared;
    auto [tested, tested_status] = open_database<database_t>(config);
    if (tested_status.failed())
        return {{}, status_t {static_cast<status_code_t>(tested_status.code), tested_status.note}};
    auto [reference, reference_status] = open_reference<database_t>(config);
    if (reference_status.failed())
        return {{}, status_t {static_cast<status_code_t>(reference_status.code), reference_status.note}};
    compared.databases = {std::move(tested), std::move(reference)};
    for (std::size_t side = 0; side != 2; ++side) {
        if (status_t const status = compared.databases[side].clear(ustore_drop_mode_collection_k); status.failed())
            return {{}, status};
        auto [collection, collection_status] = create_collection(compared.databases[side].handle(), "ranges", modality);
        if (collection_status.failed()) return {{}, collection_status};
        auto [arena, arena_status] = arena_t::make();
        if (arena_status.failed()) return {{}, arena_status};
        compared.collections[side] = collection;
        compared.arenas[side] = std::move(arena);
    }
    return {std::move(compared)};
}

/** A range a case lists or measures: from @c start, inclusive, or the first key in @c direction
 *  when null, to @c end, exclusive, or no bound when null, at most @c wanted keys. */
struct key_bounds_t {
    ustore_key_t const* start = nullptr;
    ustore_key_t const* end = nullptr;
    ustore_scan_direction_t direction = ustore_scan_direction_ascending_k;
    ustore_size_t wanted = 0;
};

/** Lists the keys of @p bounds in @p side of @p compared via @p call, into that side's arena. */
template <typename arguments_type_>
expected<std::span<ustore_key_t const>> scan_bounds(void (*call)(arguments_type_*), compared_collections_t& compared,
                                                    std::size_t side, key_bounds_t const& bounds) noexcept {
    ustore_length_t const* offsets = nullptr;
    ustore_key_t const* keys = nullptr;
    ustore_outcome_t outcome {};
    arguments_type_ scan {};
    scan.database = compared.databases[side].handle();
    scan.outcome = &outcome;
    scan.count = 1;
    scan.collections = {&compared.collections[side], 0};
    if (bounds.start) scan.start_keys = {bounds.start, 0};
    if (bounds.end) scan.end_keys = {bounds.end, 0};
    scan.direction = bounds.direction;
    scan.offsets = &offsets;
    scan.keys = &keys;
    scan.arena = compared.arenas[side].handle();
    scan.wanted = bounds.wanted;
    call(&scan);
    if (status_t const status = status_of<status_t, status_code_t>(outcome); status.failed()) return {{}, status};
    if (!offsets) return {{}, status_t {status_code_t::internal_k, "The scan exported no offsets"}};
    return {std::span<ustore_key_t const> {keys + offsets[0], keys + offsets[1]}};
}

/** Counts a failure for every key the engine under test lists over @p bounds through @p call apart
 *  from the reference, and for every key the reference lists apart from @p pinned. */
template <typename arguments_type_>
void expect_same_scan(void (*call)(arguments_type_*), compared_collections_t& compared, key_bounds_t const& bounds,
                      std::span<ustore_key_t const> pinned) {
    auto [tested, tested_status] = scan_bounds(call, compared, 0, bounds);
    auto [reference, reference_status] = scan_bounds(call, compared, 1, bounds);
    if (!expect_true(!tested_status.failed()) || !expect_true(!reference_status.failed())) return;
    expect_equal(tested.size(), reference.size());
    for (std::size_t index = 0; index != tested.size() && index != reference.size(); ++index)
        expect_equal(tested[index], reference[index]);
    expect_equal(reference.size(), pinned.size());
    for (std::size_t index = 0; index != reference.size() && index != pinned.size(); ++index)
        expect_equal(reference[index], pinned[index]);
}

/** Removes every key in [ start, end ) of each pair of @p starts and @p ends from both sides of
 *  @p compared through @p call, counting a failure for each side that refuses. */
template <typename arguments_type_>
void remove_ranges(void (*call)(arguments_type_*), compared_collections_t& compared,
                   std::span<ustore_key_t const> starts, std::span<ustore_key_t const> ends) {
    for (std::size_t side = 0; side != 2; ++side) {
        ustore_outcome_t outcome {};
        arguments_type_ remove {};
        remove.database = compared.databases[side].handle();
        remove.outcome = &outcome;
        remove.count = starts.size();
        remove.collections = {&compared.collections[side], 0};
        remove.keys = {starts.data(), sizeof(ustore_key_t)};
        remove.end_keys = {ends.data(), sizeof(ustore_key_t)};
        call(&remove);
        expect_success(outcome);
    }
}

/** The bounds one measure reported of one range. */
struct measured_bounds_t {
    ustore_size_t min_cardinality = 0;
    ustore_size_t max_cardinality = 0;
    ustore_size_t min_value_bytes = 0;
    ustore_size_t max_value_bytes = 0;
};

/** Measures @p bounds in collection @p side of @p compared via @p call, into that side's arena. */
template <typename arguments_type_>
expected<measured_bounds_t> measure_bounds(void (*call)(arguments_type_*), compared_collections_t& compared,
                                           std::size_t side, key_bounds_t const& bounds) noexcept {
    ustore_size_t const *min_cardinalities = nullptr, *max_cardinalities = nullptr;
    ustore_size_t const *min_value_bytes = nullptr, *max_value_bytes = nullptr;
    ustore_outcome_t outcome {};
    arguments_type_ measure {};
    measure.database = compared.databases[side].handle();
    measure.outcome = &outcome;
    measure.count = 1;
    measure.collections = {&compared.collections[side], 0};
    if (bounds.start) measure.start_keys = {bounds.start, 0};
    if (bounds.end) measure.end_keys = {bounds.end, 0};
    measure.direction = bounds.direction;
    measure.min_cardinalities = &min_cardinalities;
    measure.max_cardinalities = &max_cardinalities;
    measure.min_value_bytes = &min_value_bytes;
    measure.max_value_bytes = &max_value_bytes;
    measure.arena = compared.arenas[side].handle();
    call(&measure);
    if (status_t const status = status_of<status_t, status_code_t>(outcome); status.failed()) return {{}, status};
    if (!min_cardinalities || !max_cardinalities || !min_value_bytes || !max_value_bytes)
        return {{}, status_t {status_code_t::internal_k, "The measure exported no bounds"}};
    return {measured_bounds_t {min_cardinalities[0], max_cardinalities[0], min_value_bytes[0], max_value_bytes[0]}};
}

/** Counts a failure unless the reference measures exactly @p cardinality entries in @p bounds
 *  through @p call, and the bounds of the engine under test hold that count. */
template <typename arguments_type_>
void expect_measure_holds(void (*call)(arguments_type_*), compared_collections_t& compared, key_bounds_t const& bounds,
                          ustore_size_t cardinality) {
    auto [tested, tested_status] = measure_bounds(call, compared, 0, bounds);
    auto [reference, reference_status] = measure_bounds(call, compared, 1, bounds);
    if (!expect_true(!tested_status.failed()) || !expect_true(!reference_status.failed())) return;
    expect_equal(reference.min_cardinality, cardinality);
    expect_equal(reference.max_cardinality, cardinality);
    expect_true(tested.min_cardinality <= cardinality && cardinality <= tested.max_cardinality);
}

/** Counts a failure unless both sides of @p compared draw @p drawn distinct keys of @p written
 *  through @p call when asked for @p wanted. */
template <typename arguments_type_>
void expect_samples_of(void (*call)(arguments_type_*), compared_collections_t& compared,
                       std::span<ustore_key_t const> written, ustore_size_t wanted, std::size_t drawn) {
    for (std::size_t side = 0; side != 2; ++side) {
        ustore_length_t const* offsets = nullptr;
        ustore_key_t const* keys = nullptr;
        ustore_outcome_t outcome {};
        arguments_type_ sample {};
        sample.database = compared.databases[side].handle();
        sample.outcome = &outcome;
        sample.count = 1;
        sample.collections = {&compared.collections[side], 0};
        sample.offsets = &offsets;
        sample.keys = &keys;
        sample.arena = compared.arenas[side].handle();
        sample.wanted = wanted;
        call(&sample);
        expect_success(outcome);
        if (outcome.status != ustore_status_success_k) continue;
        expect_true(offsets != nullptr);
        if (!offsets) continue;
        expect_equal(static_cast<std::size_t>(offsets[1] - offsets[0]), drawn);
        for (ustore_length_t index = offsets[0]; index != offsets[1]; ++index) {
            expect_true(std::find(written.begin(), written.end(), keys[index]) != written.end());
            expect_true(std::find(keys + offsets[0], keys + index, keys[index]) == keys + index);
        }
    }
}

/** The keys of @p count_ integers from @p first on, in the order @p direction lists them. */
template <std::size_t count_>
std::array<ustore_key_t, count_> keys_of_integers(
    std::uint64_t first, ustore_scan_direction_t direction = ustore_scan_direction_ascending_k) noexcept {
    std::array<ustore_key_t, count_> keys;
    for (std::size_t index = 0; index != count_; ++index)
        keys[index] = key_from_integer(direction == ustore_scan_direction_descending_k ? first + count_ - 1 - index
                                                                                       : first + index);
    return keys;
}

#pragma endregion Ranges Against The Reference

} // namespace unum::ustore::test::abi
