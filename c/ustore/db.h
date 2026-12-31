/**
 *  @file c/ustore/db.h
 *  @author Ash Vardanian
 *  @date June 12, 2022
 *  @brief The binary interface every engine implements: databases, snapshots, transactions, views and
 *      collections.
 */

#ifndef UNUM_USTORE_DB_H
#define UNUM_USTORE_DB_H

#include "ustore/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 *  @brief An opaque handle to an open database, safe to share across threads from open until free.
 *
 *  An embedded database owns its directory, so no two processes may open the same one at once. A database holds no
 *  collection until one is created, and every call addresses the collections it created by identifier.
 */
typedef struct ustore_database_handle_t* ustore_database_t;

/** An opaque handle to a point-in-time state of the whole database, which reads address through
 *  @c ustore_snapshot_view. Short-lived: it pins the versions its reads need and is freed
 *  before its database. */
typedef struct ustore_snapshot_handle_t* ustore_snapshot_t;

/** An opaque handle to an optimistic transaction that groups operations across collections and
 *  modalities. It serves one call at a time, so a call on a transaction that serves an unfinished one finishes
 *  with @c ustore_status_contended_k, and is freed before its database. */
typedef struct ustore_transaction_handle_t* ustore_transaction_t;

/**
 *  @brief An opaque handle to what a read sees: the head of the database, a transaction or a snapshot.
 *
 *  @c NULL is the head. Others come from @c ustore_transaction_view and @c ustore_snapshot_view,
 *  which tag the parent's pointer and allocate nothing, so a view needs no free and dies with its
 *  parent, before which a cursor reading through it is freed. A view names its parent, not a
 *  moment: after a commit, a transaction's view reads the transaction's next generation. Writes
 *  take a transaction instead, so nothing can write through a snapshot.
 */
typedef struct ustore_view_handle_t* ustore_view_t;

/**
 *  @brief Sixteen bytes naming one thing everywhere, ordered as their bytes and compared with @c memcmp.
 *
 *  An integer spells as its 128-bit big-endian bytes, as Python's <tt>uuid.UUID(int=...)</tt> does,
 *  so identifiers made from integers order as the integers.
 */
typedef struct ustore_uuid_t {
    uint8_t bytes[16];
} ustore_uuid_t;

/** The identifier of a collection: a UUIDv7 its create mints once and never reuses, so it stays the same across
 *  restarts and never names two collections. The nil UUID names none. */
typedef struct ustore_collection_id_t {
    ustore_uuid_t uuid;
} ustore_collection_id_t;

/** The identifier of a value within one collection. */
typedef struct ustore_key_t {
    ustore_uuid_t uuid;
} ustore_key_t;

/** The length of a value in bytes, or an offset into a run of keys, wide enough for a run past 4 GB. */
typedef uint64_t ustore_length_t;

/** The smallest bitset, holding eight bits. */
typedef uint8_t ustore_octet_t;

/** A position in the order commits apply in, which grows with every commit: where a commit landed, or the newest
 *  commit a transaction or a snapshot reads. */
typedef uint64_t ustore_stamp_t;

/** A strided run of keys, one per task, where a zero stride repeats the first. */
typedef struct ustore_keys_view_t {

    /** First key of the run. */
    ustore_key_t const* data;

    /** Bytes between consecutive keys, where zero repeats the first one. */
    ustore_size_t stride;

} ustore_keys_view_t;

/** A strided run of collections, one per task, whose @c NULL data a call refuses with
 *  @c ustore_status_invalid_argument_k, as no collection was named. */
typedef struct ustore_collections_view_t {

    /** First collection of the run. */
    ustore_collection_id_t const* data;

    /** Bytes between consecutive collections, where zero repeats the first one. */
    ustore_size_t stride;

} ustore_collections_view_t;

/** A strided run of lengths or positions, one per task. */
typedef struct ustore_lengths_view_t {

    /** First length of the run. */
    ustore_length_t const* data;

    /** Bytes between consecutive lengths, where zero repeats the first one. */
    ustore_size_t stride;

} ustore_lengths_view_t;

/** Whether a predicate keeps a listed key or passes over it, numbered as USearch numbers its admissions. */
typedef enum ustore_admission_t {

    /** Pass over the key. */
    ustore_reject_k = 0,

    /** Keep the key among the listed ones. */
    ustore_admit_k = 1,

} ustore_admission_t;

/** Admits or rejects @p count listed keys at once, never zero, writing one admission per key into
 *  @p admissions, a buffer the library owns for the call and fills with @c ustore_reject_k first,
 *  so a key the handler leaves unanswered stays rejected. May be called concurrently from the
 *  executor's threads, so the handler and its state must be safe to call from several at once. */
typedef void (*ustore_predicate_callback_t)(ustore_key_t const* keys, ustore_admission_t* admissions,
                                            ustore_size_t count, void* state);

/** What one call costs the predicate's handler, which decides where in a scan it is asked. */
typedef enum ustore_predicate_cost_t {

    /** Asked once per page of listed keys, or per round of a cursor's task, before patterns or
     *  filters read any value, so it narrows those reads. */
    ustore_predicate_cost_cheap_k = 0,

    /** Asked once per page, or per round of a cursor's task, about the keys patterns and filters
     *  kept, for handlers that pay per call, such as a lookup in an external database. */
    ustore_predicate_cost_expensive_k = 1,

} ustore_predicate_cost_t;

/** The canonical spelling of a predicate cost, as @c ustore_predicate_cost_expensive_k spells
 *  "expensive", or "unrecognized". */
USTORE_EXPORT char const* ustore_predicate_cost_name(ustore_predicate_cost_t cost);

/** Reads a predicate cost back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_predicate_cost_from_name(ustore_bytes_view_t name, ustore_predicate_cost_t* cost);

/** The caller's verdict on the keys a scan lists, always asked on the host, as a scan on a device executor lists its
 *  pages there too. */
typedef struct ustore_predicate_t {

    /** The optional handler, where @c NULL admits every key. */
    ustore_predicate_callback_t callback;

    /** Opaque pointer passed to every @c callback call. */
    void* state;

    /** What one @c callback call costs the handler, which decides where in a scan it is asked. */
    ustore_predicate_cost_t cost;

} ustore_predicate_t;

/** How durable the writes a call publishes are once the call finishes. */
typedef enum ustore_durability_t {

    /** The writes are visible, and reach the disk as the engine's buffers fill. */
    ustore_durability_buffered_k = 0,

    /** The writes are on disk, at a cost that varies by engine and drive. */
    ustore_durability_flushed_k = 1,

} ustore_durability_t;

/** The canonical spelling of a durability, as @c ustore_durability_flushed_k
 *  spells "flushed", or "unrecognized". */
USTORE_EXPORT char const* ustore_durability_name(ustore_durability_t durability);

/** Reads a durability back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_durability_from_name(ustore_bytes_view_t name, ustore_durability_t* durability);

/** Whether a transaction records the keys a call reads or writes, to refuse its commit when another writer
 *  changes them first. */
typedef enum ustore_watch_t {

    /** Records the keys, so a concurrent change to any of them fails the commit with a conflict. */
    ustore_watch_keys_k = 0,

    /** Records nothing, so concurrent changes to these keys never fail the commit. */
    ustore_watch_none_k = 1,

} ustore_watch_t;

/** The canonical spelling of a watch, as @c ustore_watch_none_k
 *  spells "none", or "unrecognized". */
USTORE_EXPORT char const* ustore_watch_name(ustore_watch_t watch);

/** Reads a watch back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_watch_from_name(ustore_bytes_view_t name, ustore_watch_t* watch);

/** In what order a scan hands its keys over. */
typedef enum ustore_scan_mode_t {

    /** Keys come in order, each once, and only while present. */
    ustore_scan_mode_ordered_k = 0,

    /** Keys may come out of order, deleted or repeated, as each partition or run is walked on its own with no merge
     *  across them, so a page of fewer than all keys cannot resume where it ended. */
    ustore_scan_mode_unordered_k = 1,

} ustore_scan_mode_t;

/** The canonical spelling of a scan mode, as @c ustore_scan_mode_unordered_k spells "unordered", or
 *  "unrecognized". */
USTORE_EXPORT char const* ustore_scan_mode_name(ustore_scan_mode_t scan_mode);

/** Reads a scan mode back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_scan_mode_from_name(ustore_bytes_view_t name, ustore_scan_mode_t* scan_mode);

/** Which way a scan, a cursor or a measure walks a range from its start key. */
typedef enum ustore_scan_direction_t {

    /** Up from the start key, inclusive, to the end key, exclusive, smallest key first. */
    ustore_scan_direction_ascending_k = 0,

    /** Down from the start key, inclusive, to the end key, exclusive, largest key first. */
    ustore_scan_direction_descending_k = 1,

} ustore_scan_direction_t;

/** The canonical spelling of a scan direction, as @c ustore_scan_direction_descending_k spells
 *  "descending", or "unrecognized". */
USTORE_EXPORT char const* ustore_scan_direction_name(ustore_scan_direction_t scan_direction);

/** Reads a scan direction back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_scan_direction_from_name(ustore_bytes_view_t name,
                                                              ustore_scan_direction_t* scan_direction);

/** What dropping a collection removes. */
typedef enum ustore_drop_mode_t {

    /** The collection together with its name and every pair it holds. */
    ustore_drop_mode_collection_k = 0,

    /** Every key and value, keeping the collection. */
    ustore_drop_mode_pairs_k = 1,

    /** Every value, keeping the keys, which a strings collection refuses, as its values are keys.
     *  @c ustore_database_clear with this mode leaves strings collections untouched. */
    ustore_drop_mode_values_k = 2,

} ustore_drop_mode_t;

/** The canonical spelling of a drop mode, as @c ustore_drop_mode_pairs_k spells "pairs", or
 *  "unrecognized". */
USTORE_EXPORT char const* ustore_drop_mode_name(ustore_drop_mode_t drop_mode);

/** Reads a drop mode back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_drop_mode_from_name(ustore_bytes_view_t name, ustore_drop_mode_t* drop_mode);

/** Capabilities an engine reports. */
typedef enum ustore_capabilities_t {

    /** The engine supports transactions. */
    ustore_capabilities_transactions_k = 1,

    /** The engine supports snapshots. */
    ustore_capabilities_snapshots_k = 4,

    /** The engine writes a snapshot out as a database of its own, through @c
     *  ustore_snapshot_save. */
    ustore_capabilities_saves_snapshots_k = 8,

} ustore_capabilities_t;

/** The key that stands for no key, every bit of it set. */
static ustore_key_t const ustore_key_unknown_k = {
    {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}}};

/** How the transactions of the in-memory engine see each other's writes. */
typedef enum ustore_isolation_t {

    /** Every transaction appears to run alone at one moment between its start and its commit. */
    ustore_isolation_strict_serializable_k = 0,

    /** Every transaction reads the state its start saw and conflicts only over what it writes. */
    ustore_isolation_snapshot_k = 1,

} ustore_isolation_t;

/** The canonical spelling of an isolation, as @c ustore_isolation_strict_serializable_k
 *  spells "strict-serializable", or "unrecognized". */
USTORE_EXPORT char const* ustore_isolation_name(ustore_isolation_t isolation);

/** Reads an isolation back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_isolation_from_name(ustore_bytes_view_t name, ustore_isolation_t* isolation);

/** The engine serving a database, as @c ustore_database_describe reports it. */
typedef enum ustore_engine_t {

    /** The in-memory engine of @c ustore_database_init_ram and @c ustore_database_open_ram. */
    ustore_engine_ram_k = 0,

    /** The RocksDB engine of @c ustore_database_open_rocksdb and @c ustore_database_view_rocksdb. */
    ustore_engine_rocksdb_k = 1,

    /** The LevelDB engine of @c ustore_database_open_leveldb. */
    ustore_engine_leveldb_k = 2,

    /** The NVMe engine of @c ustore_database_open_nvme. */
    ustore_engine_nvme_k = 3,

} ustore_engine_t;

/** The canonical spelling of an engine, as @c ustore_engine_rocksdb_k
 *  spells "rocksdb", or "unrecognized". */
USTORE_EXPORT char const* ustore_engine_name(ustore_engine_t engine);

/** Reads an engine back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_engine_from_name(ustore_bytes_view_t name, ustore_engine_t* engine);

#pragma region Database

/** A directory the data files may occupy, with the bytes they may take there. */
typedef struct ustore_data_directory_t {

    /** The directory, which must exist; on NVMe also an extent of a raw device, as in
     *  @c /dev/nvme0n1@64GiB+16GiB, whose length may come from @c max_bytes instead. */
    ustore_bytes_view_t path;

    /** Bytes the files may take there, zero being unlimited on RocksDB and the whole
     *  directory on NVMe; a raw device is refused without a length here or in its path. */
    ustore_size_t max_bytes;

} ustore_data_directory_t;

/** The arguments of @c ustore_database_init_ram. */
typedef struct ustore_database_init_ram_t {

    /** Output for the new database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Output for the outcome, final on return. */
    ustore_outcome_t* outcome;

    /** How transactions see each other. */
    ustore_isolation_t isolation;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

    /** Bytes of keys and values the database may hold, past which a write, import or ingest
     *  answers @c ustore_status_capacity_exhausted_k. Every write counts the bytes it lands, and
     *  only a clear gives them back, as removals and overwrites leave older versions to the store;
     *  zero takes 16 GiB. */
    ustore_size_t memory_limit;

    /** Conflicts with concurrent commits a commit of the database's own absorbs before it answers
     *  @c ustore_status_write_conflict_k; zero derives 12 per logical core, enough that a commit
     *  racing a committer on every core loses all of its rounds with odds of one in 65536. */
    ustore_size_t commit_conflicts_limit;

} ustore_database_init_ram_t;

/**
 *  @brief Starts an empty database of the in-memory engine, which persists nowhere, on the calling
 *      thread, as there is nothing for an executor to run.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_out_of_memory_k No room for the database.
 *  - @c ustore_status_invalid_argument_k The @c database output is @c NULL, or the isolation or the
 *    CPU class ceiling is unknown.
 *  - @c ustore_status_unsupported_k No class this build compiled fits under the ceiling
 *    on this CPU.
 */
USTORE_EXPORT void ustore_database_init_ram(ustore_database_init_ram_t* arguments);

/** The arguments of @c ustore_database_open_ram. */
typedef struct ustore_database_open_ram_t {

    /** Output for the opened database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Directory the database persists in as one image, which must exist. */
    ustore_bytes_view_t directory;

    /** How transactions see each other. */
    ustore_isolation_t isolation;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

    /** Bytes of keys and values the database may hold, past which a write, import or ingest
     *  answers @c ustore_status_capacity_exhausted_k. Every write counts the bytes it lands, and
     *  only a clear gives them back, as removals and overwrites leave older versions to the store;
     *  zero takes 16 GiB. */
    ustore_size_t memory_limit;

    /** Conflicts with concurrent commits a commit of the database's own absorbs before it answers
     *  @c ustore_status_write_conflict_k; zero derives 12 per logical core, enough that a commit
     *  racing a committer on every core loses all of its rounds with odds of one in 65536. */
    ustore_size_t commit_conflicts_limit;

} ustore_database_open_ram_t;

/**
 *  @brief Serves a directory in place through the in-memory engine, loading the image it holds, if any, and rewriting
 *      it whole on a flushed commit and on @c ustore_database_flush, never on free.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_device_k The executor computes on a device.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_invalid_argument_k The @c directory is empty, the @c database output
 *    is @c NULL, or the isolation or the CPU class ceiling is unknown.
 *  - @c ustore_status_unsupported_k No class this build compiled fits under the ceiling on this
 *    CPU.
 *  - @c ustore_status_not_found_k The directory does not exist.
 *  - @c ustore_status_malformed_k The image has an unknown format, is truncated or names an unknown
 *    modality.
 */
USTORE_EXPORT void ustore_database_open_ram(ustore_database_open_ram_t* arguments);

/** The arguments of @c ustore_database_open_rocksdb. */
typedef struct ustore_database_open_rocksdb_t {

    /** Output for the opened database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Directory of the database, which must exist. */
    ustore_bytes_view_t directory;

    /** Directories the table files fill in order, or null to keep them in @c directory. */
    ustore_data_directory_t const* data_directories;

    /** Entries of @c data_directories. */
    ustore_size_t data_directories_count;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

    /** Bytes of host memory the engine may cache and buffer, a quarter of it for one block cache
     *  and a quarter for one write buffer manager every column family shares; zero takes 1 GiB. */
    ustore_size_t memory_limit;

    /** Threads of the pool this database owns, which runs its flushes and compactions, never the
     *  process-global environment's; zero takes 2. */
    ustore_size_t background_threads;

} ustore_database_open_rocksdb_t;

/**
 *  @brief Serves a directory in place through the RocksDB engine, creating the database if absent.
 *
 *  @par Statuses:
 *  - @c ustore_status_unsupported_k The library was built without the engine, or no class this
 *    build compiled fits under the ceiling on this CPU.
 *  - @c ustore_status_device_k The executor computes on a device.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_invalid_argument_k The @c database output is @c NULL, the @c directory is
 *    empty, the counted @c data_directories are @c NULL or one has an empty path, or the CPU
 *    class ceiling is unknown.
 *  - @c ustore_status_not_found_k The directory does not exist.
 *  - @c ustore_status_malformed_k A column family or a collections entry is of another layout or
 *    corrupt.
 */
USTORE_EXPORT void ustore_database_open_rocksdb(ustore_database_open_rocksdb_t* arguments);

/** The arguments of @c ustore_database_view_rocksdb. */
typedef struct ustore_database_view_rocksdb_t {

    /** Output for the opened database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Directory of an existing database. */
    ustore_bytes_view_t directory;

    /** Directories the table files fill, as the database was opened with, or null to find them in @c directory. */
    ustore_data_directory_t const* data_directories;

    /** Entries of @c data_directories. */
    ustore_size_t data_directories_count;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

    /** Bytes of host memory the engine may cache and buffer, a quarter of it for one block cache
     *  and a quarter for one write buffer manager every column family shares; zero takes 1 GiB. */
    ustore_size_t memory_limit;

    /** Threads of the pool this database owns, which runs its flushes and compactions, never the
     *  process-global environment's; zero takes 2. */
    ustore_size_t background_threads;

} ustore_database_view_rocksdb_t;

/**
 *  @brief Serves a directory in place through the RocksDB engine, read-only.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  The database reads the state its directory held at open, and refuses every call that would
 *  change it with @c ustore_status_read_only_k: writes, removes, transactions, collection creates
 *  and drops, clears and compactions. Snapshots and their saves still serve.
 *
 *  @par Statuses:
 *  - @c ustore_status_unsupported_k The library was built without the engine, or no class this
 *    build compiled fits under the ceiling on this CPU.
 *  - @c ustore_status_device_k The executor computes on a device.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_invalid_argument_k The @c database output is @c NULL, the @c directory is
 *    empty, the counted @c data_directories are @c NULL or one has an empty path, or the CPU
 *    class ceiling is unknown.
 *  - @c ustore_status_not_found_k The directory does not exist.
 *  - @c ustore_status_malformed_k A column family or a collections entry is of another layout or
 *    corrupt, the system collections are missing, or a crashed create or drop left a family behind.
 */
USTORE_EXPORT void ustore_database_view_rocksdb(ustore_database_view_rocksdb_t* arguments);

/** The arguments of @c ustore_database_open_leveldb. */
typedef struct ustore_database_open_leveldb_t {

    /** Output for the opened database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Directory of the database, which must exist. */
    ustore_bytes_view_t directory;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

    /** Bytes of host memory the engine may cache and buffer, a quarter of it for the block cache
     *  and a quarter for the write buffer; zero takes 1 GiB. */
    ustore_size_t memory_limit;

    /** Threads that compact the database, of which LevelDB runs one, so zero and one are accepted
     *  and more answers @c ustore_status_unsupported_k. */
    ustore_size_t background_threads;

} ustore_database_open_leveldb_t;

/**
 *  @brief Serves a directory in place through the LevelDB engine, creating the database if absent.
 *
 *  @par Statuses:
 *  - @c ustore_status_unsupported_k The library was built without the engine, more than one
 *    @c background_threads are asked, or no class this build compiled fits under the ceiling on
 *    this CPU.
 *  - @c ustore_status_device_k The executor computes on a device.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_invalid_argument_k The @c database output is @c NULL, the @c directory is
 *    empty, or the CPU class ceiling is unknown.
 *  - @c ustore_status_not_found_k The directory does not exist.
 */
USTORE_EXPORT void ustore_database_open_leveldb(ustore_database_open_leveldb_t* arguments);

/** The arguments of @c ustore_database_open_nvme, where every zero size or count keeps the engine's default. */
typedef struct ustore_database_open_nvme_t {

    /** Output for the opened database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. The
     *  database moves bytes as the placement of one made by @c ustore_executor_for_nvme names, read
     *  once here, and with that call's defaults for any other executor and for none. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** The manifest, <tt>\<database\>.ustore.json</tt>, whose directory must exist and holds the database's
     *  first data directory, or the raw extent its first slot opens, like
     *  @c /dev/nvme0n1@64GiB+16GiB. */
    ustore_bytes_view_t directory;

    /** Further data directories every run may land on, the one with the most free bytes taking
     *  it, or null. */
    ustore_data_directory_t const* data_directories;

    /** Entries of @c data_directories. */
    ustore_size_t data_directories_count;

    /** Placement only: an executor of @c ustore_executor_for_vram on NVIDIA, AMD or Apple devices,
     *  whose first device, scratch budget and, on NVIDIA, GPUDirect Storage mode every merge of the
     *  database takes, read once here without waiting for a call it runs, so it may be freed
     *  afterwards; @c NULL merges on host threads. */
    ustore_executor_t compactions;

    /** Bytes of host memory the engine may pin and cache. */
    ustore_size_t memory_limit;

    /** Bytes a transaction may buffer before it must commit. */
    ustore_size_t transaction_max_bytes;

    /** Deltas a transaction may buffer before it must commit. */
    ustore_size_t transaction_max_deltas;

    /** Operations that may run on one collection at once. */
    ustore_size_t collection_concurrency_limit;

    /** Bytes of values each collection may cache. */
    ustore_size_t collection_cache_limit;

    /** Bytes of memory runs a collection holds before the commit that crosses them flushes level 0. */
    ustore_size_t collection_memory_runs_max_bytes;

    /** Deltas of memory runs a collection holds before the commit that crosses them flushes level 0. */
    ustore_size_t collection_memory_runs_max_deltas;

    /** How many times larger each level of a collection is than the one above it. */
    ustore_size_t collection_level_enlarge_factor;

    /** Bytes of every value of a collection whose values share one size, or zero for varying sizes. */
    ustore_size_t collection_value_size;

    /** Bytes of the largest value of a collection whose values vary in size. */
    ustore_size_t collection_value_max_size;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

    /** Conflicts with concurrent commits a commit of the database's own absorbs before it answers
     *  @c ustore_status_write_conflict_k; zero derives 12 per logical core, enough that a commit
     *  racing a committer on every core loses all of its rounds with odds of one in 65536. */
    ustore_size_t commit_conflicts_limit;

} ustore_database_open_nvme_t;

/**
 *  @brief Serves the database a manifest names through the NVMe engine, creating it when the
 *      manifest is absent.
 *
 *  @par Statuses:
 *  @c ustore_status_unsupported_k means the library was built without the engine, SPDK is asked
 *  for, the manifest or a slot has another format version, the @c compactions executor drives an
 *  NVIDIA, AMD or Apple device that loaded no bundle of the library's kernels, the io_uring NVMe
 *  class was named on a kernel without one, or no compiled class fits under the
 *  @c cpu_class_ceiling.
 *
 *  - @c ustore_status_device_k The executor computes on a device, or the @c compactions executor is
 *    no VRAM one.
 *  - @c ustore_status_uninitialized_k Either executor is closed.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_invalid_argument_k The @c database output is @c NULL, the @c directory is
 *    empty or names no @c .ustore.json file nor raw address, the counted @c data_directories are
 *    @c NULL, one has an empty path or a path past the platform's limit, the NVMe class or the CPU
 *    class ceiling is unknown, or a size or count is out of range.
 *  - @c ustore_status_out_of_memory_k The @c memory_limit refuses the arena or the channels.
 *  - @c ustore_status_not_found_k The manifest's directory does not exist.
 *  - @c ustore_status_already_exists_k The first slot of a raw medium belongs to something else.
 *  - @c ustore_status_capacity_exhausted_k The drives need more queue pairs than a disk holds, or
 *    the @c memory_limit leaves no block per channel.
 *  - @c ustore_status_malformed_k The manifest is corrupt or names a SHA-256 a run's bytes miss,
 *    or raw data directories are listed in another order than the database was created with.
 */
USTORE_EXPORT void ustore_database_open_nvme(ustore_database_open_nvme_t* arguments);

/** The arguments of @c ustore_database_view_nvme, where a zero size keeps the engine's default. */
typedef struct ustore_database_view_nvme_t {

    /** Output for the opened database, left @c NULL on failure. */
    ustore_database_t* database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. The
     *  database moves bytes as the placement of one made by @c ustore_executor_for_nvme names, read
     *  once here, and with that call's defaults for any other executor and for none. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** The manifest of an existing database, <tt>\<database\>.ustore.json</tt>, in its first data
     *  directory. */
    ustore_bytes_view_t directory;

    /** Further data directories, as the database was opened with, or null. */
    ustore_data_directory_t const* data_directories;

    /** Entries of @c data_directories. */
    ustore_size_t data_directories_count;

    /** Bytes of host memory the engine may pin and cache. */
    ustore_size_t memory_limit;

    /** Operations that may run on one collection at once. */
    ustore_size_t collection_concurrency_limit;

    /** Bytes of values each collection may cache. */
    ustore_size_t collection_cache_limit;

    /** The newest CPU class the database may confine its waits, atomics and string kernels to,
     *  intersected with what the CPU runs, so a class the CPU lacks narrows the pick rather than
     *  refusing it; zero sets none. The description reports the class picked. */
    ustore_cpu_class_t cpu_class_ceiling;

} ustore_database_view_nvme_t;

/**
 *  @brief Serves the database a manifest names through the NVMe engine, read-only.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  The database reads the state its manifest named at open, up to its durable stamp, and writes
 *  nothing to any data directory: no manifest, no recovery of torn commits and no sweep of leftover
 *  runs, at open or at close. It takes no lock, so it reads beside a writer the runs its manifest
 *  named. It refuses every call that would change it with @c ustore_status_read_only_k: writes,
 *  removes, transactions, collection creates and drops, clears, flushes, ingests and compactions.
 *  Snapshots and their saves still serve.
 *
 *  @par Statuses:
 *  - @c ustore_status_unsupported_k The library was built without the engine, the manifest names
 *    raw media, or no compiled class fits under the @c cpu_class_ceiling.
 *  - @c ustore_status_device_k The executor computes on a device.
 *  - @c ustore_status_uninitialized_k The @c executor is closed.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_invalid_argument_k The @c database output is @c NULL, the @c directory names
 *    no @c .ustore.json file, the counted @c data_directories are @c NULL or one has an empty path,
 *    or a size is out of range.
 *  - @c ustore_status_not_found_k The manifest or its directory does not exist.
 *  - @c ustore_status_malformed_k The manifest is corrupt or the system collections are missing.
 */
USTORE_EXPORT void ustore_database_view_nvme(ustore_database_view_nvme_t* arguments);

/** What an open database reports about itself in one call, where every size is the engine's estimate, and zero where
 *  the engine keeps none. */
typedef struct ustore_database_description_t {

    /** The capabilities of the engine. */
    ustore_capabilities_t capabilities;

    /** The engine serving the database. */
    ustore_engine_t engine;

    /** How transactions see each other: what the RAM engine was opened with, and @c ustore_isolation_snapshot_k
     *  elsewhere. */
    ustore_isolation_t isolation;

    /** The CPU class the engine's calls run as, picked at open under the @c cpu_class_ceiling, or
     *  @c ustore_cpu_class_unknown_k for RocksDB and LevelDB, which run no class's kernels. */
    ustore_cpu_class_t cpu_class;

    /** Keys across every collection. */
    ustore_size_t keys;

    /** Bytes of memory the engine holds for the data. */
    ustore_size_t memory_bytes;

    /** Bytes the files of the database take on disk. */
    ustore_size_t disk_bytes;

    /** Bytes of the NVMe engine's io_uring arena the locked-memory cap refused to pin, so each
     *  request pins its own. */
    ustore_size_t unpinned_staging_bytes;

    /** Requests the NVMe engine sent unpinned while its arena was pinned, as each crossed a
     *  gibibyte of it. */
    ustore_size_t requests_across_registered_slots;

    /** Conflicts a commit of the database's own absorbs before it answers
     *  @c ustore_status_write_conflict_k, as its open named or derived them, on the RAM and NVMe
     *  engines, and zero elsewhere. */
    ustore_size_t commit_conflicts_limit;

} ustore_database_description_t;

/** The arguments of @c ustore_database_describe. */
typedef struct ustore_database_describe_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Output for the description, filled whole; zeroed on failure. */
    ustore_database_description_t* description;

} ustore_database_describe_t;

/**
 *  @brief Reports the engine of an open database, what it supports and how much it holds.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_invalid_argument_k The @c description output is @c NULL, on the RAM and NVMe
 *    engines.
 */
USTORE_EXPORT void ustore_database_describe(ustore_database_describe_t* arguments);

/** The arguments of @c ustore_database_clear, which empties every collection at once at the head. */
typedef struct ustore_database_clear_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** What goes: every pair, keeping the collections and their names; every collection with its name; or every
     *  value, keeping the keys where the engine can. */
    ustore_drop_mode_t mode;

} ustore_database_clear_t;

/**
 *  @brief Empties every collection at once, as @c ustore_collection_drop empties one.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  Every engine refuses to drop the collections while a snapshot is open, since the
 *  snapshot belongs to its holder, and NVMe while a transaction is open too, as both read
 *  runs a drop gives back.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call, an ingest of the database is
 *    open, or @c ustore_drop_mode_collection_k finds a snapshot open, or a transaction open on the
 *    NVMe engine; nothing changes.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_invalid_argument_k The @c mode is unknown.
 *  - @c ustore_status_not_found_k A listed collection was dropped meanwhile, on the NVMe engine.
 *  - @c ustore_status_write_conflict_k Concurrent commits kept conflicting, on the RAM and NVMe
 *    engines.
 */
USTORE_EXPORT void ustore_database_clear(ustore_database_clear_t* arguments);

/**
 *  @brief One compaction in flight: the phase it reached, and the list of collections it opened
 *      with, which it owns.
 *
 *  A @c ustore_database_compact holding it continues where a cancel stopped it;
 *  @c ustore_database_compact_plan_free frees it. A plan opens only with an executor and continues
 *  on any host executor; each call names the database the plan was opened on, which must outlive
 *  the call and the plan's free. A database admits one live plan at a time.
 */
typedef struct ustore_database_compact_plan_handle_t* ustore_database_compact_plan_t;

/** The arguments of @c ustore_database_compact. */
typedef struct ustore_database_compact_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** The @b optional handler, called at every barrier of every phase with that phase's units; a
     *  cancel stops at that barrier and answers @c ustore_status_cancelled_k. */
    ustore_progress_t progress;

    /** The @b optional plan: @c NULL runs the compaction to its end, and a cancel keeps what it
     *  compacted; with an @c executor, a @c NULL pointee opens one that a cancel leaves live, set
     *  by the time the call is final, and a live one continues from the phase it stopped at. */
    ustore_database_compact_plan_t* plan;

    /** The @b optional output for where this call stopped, @c ustore_phase_done_k once the
     *  compaction ended; a refused call leaves it as it was. */
    ustore_phase_progress_t* phase;

} ustore_database_compact_t;

/**
 *  @brief Reclaims the space overwritten and removed data still takes: RocksDB and LevelDB flush
 *      and compact their trees, the NVMe engine flushes its memory runs and merges its levels, and
 *      the RAM engine frees the versions no reader needs and rewrites its image.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  The work runs in phases, @c ustore_phase_flush_k, @c ustore_phase_merge_k and
 *  @c ustore_phase_reclaim_k, each engine running the ones it has, in tasks: a collection on RAM
 *  and a column family on RocksDB, while the NVMe and LevelDB merges repeat in passes of one task,
 *  over the levels due and over each collection's key range. With an @c executor, the tasks of one
 *  phase run at once on its threads. Each barrier reports its phase's units: the bytes of its tasks
 *  where the engine measures them, as RocksDB does, and one per task elsewhere. A cancel starts no
 *  further phase, keeping what the phases run compacted; with a @c plan, the next call naming it
 *  continues from the phase it stopped at, and @c ustore_database_compact_plan_free frees it. A
 *  call naming no plan runs one of its own to its end, freeing it after.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_invalid_argument_k A @c plan without an @c executor.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_contended_k The executor serves another call, another compaction or live plan
 *    holds the database, or an ingest of the database is open; the call changes nothing.
 *  - @c ustore_status_cancelled_k The @c progress callback stopped the call; a plan stays live.
 */
USTORE_EXPORT void ustore_database_compact(ustore_database_compact_t* arguments);

/**
 *  @brief Waits until no call runs the plan, then frees it, so another compaction may open on its
 *      database, which keeps what the plan compacted.
 *  @param[in,out] plan The plan, read once the call that opened it is final; @c NULL is safe.
 */
USTORE_EXPORT void ustore_database_compact_plan_free(ustore_database_compact_plan_t plan);

/** The arguments of @c ustore_database_flush. */
typedef struct ustore_database_flush_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

} ustore_database_flush_t;

/**
 *  @brief Makes every commit that returned before this call durable, as if each had asked for
 *      @c ustore_durability_flushed_k.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  LevelDB syncs only its current log, so a commit in a log it already rotated stays unsynced
 *  until its compaction lands.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call, or an ingest of the database is
 *    open; the call changes nothing.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 */
USTORE_EXPORT void ustore_database_flush(ustore_database_flush_t* arguments);

/** The arguments of @c ustore_database_close. */
typedef struct ustore_database_close_t {

    /** The database to close; @c NULL and one already closed succeed. */
    ustore_database_t database;

    /** Output for the outcome, final on return. */
    ustore_outcome_t* outcome;

} ustore_database_close_t;

/**
 *  @brief Waits out the calls in flight on the database, then releases everything it holds: its
 *      data, files and their locks, NVMe sections, device memory and threads.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  It flushes nothing, as the free does, so commits made with @c ustore_durability_buffered_k that
 *  the RAM and NVMe engines still hold in memory are lost without a failure: call
 *  @c ustore_database_flush first. RocksDB alone syncs its log as it closes.
 *
 *  Open transactions, snapshots, changes cursors, ingests and compaction plans keep the database's
 *  state until the last of them is freed, which releases it; everything else releases at once. This
 *  close succeeds while any of them is open, and the later release answers through the close of the
 *  last transaction or snapshot, while a free drops its failure.
 *
 *  What remains is a small shell, on which every later call, and every call on a transaction,
 *  snapshot, cursor, changes cursor, ingest or compaction plan of it, answers
 *  @c ustore_status_uninitialized_k, until @c ustore_database_free deletes it. The outcomes of the
 *  calls waited out are final once it returns, and of several threads closing one database, none
 *  returns while another still releases it. Close exists for languages that share references to a
 *  handle, and to report what the release found; C, C++ and Rust may call the free alone, as it
 *  closes the database first. Never call it from a callback of a call naming the database, which
 *  would wait on itself.
 *
 *  It answers the first failure and releases the rest all the same, so the database is closed
 *  whatever it answers. The RAM engine releases memory alone and always succeeds.
 *
 *  @par Statuses:
 *  - @c ustore_status_io_k A file, a medium or a lock of the NVMe engine failed as it closed, which
 *    leaves none of them held and everything flushed durable, or RocksDB could not sync or close
 *    its log, so the commits past the last flush may be lost.
 *  - @c ustore_status_device_k The GPU running the database's compactions failed the work submitted
 *    to it. The stored data is intact, and the scratch that device may still write stays allocated
 *    until the process ends.
 */
USTORE_EXPORT void ustore_database_close(ustore_database_close_t* arguments);

/**
 *  @brief Closes the database unless @c ustore_database_close already did, then frees the shell
 *      left, doing no I/O and reporting nothing.
 *  @param[in,out] database The database to be freed; @c NULL is safe.
 *
 *  Every cursor, changes cursor, ingest, compaction plan, transaction and snapshot of it is freed
 *  first, as their frees may read it. Commits made with @c ustore_durability_buffered_k and not yet
 *  flushed are not on disk: call @c ustore_database_flush on an executor before freeing.
 */
USTORE_EXPORT void ustore_database_free(ustore_database_t database);

#pragma endregion Database

#pragma region Snapshots

/** The arguments of @c ustore_snapshot_init. */
typedef struct ustore_snapshot_init_t {

    /** Output for the new snapshot, which the caller frees with @c ustore_snapshot_free; @c NULL on failure. */
    ustore_snapshot_t* snapshot;

    /** An open database. */
    ustore_database_t database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Optional output for the stamp the snapshot reads at; zeroed on failure. */
    ustore_stamp_t* read_stamp;

} ustore_snapshot_init_t;

/**
 *  @brief Pins a point-in-time state of the database until @c ustore_snapshot_free releases it.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call, or a collection drop is in
 *    progress on the NVMe engine.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_invalid_argument_k The @c snapshot output is @c NULL.
 */
USTORE_EXPORT void ustore_snapshot_init(ustore_snapshot_init_t* arguments);

/** The arguments of @c ustore_snapshot_save. */
typedef struct ustore_snapshot_save_t {

    /** The snapshot to save, a child of its database. */
    ustore_snapshot_t snapshot;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Directory that receives the saved database, or on NVMe its manifest,
     *  <tt>\<database\>.ustore.json</tt>, or the raw address of its first slot. */
    ustore_bytes_view_t path;

    /** Optional callback reporting the bytes saved. */
    ustore_progress_t progress;

} ustore_snapshot_save_t;

/**
 *  @brief Writes a snapshot out as a new database of the same engine, which that engine's open then serves.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  The copy holds exactly the collections and names the snapshot records, whatever changed since.
 *  RocksDB and LevelDB create @c path, while the RAM engine writes its image into the directory
 *  @c path names. Its progress counts the bytes of the keys and values saved, and a save its
 *  progress callback cancels removes what it wrote, as a failed one does. The NVMe engine names the
 *  SHA-256 of every run in the saved manifest, which the first open of the copy checks before it
 *  reads and then drops from every manifest it publishes.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c snapshot, or a closed @c executor.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_invalid_argument_k The @c path is empty on the NVMe engine, or RocksDB finds a
 *    database there already.
 *  - @c ustore_status_not_found_k The @c path is no directory on the RAM engine, or a collection was
 *    dropped meanwhile on the NVMe engine.
 */
USTORE_EXPORT void ustore_snapshot_save(ustore_snapshot_save_t* arguments);

/**
 *  @brief Names a snapshot as the view a read sees, without allocating.
 *  @param[in] snapshot A snapshot, which the view dies with.
 *  @return The view, or @c NULL, the head, for a @c NULL snapshot.
 */
USTORE_EXPORT ustore_view_t ustore_snapshot_view(ustore_snapshot_t snapshot);

/** The arguments of @c ustore_snapshot_close. */
typedef struct ustore_snapshot_close_t {

    /** The snapshot to close; @c NULL and one already closed succeed. */
    ustore_snapshot_t snapshot;

    /** Output for the outcome, final on return. */
    ustore_outcome_t* outcome;

} ustore_snapshot_close_t;

/**
 *  @brief Waits out the calls in flight on the snapshot, then releases its pins and buffers.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  Every later call reading through it, or through a cursor over it, answers
 *  @c ustore_status_uninitialized_k until @c ustore_snapshot_free deletes the shell left. C, C++
 *  and Rust may call the free alone, which closes first. Never call it from a callback of a call
 *  naming the snapshot, which would wait on itself.
 *
 *  It always succeeds, unless its database was closed before and waited for this snapshot alone:
 *  then it releases that database too and answers the statuses of @c ustore_database_close.
 */
USTORE_EXPORT void ustore_snapshot_close(ustore_snapshot_close_t* arguments);

/**
 *  @brief Closes the snapshot unless @c ustore_snapshot_close already did, unpinning the versions
 *      only it kept, then frees the shell left with every view of it.
 *  @param[in,out] snapshot The snapshot to be freed; @c NULL is safe.
 *
 *  Every cursor reading through it is freed first, and it is freed before its database.
 */
USTORE_EXPORT void ustore_snapshot_free(ustore_snapshot_t snapshot);

#pragma endregion Snapshots

/** What a collection holds, recorded beside its name so a view of another kind is refused. Zero names no modality. */
typedef enum ustore_modality_t {

    /** Binary values of @c blobs.h. */
    ustore_modality_blobs_k = 1,

    /** JSON documents of @c docs.h. */
    ustore_modality_docs_k = 2,

    /** Vertices and their edges of @c graph.h. */
    ustore_modality_graph_k = 3,

    /** Values keyed by strings of @c strings.h. */
    ustore_modality_strings_k = 4,

    /** Ordered documents of @c pages.h. */
    ustore_modality_pages_k = 5,

} ustore_modality_t;

/** The canonical spelling of a modality, as @c ustore_modality_graph_k spells "graph", or "unrecognized". */
USTORE_EXPORT char const* ustore_modality_name(ustore_modality_t modality);

/** Reads a modality back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_modality_from_name(ustore_bytes_view_t name, ustore_modality_t* modality);

/** The modalities this build serves, as bit @c n set for the modality of value @c n, blobs always
 *  among them. */
USTORE_EXPORT uint64_t ustore_modalities_compiled(void);

#pragma region Collections

/**
 *  @brief The arguments of @c ustore_collection_list, which exports every collection with its name and modality.
 *
 *  The system collections, @c _names and @c _collections, are never listed, and the order of the others is the
 *  engine's. A listing describes the database, never a transaction, so it reads the head or a snapshot.
 */
typedef struct ustore_collection_list_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Optional snapshot whose collections are listed, where @c NULL lists the head. */
    ustore_snapshot_t snapshot;

    /** Optional output for the identifiers of the collections, inside @c arena. */
    ustore_collection_id_t const** collections;

    /** Optional output for what every collection holds, inside @c arena. */
    ustore_modality_t const** modalities;

    /** Optional output for the names as a tape inside @c arena, in the order of the identifiers, where a collection
     *  without a name has an empty one. */
    ustore_strings_view_t* names;

    /** Output for the collections written; zeroed on failure. */
    ustore_size_t* written;

    /** Rewound by this call, then holding every output it writes; @c NULL is refused. */
    ustore_arena_t arena;

} ustore_collection_list_t;

/**
 *  @brief Lists the collections of the database.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_invalid_argument_k The @c written output is @c NULL.
 *  - @c ustore_status_contended_k The arena serves another call, or the executor serves another
 *    call.
 *  - @c ustore_status_uninitialized_k The @c database or the @c arena is @c NULL or closed, or the
 *    @c executor is closed.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_not_found_k A listed collection was dropped meanwhile, on the NVMe engine.
 */
USTORE_EXPORT void ustore_collection_list(ustore_collection_list_t* arguments);

/**
 *  @brief The arguments of @c ustore_collection_create, which always creates an empty collection and answers the
 *      identifier addressing it.
 *
 *  Runs at the head of the database. A name is recorded with the collection in one step and
 *  survives a crash beside it, and a name another collection holds, even one a concurrent creator
 *  took first, fails the call and creates nothing. Each engine keeps the names in the system
 *  collection @c _names and every collection's modality and name in @c _collections, which no
 *  identifier reaches, and a name resolves in two phases: once through @c ustore_collection_find,
 *  and from then on by identifier, as no other call holds one. A name starting with @c _ is
 *  reserved for system collections and refused.
 */
typedef struct ustore_collection_create_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Optional name no other collection holds and not starting with @c _, where a zeroed view
     *  creates a collection without one. */
    ustore_bytes_view_t name;

    /** What the collection holds, which fixes how it is keyed and so which calls reach it. */
    ustore_modality_t modality;

    /** Output for the identifier of the collection, zeroed on failure. */
    ustore_collection_id_t* collection;

} ustore_collection_create_t;

/**
 *  @brief Creates an empty collection, named or not.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call, or an ingest of the database is
 *    open; the call changes nothing.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_invalid_argument_k The @c modality is unknown, the @c name starts with @c _ or
 *    is empty with non-null data, or the @c collection output is @c NULL.
 *  - @c ustore_status_unsupported_k The executor computes on a device, the build omits the
 *    @c modality, or a documents, graph or pages collection is asked of an NVMe database whose
 *    values share one size.
 *  - @c ustore_status_already_exists_k Another collection holds the @c name.
 *  - @c ustore_status_write_conflict_k Concurrent commits kept conflicting, on the RAM and NVMe
 *    engines.
 *  - @c ustore_status_capacity_exhausted_k The name outgrows the NVMe schema's record.
 */
USTORE_EXPORT void ustore_collection_create(ustore_collection_create_t* arguments);

/**
 *  @brief The arguments of @c ustore_collection_find, which reads the collections a batch of names address.
 *
 *  Collections are created and dropped only at the head, so their names are read at the head or at
 *  a snapshot and never inside a transaction, and resolving a name never joins the conflicts of the
 *  work that follows it. A name no collection holds, the names of the system collections included,
 *  answers the nil UUID, a zero modality and an unset presence bit. Every output holds one entry
 *  per name inside @c arena.
 */
typedef struct ustore_collection_find_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Optional snapshot whose names are read, where @c NULL reads the head. */
    ustore_snapshot_t snapshot;

    /** Number of tasks, one per name. */
    ustore_size_t count;

    /** Names to resolve, one per task. */
    ustore_strings_view_t names;

    /** Optional output for a bitset of @c count bits marking the names a collection holds,
     *  addressed as Apache Arrow does, inside @c arena. */
    ustore_octet_t const** presences;

    /** Output for the identifiers of the collections the names address, inside @c arena. */
    ustore_collection_id_t const** collections;

    /** Optional output for what the collections hold, inside @c arena. */
    ustore_modality_t const** modalities;

    /** Rewound by this call, then holding every output it writes; @c NULL is refused. */
    ustore_arena_t arena;

} ustore_collection_find_t;

/**
 *  @brief Reads the collections a batch of names address.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_invalid_argument_k The @c collections output is @c NULL, or the @c names come
 *    in an unknown layout.
 *  - @c ustore_status_contended_k The arena serves another call, or the executor serves another
 *    call.
 *  - @c ustore_status_uninitialized_k The @c database or the @c arena is @c NULL or closed, or the
 *    @c executor is closed.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 */
USTORE_EXPORT void ustore_collection_find(ustore_collection_find_t* arguments);

/** The arguments of @c ustore_collection_drop, where dropping a collection whole forgets its name before the
 *  collection goes. */
typedef struct ustore_collection_drop_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Identifier of an existing collection. */
    ustore_collection_id_t collection;

    /** Whether values, pairs or the whole collection go. */
    ustore_drop_mode_t mode;

} ustore_collection_drop_t;

/**
 *  @brief Removes or clears a collection.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The executor serves another call, an ingest of the database is
 *    open, or @c ustore_drop_mode_collection_k finds a snapshot open, or a transaction open on the
 *    NVMe engine; the call changes nothing.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_invalid_argument_k The @c mode is unknown, or @c ustore_drop_mode_values_k
 *    empties a strings collection.
 *  - @c ustore_status_not_found_k No collection holds the identifier, a system one included.
 *  - @c ustore_status_write_conflict_k Concurrent commits kept conflicting, on the RAM and NVMe
 *    engines.
 */
USTORE_EXPORT void ustore_collection_drop(ustore_collection_drop_t* arguments);

#pragma endregion Collections

#pragma region Transactions

/** The arguments of @c ustore_transaction_init. */
typedef struct ustore_transaction_init_t {

    /** In and out: a @c NULL handle here begins a new transaction, which the caller frees with
     *  @c ustore_transaction_free, written on success and left @c NULL on failure; a transaction of @c database is
     *  reset in place onto a fresh snapshot, dropping its reads and writes, and keeps its handle whatever the outcome,
     *  so after a failed reset it can only be freed or initialized again. */
    ustore_transaction_t* transaction;

    /** An open database. */
    ustore_database_t database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

} ustore_transaction_init_t;

/**
 *  @brief Begins a transaction, or resets an existing one.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The transaction reset serves another call, the executor serves
 *    another call, or a collection drop is in progress on the NVMe engine.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device, or the engine has no
 *    transactions.
 *  - @c ustore_status_invalid_argument_k The @c transaction output is @c NULL.
 */
USTORE_EXPORT void ustore_transaction_init(ustore_transaction_init_t* arguments);

/**
 *  @brief Names a transaction as the view a read sees, without allocating.
 *  @param[in] transaction A transaction, which the view dies with.
 *  @param[in] watch Whether reads through the view record their keys for conflicts.
 *  @return The view, or @c NULL, the head, for a @c NULL transaction. Every call refuses a
 *      view of an unknown @p watch with @c ustore_status_invalid_argument_k.
 */
USTORE_EXPORT ustore_view_t ustore_transaction_view(ustore_transaction_t transaction, ustore_watch_t watch);

/** The arguments of @c ustore_transaction_stage, which keeps the contents for logging or retries
 *  whatever the outcome. */
typedef struct ustore_transaction_stage_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** An initialized transaction. */
    ustore_transaction_t transaction;

    /** Optional output for the stamp the transaction reads at, which its commit validates against; zeroed on
     *  failure. */
    ustore_stamp_t* read_stamp;

} ustore_transaction_stage_t;

/**
 *  @brief Stages a transaction as the first phase of a two-phase commit.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  On the RAM and NVMe engines a stage holds every key the transaction writes, and every key it
 *  watches outside the strictly serializable RAM engine, until its commit, rollback, close or free:
 *  every other writer of those keys is refused at once, readers pass, and the commit cannot refuse
 *  over any of them.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The transaction serves another call, or the executor serves
 *    another call.
 *  - @c ustore_status_uninitialized_k The @c database or the @c transaction is @c NULL or closed,
 *    or the @c executor is closed.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device, or the engine has no
 *    transactions.
 *  - @c ustore_status_invalid_argument_k A failed RocksDB stage left the transaction needing a reset.
 *  - @c ustore_status_write_conflict_k Another commit or a staged transaction took a key this one
 *    wrote, or, on the NVMe engine, a key, range or prefix it watched or a collection it touched.
 *  - @c ustore_status_read_conflict_k Another commit changed a key this transaction read, on the RAM
 *    and RocksDB engines, or another staged transaction writes a key it watched, on the snapshot
 *    isolated RAM engine.
 *  - @c ustore_status_phantom_conflict_k Another commit changed a window this transaction walked, on
 *    the strictly serializable RAM engine.
 *  - @c ustore_status_not_found_k A collection the transaction touched was dropped, on RocksDB.
 *  - @c ustore_status_malformed_k A value outgrows what its NVMe collection admits.
 *  - @c ustore_status_capacity_exhausted_k The strings outgrow one NVMe run file, or other staged
 *    transactions hold every memory-run record of an NVMe collection it wrote, which a larger
 *    @c collection_concurrency_limit adds to.
 */
USTORE_EXPORT void ustore_transaction_stage(ustore_transaction_stage_t* arguments);

/** The arguments of @c ustore_transaction_commit, which keeps the contents for logging or retries
 *  whatever the outcome. */
typedef struct ustore_transaction_commit_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** An initialized transaction, staged first when the caller did not. */
    ustore_transaction_t transaction;

    /** Optional output for the commit's position in commit order, visible to every snapshot at or above it; zeroed
     *  unless the commit landed, so a failed flush still reports it. */
    ustore_stamp_t* commit_stamp;

    /** How durable the writes are once the commit finishes. */
    ustore_durability_t durability;

} ustore_transaction_commit_t;

/**
 *  @brief Commits a transaction.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The transaction serves another call, the executor serves another
 *    call, or a flushed commit on the NVMe engine finds an ingest open, as a flush does, which
 *    leaves the transaction staged.
 *  - @c ustore_status_uninitialized_k The @c database or the @c transaction is @c NULL or closed,
 *    or the @c executor is closed.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device, or the engine has no
 *    transactions.
 *  - @c ustore_status_invalid_argument_k The @c durability is unknown, or a failed RocksDB stage left
 *    the transaction needing a reset.
 *  - @c ustore_status_write_conflict_k Another commit changed a key this transaction wrote, or, on
 *    the NVMe engine, any key, range or prefix it watched or a collection it touched. A transaction
 *    staged on the NVMe engine meets it only over a walked range or prefix.
 *  - @c ustore_status_read_conflict_k Another commit changed a key this transaction read, on the RAM
 *    and RocksDB engines, which a stage on the snapshot isolated RAM engine rules out.
 *  - @c ustore_status_phantom_conflict_k Another commit changed a window this transaction walked, on
 *    the strictly serializable RAM engine.
 *  - @c ustore_status_not_found_k A collection the transaction touched was dropped, on RocksDB.
 *  - @c ustore_status_malformed_k A value outgrows what its NVMe collection admits.
 *  - @c ustore_status_capacity_exhausted_k The strings outgrow one NVMe run file.
 */
USTORE_EXPORT void ustore_transaction_commit(ustore_transaction_commit_t* arguments);

/** The arguments of @c ustore_transaction_rollback. */
typedef struct ustore_transaction_rollback_t {

    /** An open database. */
    ustore_database_t database;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** A transaction, staged or not. */
    ustore_transaction_t transaction;

} ustore_transaction_rollback_t;

/**
 *  @brief Withdraws a stage, releasing whatever it claimed, while keeping the reads and writes, so the transaction
 *      can stage again or be reset through @c ustore_transaction_init.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_contended_k The transaction serves another call, or the executor serves
 *    another call.
 *  - @c ustore_status_uninitialized_k The @c database or the @c transaction is @c NULL or closed,
 *    or the @c executor is closed.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The executor computes on a device, or the engine has no
 *    transactions.
 *  - @c ustore_status_invalid_argument_k A failed RocksDB stage left the transaction needing a reset.
 */
USTORE_EXPORT void ustore_transaction_rollback(ustore_transaction_rollback_t* arguments);

/** The arguments of @c ustore_transaction_close. */
typedef struct ustore_transaction_close_t {

    /** The transaction to close; @c NULL and one already closed succeed. */
    ustore_transaction_t transaction;

    /** Output for the outcome, final on return. */
    ustore_outcome_t* outcome;

} ustore_transaction_close_t;

/**
 *  @brief Waits out the calls in flight on the transaction, then releases its pins and
 *      buffers, committing nothing.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  Every later call on it, or on a cursor reading through it, answers
 *  @c ustore_status_uninitialized_k until @c ustore_transaction_free deletes the shell left. C, C++
 *  and Rust may call the free alone, which closes first. Never call it from a callback of a call
 *  naming the transaction, which would wait on itself.
 *
 *  It always succeeds, unless its database was closed before and waited for this transaction
 *  alone: then it releases that database too and answers the statuses of
 *  @c ustore_database_close.
 */
USTORE_EXPORT void ustore_transaction_close(ustore_transaction_close_t* arguments);

/**
 *  @brief Closes the transaction unless @c ustore_transaction_close already did, then frees the
 *      shell left with every view of it.
 *  @param[in,out] transaction The transaction to be freed; @c NULL is safe.
 *
 *  Every cursor reading through it is freed first, and it is freed before its database.
 */
USTORE_EXPORT void ustore_transaction_free(ustore_transaction_t transaction);

#pragma endregion Transactions

#pragma region Changes

/** What one committed change did to its key. */
typedef enum ustore_change_kind_t {

    /** Wrote the whole value. */
    ustore_change_kind_write_k = 0,

    /** Removed the key. */
    ustore_change_kind_removal_k = 1,

    /** Changed part of the value, as a document patch or a page edit does. */
    ustore_change_kind_change_k = 2,

} ustore_change_kind_t;

/** A change kind's canonical name, "removal" for @c ustore_change_kind_removal_k, or
 *  "unrecognized". */
USTORE_EXPORT char const* ustore_change_kind_name(ustore_change_kind_t change_kind);

/** Reads a change kind back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_change_kind_from_name(ustore_bytes_view_t name, ustore_change_kind_t* change_kind);

/**
 *  @brief An opaque feed of the changes committed to one collection after a stamp, oldest first.
 *
 *  It pins the stamp it reads from the way a snapshot does, so no compaction drops a version above
 *  it, and every pull resumes past the last change the pull before it handed out. Nothing reads
 *  ahead of the caller: a pull costs what it hands out. It serves one pull at a time and is freed
 *  before its database.
 */
typedef struct ustore_changes_cursor_handle_t* ustore_changes_cursor_t;

/** The arguments of @c ustore_changes_cursor_init. */
typedef struct ustore_changes_cursor_init_t {

    /** Output for the new cursor, which pins @c since_stamp until @c ustore_changes_cursor_free,
     *  or @c NULL on failure. */
    ustore_changes_cursor_t* cursor;

    /** An open database. */
    ustore_database_t database;

    /** Scheduled: the executor runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** The collection whose changes the cursor yields. */
    ustore_collection_id_t collection;

    /** Changes committed after this stamp are yielded, oldest first. */
    ustore_stamp_t since_stamp;

} ustore_changes_cursor_init_t;

/**
 *  @brief Opens a feed of one collection's changes committed after a stamp, reading nothing yet.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  @par Statuses:
 *  - @c ustore_status_invalid_argument_k The @c cursor output is @c NULL.
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_not_found_k The collection does not exist or was dropped meanwhile.
 *  - @c ustore_status_unsupported_k The executor computes on a device, or the engine
 *    keeps no stamps.
 *
 *  @c ustore_status_write_conflict_k means the versions after @c since_stamp are already gone, as
 *  no pin kept them, which a starved snapshot reader is refused with too. The RAM engine also
 *  refuses a stamp below the head unless an open feed already pins one at or below it, while NVMe
 *  and RocksDB serve any stamp their history still holds.
 */
USTORE_EXPORT void ustore_changes_cursor_init(ustore_changes_cursor_init_t* arguments);

/** The arguments of @c ustore_changes_cursor_next, which pulls the next changes of a feed, with
 *  their values when asked, in one call. */
typedef struct ustore_changes_cursor_next_t {

    /** The feed to advance, which a pull that fails leaves where it was. */
    ustore_changes_cursor_t cursor;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Most changes the pull yields, where fewer reach the newest commit. */
    ustore_size_t wanted;

    /** Output for the changes yielded, zero at the newest commit or on failure. */
    ustore_size_t* count;

    /** Output for the keys of the changes, oldest change first, inside @c arena. */
    ustore_key_t const** keys;

    /** Output for the stamp every change was committed at, inside @c arena. */
    ustore_stamp_t const** stamps;

    /** Output for what every change did, inside @c arena. */
    ustore_change_kind_t const** kinds;

    /** Optional output for the bytes every change holds as a tape inside @c arena, empty for a
     *  removal; @c NULL skips them. */
    ustore_strings_view_t* values;

    /** Rewound by this call, then holding every output it writes; @c NULL is refused. */
    ustore_arena_t arena;

} ustore_changes_cursor_next_t;

/**
 *  @brief Pulls the next changes of a feed, oldest first, and their values when asked.
 *  @param[in] arguments Named arguments, whose outputs are written through their pointers.
 *
 *  A pull yields every change committed after the last one it handed out, up to @c wanted; a key
 *  changed twice comes twice, once per commit, and the changes of one commit come by key. A range
 *  removal comes as the removal of every key it covered.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k The @c cursor or the @c arena is @c NULL, or the @c arena,
 *    the @c executor or the feed's database is closed.
 *  - @c ustore_status_invalid_argument_k An output is @c NULL.
 *  - @c ustore_status_contended_k The arena or the cursor serves another call, or the executor
 *    serves another call.
 *  - @c ustore_status_not_found_k The collection was dropped meanwhile.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_capacity_exhausted_k Every shared NVMe channel is taken.
 */
USTORE_EXPORT void ustore_changes_cursor_next(ustore_changes_cursor_next_t* arguments);

/**
 *  @brief Waits until every deferred call naming the feed finishes, then frees it, releasing the
 *      stamp it pinned, and a closed database's state when it was the database's last child.
 *  @param[in,out] cursor The feed to be freed; @c NULL is safe.
 */
USTORE_EXPORT void ustore_changes_cursor_free(ustore_changes_cursor_t cursor);

#pragma endregion Changes

#pragma region Ingests

/** In what order an ingest's rows arrive, which decides whether its appends land as they come or wait to be sorted. */
typedef enum ustore_ingest_order_t {

    /** Keys strictly ascend across every append, checked as each one is written into runs of its
     *  own. */
    ustore_ingest_order_sorted_k = 0,

    /** Keys arrive in any order and may repeat, the last row of a key winning; every append is held
     *  until finished. */
    ustore_ingest_order_unsorted_k = 1,

} ustore_ingest_order_t;

/** The canonical spelling of an order, as @c ustore_ingest_order_unsorted_k spells "unsorted", or
 *  "unrecognized". */
USTORE_EXPORT char const* ustore_ingest_order_name(ustore_ingest_order_t order);

/** Reads an order back from its canonical spelling, or fails with
 *  @c ustore_status_invalid_argument_k. */
USTORE_EXPORT ustore_status_t ustore_ingest_order_from_name(ustore_bytes_view_t name, ustore_ingest_order_t* order);

/**
 *  @brief An ingest under way into one collection, which lands every row appended to it as one commit of its own.
 *
 *  It joins no transaction and watches nothing: every row lands at one stamp, so a reader sees all
 *  of the ingest or none of it. A transaction that began before it and wrote a key it lands fails
 *  at its stage or commit, unless it sits staged on the RAM or NVMe engine, where the finish is
 *  refused instead and may be called again. Its calls run one at a time, each on the executor it
 *  names, and its state lives on the memory domain of the init's executor. On NVMe it holds the
 *  database's maintenance claim from its init to its finish or free, so flushes, compactions,
 *  creates and drops wait for it all the while it is open.
 */
typedef struct ustore_ingest_handle_t* ustore_ingest_t;

/** The arguments of @c ustore_ingest_init, which opens an ingest into one collection. */
typedef struct ustore_ingest_init_t {

    /** Output for the ingest, freed with @c ustore_ingest_free; @c NULL on failure. */
    ustore_ingest_t* ingest;

    /** An open database, which stays open until the ingest is freed. */
    ustore_database_t database;

    /** Scheduled: the executor runs the call, and its memory domain holds the ingest's state;
     *  @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Collection the rows land in. */
    ustore_collection_id_t collection;

    /** In what order the rows arrive. */
    ustore_ingest_order_t order;

} ustore_ingest_init_t;

/**
 *  @brief Opens an ingest into one collection.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k A @c NULL or closed @c database, or a closed @c executor.
 *  - @c ustore_status_invalid_argument_k The @c ingest output is @c NULL, or the @c order is unknown.
 *  - @c ustore_status_read_only_k The database was opened read-only.
 *  - @c ustore_status_unsupported_k The engine ingests nothing, or not into that collection's
 *    modality, or the executor computes on a device.
 *  - @c ustore_status_contended_k The executor serves another call.
 *  - @c ustore_status_not_found_k The collection does not exist.
 */
USTORE_EXPORT void ustore_ingest_init(ustore_ingest_init_t* arguments);

/**
 *  @brief The arguments of @c ustore_ingest_append, which hands an ingest one batch of rows.
 *
 *  The rows are copied or written before the outcome is final, so every view may die after it.
 *  Blobs, documents and pages take @c keys and @c values, strings take their strings as @c values
 *  and the keys they map onto as @c keys, and edges take @c sources, @c targets and optionally
 *  @c edges as their identifiers.
 */
typedef struct ustore_ingest_append_t {

    /** The ingest, which a failed append leaves as it was. */
    ustore_ingest_t ingest;

    /** Executor that runs the call, parsing values over its threads, or @c NULL for the caller. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Number of rows. */
    ustore_size_t count;

    /** Keys of blobs, documents and pages, or the keys strings map onto. */
    ustore_keys_view_t keys;

    /** Values of blobs, JSON documents and XML pages, or the strings of a strings collection. */
    ustore_strings_view_t values;

    /** Sources of edges. */
    ustore_keys_view_t sources;

    /** Targets of edges. */
    ustore_keys_view_t targets;

    /** Identifiers of edges, where @c NULL data takes @c ustore_edge_id_default_k for each. */
    ustore_keys_view_t edges;

} ustore_ingest_append_t;

/**
 *  @brief Hands an ingest one batch of rows.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k The @c ingest is @c NULL, or its database or the call's
 *    @c executor is closed.
 *  - @c ustore_status_invalid_argument_k The @c ingest is finished or had a finish refused with
 *    @c ustore_status_write_conflict_k, a view the modality needs is missing, the @c values come in
 *    an unknown layout, or a key does not ascend past every key before it under
 *    @c ustore_ingest_order_sorted_k.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_contended_k Another append or the finish runs on the same @c ingest, or the
 *    executor serves another call.
 *  - @c ustore_status_malformed_k A value is past what the collection admits, a document no JSON, or a page no XML.
 *  - @c ustore_status_capacity_exhausted_k The volume is full.
 */
USTORE_EXPORT void ustore_ingest_append(ustore_ingest_append_t* arguments);

/** The arguments of @c ustore_ingest_finish, which lands every row appended as one commit and ends the ingest. */
typedef struct ustore_ingest_finish_t {

    /** The ingest, finished once the outcome is final, after which only @c ustore_ingest_free takes
     *  it, unless the call was refused as contended or with @c ustore_status_write_conflict_k. */
    ustore_ingest_t ingest;

    /** Executor that runs the call, where @c NULL runs it on the calling thread. */
    ustore_executor_t executor;

    /** Output for the outcome, final once its status leaves @c ustore_status_deferred_k. */
    ustore_outcome_t* outcome;

    /** Whether the call returns final, the default, or once submitted. */
    ustore_completion_t completion;

    /** Buffered: visible on return, durable at the next flush, dropped whole by a crash before it. */
    ustore_durability_t durability;

    /** Optional output for the one stamp every row landed at; zeroed unless the rows landed, so a
     *  failed flush still reports it. */
    ustore_stamp_t* commit_stamp;

} ustore_ingest_finish_t;

/**
 *  @brief Lands every row appended to an ingest as one commit.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k The @c ingest is @c NULL, or its database or the call's
 *    @c executor is closed.
 *  - @c ustore_status_invalid_argument_k The @c ingest is finished, or the @c durability is
 *    unknown.
 *  - @c ustore_status_unsupported_k The executor computes on a device.
 *  - @c ustore_status_write_conflict_k A staged transaction of the RAM or NVMe engine holds a key
 *    the ingest lands, or on the RAM engine a commit took one meanwhile. The ingest keeps every row
 *    and takes only another finish, which lands them once the key is free, or its free.
 *  - @c ustore_status_contended_k An append runs on the same @c ingest, the executor serves another
 *    call, or memory runs kept refilling while the ingest waited them out.
 *  - @c ustore_status_not_found_k The collection was dropped meanwhile.
 *  - @c ustore_status_capacity_exhausted_k The volume is full.
 */
USTORE_EXPORT void ustore_ingest_finish(ustore_ingest_finish_t* arguments);

/** Frees an ingest, dropping every row of an unfinished one; @c NULL is safe. */
USTORE_EXPORT void ustore_ingest_free(ustore_ingest_t ingest);

#pragma endregion Ingests

#ifdef __cplusplus
}
#endif

#endif // UNUM_USTORE_DB_H
