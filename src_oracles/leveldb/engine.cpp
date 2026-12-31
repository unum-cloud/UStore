/**
 *  @file src_oracles/leveldb/engine.cpp
 *  @author Ash Vardanian
 *  @date January 9, 2023
 *  @brief Embedded persistent key-value store on LevelDB, with collections as key ranges and without transactions.
 *
 *  LevelDB keeps one keyspace in bytewise order, so every stored key leads with the UUID of its collection and the
 *  pairs of each collection lie in one contiguous run. The collection's modality shapes the rest of the key and the
 *  value, and two system collections live under reserved UUIDs: `_collections`, recording the modality and the name
 *  of every collection once, and `_names`, mapping every name onto its collection as a strings collection would:
 *
 *  @code{.c}
 *  struct pairs {              // blobs, docs, graph and pages, valued by bytes
 *      uint8_t collection[16]; // offset 0
 *      uint8_t key[16];        // offset 16, 32 bytes in all
 *  };
 *  struct strings {            // strings collections, valued by the 16-byte key the string maps onto
 *      uint8_t collection[16]; // offset 0
 *      char string[];          // offset 16
 *  };
 *  struct collections {        // every collection, valued by a `struct collections_entry`
 *      uint8_t collection[16]; // offset 0, all bytes 0xFF
 *      uint8_t listed[16];     // offset 16
 *  };
 *  struct collections_entry {
 *      uint8_t modality;       // offset 0
 *      char name[];            // offset 1, empty for an anonymous collection
 *  };
 *  struct names {              // every named collection, valued by its 16-byte UUID
 *      uint8_t collection[16]; // offset 0, all bytes 0xFF but the last, 0xFE
 *      char name[];            // offset 16
 *  };
 *  @endcode
 *
 *  A block stores the bytes a key shares with its predecessor once, so the leading UUID costs little on disk.
 */

#include <ustore_features.h> // `modality_compiled`

#include "docs_layer.hpp"   // `docs_write_over_blobs`, `docs_read_over_blobs`, `docs_scan_over_blobs`
#include "graph_layer.hpp"  // `graph_read_edges_over_blobs`, `graph_write_edges_over_blobs`
#include "pages_layer.hpp"  // `pages_import_over_blobs`, `pages_read_over_blobs`
#include "engine.hpp"       // `engine_t`, `guarded`, `remove_over_blobs`, `scan_over_blobs`, `measure_over_blobs`
#include "lib.hpp"          // `route_init`
#include "vram/uploads.hpp" // `uploading_vram_tables`

#include "database.hpp" // `database_open`, `database_describe`, `collection_create`, `snapshot_init`
#include "blobs.hpp"    // `blobs_write`, `blobs_remove`, `blobs_read`, `blobs_scan`, `blobs_sample`
#include "strings.hpp"  // `strings_write`, `strings_remove`, `strings_scan`, `strings_sample`, `strings_measure`

namespace unum::ustore::oracles::leveldb {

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

/** The LevelDB strings verbs, or none where the build omits strings. */
consteval strings_verbs<vendored_residency_t::host_k> leveldb_strings_verbs() noexcept {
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
strings_verbs<vendored_residency_t::host_k> const strings_verbs_k = leveldb_strings_verbs();

/** The LevelDB docs verbs, or none where the build omits docs. */
consteval docs_verbs<vendored_residency_t::host_k> leveldb_docs_verbs() noexcept {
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
docs_verbs<vendored_residency_t::host_k> const docs_verbs_k = leveldb_docs_verbs();

/** The LevelDB graph verbs, or none where the build omits graph. */
consteval graph_verbs<vendored_residency_t::host_k> leveldb_graph_verbs() noexcept {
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
graph_verbs<vendored_residency_t::host_k> const graph_verbs_k = leveldb_graph_verbs();

/** The LevelDB pages verbs, or none where the build omits pages. */
consteval pages_verbs<vendored_residency_t::host_k> leveldb_pages_verbs() noexcept {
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
pages_verbs<vendored_residency_t::host_k> const pages_verbs_k = leveldb_pages_verbs();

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

} // namespace unum::ustore::oracles::leveldb

using namespace unum::ustore;
using namespace unum::ustore::oracles::leveldb;

void ustore_database_open_leveldb(ustore_database_open_leveldb_t* arguments) {
    route_init<&guarded<&database_open, ustore_database_open_leveldb_t const, cpu_ceiling_t const, view_t const>>(
        arguments);
}
