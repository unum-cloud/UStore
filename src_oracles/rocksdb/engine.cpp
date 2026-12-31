/**
 *  @file src_oracles/rocksdb/engine.cpp
 *  @author Ash Vardanian
 *  @date January 9, 2023
 *  @brief Embedded persistent key-value store on RocksDB, with two-phase transactions and snapshots.
 *
 *  Every collection is a column family of its own, so no key holds its collection. Every column
 *  family keeps RocksDB's bytewise comparator, which orders 16-byte keys and strings alike, so an
 *  open needs no modality:
 *
 *      Collection                      Column family name     Key bytes              Value bytes
 *      any UUIDs-to-bytes collection   its UUID text          uuid key[16]           bytes
 *      a strings collection            its UUID text          char string[]          uuid value[16]
 *      collections system collection   _collections           uuid collection[16]    u8 modality, char name[]
 *      names system collection         _names                 char name[]            uuid collection[16]
 *
 *  RocksDB requires the `default` column family, which exists and stores nothing.
 *
 *  A create adds the column family, then puts both system entries in one batch, and a drop deletes both entries in
 *  one batch, then the column family. A column family no collections entry records is what a crash between the two
 *  left, which a read-write open drops and a read-only open refuses. Tables stay block-based, since the plain-table
 *  format lacks non-prefix seeks that scans need.
 *
 *  Every write reaches RocksDB's log file, which a flushed write or commit, or a clean close,
 *  syncs, so a crash recovers a consistent prefix of the commits across every collection.
 *  Transactions buffer their writes and watched reads and lock nothing until they stage, when
 *  RocksDB's pessimistic transaction locks and validates every key against the snapshot its first
 *  read or write took, holding the locks until the commit writes the transaction into the log as
 *  one batch. The log is the change feed: a feed reads the batches committed after its stamp
 *  through @c GetUpdatesSince, keeping the log files alive while it is open.
 */

#include <ustore_features.h> // `modality_compiled`

#include "docs_layer.hpp"   // `docs_write_over_blobs`, `docs_read_over_blobs`, `docs_scan_over_blobs`
#include "graph_layer.hpp"  // `graph_read_edges_over_blobs`, `graph_write_edges_over_blobs`
#include "pages_layer.hpp"  // `pages_import_over_blobs`, `pages_read_over_blobs`
#include "engine.hpp"       // `engine_t`, `guarded`, `remove_over_blobs`, `scan_over_blobs`, `measure_over_blobs`
#include "lib.hpp"          // `route_init`
#include "vram/uploads.hpp" // `uploading_vram_tables`

#include "database.hpp" // `database_open`, `database_describe`, `collection_create`, `transaction_init`
#include "blobs.hpp"    // `blobs_write`, `blobs_remove`, `blobs_read`, `blobs_scan`, `blobs_sample`
#include "strings.hpp"  // `strings_write`, `strings_remove`, `strings_scan`, `strings_sample`, `strings_measure`
#include "changes.hpp"  // `changes_cursor_init`, `changes_cursor_next`, `changes_cursor_free`
#include "ingest.hpp"   // `ingest_init`, `ingest_append`, `ingest_finish`, `ingest_free`

namespace unum::ustore::oracles::rocksdb {

/** The StringZilla kernels of the floor class, the only ones every CPU running this build can
 *  execute, as the engine serves every CPU class alike. */
using strings_kit_t = strings_kit_of<cpu_ladder_floor_k>;

/** The database verbs of this engine. */
database_verbs_t const database_verbs_k {
    .describe = &guarded<&database_describe>,
    .clear = &guarded<&database_clear>,
    .compact_plan_open = &database_compact_plan_open,
    .compact_plan = plan_verbs_for<compact_plan_t>(),
    .flush = &guarded<&database_flush>,
    .database_close = &database_close,
    .snapshot_init = &guarded<&snapshot_init>,
    .snapshot_save = &guarded<&snapshot_save>,
    .snapshot_free = &snapshot_free,
    .collection_list = &guarded<&collection_list>,
    .collection_create = &guarded<&collection_create>,
    .collection_find = &guarded<&collection_find>,
    .collection_drop = &guarded<&collection_drop>,
    .transaction_init = &guarded<&transaction_init>,
    .transaction_stage = &guarded<&transaction_stage>,
    .transaction_commit = &guarded<&transaction_commit>,
    .transaction_rollback = &guarded<&transaction_rollback>,
    .transaction_free = &transaction_free,
    .changes_cursor_init = &changes_cursor_init,
    .changes_cursor_next = &guarded<&changes_cursor_next>,
    .changes_cursor_free = &changes_cursor_free,
    .ingest_init = &ingest_init,
    .ingest_append = &ingest_append,
    .ingest_finish = &ingest_finish,
    .ingest_free = &ingest_free,
    .pin_call = &pin_call,
};

/** The unchecked whole-value verbs of every collection keyed by UUIDs, which the layers over blobs reach. */
constexpr blobs_verbs<vendored_residency_t::host_k> values_verbs_k {
    .write = &guarded<&blobs_write>,
    .remove = &guarded<&blobs_remove>,
    .read = &guarded<&blobs_read>,
    .scan = &guarded<&blobs_scan>,
    .sample = &guarded<&blobs_sample>,
    .measure = &guarded<&blobs_measure>,
};

/** The verbs of this engine's blobs collections. */
blobs_verbs<vendored_residency_t::host_k> const blobs_verbs_k {
    .write = &guarded_by<ustore_modality_blobs_k, &resolve_modality, values_verbs_k.write>,
    .remove = &guarded_by<ustore_modality_blobs_k, &resolve_modality, values_verbs_k.remove>,
    .read = &guarded_by<ustore_modality_blobs_k, &resolve_modality, values_verbs_k.read>,
    .scan = &guarded_by<ustore_modality_blobs_k, &resolve_modality, values_verbs_k.scan>,
    .sample = &guarded_by<ustore_modality_blobs_k, &resolve_modality, values_verbs_k.sample>,
    .measure = &guarded_by<ustore_modality_blobs_k, &resolve_modality, values_verbs_k.measure>,
};

/** The RocksDB strings verbs, or none where the build omits strings. */
consteval strings_verbs<vendored_residency_t::host_k> rocksdb_strings_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_strings_k))
        return {
            .write = &guarded<&strings_write>,
            .remove = &guarded<&strings_remove>,
            .read = &guarded<&strings_read>,
            .scan = &guarded<&strings_scan>,
            .sample = &guarded<&strings_sample>,
            .measure = &guarded<&strings_measure>,
        };
    else return {};
}

/** The verbs of this engine's strings collections. */
strings_verbs<vendored_residency_t::host_k> const strings_verbs_k = rocksdb_strings_verbs();

/** The RocksDB docs verbs, or none where the build omits docs. */
consteval docs_verbs<vendored_residency_t::host_k> rocksdb_docs_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_docs_k))
        return {
            .write = &docs_write_over_blobs<values_verbs_k, &resolve_modality>,
            .read = &docs_read_over_blobs<strings_kit_t, values_verbs_k, &resolve_modality>,
            .gist = &docs_gist_over_blobs<values_verbs_k, &resolve_modality>,
            .gather = &docs_gather_over_blobs<strings_kit_t, values_verbs_k, &resolve_modality>,
            .remove = &remove_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_docs_k>,
            .scan = &docs_scan_over_blobs<strings_kit_t, values_verbs_k, &resolve_modality>,
            .sample = &sample_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_docs_k>,
            .measure = &measure_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_docs_k>,
        };
    else return {};
}

/** The verbs of this engine's documents collections. */
docs_verbs<vendored_residency_t::host_k> const docs_verbs_k = rocksdb_docs_verbs();

/** The RocksDB graph verbs, or none where the build omits graph. */
consteval graph_verbs<vendored_residency_t::host_k> rocksdb_graph_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_graph_k))
        return {
            .read_edges = &graph_read_edges_over_blobs<values_verbs_k, &resolve_modality>,
            .write_edges = &graph_write_edges_over_blobs<values_verbs_k, &resolve_modality>,
            .remove_edges = &graph_remove_edges_over_blobs<values_verbs_k, &resolve_modality>,
            .write_vertices = &graph_write_vertices_over_blobs<values_verbs_k, &resolve_modality>,
            .remove_vertices = &graph_remove_vertices_over_blobs<values_verbs_k, &resolve_modality>,
            .scan_vertices = &scan_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_graph_k>,
            .sample_vertices = &sample_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_graph_k>,
            .measure_vertices = &measure_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_graph_k>,
        };
    else return {};
}

/** The verbs of this engine's graph collections. */
graph_verbs<vendored_residency_t::host_k> const graph_verbs_k = rocksdb_graph_verbs();

/** The RocksDB pages verbs, or none where the build omits pages. */
consteval pages_verbs<vendored_residency_t::host_k> rocksdb_pages_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_pages_k))
        return {
            .import = &pages_import_over_blobs<strings_kit_t, values_verbs_k, &resolve_modality>,
            .insert = &pages_insert_over_blobs<strings_kit_t, values_verbs_k, &resolve_modality>,
            .remove = &pages_remove_over_blobs<values_verbs_k, &resolve_modality>,
            .move = &pages_move_over_blobs<values_verbs_k, &resolve_modality>,
            .splice = &pages_splice_over_blobs<values_verbs_k, &resolve_modality>,
            .set_attributes = &pages_set_attributes_over_blobs<values_verbs_k, &resolve_modality>,
            .remove_attributes = &pages_remove_attributes_over_blobs<values_verbs_k, &resolve_modality>,
            .read = &pages_read_over_blobs<strings_kit_t, values_verbs_k, &resolve_modality>,
            .scan = &scan_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_pages_k>,
            .sample = &sample_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_pages_k>,
            .measure = &measure_over_blobs<values_verbs_k, &resolve_modality, ustore_modality_pages_k>,
        };
    else return {};
}

/** The verbs of this engine's pages collections. */
pages_verbs<vendored_residency_t::host_k> const pages_verbs_k = rocksdb_pages_verbs();

engine_t const engine_k {
    .database = &database_verbs_k,
    .host = {.blobs = &blobs_verbs_k,
             .strings = &strings_verbs_k,
             .docs = &docs_verbs_k,
             .graph = &graph_verbs_k,
             .pages = &pages_verbs_k},
    .vram_nvidia = uploading_vram_tables<vendored_residency_t::vram_nvidia_k>,
    .vram_amd = uploading_vram_tables<vendored_residency_t::vram_amd_k>,
    .vram_apple = uploading_vram_tables<vendored_residency_t::vram_apple_k>,
};

} // namespace unum::ustore::oracles::rocksdb

using namespace unum::ustore;
using namespace unum::ustore::oracles::rocksdb;

#if USTORE_OS_LINUX_

/** Lets RocksDB's POSIX file system open io_uring rings, which it leaves off unless this weak symbol is defined. A
 *  thread whose ring the kernel or a seccomp profile refuses reads through `pread` instead. */
extern "C" bool RocksDbIOUringEnable() { return true; }
#endif

void ustore_database_open_rocksdb(ustore_database_open_rocksdb_t* arguments) {
    route_init<&guarded<&database_open, ustore_database_open_rocksdb_t const, cpu_ceiling_t const, view_t const>>(
        arguments);
}

void ustore_database_view_rocksdb(ustore_database_view_rocksdb_t* arguments) {
    route_init<&guarded<&database_view, ustore_database_view_rocksdb_t const, cpu_ceiling_t const, view_t const>>(
        arguments);
}
