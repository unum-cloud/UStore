/**
 *  @file src/graph_layer.hpp
 *  @author Ash Vardanian
 *  @date January 11, 2023
 *  @brief The graph verbs of an engine keeping every vertex as one value of its degrees and sorted neighborships, as
 *      read-modify-writes through its own whole-value verbs.
 */

#pragma once

#include <cstddef> // `std::size_t`, `std::ptrdiff_t`
#include <cstring> // `std::memcpy`

#include <algorithm> // `std::ranges::fill`, `std::ranges::partition`
#include <limits>    // `std::numeric_limits`
#include <span>      // `std::span`

#include "ustore/graph.h"              // `ustore_graph_read_edges_t`, `ustore_vertex_role_t`
#include "ustore/utilities/ranges.hpp" // `strided_span`, `values_view_t`

#include "ustore/graph/vertex_values.hpp"   // `updated_entry_t`, `neighbors`, `insert_into_entry`, `erase_from_entry`
#include "ustore/utilities/ram_buffers.hpp" // `arena_allocate`

#include "engine.hpp"            // `blobs_verbs<vendored_residency_t::host_k>`, `view_t`
#include "utilities/batches.hpp" // `edges_batch_t`, `strings_arg_t`

namespace unum::ustore {
using namespace unum::ustore::graph;

/** The identifiers an edge export writes for every neighborship, next to the degree of every vertex. */
enum class edge_export_t { degrees_k, neighbors_k, edges_k };

/** Whether an update of neighborhoods inserts edges or erases them. */
enum class neighborhood_update_t { upsert_k, erase_k };

/** Reads the values of @p count vertices through @p view with the engine's own @p values_verbs, which append to the
 *  scratch of @p view rather than rewinding it, and whose presences tell a missing vertex apart from a bare one. */
inline util::expected<util::values_view_t> read_vertices(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                                         ustore_database_t database, std::size_t count,
                                                         ustore_collections_view_t collections,
                                                         ustore_keys_view_t vertices, view_t const& view) noexcept {
    ustore_octet_t const* presences = nullptr;
    ustore_strings_view_t contents {};
    ustore_blobs_read_t read {};
    read.database = database;
    read.count = count;
    read.collections = collections;
    read.keys = vertices;
    read.presences = &presences;
    read.values = &contents;
    read.arena = view.scratch;
    if (util::status_t const status = values_verbs.read(read, view); status.failed()) return status;
    return util::values_view_t {count, presences, contents};
}

/** Writes the vertex values of @p entries back through the engine's own @p values_verbs, in the
 *  transaction of @p view. */
inline util::status_t write_entries(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                    ustore_database_t const database, std::span<updated_entry_t const> entries,
                                    ustore_durability_t const durability, view_t const& view) noexcept {
    if (entries.empty()) return {};
    util::strided_span<updated_entry_t const> const written = util::strided(entries);
    util::strided_span<ustore_collection_id_t const> const collections =
        written.members(&updated_entry_t::key).members(&util::collection_key_t::collection);
    util::strided_span<ustore_key_t const> const keys =
        written.members(&updated_entry_t::key).members(&util::collection_key_t::key);

    // The views of the values are gathered here, as the router gathers what an accessor writes
    auto [values, values_status] = util::arena_allocate<ustore_bytes_view_t>(view.scratch, entries.size());
    if (values_status.failed()) return values_status;
    for (std::size_t index = 0; index != entries.size(); ++index)
        values[index] = {entries[index].content, entries[index].length};

    ustore_blobs_write_t write {};
    write.database = database;
    write.count = entries.size();
    write.collections = {collections.data(), collections.stride()};
    write.keys = {keys.data(), keys.stride()};
    write.durability = durability;
    return values_verbs.write(write, strings_arg_t::from_views(values.data()), view);
}

/** How many identifiers an export writes per neighborship. */
constexpr std::size_t ids_per_neighborship(edge_export_t export_kind) noexcept {
    switch (export_kind) {
    case edge_export_t::degrees_k: return 0;
    case edge_export_t::neighbors_k: return 1;
    case edge_export_t::edges_k: return 3;
    }
    return 0;
}

/** Writes into @p ids from @p exported_ids what @p export_kind_ exports of the @p role
 *  neighborships of @p vertex_id: each neighbor, or each edge as its source, target and edge IDs.
 *  Returns the position past the last ID written. */
template <edge_export_t export_kind_>
std::size_t export_neighborships(neighborships_view_t const neighborships, ustore_vertex_role_t const role,
                                 ustore_key_t const vertex_id, std::span<ustore_key_t> const ids,
                                 std::size_t exported_ids) noexcept {
    if constexpr (export_kind_ == edge_export_t::edges_k) {
        bool const outgoing = role == ustore_vertex_role_source_k;
        for (util::neighborship_t const neighborship : neighborships) {
            ids[exported_ids] = outgoing ? vertex_id : neighborship.neighbor_id;
            ids[exported_ids + 1] = outgoing ? neighborship.neighbor_id : vertex_id;
            ids[exported_ids + 2] = neighborship.edge_id;
            exported_ids += ids_per_neighborship(export_kind_);
        }
    }
    else if constexpr (export_kind_ == edge_export_t::neighbors_k)
        for (util::neighborship_t const neighborship : neighborships) ids[exported_ids++] = neighborship.neighbor_id;
    return exported_ids;
}

/** Reads the vertices and exports their degrees, the offsets of their edges when asked for, and their neighbors or
 *  edges when @p export_kind_ asks for them, into @p arena alone. */
template <edge_export_t export_kind_>
util::status_t export_edge_tuples( //
    blobs_verbs<vendored_residency_t::host_k> const& values_verbs, ustore_database_t const database,
    ustore_size_t const vertices_count, ustore_collections_view_t collections, ustore_keys_view_t vertices,
    ustore_vertex_roles_view_t roles, ustore_vertex_degree_t const** degrees_per_vertex,
    ustore_length_t const** edges_offsets, ustore_key_t const** neighborships_per_vertex, ustore_arena_t arena,
    view_t const& view) noexcept {

    util::edges_batch_t const read_edges {util::strided(collections), util::strided(vertices), util::strided(roles),
                                          vertices_count};
    auto [values, values_status] = read_vertices(values_verbs, database, vertices_count, collections, vertices, view);
    if (values_status.failed()) return values_status;
    constexpr std::size_t ids_per_neighborship_k = ids_per_neighborship(export_kind_);

    std::size_t ids_count = 0;
    for (std::size_t index = 0; index != vertices_count; ++index) {
        if (!is_vertex_value(values[index]))
            return {util::status_code_t::malformed_k, "A vertex holds a non-vertex value"};
        ids_count += neighbors(values[index], read_edges[index].role).size();
    }
    ids_count *= ids_per_neighborship_k;

    auto [degrees, degrees_status] = util::arena_allocate<ustore_vertex_degree_t>(arena, vertices_count);
    if (degrees_status.failed()) return degrees_status;
    auto [offsets, offsets_status] = util::arena_allocate<ustore_length_t>(arena,
                                                                           edges_offsets ? vertices_count + 1 : 0);
    if (offsets_status.failed()) return offsets_status;
    auto [ids, ids_status] = util::arena_allocate<ustore_key_t>(arena, ids_count);
    if (ids_status.failed()) return ids_status;

    std::size_t exported_ids = 0;
    std::size_t exported_edges = 0;
    for (std::size_t index = 0; index != vertices_count; ++index) {
        util::value_view_t const value = values[index];
        util::edges_task_t const read_edge = read_edges[index];
        if (edges_offsets) offsets[index] = static_cast<ustore_length_t>(exported_edges);

        if (!value) {
            degrees[index] = ustore_vertex_degree_missing_k;
            continue;
        }

        ustore_vertex_degree_t degree = 0;
        for (ustore_vertex_role_t const role : {ustore_vertex_role_source_k, ustore_vertex_role_target_k}) {
            if (!(read_edge.role & role)) continue;
            neighborships_view_t const neighborships = neighbors(value, role);
            exported_ids = export_neighborships<export_kind_>(neighborships, role, read_edge.vertex_id, ids,
                                                              exported_ids);
            degree += static_cast<ustore_vertex_degree_t>(neighborships.size());
        }
        degrees[index] = degree;
        exported_edges += degree;
    }
    if (edges_offsets) offsets[vertices_count] = static_cast<ustore_length_t>(exported_edges);
    *degrees_per_vertex = degrees.data();
    if (edges_offsets) *edges_offsets = offsets.data();
    if (neighborships_per_vertex) *neighborships_per_vertex = ids.data();
    return {};
}

inline util::status_t graph_read_edges_over_blobs(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                                  ustore_graph_read_edges_t const& arguments,
                                                  view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.degrees_per_vertex)
        return {util::status_code_t::invalid_argument_k, "Need an output for the degrees"};
    if (arguments.edges_per_vertex && !arguments.edges_offsets)
        return {util::status_code_t::invalid_argument_k, "Needs an output for the edge offsets"};
    if (util::status_t const status = util::validate_roles(arguments.roles, arguments.count); status.failed())
        return status;
    if (arguments.edges_per_vertex)
        return export_edge_tuples<edge_export_t::edges_k>( //
            values_verbs, arguments.database, arguments.count, arguments.collections, arguments.vertices,
            arguments.roles, arguments.degrees_per_vertex, arguments.edges_offsets, arguments.edges_per_vertex,
            arguments.arena, view);
    return export_edge_tuples<edge_export_t::degrees_k>( //
        values_verbs, arguments.database, arguments.count, arguments.collections, arguments.vertices, arguments.roles,
        arguments.degrees_per_vertex, arguments.edges_offsets, nullptr, arguments.arena, view);
}

/** Reads the values of @p unique_entries into the scratch of @p view and points every entry at its own bytes. */
inline util::status_t pull_and_link_for_updates( //
    blobs_verbs<vendored_residency_t::host_k> const& values_verbs, ustore_database_t const database,
    util::strided_span<updated_entry_t> unique_entries, view_t const& view) noexcept {

    std::size_t const unique_count = unique_entries.size();
    auto const collections =
        unique_entries.immutable().members(&updated_entry_t::key).members(&util::collection_key_t::collection);
    auto const keys = unique_entries.immutable().members(&updated_entry_t::key).members(&util::collection_key_t::key);

    // A transaction watches the vertices it rewrites, whatever the caller asked of the writes
    view_t watching = view;
    watching.watch = ustore_watch_keys_k;
    auto [found, status] = read_vertices(values_verbs, database, unique_count,
                                         {collections.data(), collections.stride()}, {keys.data(), keys.stride()},
                                         watching);
    if (status.failed()) return status;

    // The values lie in the scratch of this call, so the updates rewrite them in place
    for (std::size_t index = 0; index != unique_count; ++index) {
        util::value_view_t const value = found[index];
        if (!is_vertex_value(value)) return {util::status_code_t::malformed_k, "A vertex holds a non-vertex value"};
        unique_entries[index].content = const_cast<ustore_byte_t*>(
            reinterpret_cast<ustore_byte_t const*>(value.data()));
        unique_entries[index].length = value ? static_cast<ustore_length_t>(value.size()) : util::missing_length_k;
    }
    return {};
}

/** Inserts or erases edges in the neighborships of both their ends, and writes every touched vertex back. */
template <neighborhood_update_t update_, typename arguments_type_>
util::status_t update_neighborhoods(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                    arguments_type_ const& arguments, view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.sources.data || !arguments.targets.data)
        return {util::status_code_t::invalid_argument_k, "Needs the edge sources and targets"};

    ustore_arena_t const scratch = view.scratch;
    std::size_t const edges_count = arguments.count;
    util::strided_iterator<ustore_collection_id_t const> const edge_collections = util::strided(arguments.collections);
    util::strided_iterator<ustore_key_t const> const edges = util::strided(arguments.edges);
    util::strided_iterator<ustore_key_t const> const sources = util::strided(arguments.sources);
    util::strided_iterator<ustore_key_t const> const targets = util::strided(arguments.targets);

    // Both ends of every edge, deduplicated, so each touched vertex is read and written once
    auto [unique_entries, entries_status] = util::arena_allocate<updated_entry_t>(scratch, edges_count * 2);
    if (entries_status.failed()) return entries_status;
    std::ranges::fill(unique_entries, updated_entry_t {});
    for (std::size_t index = 0; index != edges_count; ++index) {
        unique_entries[index].key.collection = edge_collections[index];
        unique_entries[index].key.key = sources[index];
        unique_entries[edges_count + index].key.collection = edge_collections[index];
        unique_entries[edges_count + index].key.key = targets[index];
    }

    std::size_t const unique_count = util::sort_and_deduplicate(unique_entries.begin(), unique_entries.end());
    unique_entries = unique_entries.first(unique_count);

    if (util::status_t const status = pull_and_link_for_updates(values_verbs, arguments.database,
                                                                util::strided(unique_entries), view);
        status.failed())
        return status;

    auto const for_each_task = [&](auto update_entry) {
        for (std::size_t index = 0; index != edges_count; ++index) {
            ustore_collection_id_t const collection = edge_collections[index];
            ustore_key_t const source_id = sources[index];
            ustore_key_t const target_id = targets[index];
            ustore_key_t const edge_id = edges ? edges[index] : ustore_key_unknown_k;
            std::size_t const source_offset = util::offset_in_sorted(unique_entries,
                                                                     util::collection_key_t {collection, source_id});
            std::size_t const target_offset = util::offset_in_sorted(unique_entries,
                                                                     util::collection_key_t {collection, target_id});
            update_entry(unique_entries[source_offset], ustore_vertex_role_source_k, target_id, edge_id);
            update_entry(unique_entries[target_offset], ustore_vertex_role_target_k, source_id, edge_id);
        }
    };

    if constexpr (update_ == neighborhood_update_t::erase_k) { for_each_task(&erase_from_entry); }
    else {
        // Count the growth of every vertex, reallocate each buffer once, then insert in place
        for_each_task(&count_inserts_into_entry);
        for (std::size_t index = 0; index != unique_count; ++index) {
            updated_entry_t& entry = unique_entries[index];
            std::size_t const bytes_present = entry.length != util::missing_length_k ? entry.length : 0;
            std::size_t const bytes_for_relations = entry.degree_delta * sizeof(util::neighborship_t);
            std::size_t const bytes_for_degrees = bytes_present > bytes_in_degrees_header_k ? 0
                                                                                            : bytes_in_degrees_header_k;
            auto [buffer, status] = util::arena_allocate<util::byte_t>(
                scratch, bytes_present + bytes_for_relations + bytes_for_degrees);
            if (status.failed()) return status;
            if (bytes_present) std::memcpy(buffer.data(), entry.content, bytes_present);
            entry.content = reinterpret_cast<ustore_byte_t*>(buffer.data());
            entry.length = static_cast<ustore_length_t>(bytes_present);
        }
        for_each_task(&insert_into_entry);
    }

    // Vertices the update left unchanged move to the back and are not written
    auto const unchanged = std::ranges::partition(
        unique_entries, [](ustore_vertex_degree_t delta) { return delta != 0; }, &updated_entry_t::degree_delta);
    std::size_t const changed_count = static_cast<std::size_t>(unchanged.begin() - unique_entries.begin());
    return write_entries(values_verbs, arguments.database, unique_entries.first(changed_count), arguments.durability,
                         view);
}

inline util::status_t graph_write_edges_over_blobs(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                                   ustore_graph_write_edges_t const& arguments,
                                                   view_t const& view) noexcept {
    return update_neighborhoods<neighborhood_update_t::upsert_k>(values_verbs, arguments, view);
}

inline util::status_t graph_remove_edges_over_blobs(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                                    ustore_graph_remove_edges_t const& arguments,
                                                    view_t const& view) noexcept {
    return update_neighborhoods<neighborhood_update_t::erase_k>(values_verbs, arguments, view);
}

inline util::status_t graph_write_vertices_over_blobs(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                                      ustore_graph_write_vertices_t const& arguments,
                                                      view_t const& view) noexcept {
    std::size_t const count = arguments.count;
    if (!count) return {};

    auto [missing, missing_status] = util::arena_allocate<updated_entry_t>(view.scratch, count);
    if (missing_status.failed()) return missing_status;

    ustore_octet_t const* presences = nullptr;
    ustore_blobs_read_t read {};
    read.database = arguments.database;
    read.count = count;
    read.collections = arguments.collections;
    read.keys = arguments.vertices;
    read.presences = &presences;
    read.arena = view.scratch;
    if (util::status_t const status = values_verbs.read(read, view); status.failed()) return status;

    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    util::strided_iterator<ustore_key_t const> const vertices = util::strided(arguments.vertices);
    util::bits_view_t const present {presences};
    std::size_t missing_count = 0;
    for (std::size_t index = 0; index != count; ++index) {
        if (present[index]) continue;
        missing[missing_count++] = updated_entry_t {{collections[index], vertices[index]}, nullptr, 0, 0};
    }
    return write_entries(values_verbs, arguments.database, missing.first(missing_count), arguments.durability, view);
}

/** Removes the vertices of @p entries through the engine's own @p values_verbs, in the
 *  transaction of @p view. */
inline util::status_t remove_entries(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                     ustore_database_t const database, std::span<updated_entry_t const> entries,
                                     ustore_durability_t const durability, view_t const& view) noexcept {
    if (entries.empty()) return {};
    util::strided_span<updated_entry_t const> const removed = util::strided(entries);
    util::strided_span<ustore_collection_id_t const> const collections =
        removed.members(&updated_entry_t::key).members(&util::collection_key_t::collection);
    util::strided_span<ustore_key_t const> const keys =
        removed.members(&updated_entry_t::key).members(&util::collection_key_t::key);

    ustore_blobs_remove_t remove {};
    remove.database = database;
    remove.count = entries.size();
    remove.collections = {collections.data(), collections.stride()};
    remove.keys = {keys.data(), keys.stride()};
    remove.durability = durability;
    return values_verbs.remove(remove, view);
}

/** The removal @p requested names, with every range of vertices it names listed through the
 *  engine's own @p values_verbs into the scratch of @p view, each listed vertex in the collection
 *  and the role of its range. */
inline util::expected<ustore_graph_remove_vertices_t> vertices_of_ranges(
    blobs_verbs<vendored_residency_t::host_k> const& values_verbs, ustore_graph_remove_vertices_t const& requested,
    view_t const& view) noexcept {
    if (!requested.end_vertices.data) return requested;
    ustore_length_t const* offsets = nullptr;
    ustore_key_t const* listed = nullptr;
    ustore_blobs_scan_t scan {};
    scan.database = requested.database;
    scan.count = requested.count;
    scan.collections = requested.collections;
    scan.start_keys = requested.vertices;
    scan.end_keys = requested.end_vertices;
    scan.offsets = &offsets;
    scan.keys = &listed;
    scan.arena = view.scratch;
    scan.wanted = (std::numeric_limits<ustore_size_t>::max)();
    if (util::status_t const status = values_verbs.scan(scan, view); status.failed()) return status;

    std::size_t const listed_count = offsets[requested.count];
    auto [collections, collections_status] = util::arena_allocate<ustore_collection_id_t>(view.scratch, listed_count);
    if (collections_status.failed()) return collections_status;
    auto [roles, roles_status] = util::arena_allocate<ustore_vertex_role_t>(view.scratch,
                                                                            requested.roles.data ? listed_count : 0);
    if (roles_status.failed()) return roles_status;
    util::strided_iterator<ustore_collection_id_t const> const range_collections = util::strided(requested.collections);
    util::strided_iterator<ustore_vertex_role_t const> const range_roles = util::strided(requested.roles);
    for (std::size_t range = 0; range != requested.count; ++range)
        for (std::size_t index = offsets[range]; index != offsets[range + 1]; ++index) {
            collections[index] = range_collections[static_cast<std::ptrdiff_t>(range)];
            if (range_roles) roles[index] = range_roles[static_cast<std::ptrdiff_t>(range)];
        }

    ustore_graph_remove_vertices_t removal = requested;
    removal.count = listed_count;
    removal.collections = {collections.data(), sizeof(ustore_collection_id_t)};
    removal.vertices = {listed, sizeof(ustore_key_t)};
    removal.end_vertices = {};
    if (range_roles) removal.roles = {roles.data(), sizeof(ustore_vertex_role_t)};
    return removal;
}

inline util::status_t graph_remove_vertices_over_blobs(blobs_verbs<vendored_residency_t::host_k> const& values_verbs,
                                                       ustore_graph_remove_vertices_t const& requested,
                                                       view_t const& view) noexcept {
    if (!requested.count) return {};
    if (util::status_t const status = util::validate_roles(requested.roles, requested.count); status.failed())
        return status;
    auto [arguments, listed_status] = vertices_of_ranges(values_verbs, requested, view);
    if (listed_status.failed()) return listed_status;
    if (!arguments.count) return {};

    ustore_arena_t const scratch = view.scratch;
    util::strided_iterator<ustore_collection_id_t const> const vertex_collections = util::strided(
        arguments.collections);
    util::strided_iterator<ustore_key_t const> const vertices = util::strided(arguments.vertices);
    util::strided_iterator<ustore_vertex_role_t const> const vertex_roles = util::strided(arguments.roles);

    // Only the neighbors of every removed vertex are needed to find the references to erase
    ustore_vertex_degree_t const* degrees = nullptr;
    ustore_key_t const* neighbors_per_vertex = nullptr;
    if (util::status_t const status = export_edge_tuples<edge_export_t::neighbors_k>( //
            values_verbs, arguments.database, arguments.count, arguments.collections, arguments.vertices,
            arguments.roles, &degrees, nullptr, &neighbors_per_vertex, scratch, view);
        status.failed())
        return status;

    auto const present_degree = [&](std::size_t index) {
        ustore_vertex_degree_t const degree = degrees[index];
        return degree == ustore_vertex_degree_missing_k ? std::size_t {0} : std::size_t {degree};
    };

    std::size_t unique_count = arguments.count;
    for (std::size_t index = 0; index != arguments.count; ++index) unique_count += present_degree(index);

    auto [unique_entries, entries_status] = util::arena_allocate<updated_entry_t>(scratch, unique_count);
    if (entries_status.failed()) return entries_status;
    std::ranges::fill(unique_entries, updated_entry_t {});

    // Every removed vertex and every neighbor of it, sorted and deduplicated for lookups
    updated_entry_t* planned = unique_entries.data();
    ustore_key_t const* neighbor = neighbors_per_vertex;
    for (std::size_t index = 0; index != arguments.count; ++index) {
        ustore_collection_id_t const collection = vertex_collections[index];
        planned->key.collection = collection;
        planned->key.key = vertices[index];
        ++planned;
        for (std::size_t offset = 0; offset != present_degree(index); ++offset, ++neighbor, ++planned) {
            planned->key.collection = collection;
            planned->key.key = *neighbor;
        }
    }
    unique_count = util::sort_and_deduplicate(unique_entries.data(), planned);
    unique_entries = unique_entries.first(unique_count);

    if (util::status_t const status = pull_and_link_for_updates(values_verbs, arguments.database,
                                                                util::strided(unique_entries), view);
        status.failed())
        return status;

    // Erase the references every neighbor holds, then the removed vertex itself
    for (std::size_t index = 0; index != arguments.count; ++index) {
        ustore_collection_id_t const collection = vertex_collections[index];
        ustore_key_t const vertex_id = vertices[index];
        ustore_vertex_role_t const vertex_role = vertex_roles ? vertex_roles[index] : ustore_vertex_role_any_k;
        updated_entry_t& vertex_entry =
            unique_entries[util::offset_in_sorted(unique_entries, util::collection_key_t {collection, vertex_id})];

        for (util::neighborship_t const neighborship : neighbors(vertex_entry, vertex_role)) {
            updated_entry_t& neighbor_entry = unique_entries[util::offset_in_sorted(
                unique_entries, util::collection_key_t {collection, neighborship.neighbor_id})];
            if (vertex_role == ustore_vertex_role_any_k) {
                erase_from_entry(neighbor_entry, ustore_vertex_role_source_k, vertex_id);
                erase_from_entry(neighbor_entry, ustore_vertex_role_target_k, vertex_id);
            }
            else erase_from_entry(neighbor_entry, util::invert(vertex_role), vertex_id);
        }

        vertex_entry.content = nullptr;
        vertex_entry.length = util::missing_length_k;
    }

    // Rewritten neighbors lead, removed vertices follow, and the untouched rest is never written
    auto const removed_and_untouched = std::ranges::partition(unique_entries, [](updated_entry_t const& entry) {
        return entry.length != util::missing_length_k && entry.degree_delta != 0;
    });
    auto const untouched = std::ranges::partition(
        removed_and_untouched, [](updated_entry_t const& entry) { return entry.length == util::missing_length_k; });
    std::size_t const rewritten_count = static_cast<std::size_t>(removed_and_untouched.begin() -
                                                                 unique_entries.begin());
    std::size_t const removed_count = static_cast<std::size_t>(untouched.begin() - removed_and_untouched.begin());

    // Neighbors are rewritten before the vertices go, so a removal failing at the head leaves them for a retry
    if (util::status_t const status = write_entries(values_verbs, arguments.database,
                                                    unique_entries.first(rewritten_count), arguments.durability, view);
        status.failed())
        return status;
    return remove_entries(values_verbs, arguments.database, unique_entries.subspan(rewritten_count, removed_count),
                          arguments.durability, view);
}

/** The graph verbs of an engine keeping every vertex as one value of its degrees and sorted neighborships, bound to
 *  its unchecked whole-value verbs @p values_verbs_ and its resolver @p resolve_, which refuses every collection
 *  holding another modality first. */
template <blobs_verbs<vendored_residency_t::host_k> const& values_verbs_, auto resolve_>
util::status_t graph_read_edges_over_blobs(ustore_graph_read_edges_t const& arguments, view_t const& view) noexcept {
    util::status_t const resolved = resolve_(arguments.database, arguments.collections, arguments.count,
                                             ustore_modality_graph_k, view);
    return resolved.failed() ? resolved : graph_read_edges_over_blobs(values_verbs_, arguments, view);
}

template <blobs_verbs<vendored_residency_t::host_k> const& values_verbs_, auto resolve_>
util::status_t graph_write_edges_over_blobs(ustore_graph_write_edges_t const& arguments, view_t const& view) noexcept {
    util::status_t const resolved = resolve_(arguments.database, arguments.collections, arguments.count,
                                             ustore_modality_graph_k, view);
    return resolved.failed() ? resolved : graph_write_edges_over_blobs(values_verbs_, arguments, view);
}

template <blobs_verbs<vendored_residency_t::host_k> const& values_verbs_, auto resolve_>
util::status_t graph_remove_edges_over_blobs(ustore_graph_remove_edges_t const& arguments,
                                             view_t const& view) noexcept {
    util::status_t const resolved = resolve_(arguments.database, arguments.collections, arguments.count,
                                             ustore_modality_graph_k, view);
    return resolved.failed() ? resolved : graph_remove_edges_over_blobs(values_verbs_, arguments, view);
}

template <blobs_verbs<vendored_residency_t::host_k> const& values_verbs_, auto resolve_>
util::status_t graph_write_vertices_over_blobs(ustore_graph_write_vertices_t const& arguments,
                                               view_t const& view) noexcept {
    util::status_t const resolved = resolve_(arguments.database, arguments.collections, arguments.count,
                                             ustore_modality_graph_k, view);
    return resolved.failed() ? resolved : graph_write_vertices_over_blobs(values_verbs_, arguments, view);
}

template <blobs_verbs<vendored_residency_t::host_k> const& values_verbs_, auto resolve_>
util::status_t graph_remove_vertices_over_blobs(ustore_graph_remove_vertices_t const& arguments,
                                                view_t const& view) noexcept {
    util::status_t const resolved = resolve_(arguments.database, arguments.collections, arguments.count,
                                             ustore_modality_graph_k, view);
    return resolved.failed() ? resolved : graph_remove_vertices_over_blobs(values_verbs_, arguments, view);
}

} // namespace unum::ustore
