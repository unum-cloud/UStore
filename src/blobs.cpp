/**
 *  @file src/blobs.cpp
 *  @author Ash Vardanian
 *  @date September 27, 2026
 *  @brief Implements <tt>c/ustore/blobs.h</tt>: routing the binary calls to their engine, and the
 *      cursors walking the keys of one collection.
 */

#include <cstddef> // `std::size_t`

#include <variant> // `std::variant`

#include "ustore/blobs.h" // `ustore_blobs_write_t`, `ustore_blobs_cursor_next_t`

#include "lib.hpp" // `route`, `open_cursor`, `free_cursor`, `ustore_blobs_cursor_handle_t`

namespace unum::ustore {

/** Pulls the next page of @p cursor as @c pull does, narrowing through @p match, the walk's own
 *  match or the face a device pull shows it. */
template <typename match_type_>
util::status_t pull_through(engine_t const& engine, ustore_blobs_cursor_next_t const& arguments,
                            ustore_blobs_cursor_handle_t& cursor, match_type_ const& match,
                            view_t const& view) noexcept {
    if (!arguments.keys || !arguments.written)
        return {util::status_code_t::invalid_argument_k, "Needs outputs for the keys and count"};
    if (arguments.values && !engine.host.blobs->read)
        return {util::status_code_t::unsupported_k, "The engine does not implement this call"};
    keyed_survivors_t survivors {util::arena_allocator<ustore_key_t> {view.scratch}};
    std::variant<ustore_key_t, exhausted_t> resume;
    if (util::status_t const status = list_cursor_keys<ustore_blobs_scan_t>(
            engine, arguments.database, cursor, match, arguments.wanted, arguments.arena, view, survivors, resume);
        status.failed())
        return status;
    match.rewind_page(arguments.arena);
    std::size_t const written = survivors.size();
    if (written && arguments.values) {
        ustore_blobs_read_t const read {.database = arguments.database,
                                        .count = written,
                                        .collections = {&cursor.walk.collection, 0},
                                        .keys = {survivors.data(), sizeof(ustore_key_t)},
                                        .values = arguments.values,
                                        .arena = arguments.arena};
        if (util::status_t const status = engine.host.blobs->read(read, view); status.failed()) return status;
    }
    auto [keys, keys_status] = util::arena_copy<ustore_key_t>(arguments.arena, survivors);
    if (keys_status.failed()) return keys_status;
    if (!util::progress_t {arguments.progress, arguments.progress_state, 1}.advance(1))
        return util::progress_cancelled_k;
    cursor.position = resume;
    *arguments.keys = keys.data();
    *arguments.written = written;
    return {};
}

util::status_t pull(engine_t const& engine, ustore_blobs_cursor_next_t const& arguments,
                    ustore_blobs_cursor_handle_t& cursor, view_t const& view) noexcept {
    auto const* const walker = host_engine_of(cursor);
    if (!walker) return {util::status_code_t::device_k, "The cursor walks on another kind of executor"};
    return pull_through(engine, arguments, cursor, walker->match, view);
}

} // namespace unum::ustore

void ustore_blobs_write(ustore_blobs_write_t* arguments) { route(arguments); }
void ustore_blobs_remove(ustore_blobs_remove_t* arguments) { route(arguments); }
void ustore_blobs_read(ustore_blobs_read_t* arguments) { route(arguments); }
void ustore_blobs_scan(ustore_blobs_scan_t* arguments) { route(arguments); }
void ustore_blobs_sample(ustore_blobs_sample_t* arguments) { route(arguments); }
void ustore_blobs_measure(ustore_blobs_measure_t* arguments) { route(arguments); }
void ustore_blobs_cursor_next(ustore_blobs_cursor_next_t* arguments) { route(arguments); }

void ustore_blobs_cursor_init(ustore_blobs_cursor_init_t* arguments) {
    auto [cursor, status] = open_cursor<ustore_blobs_cursor_handle_t, blobs_verbs, ustore_blobs_scan_t>(*arguments);
    if (status.failed()) return finish(*arguments->outcome, status);
    cursor->position = arguments->start_key;
    *arguments->cursor = cursor;
    finish(*arguments->outcome, {});
}

void ustore_blobs_cursor_free(ustore_blobs_cursor_t cursor) { free_cursor(cursor); }
