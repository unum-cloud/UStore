/**
 *  @file src/db.cpp
 *  @author Ash Vardanian
 *  @date September 27, 2026
 *  @brief Implements <tt>c/ustore/db.h</tt>: databases, snapshots, transactions and collections, the views they read
 *      through, the spelling of their closed sets, and the refusing opens of the engines a build lacks.
 */

#include <cstddef> // size_t, which Emscripten's <sys/random.h> needs
#include <cstdint> // `std::uint8_t`, `std::uint64_t`

#include "ustore/types.h" // `USTORE_OS_WINDOWS_`

#if USTORE_OS_WINDOWS_
#include <winsock2.h> // ahead of `<windows.h>`, which would pull in Winsock 1.1
#include <windows.h>  // NTSTATUS, which <bcrypt.h> needs
#include <bcrypt.h>   // `BCryptGenRandom`
#else
#include <sys/random.h> // `getentropy`
#endif

#include <chrono> // `std::chrono::system_clock`

#include <ustore_features.h> // `modalities_compiled_k`

#include "ustore/db.h" // `ustore_database_describe_t`, `ustore_transaction_init_t`, `ustore_ingest_init_t`

#include "lib.hpp" // `route`, `tagged_view`, `enumerator_spelling`

namespace unum::ustore {

/** The canonical spelling of every durability. */
constexpr enumerator_spelling<ustore_durability_t> durability_names_k[] {
    {ustore_durability_buffered_k, "buffered"},
    {ustore_durability_flushed_k, "flushed"},
};

/** The canonical spelling of every watch. */
constexpr enumerator_spelling<ustore_watch_t> watch_names_k[] {
    {ustore_watch_keys_k, "keys"},
    {ustore_watch_none_k, "none"},
};

/** The canonical spelling of every scan mode. */
constexpr enumerator_spelling<ustore_scan_mode_t> scan_mode_names_k[] {
    {ustore_scan_mode_ordered_k, "ordered"},
    {ustore_scan_mode_unordered_k, "unordered"},
};

/** The canonical spelling of every scan direction. */
constexpr enumerator_spelling<ustore_scan_direction_t> scan_direction_names_k[] {
    {ustore_scan_direction_ascending_k, "ascending"},
    {ustore_scan_direction_descending_k, "descending"},
};

/** The canonical spelling of every drop mode. */
constexpr enumerator_spelling<ustore_drop_mode_t> drop_mode_names_k[] {
    {ustore_drop_mode_collection_k, "collection"},
    {ustore_drop_mode_pairs_k, "pairs"},
    {ustore_drop_mode_values_k, "values"},
};

/** The canonical spelling of every isolation. */
constexpr enumerator_spelling<ustore_isolation_t> isolation_names_k[] {
    {ustore_isolation_strict_serializable_k, "strict-serializable"},
    {ustore_isolation_snapshot_k, "snapshot"},
};

/** The canonical spelling of every engine. */
constexpr enumerator_spelling<ustore_engine_t> engine_names_k[] {
    {ustore_engine_ram_k, "ram"},
    {ustore_engine_rocksdb_k, "rocksdb"},
    {ustore_engine_leveldb_k, "leveldb"},
    {ustore_engine_nvme_k, "nvme"},
};

/** The canonical spelling of every modality. */
constexpr enumerator_spelling<ustore_modality_t> modality_names_k[] {
    {ustore_modality_blobs_k, "blobs"},     {ustore_modality_docs_k, "docs"},   {ustore_modality_graph_k, "graph"},
    {ustore_modality_strings_k, "strings"}, {ustore_modality_pages_k, "pages"},
};

/** The canonical spelling of every change kind. */
constexpr enumerator_spelling<ustore_change_kind_t> change_kind_names_k[] {
    {ustore_change_kind_write_k, "write"},
    {ustore_change_kind_removal_k, "removal"},
    {ustore_change_kind_change_k, "change"},
};

/** The canonical spelling of every ingest order. */
constexpr enumerator_spelling<ustore_ingest_order_t> ingest_order_names_k[] {
    {ustore_ingest_order_sorted_k, "sorted"},
    {ustore_ingest_order_unsorted_k, "unsorted"},
};

util::expected<ustore_collection_id_t> mint_collection_id() noexcept {
    ustore_collection_id_t id {};
    std::uint8_t* const bytes = id.uuid.bytes;
#if USTORE_OS_WINDOWS_
    bool const drawn = BCRYPT_SUCCESS(
        BCryptGenRandom(nullptr, bytes, sizeof(id.uuid.bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
#else
    bool const drawn = getentropy(bytes, sizeof(id.uuid.bytes)) == 0;
#endif
    if (!drawn) return util::status_t {util::status_code_t::internal_k, "No entropy for a collection identifier"};
    // Version 7: Unix milliseconds big-endian in bytes [0, 6), then the version nibble and the RFC variant over the
    // random bits, so identifiers minted later order after earlier ones
    auto const now = std::chrono::system_clock::now().time_since_epoch();
    auto const milliseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
    for (unsigned index = 0; index != 6; ++index)
        bytes[index] = static_cast<std::uint8_t>(milliseconds >> (40 - 8 * index));
    bytes[6] = static_cast<std::uint8_t>(0x70 | (bytes[6] & 0x0F));
    bytes[8] = static_cast<std::uint8_t>(0x80 | (bytes[8] & 0x3F));
    return id;
}

util::status_t open_changes_cursor(engine_t const& engine, ustore_changes_cursor_init_t const& arguments,
                                   view_t const& view) noexcept {
    if (!engine.database->changes_cursor_init)
        return {util::status_code_t::unsupported_k, "The engine keeps no stamps for changes"};
    util::allocated_pointer<ustore_changes_cursor_handle_t, st::default_allocator_t> cursor =
        util::allocate_unique<ustore_changes_cursor_handle_t>(st::default_allocator_t {});
    if (!cursor) return {util::status_code_t::out_of_memory_k, "No room for the change feed"};
    cursor->walk.database = arguments.database;
    cursor->walk.collection = arguments.collection;
    if (util::status_t const opened = engine.database->changes_cursor_init(arguments, cursor.get(), view);
        opened.failed())
        return opened;
    if (util::status_t const adopted = open_child(arguments.database); adopted.failed()) {
        engine.database->changes_cursor_free(cursor.get());
        return adopted;
    }
    *arguments.cursor = cursor.release();
    return {};
}

util::status_t pull(engine_t const& engine, ustore_changes_cursor_next_t const& arguments,
                    ustore_changes_cursor_handle_t&, view_t const& view) noexcept {
    if (!arguments.count || !arguments.keys || !arguments.stamps || !arguments.kinds)
        return {util::status_code_t::invalid_argument_k, "Needs outputs for count, keys, stamps, kinds"};
    return engine.database->changes_cursor_next(arguments, view);
}

} // namespace unum::ustore

char const* ustore_durability_name(ustore_durability_t durability) { return name_in(durability_names_k, durability); }
ustore_status_t ustore_durability_from_name(ustore_bytes_view_t name, ustore_durability_t* durability) {
    return value_in(durability_names_k, name, durability);
}
char const* ustore_watch_name(ustore_watch_t watch) { return name_in(watch_names_k, watch); }
ustore_status_t ustore_watch_from_name(ustore_bytes_view_t name, ustore_watch_t* watch) {
    return value_in(watch_names_k, name, watch);
}
char const* ustore_scan_mode_name(ustore_scan_mode_t scan_mode) { return name_in(scan_mode_names_k, scan_mode); }
ustore_status_t ustore_scan_mode_from_name(ustore_bytes_view_t name, ustore_scan_mode_t* scan_mode) {
    return value_in(scan_mode_names_k, name, scan_mode);
}
char const* ustore_scan_direction_name(ustore_scan_direction_t scan_direction) {
    return name_in(scan_direction_names_k, scan_direction);
}
ustore_status_t ustore_scan_direction_from_name(ustore_bytes_view_t name, ustore_scan_direction_t* scan_direction) {
    return value_in(scan_direction_names_k, name, scan_direction);
}
char const* ustore_drop_mode_name(ustore_drop_mode_t drop_mode) { return name_in(drop_mode_names_k, drop_mode); }
ustore_status_t ustore_drop_mode_from_name(ustore_bytes_view_t name, ustore_drop_mode_t* drop_mode) {
    return value_in(drop_mode_names_k, name, drop_mode);
}
char const* ustore_isolation_name(ustore_isolation_t isolation) { return name_in(isolation_names_k, isolation); }
ustore_status_t ustore_isolation_from_name(ustore_bytes_view_t name, ustore_isolation_t* isolation) {
    return value_in(isolation_names_k, name, isolation);
}
char const* ustore_engine_name(ustore_engine_t engine) { return name_in(engine_names_k, engine); }
ustore_status_t ustore_engine_from_name(ustore_bytes_view_t name, ustore_engine_t* engine) {
    return value_in(engine_names_k, name, engine);
}

#if !USTORE_WITH_ROCKSDB
void ustore_database_open_rocksdb(ustore_database_open_rocksdb_t* arguments) {
    clear(arguments->database);
    finish(*arguments->outcome, {util::status_code_t::unsupported_k, "This build holds no RocksDB engine"});
}

void ustore_database_view_rocksdb(ustore_database_view_rocksdb_t* arguments) {
    clear(arguments->database);
    finish(*arguments->outcome, {util::status_code_t::unsupported_k, "This build holds no RocksDB engine"});
}
#endif

#if !USTORE_WITH_LEVELDB
void ustore_database_open_leveldb(ustore_database_open_leveldb_t* arguments) {
    clear(arguments->database);
    finish(*arguments->outcome, {util::status_code_t::unsupported_k, "This build holds no LevelDB engine"});
}
#endif

#if !USTORE_WITH_NVME
void ustore_database_open_nvme(ustore_database_open_nvme_t* arguments) {
    clear(arguments->database);
    finish(*arguments->outcome, {util::status_code_t::unsupported_k, "This build holds no NVMe engine"});
}

void ustore_database_view_nvme(ustore_database_view_nvme_t* arguments) {
    clear(arguments->database);
    finish(*arguments->outcome, {util::status_code_t::unsupported_k, "This build holds no NVMe engine"});
}
#endif

void ustore_database_describe(ustore_database_describe_t* arguments) { route(arguments); }
void ustore_database_clear(ustore_database_clear_t* arguments) { route(arguments); }
void ustore_database_compact(ustore_database_compact_t* arguments) { route_compaction(arguments); }

void ustore_database_compact_plan_free(ustore_database_compact_plan_t plan) {
    if (!plan) return;
    ustore_database_t const database = plan->opened_on;
    take_when_free(database->compaction);
    engine_of(database).database->compact_plan.free(plan->engine_plan);
    database->live_plan = nullptr;
    release(database->compaction);
    util::allocated_pointer<ustore_database_compact_plan_handle_t, st::default_allocator_t> {plan}.reset();
    [[maybe_unused]] util::status_t const released = leave_parent(database);
}

void ustore_database_flush(ustore_database_flush_t* arguments) { route(arguments); }

/** Closes @p database unless it is null or closed already, answering the first failure of its
 *  release, which open children leave to the last of them. */
util::status_t close_database(ustore_database_t database) noexcept {
    if (!database || !database->lifetime.close<floor_waiter_t, floor_atomic_ref>()) return {};
    return release_database(database);
}

void ustore_database_close(ustore_database_close_t* arguments) {
    finish(*arguments->outcome, close_database(arguments->database));
}

void ustore_database_free(ustore_database_t database) {
    [[maybe_unused]] util::status_t const closed = close_database(database);
    util::allocated_pointer<ustore_database_handle_t, st::default_allocator_t> {database}.reset();
}

void ustore_snapshot_init(ustore_snapshot_init_t* arguments) { route(arguments); }
void ustore_snapshot_save(ustore_snapshot_save_t* arguments) { route(arguments); }

ustore_view_t ustore_snapshot_view(ustore_snapshot_t snapshot) { return tagged_view(snapshot, view_tag_t::snapshot_k); }

/** Closes @p child, a transaction or a snapshot, unless it is null or closed already: releases its
 *  engine state, then its count on its database, answering for the database when that was the last
 *  child of a closed one. */
template <typename handle_type_>
util::status_t close_child(handle_type_* child) noexcept {
    if (!child || !child->lifetime.template close<floor_waiter_t, floor_atomic_ref>()) return {};
    if constexpr (std::is_same_v<handle_type_, ustore_transaction_handle_t>)
        engine_of(child).database->transaction_free(child);
    else engine_of(child).database->snapshot_free(child);
    child->state = nullptr;
    util::status_t const released = leave_parent(child->database);
    child->lifetime.template settle<floor_waiter_t, floor_atomic_ref>();
    return released;
}

void ustore_snapshot_close(ustore_snapshot_close_t* arguments) {
    finish(*arguments->outcome, close_child(arguments->snapshot));
}

void ustore_snapshot_free(ustore_snapshot_t snapshot) {
    [[maybe_unused]] util::status_t const closed = close_child(snapshot);
    util::allocated_pointer<ustore_snapshot_handle_t, st::default_allocator_t> {snapshot}.reset();
}

char const* ustore_modality_name(ustore_modality_t modality) { return name_in(modality_names_k, modality); }
ustore_status_t ustore_modality_from_name(ustore_bytes_view_t name, ustore_modality_t* modality) {
    return value_in(modality_names_k, name, modality);
}
uint64_t ustore_modalities_compiled(void) { return modalities_compiled_k; }

void ustore_collection_list(ustore_collection_list_t* arguments) { route(arguments); }
void ustore_collection_create(ustore_collection_create_t* arguments) { route(arguments); }
void ustore_collection_find(ustore_collection_find_t* arguments) { route(arguments); }
void ustore_collection_drop(ustore_collection_drop_t* arguments) { route(arguments); }
void ustore_transaction_init(ustore_transaction_init_t* arguments) { route(arguments); }

ustore_view_t ustore_transaction_view(ustore_transaction_t transaction, ustore_watch_t watch) {
    // Every call refuses the head's tag on a handle
    if (util::past_last_enumerator(watch, ustore_watch_none_k)) return tagged_view(transaction, view_tag_t::head_k);
    return tagged_view(transaction, watch == ustore_watch_none_k ? view_tag_t::blind_k : view_tag_t::watching_k);
}

void ustore_transaction_stage(ustore_transaction_stage_t* arguments) { route(arguments); }
void ustore_transaction_commit(ustore_transaction_commit_t* arguments) { route(arguments); }
void ustore_transaction_rollback(ustore_transaction_rollback_t* arguments) { route(arguments); }

void ustore_transaction_close(ustore_transaction_close_t* arguments) {
    finish(*arguments->outcome, close_child(arguments->transaction));
}

void ustore_transaction_free(ustore_transaction_t transaction) {
    [[maybe_unused]] util::status_t const closed = close_child(transaction);
    util::allocated_pointer<ustore_transaction_handle_t, st::default_allocator_t> {transaction}.reset();
}

char const* ustore_change_kind_name(ustore_change_kind_t change_kind) {
    return name_in(change_kind_names_k, change_kind);
}
ustore_status_t ustore_change_kind_from_name(ustore_bytes_view_t name, ustore_change_kind_t* change_kind) {
    return value_in(change_kind_names_k, name, change_kind);
}

void ustore_changes_cursor_init(ustore_changes_cursor_init_t* arguments) { route(arguments); }
void ustore_changes_cursor_next(ustore_changes_cursor_next_t* arguments) { route(arguments); }

void ustore_changes_cursor_free(ustore_changes_cursor_t cursor) {
    if (!cursor) return;
    wait_calls_out(cursor->walk.lifetime);
    ustore_database_t const database = cursor->walk.database;
    if (cursor->state) engine_of(database).database->changes_cursor_free(cursor);
    util::allocated_pointer<ustore_changes_cursor_handle_t, st::default_allocator_t> {cursor}.reset();
    [[maybe_unused]] util::status_t const released = leave_parent(database);
}

char const* ustore_ingest_order_name(ustore_ingest_order_t order) { return name_in(ingest_order_names_k, order); }

ustore_status_t ustore_ingest_order_from_name(ustore_bytes_view_t name, ustore_ingest_order_t* order) {
    return value_in(ingest_order_names_k, name, order);
}

/** Refuses an ingest call on an executor computing on a device, as changes run on the host. */
util::status_t refuse_device_ingests(view_t const& runner) noexcept {
    if (residency_of(runner.executor) != vendored_residency_t::host_k)
        return {util::status_code_t::unsupported_k, "Ingests run on host executors"};
    return {};
}

util::status_t open_ingest(ustore_ingest_init_t& arguments, view_t const& runner) noexcept {
    if (!arguments.ingest) return {util::status_code_t::invalid_argument_k, "Needs an output for the ingest"};
    ustore_database_t const database = arguments.database;
    if (!database) return {util::status_code_t::uninitialized_k, "The database is null or closed"};
    if (util::past_last_enumerator(arguments.order, ustore_ingest_order_unsorted_k))
        return {util::status_code_t::invalid_argument_k, "Unknown ingest order"};
    if (database->access == access_t::read_only_k)
        return {util::status_code_t::read_only_k, "The database was opened read-only"};
    engine_t const& engine = engine_of(database);
    if (!engine.database->ingest_init) return {util::status_code_t::unsupported_k, "The engine ingests nothing"};
    if (util::status_t const refused = refuse_device_ingests(runner); refused.failed()) return refused;
    if (util::status_t const seeded = reserve_scratches(runner, 0); seeded.failed()) return seeded;
    fu_memory_domain_id_t const memory_domain = runner.executor ? runner.executor->memory_domain : 0;
    util::allocated_pointer<ustore_ingest_handle_t, st::default_allocator_t> ingest =
        util::allocate_unique<ustore_ingest_handle_t>(st::default_allocator_t {});
    if (!ingest) return {util::status_code_t::out_of_memory_k, "No room for the ingest"};
    ingest->engine = &engine;
    ingest->database = database;
    ingest->kept.memory = pageable_arena_t {.memory_domain = memory_domain};
    *arguments.ingest = ingest.get();
    util::status_t opened = engine.database->ingest_init(arguments, runner);
    if (opened.succeeded()) {
        opened = open_child(database);
        if (opened.failed()) engine.database->ingest_free(ingest.get());
    }
    if (opened.failed()) {
        *arguments.ingest = nullptr;
        util::arena_free_chunks(ingest->kept);
        return opened;
    }
    *arguments.ingest = ingest.release();
    floor_atomic_ref<std::uint32_t> {database->open_ingests}.fetch_add(1, std::memory_order_acq_rel);
    return {};
}

void ustore_ingest_init(ustore_ingest_init_t* arguments) {
    clear(arguments->ingest);
    dispatch<ustore_ingest_init_t, &open_ingest>(arguments);
}

/** Bytes the @p count strings of a tape in @p values span, or zero for an accessor or no tape. */
std::size_t tape_bytes(ustore_strings_view_t const& values, std::size_t count) noexcept {
    if (!count) return 0;
    if (values.layout == ustore_strings_layout_u64_tape_k && values.data.u64_tape.offsets)
        return values.data.u64_tape.offsets[count] - values.data.u64_tape.offsets[0];
    if (values.layout == ustore_strings_layout_u32_tape_k && values.data.u32_tape.offsets)
        return values.data.u32_tape.offsets[count] - values.data.u32_tape.offsets[0];
    return 0;
}

util::status_t append_ingest(ustore_ingest_append_t& arguments, view_t const& runner) noexcept {
    ustore_ingest_t const ingest = arguments.ingest;
    if (!ingest->state) return {util::status_code_t::invalid_argument_k, "The ingest is finished"};
    if (ingest->finishing) return {util::status_code_t::invalid_argument_k, "The ingest takes only another finish"};
    if (util::status_t const refused = refuse_device_ingests(runner); refused.failed()) return refused;
    // Each thread parses its share of the values into its scratch, about twice their bytes
    std::size_t const threads = runner.executor ? runner.executor->scratches.size() : 1;
    std::size_t const bytes = tape_bytes(arguments.values, arguments.count);
    if (util::status_t const seeded = reserve_scratches(runner, 2 * bytes / threads); seeded.failed()) return seeded;
    strings_arg_t values;
    if (util::status_t const gathered = gather_strings({arguments.values, arguments.count}, runner.scratch, values);
        gathered.failed())
        return gathered;
    return ingest->engine->database->ingest_append(arguments, values, runner);
}

void ustore_ingest_append(ustore_ingest_append_t* arguments) {
    dispatch<ustore_ingest_append_t, &append_ingest>(arguments);
}

/** Lets the engine drop what @p ingest never published, and stops counting it open on its
 *  database. */
void close_ingest(ustore_ingest_t ingest) noexcept {
    ingest->engine->database->ingest_free(ingest);
    ingest->state = nullptr;
    floor_atomic_ref<std::uint32_t> {ingest->database->open_ingests}.fetch_sub(1, std::memory_order_acq_rel);
}

util::status_t finish_ingest(ustore_ingest_finish_t& arguments, view_t const& runner) noexcept {
    ustore_ingest_t const ingest = arguments.ingest;
    if (!ingest->state) return {util::status_code_t::invalid_argument_k, "The ingest is finished"};
    if (util::status_t const refused = refuse_device_ingests(runner); refused.failed()) return refused;
    util::status_t landed {util::status_code_t::invalid_argument_k, "Unknown durability"};
    if (util::status_t const seeded = reserve_scratches(runner, 0); seeded.failed()) {
        close_ingest(ingest);
        return seeded;
    }
    if (!util::past_last_enumerator(arguments.durability, ustore_durability_flushed_k))
        landed = ingest->engine->database->ingest_finish(arguments, runner);
    ingest->finishing = landed == util::status_code_t::write_conflict_k;
    if (!ingest->finishing) close_ingest(ingest);
    return landed;
}

void ustore_ingest_finish(ustore_ingest_finish_t* arguments) {
    clear(arguments->commit_stamp);
    dispatch<ustore_ingest_finish_t, &finish_ingest>(arguments);
}

void ustore_ingest_free(ustore_ingest_t ingest) {
    if (!ingest) return;
    wait_calls_out(ingest->lifetime);
    ustore_database_t const database = ingest->database;
    if (ingest->state) close_ingest(ingest);
    util::arena_free_chunks(ingest->kept);
    util::allocated_pointer<ustore_ingest_handle_t, st::default_allocator_t> {ingest}.reset();
    [[maybe_unused]] util::status_t const released = leave_parent(database);
}
