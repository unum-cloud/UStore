/**
 *  @file c/ustore/arrow.h
 *  @author Ash Vardanian
 *  @date October 29, 2026
 *  @brief The binary interface between Apache Arrow and the views every call takes and answers.
 *
 *  Converters read one Arrow column into a @c ustore_keys_view_t or a @c ustore_strings_view_t in
 *  place, and exporters hand the keys, tapes and bitmaps a call wrote into an arena out as Arrow
 *  columns that read it in place. Loops over whole collections, record batches and schemas belong
 *  to their callers: a cursor and the exporters move a collection out, and the converters and the
 *  writes, or an ingest of @c ustore/db.h, move one in.
 *
 *  Keys are @c fixed_size_binary(16), tagged as the @c arrow.uuid extension or not, whose bytes are
 *  those of @c ustore_key_t, and byte strings are @c binary or @c large_binary, or @c utf8 and
 *  @c large_utf8, which share their layout. No column a converter reads may hold a null, a
 *  dictionary or a view, while a gathered column of documents exports with its nulls.
 *
 *  The structures of the Arrow C data, stream and device interfaces come from Arrow's own
 *  @c ustore/arrow_abi.h, under the guards Arrow defines, so a program including another copy of
 *  them compiles with either one.
 */

#ifndef UNUM_USTORE_ARROW_H
#define UNUM_USTORE_ARROW_H

#include "ustore/arrow_abi.h" // `ArrowSchema`, `ArrowArray`, `ArrowDeviceArray`
#include "ustore/db.h"
#include "ustore/docs.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 *  @brief Views the 16-byte keys of one Arrow @c fixed_size_binary(16) column in place, tagged @c arrow.uuid or not.
 *  @param[in] schema The column's schema.
 *  @param[in] array The column, whose @c offset is applied; only its lengths and pointers are read, never its buffers,
 *      so the @c array of an @c ArrowDeviceArray converts as well.
 *  @param[out] keys The keys, one every 16 bytes.
 *  @param[out] count The number of keys.
 *  @return @c ustore_status_invalid_argument_k for a missing or released input or one holding a
 *      null, @c ustore_status_unsupported_k for another format, a dictionary or a view,
 *      @c ustore_status_malformed_k for a negative length or offset or a missing buffer.
 *
 *  A @c null_count of -1 with a validity buffer may hold a null.
 */
USTORE_EXPORT ustore_status_t ustore_keys_view_from_arrow(struct ArrowSchema const* schema,
                                                          struct ArrowArray const* array, ustore_keys_view_t* keys,
                                                          ustore_size_t* count);

/**
 *  @brief Views the byte strings of one Arrow column in place: @c binary or @c utf8 as a tape of
 *      32-bit offsets, and @c large_binary or @c large_utf8 as one of 64-bit offsets, starting at
 *      the column's @c offset.
 *  @return The statuses of @c ustore_keys_view_from_arrow.
 */
USTORE_EXPORT ustore_status_t ustore_strings_view_from_arrow(struct ArrowSchema const* schema,
                                                             struct ArrowArray const* array,
                                                             ustore_strings_view_t* strings, ustore_size_t* count);

/**
 *  @brief Exports @p count keys a call wrote into @p arena as one Arrow @c fixed_size_binary(16)
 *      column tagged as @c arrow.uuid, in place.
 *
 *  The array holds the outputs of @p arena, as @c ustore_arena_hold_outputs does, until its
 *  @c release, so no call rewinds the arena and no close releases it meanwhile, and that @c release
 *  frees only the array's own nodes. Arenas on host pages export as @c ARROW_DEVICE_CPU, and those
 *  of a VRAM executor as @c ARROW_DEVICE_CUDA, @c ARROW_DEVICE_ROCM or @c ARROW_DEVICE_METAL, or in
 *  RAM as @c ARROW_DEVICE_CUDA_HOST, @c ARROW_DEVICE_ROCM_HOST or @c ARROW_DEVICE_CPU on Apple,
 *  with the vendor's ordinal of their device and no @c sync_event, as the call that filled one
 *  waited for its device. A buffer of no bytes is @c NULL in the memory of an NVIDIA or AMD device
 *  and a readable address elsewhere. The schema's @c name is empty, for the caller to fill.
 *
 *  Keys of another stride, like the triples of edges, are copied dense into @p arena first, under
 *  the claim a call takes, so no other call or carving export runs on @p arena meanwhile; those in
 *  the arena of a VRAM executor are copied on its device, under that executor's claim too.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k The @p arena is @c NULL or closed, or its executor is closed
 *    and its device would have to copy keys of another stride.
 *  - @c ustore_status_invalid_argument_k An output is missing, or dense keys lie outside @p arena.
 *  - @c ustore_status_contended_k A call holds @p arena, or keys of another stride met a call
 *    filling it, another export carving it, or a call on its executor while being copied dense.
 *  - @c ustore_status_device_k The arena's executor drives no device, or its device has no kernels.
 *  - @c ustore_status_out_of_memory_k An allocation failed.
 */
USTORE_EXPORT ustore_status_t ustore_keys_view_to_arrow(ustore_keys_view_t keys, ustore_size_t count,
                                                        ustore_arena_t arena, struct ArrowSchema* schema,
                                                        struct ArrowDeviceArray* array);

/**
 *  @brief Exports a tape of @p count strings a call wrote into @p arena as one Arrow column of @p layout, in place
 *      when the tape already has it.
 *
 *  A @c ustore_strings_layout_u32_tape_k layout exports as @c binary and a
 *  @c ustore_strings_layout_u64_tape_k one as @c large_binary, holding an export of @p arena open
 *  until its @c release as @c ustore_keys_view_to_arrow does. A tape of the other width has its
 *  offsets converted into @p arena first, under the claim, narrowed ones counted from the tape's
 *  first byte; those in the arena of a VRAM executor cross to the host and back through that
 *  executor. Strings spanning more bytes than 32-bit offsets reach answer
 *  @c ustore_status_capacity_exhausted_k.
 *
 *  @return The statuses of @c ustore_keys_view_to_arrow, contended only while converting a tape
 *      of the other width, with an accessor or an unknown @p layout an invalid argument.
 */
USTORE_EXPORT ustore_status_t ustore_strings_view_to_arrow(ustore_strings_view_t strings, ustore_size_t count,
                                                           ustore_strings_layout_t layout, ustore_arena_t arena,
                                                           struct ArrowSchema* schema, struct ArrowDeviceArray* array);

/**
 *  @brief Exports one column of @p count rows a @c ustore_docs_gather of @p type wrote into
 *      @p arena as an Arrow column whose validity buffer is the column's validities, in place where
 *      Arrow lays the column out alike.
 *
 *  Scalars export as the Arrow type of their width, UUIDs as @c fixed_size_binary(16) tagged as
 *  @c arrow.uuid, and binary strings as @c binary or @c large_binary by the width of their
 *  offsets, all in place. Booleans are packed into bits, and strings copied without the null byte
 *  ending every row into @c utf8 or @c large_utf8, behind the call's outputs in @p arena under the
 *  claim a call takes, on its device where a VRAM executor made the arena, through that executor,
 *  which also reads a @p column the gather left on the device. The array leaves its null count
 *  unknown and holds an export of @p arena open until its @c release, as the keys' export does.
 *
 *  @par Statuses:
 *  - @c ustore_status_uninitialized_k The @p arena is @c NULL or closed, or was made by a VRAM
 *    executor that is closed.
 *  - @c ustore_status_invalid_argument_k An output or the @p column is missing, @p type is no
 *    column type, or the column names memory outside @p arena.
 *  - @c ustore_status_contended_k A call fills @p arena, another export carves it, or a call holds
 *    the arena's executor.
 *  - @c ustore_status_device_k The arena's executor drives no device, or its device has no kernels.
 *  - @c ustore_status_out_of_memory_k An allocation failed.
 */
USTORE_EXPORT ustore_status_t ustore_docs_column_view_to_arrow(ustore_docs_column_view_t const* column,
                                                               ustore_size_t count, ustore_docs_field_type_t type,
                                                               ustore_arena_t arena, struct ArrowSchema* schema,
                                                               struct ArrowDeviceArray* array);

#ifdef __cplusplus
}
#endif

#endif // UNUM_USTORE_ARROW_H
