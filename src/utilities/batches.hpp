/**
 *  @file src/utilities/batches.hpp
 *  @author Ash Vardanian
 *  @date July 4, 2022
 *  @brief The batched arguments of the C ABI gathered for the engines, and the checks every engine runs on them.
 */

#pragma once

#include <cstddef> // `std::size_t`, `std::ptrdiff_t`
#include <cstdint> // `std::uint64_t`, `std::uintptr_t`

#include <algorithm>   // `std::sort`
#include <chrono>      // `std::chrono::steady_clock`
#include <limits>      // `std::numeric_limits`
#include <span>        // `std::span`
#include <string_view> // `std::string_view`

#include <ustore_features.h> // `modality_compiled`

#include "ustore/db.h"                 // `ustore_ingest_append_t`, `ustore_collection_create_t`, `ustore_drop_mode_t`
#include "ustore/docs.h"               // `ustore_docs_write_t`, `ustore_docs_field_type_name`
#include "ustore/graph.h"              // `ustore_vertex_roles_view_t`
#include "ustore/utilities/ranges.hpp" // `strided_iterator`, `strided`, `place_batch_t`, `edges_view_t`, `tape_string`
#include "ustore/utilities/types.hpp"  // `status_t`, `expected`, `smallest_key_k`, `chars_of`

#include "ustore/utilities/ram_buffers.hpp" // `arena_allocate`

#include "utilities/outputs.hpp" // `collection_find_outputs_t`

namespace unum::ustore::utilities {

#pragma region Argument Packs

/** Reads string @c index of a ragged input in any layout, the accessor's views gathered into scratch beforehand. */
struct strings_arg_t {

    /** The input as the caller passed it. */
    ustore_strings_view_t view {};

    /** The view of every string an accessor wrote, or null for a tape. */
    ustore_bytes_view_t const* gathered = nullptr;

    /** Reads @p views, one per string, as the views an accessor wrote. */
    static strings_arg_t from_views(ustore_bytes_view_t const* views) noexcept {
        strings_arg_t strings;
        strings.view.layout = ustore_strings_accessor_k;
        strings.gathered = views;
        return strings;
    }

    /** Whether the input holds strings, where a zeroed view stands for the input's default. */
    explicit operator bool() const noexcept {
        return view.layout != ustore_strings_u32_tape_k || view.data.u32_tape.offsets;
    }

    ustore_bytes_view_t operator[](std::size_t index) const noexcept {
        if (view.layout == ustore_strings_accessor_k) return gathered[index];
        return tape_string(view, index);
    }
};

/** One range's keys, both bounds inclusive, entered at @c lower or @c upper by walk direction. */
struct key_range_t {
    ustore_key_t lower = smallest_key_k;
    ustore_key_t upper = largest_key_k;

    bool contains(ustore_key_t const& key) const noexcept { return !(key < lower) && !(upper < key); }
};

/** Whether a range a call names holds any key, as an end at or behind its start leaves none. */
enum class range_extent_t : std::uint8_t {
    empty_k,
    keys_k,
};

/** A range named by inclusive @p start, exclusive @p end and @p direction, as inclusive bounds. */
struct named_range_t {
    key_range_t keys;
    range_extent_t extent = range_extent_t::keys_k;
};

/** The inclusive bounds of the keys from @p start, or the first key in @p direction when null, to
 *  @p end, exclusive, or the last key in @p direction when null. */
inline named_range_t range_of(ustore_key_t const* start, ustore_key_t const* end,
                              ustore_scan_direction_t direction) noexcept {
    named_range_t named;
    if (direction == ustore_scan_descending_k) {
        if (start) named.keys.upper = *start;
        if (!end) return named;
        if (!(*end < named.keys.upper)) named.extent = range_extent_t::empty_k;
        else named.keys.lower = key_after(*end);
        return named;
    }
    if (start) named.keys.lower = *start;
    if (!end) return named;
    if (!(named.keys.lower < *end)) named.extent = range_extent_t::empty_k;
    else named.keys.upper = key_before(*end);
    return named;
}

/** One task of a batched scan: up to @c limit keys of @c keys, walked in @c direction, where an
 *  empty range leaves @c limit zero. */
struct scan_task_t {
    ustore_collection_id_t collection;
    key_range_t keys;
    ustore_scan_direction_t direction;
    ustore_size_t limit;

    /** The key the walk enters the range at. */
    ustore_key_t const& start_key() const noexcept {
        return direction == ustore_scan_descending_k ? keys.upper : keys.lower;
    }
};

/** The arguments of a scan or a measure gathered into a structure of arrays for validation. */
struct scan_batch_t {
    strided_iterator<ustore_collection_id_t const> collections;
    strided_iterator<ustore_key_t const> start_keys;
    strided_iterator<ustore_key_t const> end_keys;
    ustore_scan_direction_t direction = ustore_scan_ascending_k;
    ustore_size_t wanted = 0;
    ustore_size_t count = 0;

    std::size_t size() const noexcept { return count; }
    scan_task_t operator[](std::size_t index) const noexcept {
        auto const signed_index = static_cast<std::ptrdiff_t>(index);
        named_range_t const named = range_of(start_keys ? &start_keys[signed_index] : nullptr,
                                             end_keys ? &end_keys[signed_index] : nullptr, direction);
        return {collections[signed_index], named.keys, direction,
                named.extent == range_extent_t::empty_k ? ustore_size_t {0} : wanted};
    }
};

/** One task of a batched sample. */
struct sample_task_t {
    ustore_collection_id_t collection;
    ustore_size_t limit;
};

/** The arguments of @c ustore_blobs_sample gathered into a structure of arrays for validation. */
struct sample_batch_t {
    strided_iterator<ustore_collection_id_t const> collections;
    ustore_size_t wanted = 0;
    ustore_size_t count = 0;

    std::size_t size() const noexcept { return count; }
    sample_task_t operator[](std::size_t index) const noexcept {
        return {collections[static_cast<std::ptrdiff_t>(index)], wanted};
    }
};

/** The tasks of a scan of any modality. */
template <typename arguments_type_>
scan_batch_t scans_of(arguments_type_ const& arguments) noexcept {
    return {strided(arguments.collections),
            strided(arguments.start_keys),
            strided(arguments.end_keys),
            arguments.direction,
            arguments.wanted,
            arguments.count};
}

/** The ranges of a measure of any modality, each a task of no limit unless it is empty. */
template <typename arguments_type_>
scan_batch_t measures_of(arguments_type_ const& arguments) noexcept {
    return {strided(arguments.collections),
            strided(arguments.start_keys),
            strided(arguments.end_keys),
            arguments.direction,
            (std::numeric_limits<ustore_size_t>::max)(),
            arguments.count};
}

/** Checks the direction a scan, a cursor or a measure walks in. */
inline status_t validate_direction(ustore_scan_direction_t const& direction) noexcept {
    if (past_last_enumerator(direction, ustore_scan_descending_k))
        return {status_code_t::invalid_argument_k, "Unknown scan direction"};
    return {};
}

/** The tasks of a sample of any modality. */
template <typename arguments_type_>
sample_batch_t samples_of(arguments_type_ const& arguments) noexcept {
    return {strided(arguments.collections), arguments.wanted, arguments.count};
}

/** A splitmix64 generator, drawing the positions a reservoir keeps. */
struct sample_generator_t {
    using result_type = std::uint64_t;

    /** The state every draw advances. */
    std::uint64_t state;

    static constexpr result_type(min)() noexcept { return 0; }
    static constexpr result_type(max)() noexcept { return (std::numeric_limits<result_type>::max)(); }

    /** A generator seeded by the clock and the address @p salt, so two samples of one
     *  moment still differ. */
    static sample_generator_t seeded(void const* salt) noexcept {
        auto const now = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        return sample_generator_t {now ^ reinterpret_cast<std::uintptr_t>(salt)};
    }

    result_type operator()() noexcept {
        std::uint64_t mixed = (state += 0x9E3779B97F4A7C15ull);
        mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ull;
        mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBull;
        return mixed ^ (mixed >> 31);
    }
};

/** One task of a batched edge read. */
struct edges_task_t {
    ustore_collection_id_t collection;
    ustore_key_t const& vertex_id;
    ustore_vertex_role_t role;
};

/** The vertices of a batched edge read, as the C ABI receives them. */
struct edges_batch_t {
    using value_type = edges_task_t;
    strided_iterator<ustore_collection_id_t const> collections_begin;
    strided_iterator<ustore_key_t const> vertex_id_begin;
    strided_iterator<ustore_vertex_role_t const> roles_begin;
    ustore_size_t count = 0;

    std::size_t size() const noexcept { return count; }
    edges_task_t operator[](std::size_t index) const noexcept {
        auto const signed_index = static_cast<std::ptrdiff_t>(index);
        ustore_key_t const& vertex_id = vertex_id_begin[signed_index];
        ustore_vertex_role_t role = roles_begin ? roles_begin[signed_index] : ustore_vertex_role_any_k;
        return {collections_begin[signed_index], vertex_id, role};
    }
};

/** The locations of a call addressing keys in collections, as the C ABI receives them. */
template <typename arguments_type_>
place_batch_t places_of(arguments_type_ const& arguments) noexcept {
    return {strided(arguments.collections), strided(arguments.keys), {}, arguments.count};
}

/** The tasks of a batch ordered by collection and then key: which task each sorted one was, and the
 *  batch of the same tasks in that order. */
struct sorted_places_t {

    /** The task each place of @c places was, so outputs still land in request order. */
    std::span<std::size_t> tasks;

    /** The places in sorted order, viewing pairs in the scratch the sort carved them from. */
    place_batch_t places;
};

/** Sorts the tasks at @p places by collection and then key in @p scratch, so a batched read splits
 *  over its slices as runs of neighbours, which share the blocks their values sit in. */
inline expected<sorted_places_t> sort_places(place_batch_t const& places, ustore_arena_t scratch) noexcept {
    auto [tasks, tasks_status] = arena_allocate<std::size_t>(scratch, places.count);
    if (tasks_status.failed()) return tasks_status;
    for (std::size_t task = 0; task != tasks.size(); ++task) tasks[task] = task;
    // A batch already in order, like a scan or a flight of a sorted call, keeps its own places
    std::size_t ascending = 1;
    while (ascending < places.count && !(places[ascending].collection_key() < places[ascending - 1].collection_key()))
        ++ascending;
    if (ascending >= places.count) return sorted_places_t {tasks, places};
    std::sort(tasks.begin(), tasks.end(), [&](std::size_t left, std::size_t right) noexcept {
        return places[left].collection_key() < places[right].collection_key();
    });
    auto [pairs, pairs_status] = arena_allocate<collection_key_t>(scratch, places.count);
    if (pairs_status.failed()) return pairs_status;
    for (std::size_t index = 0; index != tasks.size(); ++index) pairs[index] = places[tasks[index]].collection_key();
    auto const sorted = strided(pairs).immutable();
    sorted_places_t sorted_places {tasks, {}};
    sorted_places.places.collections_begin = sorted.members(&collection_key_t::collection).begin();
    sorted_places.places.keys_begin = sorted.members(&collection_key_t::key).begin();
    sorted_places.places.count = places.count;
    return sorted_places;
}

/** The edges of a call writing or removing them, whose identifiers default to @c ustore_edge_id_default_k. */
template <typename arguments_type_>
edges_view_t edges_of(arguments_type_ const& arguments) noexcept {
    strided_span<ustore_key_t const> const sources {strided(arguments.sources), arguments.count};
    strided_span<ustore_key_t const> const targets {strided(arguments.targets), arguments.count};
    if (!arguments.edges.data) return {sources, targets};
    return {sources, targets, {strided(arguments.edges), arguments.count}};
}

/** The rows one ingest append hands an engine for a collection of keys: blobs, documents, pages or strings. */
struct keyed_rows_t {

    /** Keys of blobs, documents and pages, or the keys strings map onto. */
    strided_span<ustore_key_t const> keys;

    /** Values of blobs, documents and pages, or the strings of a strings collection. */
    strings_arg_t values;

    std::size_t size() const noexcept { return keys.size(); }
};

/** The keyed rows @p arguments append to an ingest, with @p values gathered, refusing an append that left either
 *  column out. */
inline expected<keyed_rows_t> keyed_rows_of(ustore_ingest_append_t const& arguments,
                                            strings_arg_t const& values) noexcept {
    if (arguments.count && (!arguments.keys.data || !values))
        return status_t {status_code_t::invalid_argument_k, "Rows need their keys and values"};
    return keyed_rows_t {{strided(arguments.keys), arguments.count}, values};
}

/** The edges @p arguments append to an ingest, refusing an append that left their sources or targets out. */
inline expected<edges_view_t> ingest_edges_of(ustore_ingest_append_t const& arguments) noexcept {
    if (arguments.count && (!arguments.sources.data || !arguments.targets.data))
        return status_t {status_code_t::invalid_argument_k, "Edges need their sources and targets"};
    return edges_of(arguments);
}

#pragma endregion Argument Packs

#pragma region Validation

/** Checks the durability and watch of a write or a removal against its transaction,
 *  or its absence. */
inline status_t validate_choices(ustore_transaction_t const transaction, ustore_durability_t const& durability,
                                 ustore_watch_t const& watch) noexcept {
    if (past_last_enumerator(durability, ustore_durability_flushed_k))
        return {status_code_t::invalid_argument_k, "Unknown durability"};
    if (past_last_enumerator(watch, ustore_watch_none_k)) return {status_code_t::invalid_argument_k, "Unknown watch"};
    if (transaction && durability == ustore_durability_flushed_k)
        return {status_code_t::invalid_argument_k, "A transaction flushes at commit only"};
    return {};
}

/** Checks the keys and choices of a removal, which a write shares. */
inline status_t validate_remove(ustore_transaction_t const transaction, place_batch_t const& places,
                                ustore_durability_t const& durability, ustore_watch_t const& watch) noexcept {
    if (status_t const status = validate_choices(transaction, durability, watch); status.failed()) return status;
    if (!transaction && watch == ustore_watch_none_k)
        return {status_code_t::invalid_argument_k, "Keys stay unwatched only inside a transaction"};
    if (!places.count && places.keys_begin) return {status_code_t::invalid_argument_k, "Keys were given for no tasks"};
    if (places.count && !places.keys_begin) return {status_code_t::invalid_argument_k, "No keys were provided"};
    return {};
}

inline status_t validate_write(ustore_transaction_t const transaction, place_batch_t const& places,
                               strings_arg_t const& values, ustore_durability_t const& durability,
                               ustore_watch_t const& watch) noexcept {

    if (status_t const status = validate_remove(transaction, places, durability, watch); status.failed()) return status;
    if (places.count && !values) return {status_code_t::invalid_argument_k, "No values were provided"};
    return {};
}

inline status_t validate_read(place_batch_t const& places) noexcept {
    if (!places.keys_begin) return {status_code_t::invalid_argument_k, "No keys were provided"};
    return {};
}

/** Checks the mode and the direction of a scan of any modality. */
template <typename arguments_type_>
status_t validate_order(arguments_type_ const& arguments) noexcept {
    if (past_last_enumerator(arguments.mode, ustore_scan_unordered_k))
        return {status_code_t::invalid_argument_k, "Unknown scan mode"};
    return validate_direction(arguments.direction);
}

/** Checks the order and the outputs of a scan of any modality but strings. */
template <typename arguments_type_>
status_t validate_scan(arguments_type_ const& arguments) noexcept {

    if (status_t const status = validate_order(arguments); status.failed()) return status;
    if (!arguments.offsets || !arguments.keys)
        return {status_code_t::invalid_argument_k, "Need outputs for the offsets and the keys"};
    return {};
}

/** Checks the output, the name and the modality of a collection create, answering the name, empty
 *  for an unnamed collection. */
inline expected<std::string_view> validate_collection_create(ustore_collection_create_t const& arguments) noexcept {
    if (!arguments.collection) return status_t {status_code_t::invalid_argument_k, "Need an output for the collection"};
    std::string_view const name = chars_of(arguments.name);
    if (arguments.name.data && name.empty())
        return status_t {status_code_t::invalid_argument_k, "A name is never empty"};
    if (!modality_compiled(arguments.modality))
        return status_t {status_code_t::unsupported_k, "This build omits the modality"};
    return name;
}

/** Checks the names and the output of a collection find of at least one name, and
 *  opens its columns. */
inline expected<collection_find_outputs_t> validate_collection_find(ustore_collection_find_t const& arguments,
                                                                    strings_arg_t const& names) noexcept {
    if (!names || !arguments.collections)
        return status_t {status_code_t::invalid_argument_k, "Needs the names and an identifiers output"};
    return collection_find_outputs_t::make(arguments);
}

/** Whether @p type names a value type, none of which is numbered past a string's. */
inline bool known_field_type(ustore_docs_field_type_t const& type) noexcept {
    return !past_last_enumerator(type, ustore_docs_field_type_string_k) &&
           std::string_view {ustore_docs_field_type_name(type)} != "unrecognized";
}

/** Checks that @p arguments name a known modification and value type. */
inline status_t validate_docs_write(ustore_docs_write_t const& arguments) noexcept {
    if (past_last_enumerator(arguments.modification, ustore_docs_modify_merge_k))
        return {status_code_t::invalid_argument_k, "Unknown modification"};
    if (!known_field_type(arguments.type)) return {status_code_t::invalid_argument_k, "Unknown value type"};
    return {};
}

/** Checks that a read asks for its documents in a type they export as. */
inline status_t validate_docs_read(ustore_docs_read_t const& arguments) noexcept {
    if (!known_field_type(arguments.outputs_type)) return {status_code_t::invalid_argument_k, "Unknown value type"};
    if (arguments.outputs_type != ustore_docs_field_type_json_k &&
        arguments.outputs_type != ustore_docs_field_type_string_k)
        return {status_code_t::unsupported_k, "Documents read only as JSON or strings"};
    return {};
}

/** Checks the outputs, the fields and the column types of a gather of at least one column. */
inline status_t validate_docs_gather(ustore_docs_gather_t const& arguments, strings_arg_t const& fields) noexcept {
    if (!arguments.columns) return {status_code_t::invalid_argument_k, "Need an output for the columns"};
    if (!fields || !arguments.outputs_types)
        return {status_code_t::invalid_argument_k, "Needs the gathered fields and column types"};
    for (std::size_t field = 0; field != arguments.fields_count; ++field)
        if (!known_field_type(arguments.outputs_types[field]))
            return {status_code_t::invalid_argument_k, "Unknown column type"};
    return {};
}

/** Checks that each of @p count tasks names a known vertex role, or leaves the roles out. */
inline status_t validate_roles(ustore_vertex_roles_view_t const& roles, std::size_t count) noexcept {
    strided_iterator<ustore_vertex_role_t const> const roles_begin = strided(roles);
    for (std::size_t task = 0; roles_begin && task != count; ++task)
        if (past_last_enumerator(roles_begin[static_cast<std::ptrdiff_t>(task)], ustore_vertex_role_any_k))
            return {status_code_t::invalid_argument_k, "Unknown vertex role"};
    return {};
}

/** Checks that @p mode names one of the three drop modes. */
inline status_t validate_drop_mode(ustore_drop_mode_t const& mode) noexcept {
    if (past_last_enumerator(mode, ustore_drop_values_k))
        return {status_code_t::invalid_argument_k, "Unknown drop mode"};
    return {};
}

inline status_t validate_transaction_begin(ustore_transaction_t const* transaction) noexcept {
    if (!transaction) return {status_code_t::invalid_argument_k, "Need an output for the transaction"};
    return {};
}

inline status_t validate_transaction_commit(ustore_transaction_t const transaction,
                                            ustore_durability_t const& durability) noexcept {

    if (!transaction) return {status_code_t::uninitialized_k, "Transaction is uninitialized"};
    if (past_last_enumerator(durability, ustore_durability_flushed_k))
        return {status_code_t::invalid_argument_k, "Unknown durability"};
    return {};
}

#pragma endregion Validation

} // namespace unum::ustore::utilities
