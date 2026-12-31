/**
 *  @file src/arrow.cpp
 *  @author Ash Vardanian
 *  @date October 29, 2026
 *  @brief Implements <tt>c/ustore/arrow.h</tt>: Arrow columns read into views and views exported as Arrow columns that
 *      read their arena's outputs until its next call or free.
 *
 *  An export that carves behind the outputs, dense keys or offsets of another width, takes
 *  the claim as a call does, so neither a call nor another carving export touches the
 *  arena's chunks meanwhile.
 */

#include <cstddef> // `std::size_t`
#include <cstdint> // `std::int64_t`, `std::uint32_t`, `std::uint64_t`, `std::uintptr_t`

#include <array>            // `std::array`
#include <bit>              // `std::endian`
#include <initializer_list> // `std::initializer_list`
#include <limits>           // `std::numeric_limits`
#include <span>             // `std::span`
#include <string_view>      // `std::string_view`
#include <type_traits>      // `std::is_same_v`
#include <variant>          // `std::variant`, `std::visit`

#include "ustore/arrow.h" // `ustore_keys_view_from_arrow`, `ustore_strings_view_to_arrow`

#include "ustore/docs/vram_gather.cuh" // `pack_bools`, `terminated_texts`, `drop_terminator`

#include "lib.hpp" // `take`, `release`, `arena_allocate`, `pageable_arena_of`, `strided`, `carve`

namespace unum::ustore {

#pragma region Converters

/** The format of a column, or empty for one missing or released. */
std::string_view format_of(ArrowSchema const* schema, ArrowArray const* array) noexcept {
    if (!schema || !array || !schema->release || !array->release || !schema->format) return {};
    return schema->format;
}

/** Refuses a column of the right format that is dictionary-encoded, holds a null, or holds fewer
 *  than @p buffers buffers, reading only its lengths and pointers. */
ustore_status_t check_column(ArrowSchema const& schema, ArrowArray const& array, std::int64_t buffers) noexcept {
    if (schema.dictionary || array.dictionary) return ustore_status_unsupported_k;
    if (array.length < 0 || array.offset < 0 || array.n_buffers < buffers || !array.buffers)
        return ustore_status_malformed_k;
    // A count of -1 is unknown, so only a missing validity buffer rules nulls out
    if (array.null_count > 0 || (array.null_count < 0 && array.buffers[0])) return ustore_status_invalid_argument_k;
    return ustore_status_success_k;
}

#pragma endregion Converters

#pragma region Exporters

/** What a host consumer may read of a buffer of no bytes, as the one offset of an empty tape. */
inline constexpr std::uint64_t no_rows_k[1] {};

/** One key and its value in the metadata of a schema. */
struct metadata_pair_t {
    std::string_view key;
    std::string_view value;
};

/** Bytes the metadata of an exported column takes at most. */
constexpr std::size_t metadata_capacity_k = 96;

/** Encodes @p pairs as Arrow metadata: the count of pairs, then every key and value behind its length, each count a
 *  32-bit integer in the native byte order. */
consteval std::array<char, metadata_capacity_k> encode_metadata(std::initializer_list<metadata_pair_t> pairs) noexcept {
    std::array<char, metadata_capacity_k> bytes {};
    std::size_t length = 0;
    auto const append_count = [&](std::size_t count) {
        for (std::size_t byte = 0; byte != sizeof(std::int32_t); ++byte) {
            std::size_t const shift = 8 * (std::endian::native == std::endian::little ? byte : 3 - byte);
            bytes[length++] = static_cast<char>((count >> shift) & 0xFF);
        }
    };
    auto const append_text = [&](std::string_view text) {
        append_count(text.size());
        for (char const character : text) bytes[length++] = character;
    };
    append_count(pairs.size());
    for (metadata_pair_t const& pair : pairs) append_text(pair.key), append_text(pair.value);
    return bytes;
}

inline constexpr std::array<char, metadata_capacity_k> uuid_metadata_k = encode_metadata(
    {{"ARROW:extension:name", "arrow.uuid"}, {"ARROW:extension:metadata", ""}});

/** What an exported column owns: the buffers it points at. */
struct exported_column_t {
    std::array<void const*, 3> buffers {};

    /** The arena whose outputs the column views, held until the column's release. */
    ustore_arena_t arena = nullptr;
};

/** The Arrow device type and ordinal the memory of an arena exports under. */
struct arrow_device_t {
    ArrowDeviceType type = ARROW_DEVICE_CPU;
    std::int64_t device = -1;
};

/** Where @p arena exports: page-locked chunks name their device, and Apple's RAM names the host. */
arrow_device_t arrow_device_of(ustore_arena_t arena) noexcept {
    if (auto const* const cuda = std::get_if<util::cuda_driver_arena_t>(&arena->memory))
        return {ARROW_DEVICE_CUDA, cuda->upstream().device};
    if (auto const* const hip = std::get_if<util::hip_driver_arena_t>(&arena->memory))
        return {ARROW_DEVICE_ROCM, hip->upstream().device};
    if (auto const* const cuda = std::get_if<util::cuda_pinned_arena_t>(&arena->memory))
        return {ARROW_DEVICE_CUDA_HOST, cuda->upstream().device};
    if (auto const* const hip = std::get_if<util::hip_pinned_arena_t>(&arena->memory))
        return {ARROW_DEVICE_ROCM_HOST, hip->upstream().device};
    if (auto const* const metal = std::get_if<util::metal_unified_arena_t>(&arena->memory);
        metal && arena->residency == ustore_residency_vram_k)
        return {ARROW_DEVICE_METAL, metal->upstream().device};
    return {};
}

/** Where an export of @p arena points a buffer of no bytes: at @c no_rows_k, or nowhere in memory
 *  the host cannot read, whose device knows no host address. */
void const* empty_buffer_of(ustore_arena_t arena) noexcept {
    ArrowDeviceType const type = arrow_device_of(arena).type;
    return type == ARROW_DEVICE_CUDA || type == ARROW_DEVICE_ROCM ? nullptr : no_rows_k;
}

/** Whether the @p bytes at @p data lie in the memory of @p arena, on host pages inside one chunk it
 *  handed out; an empty run lies anywhere. */
bool arena_holds(ustore_arena_t arena, void const* data, std::size_t bytes) noexcept {
    if (!bytes) return true;
    if (!data) return false;
    std::uintptr_t const first = reinterpret_cast<std::uintptr_t>(data);
    return std::visit(
        [&]<typename arena_type_>(arena_type_ const& memory) noexcept {
            if constexpr (std::is_same_v<arena_type_, pageable_arena_t>) {
                for (util::pageable_chunk_t const* chunk = memory.newest; chunk; chunk = chunk->previous) {
                    std::uintptr_t const begin = reinterpret_cast<std::uintptr_t>(chunk);
                    if (first >= begin && first - begin <= chunk->used && bytes <= chunk->used - (first - begin))
                        return true;
                }
                return false;
            }
            else return memory.contains(data) && memory.contains(static_cast<ustore_byte_t const*>(data) + bytes - 1);
        },
        arena->memory);
}

/** Whether the offsets of the @p count strings of a tape and the bytes they span lie inside @p arena. */
bool arena_holds_tape(ustore_arena_t arena, ustore_strings_view_t const& strings, std::size_t count) noexcept {
    bool const wide = strings.layout == ustore_strings_layout_u64_tape_k;
    void const* const offsets = wide ? static_cast<void const*>(strings.data.u64_tape.offsets)
                                     : strings.data.u32_tape.offsets;
    ustore_byte_t const* const data = wide ? strings.data.u64_tape.data : strings.data.u32_tape.data;
    std::size_t const width = wide ? sizeof(std::uint64_t) : sizeof(std::uint32_t);
    // The host reads no device offsets, so a device tape is held where its offsets and its
    // first byte are
    if (util::wraps_on_multiply(count + 1, width) || !arena_holds(arena, offsets, (count + 1) * width)) return false;
    if (!util::pageable_arena_of(arena)) return !data || arena_holds(arena, data, 1);
    std::uint64_t const first = wide ? strings.data.u64_tape.offsets[0] : strings.data.u32_tape.offsets[0];
    std::uint64_t const end = wide ? strings.data.u64_tape.offsets[count] : strings.data.u32_tape.offsets[count];
    return end >= first && arena_holds(arena, data + first, end - first);
}

/** Copies the @p converted.size() offsets at @p source into @p converted, less @p first, in the other width. */
template <typename converted_type_, typename source_type_>
void convert_offsets(source_type_ const* source, std::span<converted_type_> converted, std::uint64_t first) noexcept {
    for (std::size_t index = 0; index != converted.size(); ++index)
        converted[index] = static_cast<converted_type_>(source[index] - first);
}

/** A tape's offsets converted into the other width, and the offset a narrowing counts from. */
struct converted_offsets_t {
    void const* offsets = nullptr;
    std::uint64_t first = 0;
};

/** Converts the tape @p strings of @p rows strings on host pages into the other width behind the
 *  call's outputs in @p arena. */
util::expected<converted_offsets_t> convert_on_host(ustore_arena_t arena, ustore_strings_view_t const& strings,
                                                    std::size_t rows) noexcept {
    bool const wide = strings.layout == ustore_strings_layout_u64_tape_k;
    if (wide && (util::wraps_on_multiply(rows + 1, sizeof(std::uint64_t)) ||
                 !arena_holds(arena, strings.data.u64_tape.offsets, (rows + 1) * sizeof(std::uint64_t))))
        return util::status_code_t::invalid_argument_k;
    // A span past 32 bits is refused before its bytes are looked for, as no arena holds that
    // many of them
    std::uint64_t const first = wide ? strings.data.u64_tape.offsets[0] : 0;
    std::uint64_t const end = wide ? strings.data.u64_tape.offsets[rows] : 0;
    if (end >= first && end - first > (std::numeric_limits<std::uint32_t>::max)())
        return util::status_code_t::capacity_exhausted_k;
    if (!arena_holds_tape(arena, strings, rows)) return util::status_code_t::invalid_argument_k;
    if (wide) {
        auto [narrowed, carve_status] = util::arena_allocate<std::uint32_t>(arena, rows + 1);
        if (carve_status.failed()) return carve_status;
        convert_offsets(strings.data.u64_tape.offsets, narrowed, first);
        return converted_offsets_t {narrowed.data(), first};
    }
    auto [widened, carve_status] = util::arena_allocate<std::uint64_t>(arena, rows + 1);
    if (carve_status.failed()) return carve_status;
    convert_offsets(strings.data.u32_tape.offsets, widened, 0);
    return converted_offsets_t {widened.data(), 0};
}

/** Converts the @p rows + 1 offsets at @p offsets on @p executor's device into @p chunks in the
 *  other width, through the executor's bounce. */
template <typename converted_type_, typename source_type_, typename chunks_type_, a_gpu_stream executor_type_>
util::expected<converted_offsets_t> convert_through(executor_type_& executor, chunks_type_& chunks,
                                                    source_type_ const* offsets, std::size_t rows) noexcept {
    ustore_arena_t const bounce = executor.memory.bounce.arena();
    auto [source, source_status] = util::arena_allocate<source_type_>(bounce, rows + 1);
    if (source_status.failed()) return source_status;
    auto [target, target_status] = util::arena_allocate<converted_type_>(bounce, rows + 1);
    if (target_status.failed()) return target_status;
    util::status_t status = executor.memory.bounce.pin();
    if (status.succeeded())
        status = executor.download_async(std::as_writable_bytes(source), reinterpret_cast<std::uintptr_t>(offsets));
    if (status.succeeded()) status = executor.wait();
    if (status.failed()) return status;
    std::uint64_t const first = sizeof(converted_type_) < sizeof(source_type_) ? static_cast<std::uint64_t>(source[0])
                                                                               : 0;
    std::uint64_t const end = source[rows];
    if (end < first) return util::status_code_t::invalid_argument_k;
    if (end - first > (std::numeric_limits<std::uint32_t>::max)()) return util::status_code_t::capacity_exhausted_k;
    convert_offsets(source.data(), target, first);
    auto [carved, carved_status] = util::carve<converted_type_>(chunks, executor, rows + 1);
    if (carved_status.failed()) return carved_status;
    status = executor.upload_async(reinterpret_cast<std::uintptr_t>(carved.data()), std::as_bytes(target));
    if (status.succeeded()) status = executor.wait();
    if (status.failed()) return status;
    return converted_offsets_t {carved.data(), first};
}

/** Hands @p visitor the first stream of the executor that made @p arena and the arena's chunks,
 *  under the claim its calls and its close take, answering contended at once while one holds it. */
template <typename visitor_type_>
ustore_status_t visit_export_executor(ustore_arena_t arena, visitor_type_&& visitor) noexcept {
    ustore_executor_t const maker = arena->executor;
    if (!maker) return ustore_status_device_k;
    if (!take(maker->holding_call.claim))
        return closed(maker->holding_call.claim) ? ustore_status_uninitialized_k : ustore_status_contended_k;
    abandon_failed_scratch(*maker);
    ustore_status_t const exported = std::visit(
        [&]<typename kind_type_>(kind_type_& executor) noexcept -> ustore_status_t {
            if constexpr (!util::a_gpu_executor<kind_type_>) return ustore_status_device_k;
            else {
                auto [claim, claim_status] = executor.claim();
                if (claim_status.failed()) return static_cast<ustore_status_t>(claim_status.code);
                [[maybe_unused]] auto const caller = caller_of<kind_type_>();
                if (util::status_t const bound = executor.stream(0).bind(); bound.failed())
                    return static_cast<ustore_status_t>(bound.code);
                util::status_t const visited = util::visit_arena_chunks(
                    arena, executor.stream(0), [&](auto& chunks) noexcept -> util::status_t {
                        return static_cast<util::status_code_t>(visitor(executor.stream(0), chunks));
                    });
                if (visited.succeeded()) return ustore_status_success_k;
                // What a failed conversion queued may still write the arena
                util::status_t const settled = util::settle_arena(arena, executor.stream(0));
                return static_cast<ustore_status_t>(settled.failed() ? settled.code : visited.code);
            }
        },
        maker->device);
    release(maker->holding_call.claim);
    return exported;
}

/** Converts the device tape @p strings of @p rows strings as @c convert_on_host does, through the
 *  executor that made the arena: the offsets come down into its bounce, convert there and go back
 *  up behind the call's outputs. */
util::expected<converted_offsets_t> convert_on_device(ustore_arena_t arena, ustore_strings_view_t const& strings,
                                                      std::size_t rows) noexcept {
    if (!arena_holds_tape(arena, strings, rows)) return util::status_code_t::invalid_argument_k;
    converted_offsets_t converted;
    ustore_status_t const visited = visit_export_executor(
        arena, [&]<typename executor_type_>(executor_type_& executor, auto& chunks) noexcept {
            auto const [offsets, convert_status] =
                strings.layout == ustore_strings_layout_u64_tape_k
                    ? convert_through<std::uint32_t>(executor, chunks, strings.data.u64_tape.offsets, rows)
                    : convert_through<std::uint64_t>(executor, chunks, strings.data.u32_tape.offsets, rows);
            converted = offsets;
            return static_cast<ustore_status_t>(convert_status.code);
        });
    if (visited != ustore_status_success_k) return static_cast<util::status_code_t>(visited);
    return converted;
}

/** Densely copies strided @p rows past the call's outputs in host @p arena, pointing them at it. */
ustore_status_t densify_on_host(ustore_arena_t arena, util::strided_rows_t& rows) noexcept {
    auto [dense, carve_status] = util::arena_allocate<ustore_key_t>(arena, static_cast<std::size_t>(rows.rows));
    if (carve_status.failed()) return static_cast<ustore_status_t>(carve_status.code);
    rows.dense = util::bytes_of(dense.data(), dense.size()).data();
    for (std::uint64_t row = 0; row != rows.rows; ++row) densify_row(rows, row);
    return ustore_status_success_k;
}

/** Copies the @p strided rows of a VRAM executor's arena dense behind the call's outputs, through
 *  the executor that made the arena, pointing them at the copy. */
ustore_status_t densify_on_device(ustore_arena_t arena, util::strided_rows_t& strided) noexcept {
    std::size_t const spanned = static_cast<std::size_t>((strided.rows - 1) * strided.stride + strided.row_bytes);
    if (!arena_holds(arena, strided.source, spanned)) return ustore_status_invalid_argument_k;
    return visit_export_executor(arena, [&]<typename executor_type_>(executor_type_& executor, auto& chunks) noexcept {
        if (!executor.kernels) return ustore_status_device_k;
        auto [dense, carve_status] = util::carve<ustore_key_t>(chunks, executor,
                                                               static_cast<std::size_t>(strided.rows));
        if (carve_status.failed()) return static_cast<ustore_status_t>(carve_status.code);
        strided.dense = util::bytes_of(dense.data(), dense.size()).data();
        util::status_t status = launch(
            executor, executor.kernels->function("ustore_tape_densify"),
            static_cast<unsigned>(util::divide_round_up<std::size_t>(strided.rows, util::tape_block_threads_k)),
            util::tape_block_threads_k, 0u, strided);
        if (status.succeeded()) status = executor.wait();
        return static_cast<ustore_status_t>(status.code);
    });
}

void release_exported_schema(ArrowSchema* schema) noexcept { schema->release = nullptr; }

void release_exported_column(ArrowArray* array) noexcept {
    auto* const column = static_cast<exported_column_t*>(array->private_data);
    ustore_arena_release_outputs(column->arena);
    util::allocated_pointer<exported_column_t, st::default_allocator_t> {column}.reset();
    array->release = nullptr;
}

/** Exports @p rows rows of @p buffers out of @p arena, laid out as @p format says, into @p schema
 *  and @p array, keeping the outputs of @p arena its caller held until the array's @c release. */
ustore_status_t export_column(ustore_arena_t arena, std::size_t rows, std::array<void const*, 3> buffers,
                              std::int64_t buffers_count, char const* format, char const* metadata, ArrowSchema* schema,
                              ArrowDeviceArray* array) noexcept {
    util::allocated_pointer<exported_column_t, st::default_allocator_t> column =
        util::allocate_unique<exported_column_t>(st::default_allocator_t {}, buffers, arena);
    if (!column) return ustore_arena_release_outputs(arena), ustore_status_out_of_memory_k;
    *schema = {.format = format,
               .name = "",
               .metadata = metadata,
               .flags = 0,
               .n_children = 0,
               .children = nullptr,
               .dictionary = nullptr,
               .release = &release_exported_schema,
               .private_data = nullptr};
    *array = {};
    // A validity buffer leaves the count of nulls unknown, as no export counts them
    array->array = {.length = static_cast<std::int64_t>(rows),
                    .null_count = buffers[0] ? -1 : 0,
                    .offset = 0,
                    .n_buffers = buffers_count,
                    .n_children = 0,
                    .buffers = column->buffers.data(),
                    .children = nullptr,
                    .dictionary = nullptr,
                    .release = &release_exported_column,
                    .private_data = column.release()};
    // Every call filling the arena waited for its executor, so its outputs are final and no
    // event guards them
    arrow_device_t const device = arrow_device_of(arena);
    array->device_id = device.device;
    array->device_type = device.type;
    return ustore_status_success_k;
}

#pragma endregion Exporters

#pragma region Gathered Columns

/** The Arrow format of a gathered @p type column of @p layout, or null for a type no column has. */
char const* docs_column_format(ustore_docs_field_type_t type, ustore_strings_layout_t layout) noexcept {
    bool const wide = layout == ustore_strings_layout_u64_tape_k;
    switch (type) {
    case ustore_docs_field_type_bool_k: return "b";
    case ustore_docs_field_type_uuid_k: return "w:16";
    case ustore_docs_field_type_f64_k: return "g";
    case ustore_docs_field_type_f32_k: return "f";
    case ustore_docs_field_type_f16_k: return "e";
    case ustore_docs_field_type_i64_k: return "l";
    case ustore_docs_field_type_i32_k: return "i";
    case ustore_docs_field_type_i16_k: return "s";
    case ustore_docs_field_type_i8_k: return "c";
    case ustore_docs_field_type_u64_k: return "L";
    case ustore_docs_field_type_u32_k: return "I";
    case ustore_docs_field_type_u16_k: return "S";
    case ustore_docs_field_type_u8_k: return "C";
    case ustore_docs_field_type_binary_k: return wide ? "Z" : "z";
    case ustore_docs_field_type_string_k: return wide ? "U" : "u";
    default: return nullptr;
    }
}

/** The buffers an exported gathered column points at: validities, values or offsets, then bytes. */
using column_buffers_t = std::array<void const*, 3>;

/** Packs the @p rows booleans at @p bools into bits past the call's outputs in host @p arena. */
util::expected<std::span<ustore_octet_t>> pack_on_host(ustore_arena_t arena, ustore_byte_t const* bools,
                                                       std::size_t rows) noexcept {
    auto [bits, bits_status] = util::arena_allocate<ustore_octet_t>(arena,
                                                                    util::divide_round_up(rows, util::bits_in_byte_k));
    if (bits_status.failed()) return bits_status;
    for (std::size_t first = 0; first < rows; first += util::bits_in_byte_k)
        bits[first / util::bits_in_byte_k] = docs::pack_bools(bools, rows, first);
    return bits;
}

/** Copies the text tape of @p rows rows at @p offsets and @p bytes without the null byte
 *  ending every row, behind the call's outputs in the host @p arena, its offsets counted from
 *  its first row. */
template <typename offset_type_>
ustore_status_t drop_on_host(ustore_arena_t arena, offset_type_ const* offsets, ustore_byte_t const* bytes,
                             std::size_t rows, column_buffers_t& buffers) noexcept {
    if (static_cast<std::uint64_t>(offsets[rows] - offsets[0]) < rows) return ustore_status_invalid_argument_k;
    auto [bare_offsets, offsets_status] = util::arena_allocate<offset_type_>(arena, rows + 1);
    if (offsets_status.failed()) return static_cast<ustore_status_t>(offsets_status.code);
    auto [bare_bytes, bytes_status] = util::arena_allocate<ustore_byte_t>(
        arena, static_cast<std::size_t>(offsets[rows] - offsets[0]) - rows);
    if (bytes_status.failed()) return static_cast<ustore_status_t>(bytes_status.code);
    docs::terminated_texts<offset_type_> const texts {bytes, offsets, bare_bytes.data(), bare_offsets.data(), rows};
    for (std::size_t row = 0; row != rows; ++row) docs::drop_terminator(texts, row);
    buffers[1] = bare_offsets.data(), buffers[2] = bare_bytes.data();
    return ustore_status_success_k;
}

/** Packs the @p rows booleans at @p bools on @p executor's device into bits cut from @p chunks. */
template <a_gpu_stream executor_type_, typename chunks_type_>
util::expected<std::span<ustore_octet_t>> pack_on_device(executor_type_& executor, chunks_type_& chunks,
                                                         ustore_byte_t const* bools, std::size_t rows) noexcept {
    if (!executor.kernels) return util::status_code_t::device_k;
    std::size_t const bytes = util::divide_round_up(rows, util::bits_in_byte_k);
    auto [bits, bits_status] = util::carve<ustore_octet_t>(chunks, executor, bytes);
    if (bits_status.failed()) return bits_status;
    util::status_t status = launch(
        executor, executor.kernels->function("ustore_docs_pack_bools"),
        static_cast<unsigned>(util::divide_round_up<std::size_t>(bytes, docs::gather_block_threads_k)),
        docs::gather_block_threads_k, 0u, bools, std::uint64_t {rows}, bits.data());
    if (status.succeeded()) status = executor.wait();
    if (status.failed()) return status;
    return bits;
}

/** Copies the device text tape of @p rows rows at @p offsets and @p bytes without the null byte
 *  ending every row, on @p executor's device into @p chunks, learning its length from its first and
 *  last offsets through the bounce. */
template <typename offset_type_, a_gpu_stream executor_type_, typename chunks_type_>
ustore_status_t drop_on_device(executor_type_& executor, chunks_type_& chunks, offset_type_ const* offsets,
                               ustore_byte_t const* bytes, std::size_t rows, column_buffers_t& buffers) noexcept {
    if (!executor.kernels) return ustore_status_device_k;
    auto [ends, ends_status] = util::arena_allocate<offset_type_>(executor.memory.bounce.arena(), 2);
    if (ends_status.failed()) return static_cast<ustore_status_t>(ends_status.code);
    util::status_t status = executor.memory.bounce.pin();
    if (status.succeeded())
        status = executor.download_async(std::as_writable_bytes(ends.first(1)),
                                         reinterpret_cast<std::uintptr_t>(offsets));
    if (status.succeeded())
        status = executor.download_async(std::as_writable_bytes(ends.last(1)),
                                         reinterpret_cast<std::uintptr_t>(offsets + rows));
    if (status.succeeded()) status = executor.wait();
    if (status.failed()) return static_cast<ustore_status_t>(status.code);
    if (ends[1] < ends[0] || static_cast<std::uint64_t>(ends[1] - ends[0]) < rows)
        return ustore_status_invalid_argument_k;
    auto [bare_offsets, offsets_status] = util::carve<offset_type_>(chunks, executor, rows + 1);
    if (offsets_status.failed()) return static_cast<ustore_status_t>(offsets_status.code);
    auto [bare_bytes, bytes_status] = util::carve<ustore_byte_t>(chunks, executor,
                                                                 static_cast<std::size_t>(ends[1] - ends[0]) - rows);
    if (bytes_status.failed()) return static_cast<ustore_status_t>(bytes_status.code);
    docs::terminated_texts<offset_type_> const texts {bytes, offsets, bare_bytes.data(), bare_offsets.data(), rows};
    char const* const kernel = sizeof(offset_type_) == sizeof(std::uint64_t) ? "ustore_docs_drop_terminators_u64"
                                                                             : "ustore_docs_drop_terminators_u32";
    status = launch(executor, executor.kernels->function(kernel),
                    static_cast<unsigned>(util::divide_round_up<std::size_t>(rows, docs::gather_block_threads_k)),
                    docs::gather_block_threads_k, 0u, texts);
    if (status.succeeded()) status = executor.wait();
    if (status.failed()) return static_cast<ustore_status_t>(status.code);
    buffers[1] = bare_offsets.data(), buffers[2] = bare_bytes.data();
    return ustore_status_success_k;
}

/** Fills @p buffers with the Arrow layout of @p column, of @p rows rows of @p type in @p arena,
 *  after checking the arena holds what it names: in place where Arrow lays it out alike, and
 *  through @p pack and @p drop otherwise. */
template <typename pack_type_, typename drop_type_>
ustore_status_t lay_out_column(ustore_docs_column_view_t const& column, std::size_t rows, ustore_docs_field_type_t type,
                               ustore_arena_t arena, pack_type_&& pack, drop_type_&& drop,
                               column_buffers_t& buffers) noexcept {
    buffers = {column.validities, column.scalars, nullptr};
    if (!arena_holds(arena, column.validities, util::divide_round_up(rows, util::bits_in_byte_k)))
        return ustore_status_invalid_argument_k;
    if (std::size_t const width = docs::field_size_bytes(type); width) {
        if (!arena_holds(arena, column.scalars, rows * width)) return ustore_status_invalid_argument_k;
        if (type != ustore_docs_field_type_bool_k) return ustore_status_success_k;
        auto const [bits, pack_status] = pack(column.scalars, rows);
        buffers[1] = bits.data();
        return static_cast<ustore_status_t>(pack_status.code);
    }
    ustore_strings_view_t const& strings = column.strings;
    if (util::past_last_enumerator(strings.layout, ustore_strings_layout_u64_tape_k))
        return ustore_status_invalid_argument_k;
    bool const wide = strings.layout == ustore_strings_layout_u64_tape_k;
    if (!arena_holds_tape(arena, strings, rows)) return ustore_status_invalid_argument_k;
    ustore_byte_t const* const bytes = wide ? strings.data.u64_tape.data : strings.data.u32_tape.data;
    if (type == ustore_docs_field_type_string_k)
        return wide ? drop(strings.data.u64_tape.offsets, bytes, rows, buffers)
                    : drop(strings.data.u32_tape.offsets, bytes, rows, buffers);
    buffers[1] = wide ? static_cast<void const*>(strings.data.u64_tape.offsets) : strings.data.u32_tape.offsets;
    buffers[2] = bytes;
    return ustore_status_success_k;
}

#pragma endregion Gathered Columns

} // namespace unum::ustore

using namespace unum::ustore;

void ustore_arena_device(ustore_arena_t arena, std::int32_t* device_type, std::int64_t* device_id) {
    arrow_device_t const placed = arena ? arrow_device_of(arena) : arrow_device_t {};
    *device_type = placed.type;
    *device_id = placed.device;
}

ustore_status_t ustore_keys_view_from_arrow(ArrowSchema const* schema, ArrowArray const* array,
                                            ustore_keys_view_t* keys, ustore_size_t* count) {
    std::string_view const format = format_of(schema, array);
    if (!keys || !count || format.empty()) return ustore_status_invalid_argument_k;
    if (format != "w:16") return ustore_status_unsupported_k;
    if (ustore_status_t const checked = check_column(*schema, *array, 2); checked != ustore_status_success_k)
        return checked;
    auto const* const data = static_cast<ustore_key_t const*>(array->buffers[1]);
    if (!data && array->length) return ustore_status_malformed_k;
    *keys = {data ? data + array->offset : nullptr, sizeof(ustore_key_t)};
    *count = static_cast<ustore_size_t>(array->length);
    return ustore_status_success_k;
}

ustore_status_t ustore_strings_view_from_arrow(ArrowSchema const* schema, ArrowArray const* array,
                                               ustore_strings_view_t* strings, ustore_size_t* count) {
    std::string_view const format = format_of(schema, array);
    if (!strings || !count || format.empty()) return ustore_status_invalid_argument_k;
    bool const narrow = format == "z" || format == "u";
    if (!narrow && format != "Z" && format != "U") return ustore_status_unsupported_k;
    if (ustore_status_t const checked = check_column(*schema, *array, 3); checked != ustore_status_success_k)
        return checked;
    void const* const offsets = array->buffers[1];
    if (!offsets) return ustore_status_malformed_k;
    auto const* const bytes = static_cast<ustore_byte_t const*>(array->buffers[2]);
    *strings = narrow ? util::u32_tape(bytes, static_cast<std::uint32_t const*>(offsets) + array->offset)
                      : util::u64_tape(bytes, static_cast<std::uint64_t const*>(offsets) + array->offset);
    *count = static_cast<ustore_size_t>(array->length);
    return ustore_status_success_k;
}

ustore_status_t ustore_keys_view_to_arrow(ustore_keys_view_t keys, ustore_size_t count, ustore_arena_t arena,
                                          ArrowSchema* schema, ArrowDeviceArray* array) {
    if (!arena) return ustore_status_uninitialized_k;
    if (!schema || !array || (count && !keys.data)) return ustore_status_invalid_argument_k;
    // The outputs are held before anything is carved, so no call refills the arena between the two
    if (util::status_t const held = hold_outputs(arena); held.failed()) return static_cast<ustore_status_t>(held.code);
    void const* data = count ? static_cast<void const*>(keys.data) : empty_buffer_of(arena);
    if (count > 1 && keys.stride != sizeof(ustore_key_t)) {
        // Strided keys, like the triples of edges, are carved dense behind the call's outputs under the claim
        if (!take(arena->claim)) return ustore_arena_release_outputs(arena), ustore_status_contended_k;
        std::size_t const rows = static_cast<std::size_t>(count);
        util::strided_rows_t strided_keys {util::bytes_of(keys.data, 1).data(), keys.stride, sizeof(ustore_key_t), rows,
                                           nullptr};
        ustore_status_t const status = util::pageable_arena_of(arena) ? densify_on_host(arena, strided_keys)
                                                                      : densify_on_device(arena, strided_keys);
        release(arena->claim);
        if (status != ustore_status_success_k) return ustore_arena_release_outputs(arena), status;
        data = strided_keys.dense;
    }
    else if (!arena_holds(arena, keys.data, static_cast<std::size_t>(count) * sizeof(ustore_key_t)))
        return ustore_arena_release_outputs(arena), ustore_status_invalid_argument_k;
    return export_column(arena, count, {nullptr, data, nullptr}, 2, "w:16", uuid_metadata_k.data(), schema, array);
}

ustore_status_t ustore_strings_view_to_arrow(ustore_strings_view_t strings, ustore_size_t count,
                                             ustore_strings_layout_t layout, ustore_arena_t arena, ArrowSchema* schema,
                                             ArrowDeviceArray* array) {
    if (!arena) return ustore_status_uninitialized_k;
    if (!schema || !array) return ustore_status_invalid_argument_k;
    if (util::past_last_enumerator(strings.layout, ustore_strings_layout_u64_tape_k))
        return ustore_status_invalid_argument_k;
    bool const wide = strings.layout == ustore_strings_layout_u64_tape_k;
    if (util::past_last_enumerator(layout, ustore_strings_layout_u64_tape_k)) return ustore_status_invalid_argument_k;
    void const* offsets = wide ? static_cast<void const*>(strings.data.u64_tape.offsets)
                               : strings.data.u32_tape.offsets;
    ustore_byte_t const* const data = wide ? strings.data.u64_tape.data : strings.data.u32_tape.data;
    if (count && !offsets) return ustore_status_invalid_argument_k;
    char const* const format = layout == ustore_strings_layout_u64_tape_k ? "Z" : "z";
    std::size_t const rows = static_cast<std::size_t>(count);
    // The outputs are held before anything is carved, so no call refills the arena between the two
    if (util::status_t const held = hold_outputs(arena); held.failed()) return static_cast<ustore_status_t>(held.code);
    if (!count || layout == strings.layout) {
        if (count && !arena_holds_tape(arena, strings, rows))
            return ustore_arena_release_outputs(arena), ustore_status_invalid_argument_k;
        void const* const exported_offsets = count ? offsets : empty_buffer_of(arena);
        void const* const exported_data = data ? static_cast<void const*>(data) : empty_buffer_of(arena);
        return export_column(arena, count, {nullptr, exported_offsets, exported_data}, 3, format, nullptr, schema,
                             array);
    }

    // A tape of the other width is converted behind the call's outputs under the claim, narrowed from its first byte
    if (!take(arena->claim)) return ustore_arena_release_outputs(arena), ustore_status_contended_k;
    auto const [converted, convert_status] = util::pageable_arena_of(arena) ? convert_on_host(arena, strings, rows)
                                                                            : convert_on_device(arena, strings, rows);
    release(arena->claim);
    if (convert_status.failed())
        return ustore_arena_release_outputs(arena), static_cast<ustore_status_t>(convert_status.code);
    void const* const exported_data = data ? static_cast<void const*>(data + converted.first) : empty_buffer_of(arena);
    return export_column(arena, count, {nullptr, converted.offsets, exported_data}, 3, format, nullptr, schema, array);
}

ustore_status_t ustore_docs_column_view_to_arrow(ustore_docs_column_view_t const* column, ustore_size_t count,
                                                 ustore_docs_field_type_t type, ustore_arena_t arena,
                                                 ArrowSchema* schema, ArrowDeviceArray* array) {
    if (!arena) return ustore_status_uninitialized_k;
    if (!column || !schema || !array) return ustore_status_invalid_argument_k;
    if (!docs_column_format(type, ustore_strings_layout_u64_tape_k)) return ustore_status_invalid_argument_k;

    // The outputs are held before anything is carved, so no call refills the arena between the two,
    // and every column takes the claim, as a boolean or text one carves past the outputs
    if (util::status_t const held = hold_outputs(arena); held.failed()) return static_cast<ustore_status_t>(held.code);
    std::size_t const rows = static_cast<std::size_t>(count);
    bool const device = !util::pageable_arena_of(arena);
    ustore_docs_column_view_t view = device ? ustore_docs_column_view_t {} : *column;
    if (!take(arena->claim)) return ustore_arena_release_outputs(arena), ustore_status_contended_k;
    column_buffers_t buffers {};
    ustore_status_t status = ustore_status_success_k;
    if (!device && rows)
        status = lay_out_column(
            view, rows, type, arena,
            [&](ustore_byte_t const* bools, std::size_t bools_count) noexcept {
                return pack_on_host(arena, bools, bools_count);
            },
            [&]<typename offset_type_>(offset_type_ const* offsets, ustore_byte_t const* bytes, std::size_t texts,
                                       column_buffers_t& laid_out) noexcept {
                return drop_on_host(arena, offsets, bytes, texts, laid_out);
            },
            buffers);
    if (device)
        status = visit_export_executor(
            arena, [&]<typename executor_type_>(executor_type_& executor, auto& chunks) noexcept {
                // A view the gather left on the device comes down through the bounce first
                if (device_of(executor, column) < 0) view = *column;
                else {
                    auto [copy, copy_status] = util::arena_allocate<ustore_docs_column_view_t>(
                        executor.memory.bounce.arena(), 1);
                    util::status_t loaded = copy_status;
                    if (loaded.succeeded()) loaded = executor.memory.bounce.pin();
                    if (loaded.succeeded())
                        loaded = executor.download_async(std::as_writable_bytes(copy),
                                                         reinterpret_cast<std::uintptr_t>(column));
                    if (loaded.succeeded()) loaded = executor.wait();
                    if (loaded.failed()) return static_cast<ustore_status_t>(loaded.code);
                    view = copy[0];
                }
                if (!rows) return ustore_status_success_k;
                return lay_out_column(
                    view, rows, type, arena,
                    [&](ustore_byte_t const* bools, std::size_t bools_count) noexcept {
                        return pack_on_device(executor, chunks, bools, bools_count);
                    },
                    [&]<typename offset_type_>(offset_type_ const* offsets, ustore_byte_t const* bytes,
                                               std::size_t texts, column_buffers_t& laid_out) noexcept {
                        return drop_on_device(executor, chunks, offsets, bytes, texts, laid_out);
                    },
                    buffers);
            });
    release(arena->claim);
    if (status != ustore_status_success_k) return ustore_arena_release_outputs(arena), status;

    bool const texts = !docs::field_size_bytes(type);
    if (!rows) buffers = {nullptr, empty_buffer_of(arena), nullptr};
    if (texts && !buffers[2]) buffers[2] = empty_buffer_of(arena);
    char const* const format = docs_column_format(type, view.strings.layout);
    char const* const metadata = type == ustore_docs_field_type_uuid_k ? uuid_metadata_k.data() : nullptr;
    return export_column(arena, rows, buffers, texts ? 3 : 2, format, metadata, schema, array);
}
