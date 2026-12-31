/**
 *  @file src/match.hpp
 *  @author Ash Vardanian
 *  @date October 26, 2026
 *  @brief The match a scan or a cursor compiles once, from its patterns or filter and its predicate, and the filtered
 *      listings that compose an engine's scan and read verbs with it, page by page.
 *
 *  A page is what one scan of one task lists: up to @c wanted keys or strings from where the last page ended. A cheap
 *  predicate narrows it first, so fewer values are read; patterns or a filter then read the values of the keys left;
 *  an expensive predicate is asked last, once per page, about whatever survived. The engine's scan and read write the
 *  page into the call's arena, which every page rewinds, while the survivors grow in the runner's scratch and reach
 *  the arena once, when the listing ends, so a long filtered scan holds one page at a time.
 */

#pragma once

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::uint32_t`
#include <cstring> // `std::memcpy`

#include <concepts>    // `std::convertible_to`, `std::same_as`
#include <span>        // `std::span`
#include <type_traits> // `std::is_same_v`
#include <variant>     // `std::variant`

#include <smashtable/basic_vector.hpp> // `st::vector`
#include <stringzilla/regex.h>         // `sz_regex_engine_t`, `sz_regex_engine_init`, `sz_regex_contains`
#include <stringzilla/subdocuments.h>  // `sz_subdocuments_engine_t`, `sz_subdocuments_contains`
#include <stringzilla/substrings.h>    // `sz_substrings_engine_t`, `sz_substrings_contains`

#include "ustore/utilities/ram_buffers.hpp" // `arena_allocate`, `arena_allocator`, `arena_rewind`
#include "ustore/utilities/types.hpp"       // `key_after`, `key_before`, `largest_key_k`, `stringzilla_refusal`

#include "engine.hpp"              // `vendored_residency_t`, `residency_tables`, `view_t`
#include "utilities/arguments.hpp" // `a_call_matching_patterns`, `a_call_matching_filter`, `a_call_answering_scores`
#include "utilities/batches.hpp"   // `strings_arg_t`, `validate_scan`
#include "utilities/progress.hpp"  // `progress_t`, `progress_cancelled_k`

namespace unum::ustore {

template <typename>
struct verb_slot;

/** Where a walk or a listing stands once a page came back short of what it wanted, so nothing follows. */
struct exhausted_t {};

/** The indices of a page's entries still in the running, compacted in place by every narrowing step, with the score
 *  of each when the match scores. */
struct candidates_t {
    std::span<std::uint32_t> indices;
    std::span<float> scores;
    std::size_t count = 0;
};

/** The matcher of a match reading no values. */
struct match_everything_t {};

/** The compiled engine a match reads values with, or none, which the scans of each modality fill differently. */
using value_matcher_t =
    std::variant<match_everything_t, sz_regex_engine_t*, sz_substrings_engine_t*, sz_subdocuments_engine_t*>;

/** Marks into @p contained which of @p views @p matcher contains a match in, on the host, its
 *  workspace laid out in @p work, which the page rewinds. An emptied document holds no field, so it
 *  matches no path. */
inline util::status_t contains_values(value_matcher_t const& matcher, std::span<sz_string_view_t> views,
                                      sz_u1x8_t* contained, ustore_arena_t work) noexcept {
    sz_regex_engine_t* const* const regex = std::get_if<sz_regex_engine_t*>(&matcher);
    sz_substrings_engine_t* const* const substrings = std::get_if<sz_substrings_engine_t*>(&matcher);
    sz_subdocuments_engine_t* const* const paths = std::get_if<sz_subdocuments_engine_t*>(&matcher);
    std::size_t longest = 0, emptied = 0;
    for (sz_string_view_t const& view : views) {
        longest = fu::max_of<std::size_t>(longest, view.length);
        emptied += paths && !view.length;
    }
    std::span<sz_string_view_t> read = views;
    if (emptied) {
        std::memset(contained, 0, util::divide_round_up(views.size(), 8));
        if (emptied == views.size()) return {};
        auto [filled, filled_status] = util::arena_allocate<sz_string_view_t>(work, views.size() - emptied);
        if (filled_status.failed()) return filled_status;
        std::copy_if(views.begin(), views.end(), filled.begin(), [](auto const& view) { return view.length != 0; });
        read = filled;
    }
    sz_strings_view_t strings {};
    sz_strings_from_string_views(read.data(), read.size(), &strings);
    sz_workspace_t sizes {};
    sz_status_t status = sz_success_k;
    // Host walks size for one string this long, so the longest sizes them tighter than the total
    if (regex) status = sz_regex_workspace(*regex, strings.count, longest, &sizes, nullptr);
    else if (substrings) status = sz_substrings_workspace(*substrings, strings.count, longest, &sizes, nullptr);
    else if (paths) status = sz_subdocuments_workspace(*paths, strings.count, longest, &sizes, nullptr);
    else return {};
    if (status != sz_success_k)
        return util::stringzilla_refusal(status, util::status_code_t::internal_k, "The matcher sized no workspace");
    auto [workspace, workspace_status] = util::stringzilla_workspace(work, sizes);
    if (workspace_status.failed()) return workspace_status;
    sz_size_t overflow = 0, malformed_index = 0;
    if (regex)
        status = sz_regex_contains(*regex, &strings, contained, &overflow, workspace.data(), workspace.size(), nullptr);
    else if (substrings)
        status = sz_substrings_contains(*substrings, &strings, contained, workspace.data(), workspace.size(), nullptr);
    else
        status = sz_subdocuments_contains(*paths, &strings, contained, &malformed_index, &overflow, workspace.data(),
                                          workspace.size(), nullptr);
    if (status != sz_success_k)
        return util::stringzilla_refusal(
            status, paths ? util::status_code_t::malformed_k : util::status_code_t::invalid_argument_k,
            "The matcher rejected the values");
    if (overflow) return {util::status_code_t::internal_k, "The matcher outgrew the workspace it sized"};
    // Backwards, as a mark only ever moves to a later position
    if (emptied)
        for (std::size_t index = views.size(), position = read.size(); index-- != 0;) {
            bool const filled = views[index].length != 0;
            position -= filled;
            bool const marked = filled && (contained[position / 8] >> (position % 8) & 1u);
            contained[index / 8] = static_cast<sz_u1x8_t>((contained[index / 8] & ~(1u << (index % 8))) |
                                                          (unsigned(marked) << (index % 8)));
        }
    return {};
}

/** What one call or cursor matches at one residency. */
template <vendored_residency_t>
struct compiled_match;

/** A host match: the compiled patterns or filter, and the caller's predicate. */
template <>
struct compiled_match<vendored_residency_t::host_k> {

    /** The compiled regex, substrings or subdocuments engine, if the match reads values. */
    value_matcher_t matcher;

    /** The caller's verdict on listed keys, whose null callback admits every key. */
    ustore_predicate_t predicate {};

    /** The substrings engine scoring what @c matcher selected, or null for a match without weights. */
    sz_substrings_engine_t* scorer = nullptr;

    /** One weight per substring pattern, viewed from the call, read when @c scorer scores. */
    float const* weights = nullptr;

    /** Whether the match reads the values of the keys it narrows. */
    bool reads_values() const noexcept { return !std::holds_alternative<match_everything_t>(matcher); }

    /** Whether the match narrows nothing, so the plain scan serves. */
    bool matches_everything() const noexcept { return !reads_values() && !predicate.callback; }

    /** Whether the match scores the values it keeps. */
    bool scores() const noexcept { return scorer != nullptr; }

    /** Whether the match asks the predicate about the keys it lists. */
    bool asks() const noexcept { return predicate.callback != nullptr; }

    /** Rewinds @p page, which a listing lays every page out in. */
    void rewind_page(ustore_arena_t page) const noexcept { util::arena_rewind(page); }

    /** Pages a listing keeps in flight: one, as the host narrows each before listing the next. */
    std::size_t lanes() const noexcept { return 1; }

    /** Rewinds @p page for the next page, answering it as where that page lays out. */
    util::expected<ustore_arena_t> open_page(std::size_t, ustore_arena_t page) const noexcept {
        util::arena_rewind(page);
        return page;
    }

    /** Nothing is left to finish, as @c select narrows at once. */
    util::status_t finish(std::size_t, candidates_t&) const noexcept { return {}; }

    /** Nothing is in flight, as @c select narrows at once. */
    void drain() const noexcept {}

    /** Keeps among @p candidates of the page listing @p keys those the predicate admits, when its cost places it at
     *  @p phase, gathering the asked keys and their admissions into @p work. */
    util::status_t ask(ustore_predicate_cost_t phase, std::span<ustore_key_t const> keys, candidates_t& candidates,
                       ustore_arena_t work) const noexcept {
        if (!predicate.callback || predicate.cost != phase || !candidates.count) return {};
        auto [asked, asked_status] = util::arena_allocate<ustore_key_t>(work, candidates.count);
        if (asked_status.failed()) return asked_status;
        auto [admissions, admissions_status] = util::arena_allocate<ustore_admission_t>(work, candidates.count);
        if (admissions_status.failed()) return admissions_status;
        for (std::size_t index = 0; index != candidates.count; ++index) {
            asked[index] = keys[candidates.indices[index]];
            admissions[index] = ustore_reject_k;
        }
        predicate.callback(asked.data(), admissions.data(), candidates.count, predicate.state);
        std::size_t kept = 0;
        for (std::size_t index = 0; index != candidates.count; ++index) {
            if (admissions[index] != ustore_admit_k) continue;
            if (!candidates.scores.empty()) candidates.scores[kept] = candidates.scores[index];
            candidates.indices[kept++] = candidates.indices[index];
        }
        candidates.count = kept;
        return {};
    }

    /** Keeps among @p candidates those whose @p values, one per candidate in their order, the
     *  engine contains a match in, laying out their views and the bitmap of matches in @p work. */
    util::status_t select(strings_arg_t const& values, candidates_t& candidates, ustore_arena_t work,
                          std::size_t) const noexcept {
        if (!reads_values() || !candidates.count) return {};
        auto [views, views_status] = util::arena_allocate<sz_string_view_t>(work, candidates.count);
        if (views_status.failed()) return views_status;
        for (std::size_t index = 0; index != candidates.count; ++index) {
            ustore_bytes_view_t const value = values[index];
            views[index].start = reinterpret_cast<sz_cptr_t>(value.data);
            views[index].length = static_cast<sz_size_t>(value.length);
        }
        auto [contained, contained_status] = util::arena_allocate<sz_u1x8_t>(
            work, util::divide_round_up(candidates.count, 8));
        if (contained_status.failed()) return contained_status;
        if (util::status_t const status = contains_values(matcher, views, contained.data(), work); status.failed())
            return status;
        return narrow(views, contained.data(), candidates, work);
    }

    /** Keeps among @p candidates those @p contained marks, compacting the @p views of their values
     *  beside them, and scores the kept where @p candidates have room for scores, its workspace
     *  laid out in @p work, which the page rewinds. */
    util::status_t narrow(std::span<sz_string_view_t> views, sz_u1x8_t const* contained, candidates_t& candidates,
                          ustore_arena_t work) const noexcept {
        std::size_t kept = 0, kept_bytes = 0;
        for (std::size_t index = 0; index != candidates.count; ++index) {
            if (!((contained[index / 8] >> (index % 8)) & 1u)) continue;
            candidates.indices[kept] = candidates.indices[index];
            views[kept] = views[index];
            kept_bytes += views[kept].length;
            ++kept;
        }
        candidates.count = kept;
        if (candidates.scores.empty() || !kept) return {};
        sz_workspace_t sizes {};
        if (sz_status_t const sized = sz_substrings_workspace(scorer, kept, kept_bytes, &sizes, nullptr);
            sized != sz_success_k)
            return util::stringzilla_refusal(sized, util::status_code_t::internal_k, "The scorer sized no workspace");
        auto [workspace, workspace_status] = util::stringzilla_workspace(work, sizes);
        if (workspace_status.failed()) return workspace_status;
        // Scores ignore lengths, so a value scores the same whatever page or call lists it
        sz_strings_view_t scored {};
        sz_strings_from_string_views(views.data(), kept, &scored);
        sz_substrings_bm25_t const parameters {.term_frequency_saturation = 1.2f,
                                               .length_normalization = 0.0f,
                                               .average_document_length = 0.0f};
        sz_status_t const scoring = sz_substrings_bm25_scores(scorer, &scored, nullptr, &parameters, weights,
                                                              candidates.scores.data(), sizeof(sz_f32_t),
                                                              workspace.data(), workspace.size(), nullptr);
        if (scoring != sz_success_k)
            return util::stringzilla_refusal(scoring, util::status_code_t::invalid_argument_k,
                                             "The scorer rejected the values");
        return {};
    }
};

/** A device match: the engine compiled for the executor's device, and the host half asking the predicate and scoring
 *  what the device kept, as the listing runs on the host either way. */
template <vendored_residency_t residency_>
    requires(residency_ != vendored_residency_t::host_k)
struct compiled_match<residency_> {

    /** The compiled engine on the executor's device, if the match reads values. */
    value_matcher_t matcher;

    /** The caller's predicate and the BM25 scorer, whose own matcher reads no values. */
    compiled_match<vendored_residency_t::host_k> host;

    /** @c matcher rebased onto its tables' copy in the executor's unified chunks, which the kernels
     *  take by value, or nothing for an engine no kernel walks, which the host matches. */
    std::variant<match_everything_t, sz_regex_engine_t, sz_substrings_engine_t, sz_subdocuments_engine_t> on_device;

    /** The column images a regex group or chunk primes from, in the executor's unified chunks, or
     *  null. */
    std::uint32_t const* images = nullptr;

    /** Whether the match reads the values of the keys it narrows. */
    bool reads_values() const noexcept { return !std::holds_alternative<match_everything_t>(matcher); }

    /** Whether the match narrows nothing, so the plain scan serves. */
    bool matches_everything() const noexcept { return !reads_values() && host.matches_everything(); }
};

/** Whether @p arguments_type_ is a scan or cursor init holding a match. */
template <typename arguments_type_>
concept a_call_with_match = requires(arguments_type_ const& arguments) { arguments.predicate; };

/** Whether the patterns of a call match everything. */
inline bool matches_everything(ustore_patterns_t const& patterns) noexcept {
    return !patterns.count && !patterns.patterns.data.u32_tape.offsets && !patterns.weights;
}

/** Whether the patterns or the filter of @p arguments read the values of the keys they narrow. */
template <typename arguments_type_>
bool reads_values(arguments_type_ const& arguments) noexcept {
    if constexpr (a_call_matching_patterns<arguments_type_>) return !matches_everything(arguments.patterns);
    else if constexpr (a_call_matching_filter<arguments_type_>) return arguments.filter.length != 0;
    else return false;
}

/** The strings @p view holds, @p count of them, as StringZilla reads them, viewing @p view's own memory. */
inline sz_strings_view_t stringzilla_strings(ustore_strings_view_t const& view, std::size_t count, ustore_arena_t work,
                                             util::status_t& status) noexcept {
    sz_strings_view_t strings {};
    strings.count = count;
    if (view.layout == ustore_strings_layout_u32_tape_k) {
        strings.layout = sz_strings_u32_tape_k;
        strings.data.u32_tape.data = reinterpret_cast<sz_cptr_t>(view.data.u32_tape.data);
        strings.data.u32_tape.offsets = view.data.u32_tape.offsets;
        return strings;
    }
    if (view.layout == ustore_strings_layout_u64_tape_k) {
        strings.layout = sz_strings_u64_tape_k;
        strings.data.u64_tape.data = reinterpret_cast<sz_cptr_t>(view.data.u64_tape.data);
        strings.data.u64_tape.offsets = view.data.u64_tape.offsets;
        return strings;
    }
    auto [views, views_status] = util::arena_allocate<sz_string_view_t>(work, count);
    status = views_status;
    if (views_status.failed()) return strings;
    std::array<ustore_size_t, 64> indices;
    std::array<ustore_bytes_view_t, 64> gathered;
    for (std::size_t first = 0; first < count; first += indices.size()) {
        std::size_t const block = fu::min_of(indices.size(), count - first);
        for (std::size_t index = 0; index != block; ++index) indices[index] = first + index;
        view.data.accessor.get(view.data.accessor.handle, indices.data(), block, gathered.data());
        for (std::size_t index = 0; index != block; ++index) {
            views[first + index].start = reinterpret_cast<sz_cptr_t>(gathered[index].data);
            views[first + index].length = static_cast<sz_size_t>(gathered[index].length);
        }
    }
    sz_strings_from_string_views(views.data(), count, &strings);
    return strings;
}

/** Compiles the @p asked patterns, which the scans of blobs and strings take, into @p matcher:
 *  an engine for the kernels @p capabilities allow, whose handle is laid out in @p into and whose
 *  state @p engine_memory holds. */
inline util::status_t compile_patterns(ustore_patterns_t const& asked, ustore_arena_t into,
                                       sz_capability_t capabilities, sz_allocator_t engine_memory,
                                       value_matcher_t& matcher) noexcept {
    matcher = match_everything_t {};
    if (util::past_last_enumerator(asked.patterns.layout, ustore_strings_layout_accessor_k))
        return {util::status_code_t::invalid_argument_k, "The strings come in an unknown layout"};
    if (util::past_last_enumerator(asked.kind, ustore_pattern_kind_substrings_k))
        return {util::status_code_t::invalid_argument_k, "Unknown pattern kind"};
    if (util::past_last_enumerator(asked.sensitivity, ustore_case_sensitivity_uncased_k))
        return {util::status_code_t::invalid_argument_k, "Unknown case sensitivity"};
    if (matches_everything(asked)) return {};
    if (asked.weights && asked.kind == ustore_pattern_kind_regex_k)
        return {util::status_code_t::invalid_argument_k, "Weights score substrings, never regexes"};
    if (!asked.count) return {util::status_code_t::invalid_argument_k, "Patterns need their count"};
    util::status_t gathered;
    sz_strings_view_t const strings = stringzilla_strings(asked.patterns, asked.count, into, gathered);
    if (gathered.failed()) return gathered;
    sz_case_sensitivity_t const sensitivity = asked.sensitivity == ustore_case_sensitivity_uncased_k ? sz_uncased_k
                                                                                                     : sz_cased_k;
    if (asked.kind == ustore_pattern_kind_regex_k) {
        auto [compiled, compiled_status] = util::arena_allocate<sz_regex_engine_t>(into, 1);
        if (compiled_status.failed()) return compiled_status;
        sz_size_t malformed_index = 0;
        sz_status_t const status = sz_regex_engine_init(compiled.data(), &strings, sensitivity, 0, &malformed_index,
                                                        &engine_memory, capabilities, nullptr);
        if (status != sz_success_k)
            return util::stringzilla_refusal(status, util::status_code_t::invalid_argument_k,
                                             "The regex engine rejected the pattern");
        matcher = compiled.data();
        return {};
    }
    auto [compiled, compiled_status] = util::arena_allocate<sz_substrings_engine_t>(into, 1);
    if (compiled_status.failed()) return compiled_status;
    sz_status_t const status = sz_substrings_engine_init(
        compiled.data(), &strings, sensitivity, sz_substrings_leftmost_longest_k,
        STRINGZILLA_SUBSTRINGS_HOT_STATES_AUTO, 0, 0, &engine_memory, capabilities, nullptr);
    if (status != sz_success_k)
        return util::stringzilla_refusal(status, util::status_code_t::invalid_argument_k,
                                         "The matcher rejected the patterns");
    matcher = compiled.data();
    return {};
}

/** Compiles @p filter, a JSONPath or root filter of documents or an XPath of pages as @p format names, into
 *  @p matcher, as @c compile_patterns compiles patterns. */
inline util::status_t compile_filter(ustore_bytes_view_t filter, sz_subdocuments_format_t format, ustore_arena_t into,
                                     sz_capability_t capabilities, sz_allocator_t engine_memory,
                                     value_matcher_t& matcher) noexcept {
    matcher = match_everything_t {};
    if (!filter.length) return {};
    if (!filter.data) return {util::status_code_t::invalid_argument_k, "A filter of some length needs its bytes"};
    sz_string_view_t path;
    path.start = reinterpret_cast<sz_cptr_t>(filter.data);
    path.length = static_cast<sz_size_t>(filter.length);
    sz_strings_view_t paths {};
    sz_strings_from_string_views(&path, 1, &paths);
    auto [compiled, compiled_status] = util::arena_allocate<sz_subdocuments_engine_t>(into, 1);
    if (compiled_status.failed()) return compiled_status;
    sz_size_t malformed_index = 0;
    sz_status_t const status = sz_subdocuments_engine_init(compiled.data(), &paths, format,
                                                           sz_subdocuments_options_none_k, &malformed_index,
                                                           &engine_memory, capabilities, nullptr);
    if (status != sz_success_k)
        return util::stringzilla_refusal(status, util::status_code_t::invalid_argument_k,
                                         "The matcher rejected the filter");
    matcher = compiled.data();
    return {};
}

/** Compiles the patterns or the filter of @p arguments into @p matcher, as @c compile_patterns does. */
template <typename arguments_type_>
util::status_t compile_values(arguments_type_ const& arguments, ustore_arena_t into, sz_capability_t capabilities,
                              sz_allocator_t engine_memory, value_matcher_t& matcher) noexcept {
    if constexpr (a_call_matching_patterns<arguments_type_>)
        return compile_patterns(arguments.patterns, into, capabilities, engine_memory, matcher);
    else if constexpr (std::is_same_v<arguments_type_, ustore_docs_scan_t> ||
                       std::is_same_v<arguments_type_, ustore_docs_cursor_init_t>)
        return compile_filter(arguments.filter, sz_subdocuments_json_k, into, capabilities, engine_memory, matcher);
    else if constexpr (a_call_matching_filter<arguments_type_>)
        return compile_filter(arguments.filter, sz_subdocuments_xml_k, into, capabilities, engine_memory, matcher);
    else return {};
}

/** Compiles what @p arguments match on the host, laying the engine handles and their state out in @p into, which must
 *  outlive the match, for the kernels @p capabilities allow. */
template <typename arguments_type_>
util::expected<compiled_match<vendored_residency_t::host_k>> compile_match(arguments_type_ const& arguments,
                                                                           ustore_arena_t into,
                                                                           sz_capability_t capabilities) noexcept {
    compiled_match<vendored_residency_t::host_k> match;
    if (util::status_t const status = compile_values(arguments, into, capabilities, util::stringzilla_allocator(into),
                                                     match.matcher);
        status.failed())
        return status;
    if constexpr (a_call_matching_patterns<arguments_type_>)
        if (arguments.patterns.weights)
            match.scorer = std::get<sz_substrings_engine_t*>(match.matcher), match.weights = arguments.patterns.weights;
    if (util::past_last_enumerator(arguments.predicate.cost, ustore_predicate_cost_expensive_k))
        return util::status_t {util::status_code_t::invalid_argument_k, "Unknown predicate cost"};
    match.predicate = arguments.predicate;
    return match;
}

#pragma region Plans

/**
 *  @brief Long work split into disjoint steps per phase: @c steps counts the current phase's steps,
 *      zero once the plan is done, @c run serves one of them without allocating, and @c advance is
 *      the barrier into the next phase.
 *
 *  Progress counts steps, and cancellation is checked between them.
 */
template <typename plan_type_>
concept a_plan = requires(plan_type_& plan, typename plan_type_::step_t step, view_t const& view) {
    { plan.steps() } -> std::convertible_to<std::size_t>;
    { plan.run(step, view) } -> std::same_as<util::status_t>;
    plan.advance();
};

/** Runs every phase of @p plan on the thread @p view names, step after step, reporting one unit of
 *  @p progress per step and unwinding with @c progress_cancelled_k once it answers false. */
template <a_plan plan_type_>
util::status_t run_steps(plan_type_& plan, view_t const& view, util::progress_t& progress) noexcept {
    for (std::size_t steps = plan.steps(); steps != 0; plan.advance(), steps = plan.steps())
        for (std::size_t step = 0; step != steps; ++step) {
            if (util::status_t const status = plan.run(static_cast<typename plan_type_::step_t>(step), view);
                status.failed())
                return status;
            if (!progress.advance(1)) return util::progress_cancelled_k;
        }
    return {};
}

#pragma endregion Plans

#pragma region Keyed Listings

/** The scores of the keys or strings a listing kept, grown in scratch beside them. */
using scores_sink_t = st::vector<float, util::arena_allocator<float>>;

/** The keys a keyed listing kept, grown in scratch until they reach the call's arena. */
using keyed_survivors_t = st::vector<ustore_key_t, util::arena_allocator<ustore_key_t>>;

/** Reads into @p values the values of the @p listed keys of @p collection that @p picked names,
 *  through the host verbs of @p engine, as the scan of @p scan_type_ matches them: blobs as
 *  stored, documents whole and pages rendered as XML. */
template <typename scan_type_>
util::status_t read_page_values(residency_tables<vendored_residency_t::host_k> const& engine,
                                ustore_database_t database, ustore_collection_id_t const& collection,
                                std::span<ustore_key_t const> listed, std::span<std::uint32_t const> picked,
                                ustore_arena_t page, view_t const& view, strings_arg_t& values) noexcept {
    values = {};
    auto [keys, keys_status] = util::arena_allocate<ustore_key_t>(page, picked.size());
    if (keys_status.failed()) return keys_status;
    for (std::size_t index = 0; index != picked.size(); ++index) keys[index] = listed[picked[index]];
    if constexpr (std::is_same_v<scan_type_, ustore_blobs_scan_t>) {
        ustore_blobs_read_t const read {.database = database,
                                        .count = keys.size(),
                                        .collections = {&collection, 0},
                                        .keys = {keys.data(), sizeof(ustore_key_t)},
                                        .values = &values.view,
                                        .arena = page};
        return engine.blobs->read(read, view);
    }
    else if constexpr (std::is_same_v<scan_type_, ustore_docs_scan_t>) {
        if (!engine.docs->read) return {util::status_code_t::unsupported_k, "The engine does not read documents"};
        ustore_docs_read_t const read {.database = database,
                                       .count = keys.size(),
                                       .collections = {&collection, 0},
                                       .keys = {keys.data(), sizeof(ustore_key_t)},
                                       .values = &values.view,
                                       .arena = page};
        return engine.docs->read(read, strings_arg_t {}, view);
    }
    else if constexpr (std::is_same_v<scan_type_, ustore_pages_scan_t>) {
        if (!engine.pages->read) return {util::status_code_t::unsupported_k, "The engine does not render pages"};
        ustore_pages_read_t const read {.database = database,
                                        .count = keys.size(),
                                        .collections = {&collection, 0},
                                        .keys = {keys.data(), sizeof(ustore_key_t)},
                                        .values = &values.view,
                                        .arena = page,
                                        .outputs_encoding = ustore_page_encoding_xml_k};
        return engine.pages->read(read, view);
    }
    else return {util::status_code_t::invalid_argument_k, "The modality matches no values"};
}

/** One page a keyed listing listed into one lane of its match and awaits there: its keys, the
 *  candidates still in the running, where it lays out, and where the page after it starts. */
struct listed_keys_t {
    std::span<ustore_key_t const> keys;
    candidates_t candidates;
    ustore_arena_t work = nullptr;
    std::variant<ustore_key_t, exhausted_t> next;
};

/**
 *  @brief Appends to @p survivors up to @p wanted keys of @p collection from @p start on in
 *      @p direction, stopping before @p end where given, that @p match keeps, listing pages through
 *      the host scan verb of @p scan_type_ in @p page, or in the lanes of @p match.
 *
 *  Page i lists into lane i modulo the lanes of @p match and is finished, narrowed, asked and
 *  taken, when that lane comes round again, so a device matches one page while the host lists the
 *  next; one lane, as a host match has, finishes every page before listing the next. Pages finish
 *  in listing order, and those listed past the one filling @p wanted are dropped unread. The pages
 *  are ordered, whatever the scan's mode, as each resumes past the last key of the one before.
 *  Answers the key the next listing resumes at, or nothing once the range ends.
 */
template <typename scan_type_, typename match_type_>
util::status_t list_matched_keys(residency_tables<vendored_residency_t::host_k> const& engine,
                                 ustore_database_t database, ustore_collection_id_t const& collection,
                                 ustore_key_t start, ustore_key_t const* end, ustore_scan_direction_t direction,
                                 std::size_t wanted, match_type_ const& match, ustore_arena_t page, view_t const& view,
                                 keyed_survivors_t& survivors, std::variant<ustore_key_t, exhausted_t>& resume,
                                 scores_sink_t* scores = nullptr) noexcept {
    auto const* const verbs = engine.*verb_slot<scan_type_>::template table<vendored_residency_t::host_k>;
    auto const scan_verb = verbs->*verb_slot<scan_type_>::template verb<vendored_residency_t::host_k>;
    bool const descending = direction == ustore_scan_direction_descending_k;
    std::size_t const first = survivors.size();
    std::size_t const lanes = match.lanes();
    std::array<listed_keys_t, util::gpu_devices_capacity_k> pages;
    std::size_t listed_count = 0, finished_count = 0;
    std::variant<ustore_key_t, exhausted_t> next = start;
    resume = start;

    // Lists the next page into its lane, asks the cheap predicate and queues the values' match
    auto const list = [&](listed_keys_t& listing, std::size_t lane) noexcept -> util::status_t {
        auto const [work, work_status] = match.open_page(lane, page);
        if (work_status.failed()) return work_status;
        view_t page_view = view;
        page_view.scratch = work;
        ustore_key_t const from = std::get<ustore_key_t>(next);
        ustore_length_t const* offsets = nullptr;
        ustore_key_t const* listed = nullptr;
        scan_type_ const scan {.database = database,
                               .count = 1,
                               .collections = {&collection, 0},
                               .start_keys = {&from, 0},
                               .end_keys = {end, 0},
                               .direction = direction,
                               .offsets = &offsets,
                               .keys = &listed,
                               .arena = work,
                               .wanted = wanted};
        util::status_t scanned;
        if constexpr (std::is_same_v<scan_type_, ustore_docs_scan_t>) scanned = scan_verb(scan, nullptr, page_view);
        else scanned = scan_verb(scan, page_view);
        if (scanned.failed()) return scanned;
        std::size_t const keys_count = offsets ? offsets[1] : 0;
        std::span<ustore_key_t const> const keys {listed, keys_count};

        auto [indices, indices_status] = util::arena_allocate<std::uint32_t>(work, keys_count);
        if (indices_status.failed()) return indices_status;
        candidates_t candidates {indices, {}, keys_count};
        if (scores && match.scores()) {
            auto [scored, scored_status] = util::arena_allocate<float>(work, keys_count);
            if (scored_status.failed()) return scored_status;
            candidates.scores = scored;
        }
        for (std::size_t index = 0; index != keys_count; ++index) indices[index] = static_cast<std::uint32_t>(index);
        if (util::status_t const status = match.ask(ustore_predicate_cost_cheap_k, keys, candidates, work);
            status.failed())
            return status;
        if (match.reads_values() && candidates.count) {
            std::span<std::uint32_t const> const picked {indices.data(), candidates.count};
            strings_arg_t candidate_values;
            if (util::status_t const gathered = read_page_values<scan_type_>(engine, database, collection, keys, picked,
                                                                             work, page_view, candidate_values);
                gathered.failed())
                return gathered;
            if (util::status_t const status = match.select(candidate_values, candidates, work, lane); status.failed())
                return status;
        }
        // A page short of what it wanted reached the range's end, as did one ending at the last key
        ustore_key_t const& edge = descending ? util::smallest_key_k : util::largest_key_k;
        ustore_key_t const* const last = keys_count ? listed + keys_count - 1 : nullptr;
        if (keys_count < wanted || (last && *last == edge)) next = exhausted_t {};
        else next = descending ? util::key_before(*last) : util::key_after(*last);
        listing = {keys, candidates, work, next};
        return {};
    };

    // Narrows the oldest page on the host once the device of its lane matched it, then takes the
    // survivors it keeps
    auto const finish = [&](listed_keys_t& listing, std::size_t lane) noexcept -> util::status_t {
        candidates_t& candidates = listing.candidates;
        if (util::status_t const status = match.finish(lane, candidates); status.failed()) return status;
        if (util::status_t const status = match.ask(ustore_predicate_cost_expensive_k, listing.keys, candidates,
                                                    listing.work);
            status.failed())
            return status;
        std::size_t const room = wanted - (survivors.size() - first);
        std::size_t const taken = candidates.count < room ? candidates.count : room;
        for (std::size_t index = 0; index != taken; ++index) {
            if (util::status_t const status = util::growth_status(
                    survivors.push_back(ustore_key_t {listing.keys[candidates.indices[index]]}));
                status.failed())
                return status;
            if (!candidates.scores.empty())
                if (util::status_t const status = util::growth_status(
                        scores->push_back(float {candidates.scores[index]}));
                    status.failed())
                    return status;
        }
        // A page cut short by the room left resumes past the last key it handed out, not the page
        if (taken < candidates.count) {
            ustore_key_t const& consumed = listing.keys[candidates.indices[taken - 1]];
            resume = descending ? util::key_before(consumed) : util::key_after(consumed);
        }
        else resume = listing.next;
        return {};
    };

    util::status_t status;
    while (status.succeeded() && survivors.size() - first < wanted) {
        bool const listing_ended = std::holds_alternative<exhausted_t>(next);
        if (listing_ended && listed_count == finished_count) break;
        if (listing_ended || listed_count - finished_count == lanes) {
            std::size_t const lane = finished_count++ % lanes;
            status = finish(pages[lane], lane);
            if (std::holds_alternative<exhausted_t>(resume)) break;
            continue;
        }
        std::size_t const lane = listed_count++ % lanes;
        status = list(pages[lane], lane);
    }
    match.drain();
    return status;
}

/** A filtered scan of keys as a plan of one phase, one step per task, each listing its task's survivors after those of
 *  the tasks before it. */
template <typename scan_type_, typename match_type_>
struct keyed_scan_plan {
    using step_t = std::size_t;

    residency_tables<vendored_residency_t::host_k> const& engine;
    match_type_ const& match;
    scan_type_ const& arguments;
    std::span<ustore_length_t> offsets;
    keyed_survivors_t& survivors;
    scores_sink_t* scores = nullptr;
    std::size_t phases_left = 1;

    std::size_t steps() const noexcept { return phases_left ? arguments.count : 0; }
    void advance() noexcept { phases_left = 0; }

    util::status_t run(step_t task, view_t const& view) noexcept {
        offsets[task] = static_cast<ustore_length_t>(survivors.size());
        auto const signed_task = static_cast<std::ptrdiff_t>(task);
        util::strided_iterator<ustore_key_t const> const start_keys = util::strided(arguments.start_keys);
        util::strided_iterator<ustore_key_t const> const end_keys = util::strided(arguments.end_keys);
        util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
        bool const descending = arguments.direction == ustore_scan_direction_descending_k;
        ustore_key_t const start = start_keys   ? start_keys[signed_task]
                                   : descending ? util::largest_key_k
                                                : util::smallest_key_k;
        ustore_key_t const* const end = end_keys ? &end_keys[signed_task] : nullptr;
        std::variant<ustore_key_t, exhausted_t> resume;
        return list_matched_keys<scan_type_>(engine, arguments.database, collections[signed_task], start, end,
                                             arguments.direction, arguments.wanted, match, arguments.arena, view,
                                             survivors, resume, scores);
    }
};

/** Serves the scan @p arguments with @p match through the host verbs of @p engine as a plan of one step per task, the
 *  call's arena holding one page at a time until the survivors are copied into it. */
template <typename scan_type_, typename match_type_>
util::status_t scan_matched(residency_tables<vendored_residency_t::host_k> const& engine, match_type_ const& match,
                            scan_type_ const& arguments, view_t const& view) noexcept {
    if (util::status_t const status = util::validate_scan(arguments); status.failed() || !arguments.count)
        return status;
    auto [offsets, offsets_status] = util::arena_allocate<ustore_length_t>(view.scratch, arguments.count + 1);
    if (offsets_status.failed()) return offsets_status;
    keyed_survivors_t survivors {util::arena_allocator<ustore_key_t> {view.scratch}};
    scores_sink_t scores {util::arena_allocator<float> {view.scratch}};
    bool const scored = [&]() noexcept {
        if constexpr (a_call_answering_scores<scan_type_>) return arguments.scores && match.scores();
        else return false;
    }();
    util::progress_t progress {arguments.progress, arguments.count};
    scores_sink_t* const kept_scores = scored ? &scores : nullptr;
    keyed_scan_plan<scan_type_, match_type_> plan {engine, match, arguments, offsets, survivors, kept_scores};
    if (util::status_t const status = run_steps(plan, view, progress); status.failed()) return status;
    offsets[arguments.count] = static_cast<ustore_length_t>(survivors.size());

    match.rewind_page(arguments.arena);
    auto [copied_offsets, copied_offsets_status] = util::arena_copy<ustore_length_t>(arguments.arena, offsets);
    if (copied_offsets_status.failed()) return copied_offsets_status;
    auto [keys, keys_status] = util::arena_copy<ustore_key_t>(arguments.arena, survivors);
    if (keys_status.failed()) return keys_status;
    if constexpr (a_call_answering_scores<scan_type_>)
        if (scored) {
            auto [copied_scores, scores_status] = util::arena_copy<float>(arguments.arena, scores);
            if (scores_status.failed()) return scores_status;
            *arguments.scores = copied_scores.data();
        }
    *arguments.offsets = copied_offsets.data();
    *arguments.keys = keys.data();
    return {};
}

#pragma endregion Keyed Listings

#pragma region Strings Listings

/** Whether a strings listing hands out its starting string, or skips it as descending ones do. */
enum class start_bound_t : std::uint8_t {
    inclusive_k,
    exclusive_k,
};

/** Where a listing of strings resumes: ascending at the last string followed by a zero byte, the
 *  smallest string after it, and descending at the last string itself, past which it starts. */
constexpr start_bound_t resume_bound_of(ustore_scan_direction_t direction) noexcept {
    return direction == ustore_scan_direction_descending_k ? start_bound_t::exclusive_k : start_bound_t::inclusive_k;
}

/** One page a strings listing listed into one lane of its match and awaits there: its strings,
 *  their keys, the candidates still in the running, where it lays out, and where the page that
 *  follows it starts. */
struct listed_strings_t {
    strings_arg_t strings;
    std::size_t strings_count = 0;
    std::span<ustore_key_t const> keys;
    candidates_t candidates;
    ustore_arena_t work = nullptr;
    std::variant<ustore_bytes_view_t, exhausted_t> next;
};

/**
 *  @brief Appends to @p survivors up to @p wanted strings of @p collection under @p prefix
 *      from @p start on in @p direction, stopping before @p end where it is not empty, that
 *      @p match keeps, listing pages through the host strings scan of @p engine in @p page, or in
 *      the lanes of @p match, as @c list_matched_keys deals them.
 *
 *  The predicate sees the keys the strings map onto, which a read of every page's strings finds.
 *  Answers the string the next listing resumes at in @p resume, kept in @p resume_bytes, or nothing
 *  once the range ends; the next listing starts there as @c resume_bound_of says.
 */
template <typename match_type_, typename survivors_type_, typename resume_bytes_type_>
util::status_t list_matched_strings(residency_tables<vendored_residency_t::host_k> const& engine,
                                    ustore_database_t database, ustore_collection_id_t const& collection,
                                    ustore_bytes_view_t prefix, ustore_bytes_view_t start, start_bound_t start_bound,
                                    ustore_bytes_view_t end, ustore_scan_direction_t direction, std::size_t wanted,
                                    match_type_ const& match, ustore_arena_t page, view_t const& view,
                                    survivors_type_& survivors, resume_bytes_type_& resume_bytes,
                                    std::variant<ustore_bytes_view_t, exhausted_t>& resume,
                                    scores_sink_t* scores = nullptr) noexcept {
    strings_verbs<vendored_residency_t::host_k> const& verbs = *engine.strings;
    std::size_t const first = survivors.size();
    std::size_t const lanes = match.lanes();
    std::array<listed_strings_t, util::gpu_devices_capacity_k> pages;
    std::size_t listed_count = 0, finished_count = 0;
    std::variant<ustore_bytes_view_t, exhausted_t> next = start;
    resume = start;

    // Copies @p last, a string of a page, into the resume bytes as the start past it, which
    // outlives every lane the page sits in
    auto const resume_past = [&](ustore_bytes_view_t last) noexcept -> util::expected<ustore_bytes_view_t> {
        start_bound_t const bound = resume_bound_of(direction);
        std::size_t const resume_length = last.length + (bound == start_bound_t::inclusive_k);
        if (util::status_t const status = util::growth_status(resume_bytes.resize(resume_length)); status.failed())
            return status;
        if (last.length) std::memmove(resume_bytes.data(), last.data, last.length);
        if (bound == start_bound_t::inclusive_k) resume_bytes[last.length] = util::byte_t {0};
        return ustore_bytes_view_t {reinterpret_cast<ustore_byte_t const*>(resume_bytes.data()), resume_length};
    };

    // Lists the next page into its lane, reads its keys, asks the cheap predicate and queues the
    // match of its values
    auto const list = [&](listed_strings_t& listing, std::size_t lane) noexcept -> util::status_t {
        auto const [work, work_status] = match.open_page(lane, page);
        if (work_status.failed()) return work_status;
        view_t page_view = view;
        page_view.scratch = work;
        ustore_bytes_view_t const from = std::get<ustore_bytes_view_t>(next);
        ustore_length_t const* offsets = nullptr;
        ustore_strings_view_t listed_view {};
        // Saturated, as a caller asking for everything passes the largest count there is
        std::size_t const page_wanted = fu::max_of(wanted, wanted + (start_bound == start_bound_t::exclusive_k));
        ustore_strings_scan_t const scan {.database = database,
                                          .count = 1,
                                          .collections = {&collection, 0},
                                          .direction = direction,
                                          .offsets = &offsets,
                                          .strings = &listed_view,
                                          .arena = work,
                                          .wanted = page_wanted};
        if (util::status_t const status = verbs.scan(scan, strings_arg_t::from_views(&prefix),
                                                     strings_arg_t::from_views(&from), strings_arg_t::from_views(&end),
                                                     page_view);
            status.failed())
            return status;
        std::size_t const strings_count = offsets ? offsets[1] : 0;
        strings_arg_t const listed {listed_view};
        std::size_t const skipped = start_bound == start_bound_t::exclusive_k && strings_count &&
                                    util::chars_of(listed[0]) == util::chars_of(from);

        ustore_key_t const* keys = nullptr;
        if (match.asks() && strings_count) {
            ustore_strings_read_t const read {.database = database,
                                              .count = strings_count,
                                              .collections = {&collection, 0},
                                              .values = &keys,
                                              .arena = work};
            if (util::status_t const status = verbs.read(read, listed, page_view); status.failed()) return status;
        }
        std::span<ustore_key_t const> const listed_keys {keys, keys ? strings_count : 0};

        auto [indices, indices_status] = util::arena_allocate<std::uint32_t>(work, strings_count - skipped);
        if (indices_status.failed()) return indices_status;
        candidates_t candidates {indices, {}, strings_count - skipped};
        if (scores && match.scores()) {
            auto [scored, scored_status] = util::arena_allocate<float>(work, strings_count - skipped);
            if (scored_status.failed()) return scored_status;
            candidates.scores = scored;
        }
        for (std::size_t index = skipped; index != strings_count; ++index)
            indices[index - skipped] = static_cast<std::uint32_t>(index);
        if (util::status_t const status = match.ask(ustore_predicate_cost_cheap_k, listed_keys, candidates, work);
            status.failed())
            return status;
        if (match.reads_values() && candidates.count) {
            auto [views, views_status] = util::arena_allocate<ustore_bytes_view_t>(work, candidates.count);
            if (views_status.failed()) return views_status;
            for (std::size_t index = 0; index != candidates.count; ++index) views[index] = listed[indices[index]];
            if (util::status_t const status = match.select(strings_arg_t::from_views(views.data()), candidates, work,
                                                           lane);
                status.failed())
                return status;
        }
        // Nothing sorts below the empty string, and an empty start would begin at the top again
        bool const at_the_bottom = direction == ustore_scan_direction_descending_k && strings_count &&
                                   !listed[strings_count - 1].length;
        // The page after this one starts past its last string, which its lane keeps until it is
        // reopened, so the start is copied out first
        if (strings_count < page_wanted || strings_count == skipped || at_the_bottom) next = exhausted_t {};
        else {
            auto [past, past_status] = resume_past(listed[strings_count - 1]);
            if (past_status.failed()) return past_status;
            next = past;
            start_bound = resume_bound_of(direction);
        }
        listing = {listed, strings_count, listed_keys, candidates, work, next};
        return {};
    };

    // Narrows the oldest page on the host once the device of its lane matched it, then takes the
    // survivors it keeps
    auto const finish = [&](listed_strings_t& listing, std::size_t lane) noexcept -> util::status_t {
        candidates_t& candidates = listing.candidates;
        if (util::status_t const status = match.finish(lane, candidates); status.failed()) return status;
        if (util::status_t const status = match.ask(ustore_predicate_cost_expensive_k, listing.keys, candidates,
                                                    listing.work);
            status.failed())
            return status;
        std::size_t const room = wanted - (survivors.size() - first);
        std::size_t const taken = candidates.count < room ? candidates.count : room;
        for (std::size_t index = 0; index != taken; ++index) {
            if (util::status_t const status = survivors.push_back(listing.strings[candidates.indices[index]]);
                status.failed())
                return status;
            if (!candidates.scores.empty())
                if (util::status_t const status = util::growth_status(
                        scores->push_back(float {candidates.scores[index]}));
                    status.failed())
                    return status;
        }
        // A range ending with this page is exhausted only once all the page kept is handed out
        if (taken == candidates.count && std::holds_alternative<exhausted_t>(listing.next)) {
            resume = exhausted_t {};
            return {};
        }
        // The listing ends here once full, so the resume bytes, which only started later pages,
        // take this page's last string, still in its lane
        if (survivors.size() - first < wanted) return {};
        ustore_bytes_view_t const last = taken < candidates.count ? listing.strings[candidates.indices[taken - 1]]
                                                                  : listing.strings[listing.strings_count - 1];
        auto [past, past_status] = resume_past(last);
        if (past_status.failed()) return past_status;
        resume = past;
        return {};
    };

    util::status_t status;
    while (status.succeeded() && survivors.size() - first < wanted) {
        bool const listing_ended = std::holds_alternative<exhausted_t>(next);
        if (listing_ended && listed_count == finished_count) break;
        if (listing_ended || listed_count - finished_count == lanes) {
            std::size_t const lane = finished_count++ % lanes;
            status = finish(pages[lane], lane);
            if (std::holds_alternative<exhausted_t>(resume)) break;
            continue;
        }
        std::size_t const lane = listed_count++ % lanes;
        status = list(pages[lane], lane);
    }
    match.drain();
    return status;
}

/** Serves the strings scan @p arguments with @p match through the host verbs of @p engine, one filtered listing per
 *  task, as @c scan_matched serves the keyed scans. */
template <typename match_type_>
util::status_t scan_matched(residency_tables<vendored_residency_t::host_k> const& engine, match_type_ const& match,
                            ustore_strings_scan_t const& arguments, strings_arg_t const& prefixes,
                            strings_arg_t const& starts, strings_arg_t const& ends, view_t const& view) noexcept {
    if (util::status_t const status = util::validate_order(arguments); status.failed()) return status;
    if (!arguments.offsets || !arguments.strings)
        return {util::status_code_t::invalid_argument_k, "Need outputs for the offsets and the strings"};
    if (!arguments.count) return {};
    auto [offsets, offsets_status] = util::arena_allocate<ustore_length_t>(view.scratch, arguments.count + 1);
    if (offsets_status.failed()) return offsets_status;
    util::growing_strings<util::arena_allocator<util::byte_t>> survivors {
        util::arena_allocator<util::byte_t> {view.scratch}};
    st::vector<util::byte_t, util::arena_allocator<util::byte_t>> resume_bytes {
        util::arena_allocator<util::byte_t> {view.scratch}};
    scores_sink_t scores {util::arena_allocator<float> {view.scratch}};
    bool const scored = arguments.scores && match.scores();
    util::progress_t progress {arguments.progress, arguments.count};
    util::strided_iterator<ustore_collection_id_t const> const collections = util::strided(arguments.collections);
    for (std::size_t task = 0; task != arguments.count; ++task) {
        offsets[task] = static_cast<ustore_length_t>(survivors.size());
        ustore_bytes_view_t const prefix = prefixes ? prefixes[task] : ustore_bytes_view_t {};
        ustore_bytes_view_t const start = starts ? starts[task] : ustore_bytes_view_t {};
        ustore_bytes_view_t const end = ends ? ends[task] : ustore_bytes_view_t {};
        std::variant<ustore_bytes_view_t, exhausted_t> resume;
        if (util::status_t const status = list_matched_strings(
                engine, arguments.database, collections[static_cast<std::ptrdiff_t>(task)], prefix, start,
                start_bound_t::inclusive_k, end, arguments.direction, arguments.wanted, match, arguments.arena, view,
                survivors, resume_bytes, resume, scored ? &scores : nullptr);
            status.failed())
            return status;
        if (!progress.advance(1)) return util::progress_cancelled_k;
    }
    offsets[arguments.count] = static_cast<ustore_length_t>(survivors.size());

    match.rewind_page(arguments.arena);
    auto [copied_offsets, copied_offsets_status] = util::arena_copy<ustore_length_t>(arguments.arena, offsets);
    if (copied_offsets_status.failed()) return copied_offsets_status;
    if (util::status_t const status = survivors.export_into(arguments.arena, *arguments.strings); status.failed())
        return status;
    if (scored) {
        auto [copied_scores, scores_status] = util::arena_copy<float>(arguments.arena, scores);
        if (scores_status.failed()) return scores_status;
        *arguments.scores = copied_scores.data();
    }
    *arguments.offsets = copied_offsets.data();
    return {};
}

#pragma endregion Strings Listings

} // namespace unum::ustore
