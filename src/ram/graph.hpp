/**
 *  @file src/ram/graph.hpp
 *  @author Ash Vardanian
 *  @date January 9, 2023
 *  @brief The graph calls of the C ABI over the half-edge stores of <tt>src/ram/database.hpp</tt>,
 *      for the in-memory engine's tables.
 */

#pragma once

#include <cstddef> // `std::size_t`
#include <cstring> // `std::memcpy`

#include <type_traits> // `std::is_same_v`

#include <ustore_features.h> // `modality_compiled`

#include <smashtable/basic_vector.hpp> // `st::vector`

#include "ustore/graph.h"
#include "ustore/utilities/ranges.hpp" // `edges_view_t`, `strided`

#include "ustore/graph/half_edges.hpp"      // `half_edge_t`
#include "ustore/graph/ram_store.hpp"       // `export_edges`, `stage_edges`, `stage_vertex_removal`
#include "ustore/utilities/ram_buffers.hpp" // `arena_allocate`, `arena_allocator`

#include "database.hpp"          // `database_state`, `with_source`, `stage_runs_of`, `serve_write`, `scan_keys`
#include "utilities/batches.hpp" // `edges_batch_t`, `edges_of`, `validate_roles`
#include "utilities/slices.hpp"  // `for_task_slices`, `slice_slots`

namespace unum::ustore::ram {

#pragma region Graph Calls

/** Implements @c ustore_graph_read_edges as walks of each vertex's half-edges in the roles it asks for. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_read_edges_t const& arguments,
               view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.vertices.data || !arguments.degrees_per_vertex)
        return {status_code_t::invalid_argument_k, "Needs the vertices and a degrees output"};
    if (arguments.edges_per_vertex && !arguments.edges_offsets)
        return {status_code_t::invalid_argument_k, "Needs an output for the edge offsets"};
    if (status_t const status = util::validate_roles(arguments.roles, arguments.count); status.failed()) return status;
    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    util::edges_batch_t const tasks {collections, util::strided(arguments.vertices), util::strided(arguments.roles),
                                     arguments.count};
    auto [degrees, degrees_status] = arena_allocate<ustore_vertex_degree_t>(arguments.arena, arguments.count);
    if (degrees_status.failed()) return degrees_status;
    // Each slice exports its edges into its thread's scratch, joined in task order once all return
    using edges_tape_t = st::vector<ustore_key_t, arena_allocator<ustore_key_t>>;
    st::vector<edges_tape_t, arena_allocator<edges_tape_t>> slices_edges {{view.scratch}};
    if (st::failed(slices_edges.resize(util::slice_slots(view))))
        return {status_code_t::out_of_memory_k, "No room for the edge slices"};

    status_t outcome;
    store_status_t const exported = with_source(state, view, [&]<typename source_type_>(source_type_& source) noexcept {
        auto export_slice = [&](std::size_t first_task, std::size_t length, std::size_t run,
                                view_t const& slice) noexcept -> status_t {
            edges_tape_t& edges = slices_edges[run];
            edges = edges_tape_t {{slice.scratch}};
            st::vector<half_edge_t, arena_allocator<half_edge_t>> walked {{slice.scratch}};
            status_t slice_outcome;
            store_status_t const runs = for_each_run(
                source, collections + static_cast<std::ptrdiff_t>(first_task), length, slice_outcome,
                [&]<typename entries_type_>(entries_type_& entries, std::size_t first,
                                            std::size_t end) noexcept -> store_status_t {
                    using entry_t = entry_of<entries_type_>;
                    if constexpr (!std::is_same_v<entry_t, half_edge_t>) return refused_modality(slice_outcome);
                    else {
                        auto store = source.view(entries);
                        if (!store) return store.status();
                        return export_edges(*store, tasks, first_task + first, first_task + end, degrees,
                                            arguments.edges_per_vertex ? &edges : nullptr, walked, slice_outcome);
                    }
                });
            return reported(runs, slice_outcome);
        };
        // A transaction's reads join its watch set, so only a reader at one stamp splits the batch
        if constexpr (std::is_same_v<source_type_, reader_source<cpu_class_, isolation_>>)
            outcome = util::for_task_slices(view, arguments.count, export_slice);
        else outcome = export_slice(0, arguments.count, 0, view);
        return store_status_t::success_k;
    });
    if (status_t const status = reported(exported, outcome); status.failed()) return status;
    std::size_t edges_keys = 0;
    for (edges_tape_t const& edges : slices_edges) edges_keys += edges.size();
    auto [copied_edges, edges_status] = arena_allocate<ustore_key_t>(arguments.arena, edges_keys);
    if (edges_status.failed()) return edges_status;
    std::size_t joined = 0;
    for (edges_tape_t const& edges : slices_edges) {
        if (edges.size()) std::memcpy(copied_edges.data() + joined, edges.data(), edges.size() * sizeof(ustore_key_t));
        joined += edges.size();
    }

    // A missing vertex spans no edges
    auto [offsets, offsets_status] = arena_allocate<ustore_length_t>(arguments.arena,
                                                                     arguments.edges_offsets ? arguments.count + 1 : 0);
    if (offsets_status.failed()) return offsets_status;
    if (!offsets.empty()) offsets[0] = 0;
    for (std::size_t index = 0; index + 1 < offsets.size(); ++index)
        offsets[index + 1] = offsets[index] + (degrees[index] == ustore_vertex_degree_missing_k ? 0 : degrees[index]);

    *arguments.degrees_per_vertex = degrees.data();
    if (arguments.edges_offsets) *arguments.edges_offsets = offsets.data();
    if (arguments.edges_per_vertex) *arguments.edges_per_vertex = copied_edges.data();
    return {};
}

/** Implements @c ustore_graph_write_edges, filing every edge under both of its ends. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_write_edges_t const& arguments,
               view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.sources.data || !arguments.targets.data)
        return {status_code_t::invalid_argument_k, "Needs the edge sources and targets"};
    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    util::edges_view_t const edges = util::edges_of(arguments);
    return serve_write(state, arguments.durability, view, [&](auto& source, status_t& outcome) noexcept {
        return stage_runs_of<half_edge_t>(source, collections, arguments.count, outcome,
                                          [&](auto& part, std::size_t first, std::size_t end) noexcept {
                                              return stage_edges(part, edges, first, end);
                                          });
    });
}

/** Implements @c ustore_graph_remove_edges, erasing every edge under both of its ends and keeping the vertices. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_remove_edges_t const& arguments,
               view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.sources.data || !arguments.targets.data)
        return {status_code_t::invalid_argument_k, "Needs the edge sources and targets"};
    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    util::edges_view_t const edges = util::edges_of(arguments);
    return serve_write(state, arguments.durability, view, [&](auto& source, status_t& outcome) noexcept {
        return stage_runs_of<half_edge_t>(source, collections, arguments.count, outcome,
                                          [&](auto& part, std::size_t first, std::size_t end) noexcept {
                                              return stage_edges_removal(part, edges, first, end);
                                          });
    });
}

/** Implements @c ustore_graph_write_vertices, adding every vertex that is not one already. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_write_vertices_t const& arguments,
               view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.vertices.data) return {status_code_t::invalid_argument_k, "No vertices were provided"};
    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    util::strided_iterator<ustore_key_t const> const vertices = util::strided(arguments.vertices);
    return serve_write(state, arguments.durability, view, [&](auto& source, status_t& outcome) noexcept {
        return stage_runs_of<half_edge_t>(source, collections, arguments.count, outcome,
                                          [&](auto& part, std::size_t first, std::size_t end) noexcept {
                                              for (std::size_t index = first; index != end; ++index) {
                                                  store_status_t const staged = stage_vertex(part, vertices[index]);
                                                  if (st::failed(staged)) return staged;
                                              }
                                              return store_status_t::success_k;
                                          });
    });
}

/** Stages removing every vertex in [ @p lower, @p upper ) from @p part of a graph with its edges in
 *  @p role, listing the vertices into @p vertices first, as a walk holds its partitions. */
template <typename transaction_type_>
store_status_t stage_vertex_range_removal(transaction_type_& part, ustore_key_t const& lower, ustore_key_t const& upper,
                                          ustore_vertex_role_t role,
                                          st::vector<ustore_key_t, arena_allocator<ustore_key_t>>& vertices,
                                          st::vector<half_edge_t, arena_allocator<half_edge_t>>& walked) noexcept {
    vertices.clear();
    store_status_t listed = store_status_t::success_k;
    store_status_t const walked_range = part.range(half_edge_t::vertex_entry(lower), half_edge_t::vertex_entry(upper),
                                                   [&](half_edge_t const& entry) noexcept -> walk_control_t {
                                                       if (entry.direction != half_edge_direction_t::vertex_k)
                                                           return walk_control_t::resume_k;
                                                       listed = vertices.emplace_back(entry.vertex);
                                                       return st::failed(listed) ? walk_control_t::halt_k
                                                                                 : walk_control_t::resume_k;
                                                   });
    if (st::failed(walked_range)) return walked_range;
    if (st::failed(listed)) return listed;
    for (std::size_t index = 0; index != vertices.size(); ++index) {
        store_status_t const removed = stage_vertex_removal(part, vertices[index], role, walked);
        if (st::failed(removed)) return removed;
    }
    return store_status_t::success_k;
}

/** Implements @c ustore_graph_remove_vertices, erasing the edges every neighbor files of each
 *  vertex, or of every vertex of its range, in its role, then every entry of the vertex. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_remove_vertices_t const& arguments,
               view_t const& view) noexcept {
    if (!arguments.count) return {};
    if (!arguments.vertices.data) return {status_code_t::invalid_argument_k, "No vertices were provided"};
    if (status_t const status = util::validate_roles(arguments.roles, arguments.count); status.failed()) return status;
    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    util::strided_iterator<ustore_key_t const> const vertices = util::strided(arguments.vertices);
    util::strided_iterator<ustore_key_t const> const end_vertices = util::strided(arguments.end_vertices);
    util::strided_iterator<ustore_vertex_role_t const> const roles = util::strided(arguments.roles);
    st::vector<ustore_key_t, arena_allocator<ustore_key_t>> listed {{view.scratch}};
    st::vector<half_edge_t, arena_allocator<half_edge_t>> walked {{view.scratch}};
    return serve_write(state, arguments.durability, view, [&](auto& source, status_t& outcome) noexcept {
        return stage_runs_of<half_edge_t>(
            source, collections, arguments.count, outcome,
            [&](auto& part, std::size_t first, std::size_t end) noexcept {
                for (std::size_t index = first; index != end; ++index) {
                    ustore_vertex_role_t const role = roles ? roles[index] : ustore_vertex_role_any_k;
                    store_status_t const removed = end_vertices
                                                       ? stage_vertex_range_removal(part, vertices[index],
                                                                                    end_vertices[index], role, listed,
                                                                                    walked)
                                                       : stage_vertex_removal(part, vertices[index], role, walked);
                    if (st::failed(removed)) return removed;
                }
                return store_status_t::success_k;
            });
    });
}

/** Implements @c ustore_graph_scan_vertices as ordered walks of each graph's vertex entries. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_scan_vertices_t const& arguments,
               view_t const& view) noexcept {
    return scan_keys<half_edge_t>(state, arguments, view);
}

/** Implements @c ustore_graph_sample_vertices as a reservoir over each graph's vertices. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_sample_vertices_t const& arguments,
               view_t const& view) noexcept {
    return sample_keys<half_edge_t>(state, arguments, view);
}

/** Implements @c ustore_graph_measure_vertices, exact for vertices at the view it reads, whose
 *  half-edges hold no value bytes but take space. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
status_t serve(database_state<cpu_class_, isolation_>& state, ustore_graph_measure_vertices_t const& arguments,
               view_t const& view) noexcept {
    return measure_keys<half_edge_t>(state, arguments, view);
}

#pragma endregion Graph Calls

#pragma region Table

/** The RAM graph verbs, or none where the build omits graph. */
template <cpu_class_t cpu_class_, isolation_t isolation_>
consteval graph_verbs<vendored_residency_t::host_k> ram_graph_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_graph_k))
        return {
            .read_edges = &serve_database<cpu_class_, isolation_, ustore_graph_read_edges_t>,
            .write_edges = &serve_database<cpu_class_, isolation_, ustore_graph_write_edges_t>,
            .remove_edges = &serve_database<cpu_class_, isolation_, ustore_graph_remove_edges_t>,
            .write_vertices = &serve_database<cpu_class_, isolation_, ustore_graph_write_vertices_t>,
            .remove_vertices = &serve_database<cpu_class_, isolation_, ustore_graph_remove_vertices_t>,
            .scan_vertices = &serve_database<cpu_class_, isolation_, ustore_graph_scan_vertices_t>,
            .sample_vertices = &serve_database<cpu_class_, isolation_, ustore_graph_sample_vertices_t>,
            .measure_vertices = &serve_database<cpu_class_, isolation_, ustore_graph_measure_vertices_t>,
        };
    else return {};
}

template <cpu_class_t cpu_class_, isolation_t isolation_>
graph_verbs<vendored_residency_t::host_k> const ram_variant<cpu_class_, isolation_>::graph_verbs_k =
    ram_graph_verbs<cpu_class_, isolation_>();

#pragma endregion Table

} // namespace unum::ustore::ram
