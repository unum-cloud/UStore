/**
 *  @file src/vram/uploads.hpp
 *  @author Ash Vardanian
 *  @date October 29, 2026
 *  @brief The upload tower: the device verbs of every engine without device kernels, served by its host verbs.
 *
 *  A call on a VRAM executor runs the engine's host verb with its outputs in the executor's pinned
 *  bounce, then carves every output column off the call's arena, on the device or page-locked for
 *  it, and submits one copy per column, repointing the caller's outputs there, and hands the call
 *  to its stream, which finishes it once the copies ran; on Metal the copies are host copies in
 *  unified memory, so the call runs inline. Its inputs reach the host through @c stage_inputs
 *  before the verb runs. Document gathers and field reads run on the device first, through
 *  @c vram/gathers.hpp, and only a call their kernels leave to the host takes the tower.
 */

#pragma once

#include <cstddef> // `std::size_t`

#include <tuple>   // `std::tuple`, `std::get`
#include <utility> // `std::index_sequence`, `std::make_index_sequence`

#include <ustore_features.h> // `modality_compiled`

#include "ustore/utilities/vram_device.hpp" // `settle_arena`

#include "engine.hpp"       // `residency_tables`, `residency_stream`, `engine_of`, `database_of`
#include "lib.hpp"          // `verb_slot`
#include "vram/columns.hpp" // `queue_output_columns`
#include "vram/gathers.hpp" // `gather_documents_on_device`, `read_documents_on_device`, `device_answer_t`

namespace unum::ustore {

/**
 *  @brief Serves a device verb of @p residency_ through the host verb of the same slot, as the
 *      upload tower does.
 *
 *  The trailing @p rest are the ragged inputs the router gathered, then the view and the executor,
 *  so one adapter fills every slot. A warm call allocates nothing: the bounce and the arena keep
 *  their newest chunks.
 */
template <vendored_residency_t residency_, typename arguments_type_, typename... rest_types_>
status_t upload_through_host(arguments_type_ const& arguments, rest_types_&... rest) noexcept {
    constexpr std::size_t ragged_count = sizeof...(rest_types_) - 2;
    std::tuple<rest_types_&...> const tail {rest...};
    view_t const& view = std::get<ragged_count>(tail);
    residency_stream<residency_>& executor = std::get<ragged_count + 1>(tail);

    engine_t const& engine = engine_of(database_of(arguments));
    auto const* const verbs = engine.host.*verb_slot<arguments_type_>::template table<vendored_residency_t::host_k>;
    if (!verbs) return {status_code_t::unsupported_k, "The engine keeps no collections of that modality"};
    auto const verb = verbs->*verb_slot<arguments_type_>::template verb<vendored_residency_t::host_k>;
    if (!verb) return {status_code_t::unsupported_k, "The engine does not implement this call"};

    arguments_type_ hosted = arguments;
    hosted.arena = executor.memory.bounce.arena();
    status_t const served = [&]<std::size_t... index_>(std::index_sequence<index_...>) noexcept {
        // A scan of documents uploads its keys alone
        if constexpr (std::is_same_v<arguments_type_, ustore_docs_scan_t>) return verb(hosted, nullptr, view);
        else return verb(hosted, std::get<index_>(tail)..., view);
    }(std::make_index_sequence<ragged_count> {});
    if (served.failed()) return served;
    // Nothing reads the pinned bounce after the copies, so the stream finishes the call
    if (util::status_t const queued = queue_output_columns(hosted, arguments.arena, executor); queued.failed()) {
        util::status_t const settled = util::settle_arena(arguments.arena, executor);
        return settled.failed() ? settled : queued;
    }
    return hand_to_stream(executor, arguments.arena, *view.executor);
}

/** Serves a device verb of @p residency_ through @p on_device_, and through the upload tower when
 *  that verb leaves the call to the host. */
template <vendored_residency_t residency_, auto on_device_, typename arguments_type_, typename... rest_types_>
status_t serve_on_device(arguments_type_ const& arguments, rest_types_&... rest) noexcept {
    auto [answer, status] = on_device_(arguments, rest...);
    if (status.failed()) {
        // Kernels queued before the failure may still write the arena its caller frees next
        util::status_t const settled = util::settle_arena(arguments.arena,
                                                          std::get<sizeof...(rest_types_) - 1>(std::tie(rest...)));
        return settled.failed() ? settled : status;
    }
    if (answer == device_answer_t::served_k) return {};
    return upload_through_host<residency_>(arguments, rest...);
}

template <vendored_residency_t residency_>
inline constexpr blobs_verbs<residency_> uploading_vram_blobs {
    .read = &upload_through_host<residency_, ustore_blobs_read_t>,
    .scan = &upload_through_host<residency_, ustore_blobs_scan_t>,
    .sample = &upload_through_host<residency_, ustore_blobs_sample_t>,
};

/** The uploading VRAM strings verbs at @p residency_, or none where the build omits strings. */
template <vendored_residency_t residency_>
consteval strings_verbs<residency_> vram_strings_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_strings_k))
        return {
            .read = &upload_through_host<residency_, ustore_strings_read_t>,
            .scan = &upload_through_host<residency_, ustore_strings_scan_t>,
        };
    else return {};
}

template <vendored_residency_t residency_>
inline constexpr strings_verbs<residency_> uploading_vram_strings = vram_strings_verbs<residency_>();

/** The uploading VRAM docs verbs at @p residency_, or none where the build omits docs. */
template <vendored_residency_t residency_>
consteval docs_verbs<residency_> vram_docs_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_docs_k))
        return {
            .read = &serve_on_device<residency_, &read_documents_on_device<residency_>, ustore_docs_read_t>,
            .gather = &serve_on_device<residency_, &gather_documents_on_device<residency_>, ustore_docs_gather_t>,
            .scan = &upload_through_host<residency_, ustore_docs_scan_t>,
            .sample = &upload_through_host<residency_, ustore_docs_sample_t>,
        };
    else return {};
}

template <vendored_residency_t residency_>
inline constexpr docs_verbs<residency_> uploading_vram_docs = vram_docs_verbs<residency_>();

/** The uploading VRAM graph verbs at @p residency_, or none where the build omits graph. */
template <vendored_residency_t residency_>
consteval graph_verbs<residency_> vram_graph_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_graph_k))
        return {
            .read_edges = &upload_through_host<residency_, ustore_graph_read_edges_t>,
            .scan_vertices = &upload_through_host<residency_, ustore_graph_scan_vertices_t>,
        };
    else return {};
}

template <vendored_residency_t residency_>
inline constexpr graph_verbs<residency_> uploading_vram_graph = vram_graph_verbs<residency_>();

/** The uploading VRAM pages verbs at @p residency_, or none where the build omits pages. */
template <vendored_residency_t residency_>
consteval pages_verbs<residency_> vram_pages_verbs() noexcept {
    if constexpr (modality_compiled(ustore_modality_pages_k))
        return {
            .read = &upload_through_host<residency_, ustore_pages_read_t>,
            .scan = &upload_through_host<residency_, ustore_pages_scan_t>,
        };
    else return {};
}

template <vendored_residency_t residency_>
inline constexpr pages_verbs<residency_> uploading_vram_pages = vram_pages_verbs<residency_>();

/** The device tables at @p residency_ of an engine with no device kernels, every verb served by its
 *  host twin through the bounce. */
template <vendored_residency_t residency_>
inline constexpr residency_tables<residency_> uploading_vram_tables {
    .blobs = &uploading_vram_blobs<residency_>,
    .strings = &uploading_vram_strings<residency_>,
    .docs = &uploading_vram_docs<residency_>,
    .graph = &uploading_vram_graph<residency_>,
    .pages = &uploading_vram_pages<residency_>,
};

} // namespace unum::ustore
