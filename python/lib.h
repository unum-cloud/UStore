/**
 *  @file python/lib.h
 *  @author Ash Vardanian
 *  @date September 16, 2026
 *  @brief Declarations shared by every UStore CPython translation unit.
 *
 *  One extension, one file per header of the C ABI: @c types.c owns the vocabulary every modality
 *  shares, with executors and deferred calls, @c db.c owns databases, collections, snapshots,
 *  transactions and views, @c blobs.c owns the binary verbs and cursors, @c docs.c the document verbs, @c graph.c
 *  the graph verbs, @c pages.c the page verbs, @c strings.c resolves names onto identifiers, @c collection.c
 *  answers the collections a database is indexed by, @c arrow.c moves whole collections as Apache Arrow streams, and
 *  @c lib.c owns the module glue alone. A verb is written
 *  once and reached from every method table, since receivers differ only in what their calls
 *  address and how they run, and its core is reached from the collection views too, which skip the
 *  keywords.
 *
 *  @section python_receivers Receivers and Deferred Calls
 *
 *  A receiver holds what every argument struct puts before its inputs: the view, the executor and
 *  the completion. A @c Database, @c Transaction and @c Snapshot run their calls on the calling
 *  thread, an @c On runs them blocking on an executor, and a @c DeferredOn submits them and answers
 *  a @c Deferred at once. Constructors address no database yet, so they take an @c executor keyword
 *  and block on it, as USearch's do. Receivers never change after they are made, so one is shared
 *  across threads freely. A verb gathers its call, fills the C argument struct on its own stack and
 *  submits it, which copies the struct, so the call keeps only the outcome, the inputs it owns, the
 *  output slots and its arena: on the stack when it blocks, and inside its @c Deferred otherwise,
 *  which gathers the keys and the viewed buffers in place, because a batch's inline storage points
 *  into itself.
 *
 *  The binding starts no threads, keeps no queues and counts no deferred calls: the C executor owns
 *  every thread, freeing a database, transaction, snapshot or arena waits in C for the deferred calls
 *  naming it, a status poll reads @c ustore_outcome_status, and an await polls it between growing
 *  sleeps on the running loop, parking no thread.
 *
 *  @section python_enums Statuses and Modes
 *
 *  Every C enum a caller meets is an `enum.IntEnum` of `ustore`, valued as its enumerators and named
 *  by their canonical spellings in upper case, such as `ustore.Status.WRITE_CONFLICT` for
 *  "write-conflict". The module reads the enumerators through the C `_name` functions and exports
 *  them as `_enumerators`, `ustore/__init__.py` builds the classes from them once and keeps them as
 *  attributes of this module, and the verbs read any `int` the library spells and answer the members
 *  they look up there.
 *
 *  @section python_progress Progress
 *
 *  A verb taking `progress=` registers one trampoline, whose state is the header of its call. The
 *  library calls it from whichever thread runs the call, never two at once, so it attaches the
 *  interpreter itself, and a callable that raises cancels the call and keeps its exception in the
 *  header, which the answer raises in place of the cancellation.
 *
 *  @section python_arenas Arenas
 *
 *  Every output whose length scales with the call lands in the @c Arena the caller passes, and the
 *  verb answers results that view it without copying. A result stays valid until the next call
 *  naming the arena rewinds it; after that it reads whatever the arena holds, which is documented
 *  and never detected, and C refuses a call naming an arena another call still fills. Shorthand
 *  with no place for an arena, such as a get, a contains or a mapping view of a collection, makes a
 *  one-off arena through @c ustore_arena_init, copies what it read into Python objects and frees
 *  the arena with the call.
 *
 *  @section python_strings Ragged Inputs and Outputs
 *
 *  Every ragged input reaches the ABI as one @c ustore_strings_view_t. An Arrow array of binary or
 *  text, or a `(data, offsets)` pair of buffers, passes as the u32 or u64 tape it already is. Every
 *  other batch is viewed value by value into an array of @c ustore_bytes_view_t inside the call,
 *  which an accessor reads on the executor's thread: it reads only those views, pinned when the
 *  call was gathered, never a Python container the caller may change meanwhile. Ragged outputs are
 *  tapes of either offset width, which results read through @c ustore_py_tape_string.
 *
 *  @section python_calling_convention Latency and Arguments Parsing
 *
 *  No PyBind11, NanoBind or SWIG, only the CPython API, and never @c PyArg_ParseTupleAndKeywords,
 *  whose format specifiers are parsed at runtime and which cannot use the fast calling convention.
 *  Every verb is @c METH_FASTCALL | @c METH_KEYWORDS and walks its keywords by hand.
 *
 *  @section python_buffers Buffer Protocol and Batches
 *
 *  Keys and values arrive through PEP 3118 where the layout allows it, so a NumPy array of 16-byte
 *  keys reaches the ABI without a copy and NumPy is never a build-time dependency. A batch small
 *  enough lays its strided arrays out on the stack, so the hot path allocates nothing beyond the
 *  objects CPython itself demands.
 *
 *  @section python_identifiers Keys and Collection IDs
 *
 *  A key and a collection ID are 16-byte UUIDs, which Python meets as `uuid.UUID`. A key is read
 *  from a `uuid.UUID`, 16 raw bytes, canonical UUID text, or a non-negative integer below 2**128,
 *  which spells as its 128-bit big-endian bytes the way `uuid.UUID(int=n)` does, so integer keys
 *  order as the integers. Every key and collection ID a verb answers is a `uuid.UUID`.
 */
#ifndef UNUM_USTORE_PYTHON_LIB_H
#define UNUM_USTORE_PYTHON_LIB_H

/** CPython defines preprocessor macros that reach into the standard headers, so it leads rather
 *  than joining the group below, which the limited API does not bring along. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <errno.h>  // error codes the Arrow stream callbacks answer
#include <stdio.h>  // formatted messages
#include <stdlib.h> // allocation and sorting
#include <string.h> // byte copies and comparisons

#include <limits.h>    // integer bounds the enum readers check
#include <stdatomic.h> // the thread answering a deferred call, and an Arrow export's live count
#include <stddef.h>    // `size_t`

#include <dlpack.h> // `DLDevice`, from the vendored DLPack header beside this file
#include <yyjson.h> // `yyjson_val`, `yyjson_mut_doc`

#include "ustore/ustore.h"

#ifdef __cplusplus
extern "C" {
#endif

#pragma region Calling Convention

/** Element count of a statically-sized table, which every naming table asks for. */
#define ustore_py_table_size_(table) (sizeof(table) / sizeof((table)[0]))

/** The address @p bytes past @p address, which every file here steps through by bytes. */
static inline void* ustore_py_advance_bytes_(void* address, ustore_size_t bytes) {
    return (ustore_byte_t*)address + bytes;
}

/** The same as @c ustore_py_advance_bytes_ over memory the caller only reads. */
static inline void const* ustore_py_advance_bytes_const_(void const* address, ustore_size_t bytes) {
    return (ustore_byte_t const*)address + bytes;
}

/** Compile-time constants of the binding layer. */
enum {

    /** Fast-call plus keywords, the calling convention every verb uses. */
    ustore_py_method_flags_k = METH_FASTCALL | METH_KEYWORDS,

    /** Keys one batch lays out on the stack before it reaches for the heap. */
    ustore_py_keys_inline_k = 64,

    /** Values one batch views on the stack before it reaches for the heap. */
    ustore_py_contents_inline_k = 16,
};

#pragma endregion Calling Convention

#pragma region Shared Types

/** The `uuid.UUID` class every key and collection ID is answered as, imported once at module init. */
extern PyObject* UUIDType;

/**
 *  @brief Imports `uuid.UUID` into @c UUIDType, which every conversion between keys and objects needs.
 *  @return 0 on success, or -1 with an exception set.
 */
int ustore_py_uuid_import(void);

extern PyTypeObject* DatabaseType;
extern PyTypeObject* TransactionType;
extern PyTypeObject* SnapshotType;
extern PyTypeObject* ExecutorType;
extern PyTypeObject* ArenaType;
extern PyTypeObject* OnType;
extern PyTypeObject* DeferredOnType;
extern PyTypeObject* DeferredType;
extern PyTypeObject* BatchType;
extern PyTypeObject* ValuesType;
extern PyTypeObject* KeysType;
extern PyTypeObject* ColumnsType;
extern PyTypeObject* NeighborhoodsType;
extern PyTypeObject* SpanType;
extern PyTypeObject* CollectionType;
extern PyTypeObject* BlobsViewType;
extern PyTypeObject* DocsViewType;
extern PyTypeObject* DocsJSONViewType;
extern PyTypeObject* CursorType;
extern PyTypeObject* PageType;
extern PyTypeObject* ChangesCursorType;
extern PyTypeObject* CompactPlanType;

/** A compaction in flight, continued by every compact naming it and freed with this object. */
typedef struct CompactPlan {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The plan, NULL until a call opens it. */
    ustore_database_compact_plan_t handle;

    /** Output slot for where the last call naming the plan stopped. */
    ustore_phase_progress_t progress;

    /** The @c Database the first call naming the plan ran on, held so the plan is freed before it,
     *  or NULL before any call. */
    struct Database* database;
} CompactPlan;

extern PyTypeObject* CapabilitiesType;
extern PyTypeObject* MeasurementType;
extern PyTypeObject* ChangesType;
extern PyTypeObject* DescriptionType;
extern PyTypeObject* GPUDeviceType;

/** The specs @c PyInit_lib creates the heap types above from, each into its pointer. */
extern PyType_Spec Database_spec, Transaction_spec, Snapshot_spec, Executor_spec, Arena_spec, On_spec, DeferredOn_spec,
    Deferred_spec, Batch_spec, Values_spec, Keys_spec, Columns_spec, Neighborhoods_spec, Span_spec, Collection_spec,
    BlobsView_spec, DocsView_spec, DocsJSONView_spec, Cursor_spec, Page_spec, ChangesCursor_spec, CompactPlan_spec,
    Capabilities_spec, Measurement_spec, Changes_spec, Description_spec, GPUDevice_spec;

/** What an engine supports, as a database and its description report it. */
typedef struct Capabilities {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The flags the engine reports. */
    ustore_capabilities_t flags;
} Capabilities;

/** The bounds one measurement answers: the slots the call points into its arena, and the
 *  bounds copied out of them once it succeeded, before the arena serves another call. */
typedef struct Measurement {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** Output slots for the six bounds inside the arena, in the order of @c bounds. */
    ustore_size_t const* slots[6];

    /** The fewest and most entries, bytes of values and bytes on disk. */
    ustore_size_t bounds[6];
} Measurement;

/** The changes one feed pull answers: the slots the call writes, and the objects over them. */
typedef struct Changes {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** Output slot for the changes the pull yielded. */
    ustore_size_t count;

    /** Output slot for the key of every change, inside the arena. */
    ustore_key_t const* keys;

    /** Output slot for the stamp of every change, inside the arena. */
    ustore_stamp_t const* stamps;

    /** Output slot for the kind of every change, inside the arena. */
    ustore_change_kind_t const* kinds;

    /** Output slot for the tape of each change's bytes in the arena, when the pull asks for it. */
    ustore_strings_view_t values;

    /** The @c Page of @c keys, the @c Values of @c values or None, and the tuples of
     *  @c stamps and @c kinds, built once the pull succeeded. */
    PyObject* keys_object;
    PyObject* values_object;
    PyObject* stamps_object;
    PyObject* kinds_object;
} Changes;

/** What an open database reports about itself, as @c ustore_database_describe writes it. */
typedef struct Description {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The description the call fills whole. */
    ustore_database_description_t description;
} Description;

/** A zeroed @p type, a report or description a call writes into, or NULL with an exception set. */
PyObject* ustore_py_report_new(PyTypeObject* type);

/** A new @c Capabilities of @p flags, or NULL with an exception set. */
PyObject* ustore_py_capabilities_to_object(ustore_capabilities_t flags);

/** Copies the bounds a succeeded measurement pointed @c slots at, while its arena holds them. */
void ustore_py_measurement_settle(Measurement* measurement);

/** Lists every GPU this process can drive, as <tt>ustore.gpu_devices</tt> reads. */
PyObject* ustore_py_gpu_devices(void);

/** Answers <tt>ustore.device_from_name</tt>, the position of the GPU @p name spells. */
PyObject* ustore_py_device_from_name(PyObject* module, PyObject* name);
extern char const ustore_py_doc_device_from_name[];

/**
 *  @brief Answers @c __dlpack__ over the buffer @p self exports, which the capsule holds, pinning
 *      its arena, until the consumer deletes it.
 *  @return A new "dltensor" or "dltensor_versioned" capsule, or NULL with an exception set.
 */
PyObject* ustore_py_dlpack(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                           PyObject* keyword_names_tuple);

/** Answers @c __dlpack_device__ of the output view @p self, from where its arena lives. */
PyObject* ustore_py_dlpack_device_answer(PyObject* self, PyObject* unused);

/** Answers @c __arrow_c_array__ over @p self, raising where the host may not read its outputs. */
PyObject* ustore_py_arrow_c_array(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple);

/** Answers @c __arrow_c_device_array__ over the outputs of @p self on the device they live on. */
PyObject* ustore_py_arrow_c_device_array(PyObject* self, PyObject* const* arguments,
                                         Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);

/** Answers @c __arrow_c_stream__ as a stream of the batch @c __arrow_c_array__ answers. */
PyObject* ustore_py_arrow_c_stream(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple);

/** Orders the calls of @p executor after a foreign producer, its @p event or its @p stream, then
 *  waits for it from the host, as the host may read what it writes; 0, or -1 raising. */
int ustore_py_executor_follow_and_drain(ustore_executor_t executor, void* event, void* stream);

/** Holds the outputs of @p arena until @c ustore_arena_release_outputs, or raises ValueError and
 *  answers -1 once a later call moved it past @p generation. */
int ustore_py_arena_hold_outputs(PyObject* arena, uint64_t generation);

/**
 *  @brief Holds the outputs the view @p view reads, then checks @p view is of its arena's current
 *      generation, so no call rewinds the memory until @c ustore_py_view_release. Every host read
 *      of arena memory and every export goes through it.
 *  @return 0, or -1 raising ValueError for a result a later call made stale.
 */
int ustore_py_view_hold(PyObject* view);

/** 0 when the host may read the arena of @p view in place, or -1 raising DeviceError. */
int ustore_py_view_readable(PyObject* view);

/** Answers what @c ustore_py_view_readable does for the buffer protocol, whose consumers expect the
 *  BufferError it raises instead. */
int ustore_py_view_buffer_readable(PyObject* view);

/** Holds the outputs as @c ustore_py_view_hold does for a host read of the memory, raising
 *  DeviceError where the host may not read it. */
int ustore_py_view_hold_for_host(PyObject* view);

/** Releases the outputs @p view reads for one @c ustore_py_view_hold. */
void ustore_py_view_release(PyObject* view);

/** Releases the outputs a buffer of the view @p view held, as each @c bf_releasebuffer. */
void ustore_py_view_releasebuffer(PyObject* view, Py_buffer* buffer);

/** Answers @c __cuda_array_interface__ of @p self, raising AttributeError but for NVIDIA memory. */
PyObject* ustore_py_cuda_array_interface(PyObject* self, void* closure);

/** The docstrings of the shared exports above. */
extern char const ustore_py_arrow_c_array_doc[];
extern char const ustore_py_arrow_c_device_array_doc[];
extern char const ustore_py_arrow_c_stream_doc[];
extern char const ustore_py_cuda_array_interface_doc[];

/** The docstring of every @c __dlpack__. */
extern char const ustore_py_dlpack_doc[];

/** The docstring of every @c __dlpack_device__. */
extern char const ustore_py_dlpack_device_doc[];

/** The C enums a caller meets, each mirrored as the `enum.IntEnum` of `ustore` named in @c types.c. */
typedef enum ustore_py_enum_t {
    ustore_py_enum_status_k = 0,
    ustore_py_enum_mood_k,
    ustore_py_enum_cpu_class_k,
    ustore_py_enum_watch_k,
    ustore_py_enum_durability_k,
    ustore_py_enum_drop_mode_k,
    ustore_py_enum_scan_mode_k,
    ustore_py_enum_scan_direction_k,
    ustore_py_enum_modality_k,
    ustore_py_enum_isolation_k,
    ustore_py_enum_nvme_class_k,
    ustore_py_enum_gds_k,
    ustore_py_enum_residency_k,
    ustore_py_enum_gpu_vendor_k,
    ustore_py_enum_gpu_class_k,
    ustore_py_enum_pattern_kind_k,
    ustore_py_enum_case_sensitivity_k,
    ustore_py_enum_predicate_cost_k,
    ustore_py_enum_engine_k,
    ustore_py_enum_role_k,
    ustore_py_enum_field_type_k,
    ustore_py_enum_modification_k,
    ustore_py_enum_page_encoding_k,
    ustore_py_enum_change_kind_k,
    ustore_py_enum_phase_k,
    ustore_py_enum_ingest_order_k,
    ustore_py_enums_count_k,
} ustore_py_enum_t;

/**
 *  @brief Adds the enumerators of every enum to @p module as `_enumerators`, and keeps @p module, whose attributes
 *      hold the classes once `ustore/__init__.py` built them from it.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_register_enums(PyObject* module);

/**
 *  @brief Reads any @c int that fits a C @c int, such as a member of the class mirroring
 *      @p kind, leaving the library to refuse a value no enumerator holds.
 *  @param[in] object The value, refused when it is a bool, which reads as zero or one.
 *  @param[in] field The keyword to name in a failure.
 *  @param[out] value The value.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_enum_from_object(PyObject* object, char const* field, ustore_py_enum_t kind, int* value);

/** The member of @p kind valued @p value as a new reference, or NULL with an exception set. */
PyObject* ustore_py_enum_to_object(ustore_py_enum_t kind, int value);

/** Reads a class ceiling of @p kind; None, or no @p object at all, reads as zero, no ceiling. */
int ustore_py_class_from_object(PyObject* object, char const* field, ustore_py_enum_t kind, int* value);

/** The member of the class @p kind valued @p value, a new reference, or None for zero. */
PyObject* ustore_py_class_to_object(ustore_py_enum_t kind, int value);

/** An open database and the capabilities its engine reports. */
typedef struct Database {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The open database, which @c close marks closed and the dealloc frees. */
    ustore_database_t handle;

    /** What the engine supports, described once at open. */
    ustore_capabilities_t capabilities;
} Database;

/** An optimistic transaction grouping operations across collections and modalities. */
typedef struct Transaction {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The open transaction, which @c close marks closed and the dealloc frees. */
    ustore_transaction_t handle;

    /** The database this transaction runs against, kept alive for its whole life. */
    PyObject* database;

    /** Whether the verbs record the keys they touch, unless a view of it says otherwise. */
    ustore_watch_t watch;
} Transaction;

/** A point-in-time state of the whole database, whose read verbs see what it pinned. */
typedef struct Snapshot {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The pinned view, which @c close marks closed and the dealloc frees. */
    ustore_snapshot_t handle;

    /** The database this snapshot reads, kept alive for its whole life. */
    PyObject* database;

    /** The stamp the snapshot reads at, as its init reported it. */
    ustore_stamp_t read_stamp;
} Snapshot;

/** The threads that run calls, which the C executor owns. */
typedef struct Executor {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The executor receivers run calls on, which @c close marks closed and the dealloc frees. */
    ustore_executor_t handle;
} Executor;

/**
 *  @brief The memory every output whose length scales with a call lands in, rewound by the next call handed it.
 *
 *  Every result over its outputs stays valid until the next call naming it rewinds it.
 */
struct dlpack_export_t;

typedef struct Arena {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The arena, freed once the object dies, which waits in C for the deferred calls naming it. */
    ustore_arena_t handle;

    /** The executor whose calls the arena serves, held so it frees after the arena, or NULL. */
    Executor* executor;

    /** Dropped DLPack exports whose consumer stream the arena's stream could not follow yet, still
     *  holding the outputs, which the next call naming the arena or its dealloc releases first. */
    _Atomic(struct dlpack_export_t*) unfollowed;
} Arena;

/** What a call addresses and how it runs, fixed per receiver: the header of every argument struct. */
typedef struct On {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The @c Database, @c Transaction, @c Snapshot or @c Cursor the calls address, held. */
    PyObject* origin;

    /** The executor running the calls, held, or NULL for the calling thread. */
    Executor* executor;

    /** Whether a transaction records the keys the calls touch. */
    ustore_watch_t watch;
} On;

/** What one verb addresses and how it runs, as the receiver it was reached through names them. */
typedef struct ustore_py_context_t {

    /** The database handle the verb calls into, held open by the database object or by the origin. */
    ustore_database_t database_handle;

    /** The @c Database, @c Transaction or @c Snapshot the verb addresses, or the @c Database class an open builds,
     *  viewed. */
    PyObject* origin;

    /** The transaction the verb joins, or NULL. */
    ustore_transaction_t transaction;

    /** The snapshot the verb reads, at which collection names resolve too, or NULL. */
    ustore_snapshot_t snapshot;

    /** Whether the transaction records the keys its verbs touch. */
    ustore_watch_t watch;

    /** What a read sees: the head, the transaction under @c watch, or the snapshot. */
    ustore_view_t view;

    /** The executor running the call, viewed, or NULL for the calling thread. */
    Executor* executor;

    /** Whether the call answers once final or once submitted. */
    ustore_completion_t completion;
} ustore_py_context_t;

/** A predicate the caller passed a scan or a cursor, which the library may re-enter from several of
 *  the executor's threads at once, each entry taking the interpreter. */
typedef struct ustore_py_predicate_t {

    /** The callable asked per key or the @c Batch asked per page, held, or NULL for none. */
    PyObject* handler;
} ustore_py_predicate_t;

/** What every call keeps until it finishes, leading its verb's call: on the stack while it blocks, inside its
 *  @c Deferred once submitted. */
typedef struct ustore_py_call_t {

    /** The outcome the library finishes. */
    ustore_outcome_t outcome;

    /** The collection every task addresses, which the argument struct points into. */
    ustore_collection_id_t collection;

    /** The @c Arena the call's outputs land in, held, or NULL for a verb with none. */
    PyObject* arena;

    /** The generation the call advances @c arena to as it takes it, stamping its results. */
    uint64_t generation;

    /** The callable the progress trampoline re-enters, held, or NULL when the caller passed none. */
    PyObject* progress;

    /** Reports the callable hears at most, the last at completion, or zero for ten. */
    ustore_size_t progress_steps;

    /** The object whose slots the call writes into, held, or NULL for a verb writing none. */
    PyObject* result;

    /** The predicate a scan asks about the keys it lists. */
    ustore_py_predicate_t predicate;
} ustore_py_call_t;

/** How a verb runs a call it filled: the bytes its call takes, how it reaches the library, answers and lets go. */
typedef struct ustore_py_verb_t {

    /** Bytes of the verb's call, which leads with a @c ustore_py_call_t. */
    size_t call_bytes;

    /** Hands the C argument struct to the library, which copies it, with the thread state detached around it. */
    void (*submit)(void* arguments);

    /** Builds the answer of a call that succeeded out of its output slots, or raises. */
    PyObject* (*answer)(void* call);

    /** Lets go of whatever the fill gathered, the arena included. */
    void (*release)(void* call);
} ustore_py_verb_t;

/** A deferred call owning everything the library touches until it finishes, the object being the allocation, so
 *  nothing it points into ever moves. */
typedef struct Deferred {

    /** The object header every instance holds, sized in bytes of the verb's call. */
    PyVarObject ob_base;

    /** How the call answers and lets go. */
    ustore_py_verb_t const* verb;

    /** The @c Database, @c Transaction or @c Snapshot the call addresses, or the @c Database class an open builds,
     *  held so the handles it names outlive the call. */
    PyObject* origin;

    /** Nonzero once a thread took the call to answer it, and let go of its inputs. */
    atomic_int answering;

    /** The answer, once the call finished without raising. */
    _Atomic(PyObject*) answer;

    /** The exception, once the call finished raising it. */
    _Atomic(PyObject*) raised;

    /** The verb's call, led by a @c ustore_py_call_t, which the outcome lives in. */
    uint64_t call[];
} Deferred;

/**
 *  @brief A batch of keys, and whatever storage gathering them needed.
 *
 *  A caller passing a contiguous buffer of 16-byte keys hands us the array outright and @c owned
 *  stays NULL; a caller passing a buffer of 64-bit integers or a sequence of keys gets them
 *  converted into the inline run, or into one allocation when the batch outgrows it.
 */
typedef struct ustore_py_keys_t {

    /** The keys, aliasing whichever storage the fields below name. */
    ustore_key_t* keys;

    /** Keys the batch holds. */
    size_t count;

    /** The heap block backing @c keys, or NULL when they sit inline or in a buffer. */
    ustore_key_t* owned;

    /** The buffer backing @c keys when the caller exported one. */
    Py_buffer buffer;

    /** Whether a buffer was viewed and must be released. */
    int viewed;

    /** The capsule, Arrow capsules or CUDA array keeping imported @c keys readable, or NULL. */
    PyObject* held;

    /** Storage for a batch that fits without the heap. */
    ustore_key_t inline_keys[ustore_py_keys_inline_k];
} ustore_py_keys_t;

/** Whether one value repeats for every task, or every task holds its own. */
typedef enum ustore_py_contents_spread_t {

    /** One value per task. */
    ustore_py_contents_per_task_k = 0,

    /** One value for every task, which the accessor repeats. */
    ustore_py_contents_broadcast_k = 1,
} ustore_py_contents_spread_t;

/**
 *  @brief The values one write batch hands the ABI as one strings view, every byte owned by the
 *      caller until the call finishes.
 *
 *  A tape passes as it is. Any other batch is viewed value by value into @c views, which an
 *  accessor reads, and its buffers stay exported for the whole call. A value is never @c None,
 *  since removals take a verb of their own.
 */
typedef struct ustore_py_contents_t {

    /** The values as the call passes them: the caller's tape, or an accessor over @c views. */
    ustore_strings_view_t view;

    /** The view of every viewed value, or of the one value every task repeats. */
    ustore_bytes_view_t* views;

    /** One exported buffer per viewed value, or the bytes and the offsets of a pair of buffers. */
    Py_buffer* buffers;

    /** Values the batch holds, one when it broadcasts. */
    size_t count;

    /** Buffers already exported, so a failure releases exactly those. */
    size_t viewed;

    /** Whether the values repeat for every task or stand one per task. */
    ustore_py_contents_spread_t spread;

    /** The capsules of the Arrow array whose tape the call reads, held until it ends, or NULL. */
    PyObject* held;

    /** The one heap block the views and the buffers share, or NULL when they sit inline. */
    void* block;

    /** Storage for the views of a batch that fits without the heap. */
    ustore_bytes_view_t inline_views[ustore_py_contents_inline_k];

    /** Storage for the buffers of a batch that fits without the heap. */
    Py_buffer inline_buffers[ustore_py_contents_inline_k];
} ustore_py_contents_t;

/**
 *  @brief The texts one batch hands the ABI: markup, names, attribute values or documents.
 *
 *  A tape passes as it is. A string travels as the UTF-8 bytes it caches, so the batch holds the one text or a tuple of
 *  every text until the call finishes, which no concurrent change to the caller's list can release, and a bytes-like
 *  object is viewed as it is.
 */
typedef struct ustore_py_texts_t {

    /** The views the ABI reads, one per task or one for every task, or the tape it reads. */
    ustore_py_contents_t contents;

    /** The one text or a tuple of every text, keeping every string alive, or NULL for a tape. */
    PyObject* held;
} ustore_py_texts_t;

/**
 *  @brief Spells one item that is neither a string, a bytes-like object nor None as the next view of the batch it
 *      joins, as a JSON document serializes a dict or a list.
 *  @param[in] object The item.
 *  @param[in] state What the gatherer's caller passed beside the serializer.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
typedef int (*ustore_py_text_serializer_t)(PyObject* object, void* state);

/**
 *  @brief One tape of values a read wrote into an arena, with its presences, viewed until it rewinds.
 *
 *  Exports the tape through the buffer protocol and slices one task's bytes out of it without copying, and every
 *  exported buffer stays valid until the next call naming the arena rewinds it.
 */
typedef struct Values {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The @c Arena the outputs live in, kept alive so they outlive every other name for them. */
    PyObject* arena;

    /** The arena generation this result was made under, stale once a later call names it. */
    uint64_t generation;

    /** Reads of @c __cuda_array_interface__, each holding the outputs until this object dies. */
    atomic_size_t cuda_array_interface_reads;

    /** One bit per task marking the present keys, or NULL for a read of no tasks. */
    ustore_octet_t const* presences;

    /** The values as the read wrote them, a tape of 32-bit or 64-bit offsets, zeroed for a read of no tasks. */
    ustore_strings_view_t tape;

    /** Tasks the read held. */
    size_t count;
} Values;

/**
 *  @brief The keys one batch scan or sample wrote into an arena, viewed until it rewinds.
 *
 *  A scan and a sample answer the same shape: a run of keys per task, laid end to end, with the
 *  @c count + 1 boundaries in front of them.
 */
typedef struct Keys {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The @c Arena the outputs live in, kept alive so they outlive every other name for them. */
    PyObject* arena;

    /** The arena generation this result was made under, stale once a later call names it. */
    uint64_t generation;

    /** Reads of @c __cuda_array_interface__, each holding the outputs until this object dies. */
    atomic_size_t cuda_array_interface_reads;

    /** One offset into @c tape per task, plus one closing the last run, or NULL for no tasks. */
    ustore_length_t const* offsets;

    /** The keys every task found, laid end to end. */
    ustore_key_t const* tape;

    /** One BM25 score per key when the scan's patterns held weights, or NULL. */
    float const* scores;

    /** Tasks the scan or sample held. */
    size_t count;

    /** The shape the whole tape exports: keys, then the sixteen bytes of each. */
    Py_ssize_t shape[2];

    /** The strides matching @c shape. */
    Py_ssize_t strides[2];
} Keys;

/** The keys one pull wrote into an arena, with their values when asked, viewed until it rewinds. */
typedef struct Page {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The @c Arena the keys live in, kept alive so they outlive every other name for them. */
    PyObject* arena;

    /** The arena generation this result was made under, stale once a later call names it. */
    uint64_t generation;

    /** Reads of @c __cuda_array_interface__, each holding the outputs until this object dies. */
    atomic_size_t cuda_array_interface_reads;

    /** The keys, in ascending order. */
    ustore_key_t const* keys;

    /** Keys the page holds. */
    size_t count;

    /** The @c Values of the keys, or None when the pull asked for none. */
    PyObject* values;

    /** The shape the keys export: keys, then the sixteen bytes of each. */
    Py_ssize_t shape[2];

    /** The strides matching @c shape. */
    Py_ssize_t strides[2];
} Page;

/**
 *  @brief The typed columns one gather wrote into an arena, viewed until it rewinds.
 *
 *  Every column holds one entry per document with three bitmaps beside it, and a string column
 *  holds offsets into its own strings, as one @c ustore_docs_column_view_t per field describes.
 */
typedef struct Columns {

    /** The object header every instance holds, sized in fields of trailing storage. */
    PyVarObject ob_base;

    /** The @c Arena the columns live in, kept alive so they outlive every other name for them. */
    PyObject* arena;

    /** The arena generation this result was made under, stale once a later call names it. */
    uint64_t generation;

    /** One view per field, inside the arena, or NULL for a gather of no fields. */
    ustore_docs_column_view_t const* columns;

    /** Fields the gather held, the columns of the result. */
    size_t fields_count;

    /** Documents the gather held, the rows of every column. */
    size_t docs_count;

    /** A tuple of the field names the gather read, which name the children of an Arrow export. */
    PyObject* fields;

    /** The type every field was converted into, owned by the object. */
    ustore_docs_field_type_t types[];
} Columns;

/**
 *  @brief The edges one batch of vertices connects to, written into an arena and viewed until it rewinds.
 *
 *  Every edge is three keys, the source, the target and the edge ID, laid end to end vertex after
 *  vertex, so the whole tape exports as an array of shape (edges, 3, 16) bytes. The trailing
 *  storage holds the edge offsets derived from the degrees once the read finished.
 */
typedef struct Neighborhoods {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The @c Arena the tape, the offsets and the degrees live in, kept alive so they outlive every other name for
     *  them. */
    PyObject* arena;

    /** The arena generation this result was made under, stale once a later call names it. */
    uint64_t generation;

    /** Reads of @c __cuda_array_interface__, each holding the outputs until this object dies. */
    atomic_size_t cuda_array_interface_reads;

    /** Three keys per edge, laid end to end vertex after vertex. */
    ustore_key_t const* tape;

    /** One offset per vertex into @c tape, counted in edges, plus one closing it, or NULL for a read of no vertices. */
    ustore_length_t const* offsets;

    /** The degree of every vertex, or @c ustore_vertex_degree_missing_k where it is absent. */
    ustore_vertex_degree_t const* degrees;

    /** Vertices the lookup held. */
    size_t count;

    /** The shape the whole tape exports: edges, the three keys of each, and the sixteen bytes of a key. */
    Py_ssize_t shape[3];

    /** The strides matching @c shape. */
    Py_ssize_t strides[3];
} Neighborhoods;

/**
 *  @brief A read-only window into an arena, which a @c memoryview is built over.
 *
 *  A view of one task holds its own shape and format while keeping the arena alive, so no slice
 *  or cast is needed and an empty run still exports its shape. Each buffer it exports stays valid
 *  until the next call naming the arena rewinds it.
 */
typedef struct Span {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The @c Arena the window lies in, kept alive for as long as this window is. */
    PyObject* arena;

    /** The arena generation this result was made under, stale once a later call names it. */
    uint64_t generation;

    /** The first byte of the window. */
    void const* data;

    /** The struct-module format of one item. */
    char const* format;

    /** Bytes one item takes. */
    Py_ssize_t itemsize;

    /** Dimensions the window has, one or two. */
    int ndim;

    /** Items along every dimension. */
    Py_ssize_t shape[2];

    /** Bytes between neighbours along every dimension. */
    Py_ssize_t strides[2];
} Span;

#pragma endregion Shared Types

#pragma region Failures

/**
 *  @brief Raises the exception the status of @p outcome maps onto.
 *  @param[in] outcome The outcome of one call, whose message is static and never freed.
 *  @return -1 with an exception set when the call failed, 0 otherwise.
 */
int ustore_py_raise_on_outcome(ustore_outcome_t* outcome);

/**
 *  @brief Raises the exception @p status maps onto, with a formatted message.
 *  @param[in] status What went wrong, which picks the exception.
 *  @param[in] format A @c PyUnicode_FromFormat template for the detail.
 *  @return -1 with an exception set, always.
 */
int ustore_py_raise(ustore_status_t status, char const* format, ...);

/**
 *  @brief Raises @p kind with a formatted message, keeping whatever is already raised as its
 *      cause, since the exporter's own diagnosis is more precise than any guess we could make.
 *  @param[in] kind The exception to raise.
 *  @param[in] format A @c PyUnicode_FromFormat template for the detail.
 *  @return -1 with an exception set, always.
 */
int ustore_py_raise_from_cause(PyObject* kind, char const* format, ...);

/**
 *  @brief Readies every exception type and adds it to @p module.
 *  @param[in,out] module The extension module under construction.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_register_errors(PyObject* module);

#pragma endregion Failures

#pragma region Arenas

/**
 *  @brief Reads the @c Arena @p object a call writes into, which rewinds it: every result over its
 *      previous outputs goes stale, and raises ValueError once read.
 *  @param[in] context The call, whose executor makes a fresh arena in RAM for a NULL or None.
 *  @param[out] arena A new reference to the @c Arena.
 *  @return 0 on success, -1 with an exception set for anything but an @c Arena.
 */
int ustore_py_arena_from_object(ustore_py_context_t const* context, PyObject* object, PyObject** arena);

/** Does what @c ustore_py_arena_from_object does for a verb whose answer reads the outputs on the
 *  host, raising DeviceError for an arena the host may not read. @c Keys and @c Neighborhoods take
 *  their shape from the arena, so only such an arena ever holds them. */
int ustore_py_readable_arena_from_object(ustore_py_context_t const* context, PyObject* object, PyObject** arena);

/** The C handle of the @c Arena @p arena. */
ustore_arena_t ustore_py_arena_handle(PyObject* arena);

#pragma endregion Arenas

#pragma region Verb Options

/** The knobs every verb accepts as keywords after its own arguments. */
typedef struct ustore_py_verb_options_t {

    /** The collection the tasks address. */
    ustore_collection_id_t collection;

    /** How durable the writes are once a call at the head finishes. */
    ustore_durability_t durability;
} ustore_py_verb_options_t;

/** Starts the shared options at the nil collection, which every engine refuses, and buffered writes, so a verb only
 *  overrides what a keyword names. */
void ustore_py_verb_options_init(ustore_py_verb_options_t* options);

/**
 *  @brief Reads one of the keywords every verb shares, leaving the rest to the caller, and passes
 *      over the arena, which @c ustore_py_arena_argument took.
 *  @param[in] context The receiver the verb runs through, at whose snapshot a collection name resolves.
 *  @param[in] name The keyword's name.
 *  @param[in] value The keyword's value.
 *  @param[out] options Where a recognized keyword lands.
 *  @return 1 when the keyword was consumed, 0 when it belongs to the verb, -1 on a failure.
 */
int ustore_py_verb_option_from_keyword(ustore_py_context_t const* context, PyObject* name, PyObject* value,
                                       ustore_py_verb_options_t* options);

/**
 *  @brief Walks the keywords of a verb that takes none of its own.
 *  @param[in] context The database and view the verb runs against.
 *  @param[in] arguments The fast-call arguments, positional ones first.
 *  @param[in] positional_arguments_count Positional arguments the call held.
 *  @param[in] keyword_names_tuple The keyword names, or NULL when none followed.
 *  @param[out] options Where every recognized keyword lands.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_verb_options_from_keywords(ustore_py_context_t const* context, PyObject* const* arguments,
                                         Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple,
                                         ustore_py_verb_options_t* options);

/**
 *  @brief Walks a verb's keywords, reading shared ones and viewing those its own @p names lists.
 *  @param[in] names The keywords of the verb's own, ended by NULL.
 *  @param[out] options Where every shared keyword lands.
 *  @param[out] values One viewed value per name, NULL where it is missing or None.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_verb_keywords_from_arguments(ustore_py_context_t const* context, PyObject* const* arguments,
                                           Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple,
                                           char const* const* names, ustore_py_verb_options_t* options,
                                           PyObject** values);

#pragma endregion Verb Options

#pragma region Shared Helpers

/**
 *  @brief Fills @p context from a @c Database, @c Transaction, @c Snapshot, @c On or @c DeferredOn.
 *  @param[in] self The receiver the verb was reached through.
 *  @param[out] context What the verb addresses and how it runs.
 *  @return 0 on success, -1 with an exception set when a handle or the executor is closed.
 */
int ustore_py_context_from_object(PyObject* self, ustore_py_context_t* context);

/** The executor handle @p context runs its calls on, or NULL for the calling thread. */
ustore_executor_t ustore_py_context_executor(ustore_py_context_t const* context);

/**
 *  @brief Refuses a write through a snapshot, which only reads.
 *  @return 0 when @p context may write, or -1 with a @c TypeError set.
 */
int ustore_py_context_writable(ustore_py_context_t const* context);

/**
 *  @brief Refuses @p operation on a deferred receiver, naming the flat verb that does the same.
 *  @return 0 when @p context blocks, or -1 with a @c TypeError set.
 */
int ustore_py_context_blocking(ustore_py_context_t const* context, char const* operation, char const* instead);

/**
 *  @brief Opens the storage of one call: @p stack when @p context blocks, or the trailing storage of a new
 *      @c Deferred otherwise.
 *  @param[in] stack The caller's storage of @c verb->call_bytes, used while the call blocks.
 *  @return The zeroed call, or NULL with an exception set.
 */
void* ustore_py_call_open(ustore_py_context_t const* context, ustore_py_verb_t const* verb, void* stack);

/**
 *  @brief Runs a filled call: blocking, answering once it is final, or submitted, answering its @c Deferred at once.
 *  @param[in] arguments The C argument struct on the caller's stack, pointing into @p call, which submission copies.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_call_run(ustore_py_context_t const* context, ustore_py_verb_t const* verb, void* call,
                             void* arguments);

/**
 *  @brief Lets go of a call whose fill failed before it was submitted, keeping the exception set.
 *  @return NULL, always.
 */
PyObject* ustore_py_call_discard(ustore_py_context_t const* context, ustore_py_verb_t const* verb, void* call);

/** Lets go of the arena, the callables and the slots the header of a call holds. */
void ustore_py_call_release(ustore_py_call_t* call);

/** Answers None, for a call whose only answer is its success. */
PyObject* ustore_py_call_answer_none(void* call);

/**
 *  @brief Reads the @c progress keyword of a verb, viewing the callable for the call to hold
 *      once it opens.
 *  @param[in] object A callable taking the units finished and the units in all, or None.
 *  @param[out] progress The callable, viewed, or NULL for None.
 *  @return 0 on success, -1 with a @c TypeError set when @p object is neither callable nor None.
 */
int ustore_py_progress_from_object(PyObject* object, PyObject** progress);

/** The trampoline a verb registers with @p call as its state, or a zeroed one when the call holds
 *  no progress callable. */
ustore_progress_t ustore_py_progress(ustore_py_call_t* call);

/**
 *  @brief Reads @p object, a callable asked per key, a @c Batch or None, as the predicate of a
 *      scan or a cursor.
 *  @param[out] handler The object, viewed, or NULL for None.
 *  @return 0 on success, -1 with a @c TypeError set otherwise.
 */
int ustore_py_predicate_from_object(PyObject* object, PyObject** handler);

/** The C predicate re-entering what @p predicate holds: cheap per key for a callable, at the cost
 *  a @c Batch carries for one; zeroed when it holds none. */
ustore_predicate_t ustore_py_predicate_of(ustore_py_predicate_t* predicate);

/**
 *  @brief Reads one UUID from a `uuid.UUID`, 16 raw bytes, canonical UUID text or a non-negative integer.
 *  @param[in] object The identifier in any of those spellings.
 *  @param[out] uuid The sixteen bytes it spells, an integer big-endian as `uuid.UUID(int=n)` spells it.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_uuid_from_object(PyObject* object, ustore_uuid_t* uuid);

/**
 *  @brief Builds the `uuid.UUID` whose bytes are @p uuid.
 *  @param[in] uuid The sixteen bytes, in the order they are stored.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_uuid_to_object(ustore_uuid_t const* uuid);

/**
 *  @brief Reads one key from any spelling @c ustore_py_uuid_from_object accepts.
 *  @param[in] object The key.
 *  @param[out] key The key the ABI addresses.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_key_from_object(PyObject* object, ustore_key_t* key);

/**
 *  @brief Whether @p object spells one key rather than a batch of them.
 *
 *  A `uuid.UUID`, a string and a run of raw bytes are one key although the latter two are
 *  sequences, while an integer is one key unless it is also a sequence, as an array is.
 */
int ustore_py_is_one_key(PyObject* object);

/**
 *  @brief Gathers a batch of keys from a buffer of 16-byte keys, a buffer of 64-bit integers, or a sequence.
 *  @param[in] object The keys, as a contiguous buffer of either layout or a sequence of keys.
 *  @param[out] batch The keys and whatever storage gathering them needed.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_keys_from_object(PyObject* object, ustore_executor_t executor, ustore_py_keys_t* batch);

/**
 *  @brief Gathers one key or a batch of them, the way `view[key]` and `view[[keys]]` differ.
 *  @param[in] object One key in any spelling, or a batch as @c ustore_py_keys_from_object reads it.
 *  @param[out] batch The keys, one inline for a single key.
 *  @return 1 for one key, 0 for a batch, or -1 with an exception set.
 */
int ustore_py_keys_from_subscript(PyObject* object, ustore_executor_t executor, ustore_py_keys_t* batch);

/**
 *  @brief Releases whatever @c ustore_py_keys_from_object acquired.
 *  @param[in,out] batch The batch to release.
 */
void ustore_py_keys_release(ustore_py_keys_t* batch);

/** A strings view whose accessor writes @p views[i] for string @c i, reading only memory the call keeps in place. */
ustore_strings_view_t ustore_py_strings_each(ustore_bytes_view_t const* views);

/**
 *  @brief Reads the fields and the types of the columns a gather or a docs cursor asks for, one
 *      type for every field or one per field, refusing a type with no column layout.
 *  @param[in] option The keyword @p types came in, as a refusal names it.
 *  @param[out] fields_held A tuple of the field names, keeping alive the UTF-8 bytes @p
 *      views point into.
 *  @param[out] views One view per field, freed with @c PyMem_Free.
 *  @param[out] types_out One type per field, freed with @c PyMem_Free.
 *  @return 0 on success, -1 with an exception set otherwise, leaving what it allocated to
 *      the caller's release.
 */
int ustore_py_columns_request(PyObject* fields, PyObject* types, char const* option, PyObject** fields_held,
                              ustore_bytes_view_t** views, ustore_docs_field_type_t** types_out, size_t* count);

/**
 *  @brief A new @c Columns over the columns a gather or a docs pull wrote into @p arena.
 *  @param[in] types The type of every field, copied into the result.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_columns_new(PyObject* arena, uint64_t generation, ustore_docs_column_view_t const* columns,
                                PyObject* fields, ustore_docs_field_type_t const* types, size_t fields_count,
                                size_t docs_count);

/** The schema and array capsules of one struct pointing at the columns @p self views, wherever
 *  its arena lives. */
PyObject* ustore_py_columns_arrow_capsules(Columns* self);

/** A strings view whose accessor writes @p view for every string, which is how one string reaches every task. */
ustore_strings_view_t ustore_py_strings_repeated(ustore_bytes_view_t const* view);

/** The bytes of string @p index of a tape a call wrote, whichever width its offsets take. */
ustore_bytes_view_t ustore_py_tape_string(ustore_strings_view_t const* tape, size_t index);

/** Bytes the first @p count strings of a tape span, zero when the call wrote no offsets. */
ustore_size_t ustore_py_tape_bytes(ustore_strings_view_t const* tape, size_t count);

/**
 *  @brief Views the bytes of one value into the next view of @p batch.
 *  @param[in] object The value, as anything exporting a buffer.
 *  @param[out] batch The batch the viewed value joins.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_contents_view(PyObject* object, ustore_py_contents_t* batch);

/**
 *  @brief Sizes @p batch for @p count values, laying their views inline or in one heap block, and points its strings
 *      view at them.
 *  @param[out] batch The batch to prepare, which must stay in place until it is released.
 *  @param[in] count Values the batch will hold.
 *  @param[in] spread Whether they stand one per task or one value repeats for every task.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_contents_reserve(ustore_py_contents_t* batch, size_t count, ustore_py_contents_spread_t spread);

/**
 *  @brief Reads @p object as a tape the call passes as it is: an object exporting an Arrow `binary`, `large_binary`,
 *      `string` or `large_string` array, or a `(data, offsets)` tuple of buffers whose offsets are unsigned 32-bit or
 *      64-bit integers.
 *  @param[out] batch The batch holding the tape and whatever keeps it alive.
 *  @return 1 for a tape, 0 for anything else, or -1 with an exception set.
 */
int ustore_py_contents_from_tape(PyObject* object, ustore_executor_t executor, ustore_py_contents_t* batch);

/**
 *  @brief Releases every buffer @p batch viewed, the block they shared and the tape it held.
 *  @param[in,out] batch The batch to release.
 */
void ustore_py_contents_release(ustore_py_contents_t* batch);

/**
 *  @brief Gathers a tape, a sequence of texts, or one text for every task, where a string, a bytes-like object and a
 *      dict are each one text rather than a sequence of characters, bytes or keys.
 *  @param[in] object The texts, each a @c str or a bytes-like object, or an item @p serializer spells.
 *  @param[in] argument The argument to name in a failure.
 *  @param[in] serializer How an item of any other type joins the batch, or NULL to refuse it.
 *  @param[in] state What @p serializer is called with.
 *  @param[out] texts The batch, released on a failure.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_texts_from_object(PyObject* object, char const* argument, ustore_py_text_serializer_t serializer,
                                void* state, ustore_py_texts_t* texts);

/**
 *  @brief Releases whatever @c ustore_py_texts_from_object acquired.
 *  @param[in,out] texts The batch to release.
 */
void ustore_py_texts_release(ustore_py_texts_t* texts);

/**
 *  @brief A new @c Values over the tape a read of @p count tasks wrote into @p arena.
 *  @param[in] presences The presence bits, or NULL for a tape whose every value is present, as a cursor writes one.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_values_new(PyObject* arena, uint64_t generation, ustore_octet_t const* presences,
                               ustore_strings_view_t const* tape, size_t count);

/** Whether task @p task_index found its key, as Arrow presence bits address it, least significant first. */
int ustore_py_present(ustore_octet_t const* presences, size_t task_index);

/**
 *  @brief A new @c Keys over the runs a scan or sample of @p count tasks wrote into @p arena.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_keys_new(PyObject* arena, uint64_t generation, ustore_length_t const* offsets,
                             ustore_key_t const* tape, size_t count, float const* scores);

/**
 *  @brief Builds a read-only @c memoryview over memory a call wrote into @p arena, valid until
 *      the next call naming the arena rewinds it.
 *  @param[in] arena The @c Arena holding the memory, which the view holds a reference to.
 *  @param[in] data The first byte of the window, which may be NULL for an empty one.
 *  @param[in] format The struct-module format of one item.
 *  @param[in] itemsize Bytes one item takes.
 *  @param[in] ndim Dimensions the window has, one or two.
 *  @param[in] shape Items along every dimension.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_span_view(PyObject* arena, uint64_t generation, void const* data, char const* format,
                              Py_ssize_t itemsize, int ndim, Py_ssize_t const* shape);

/**
 *  @brief Fills a read-only buffer over memory @p owner keeps alive, honouring what @p flags ask for.
 *  @param[out] view The buffer to fill.
 *  @param[in] owner The object exporting it, which the buffer holds a reference to.
 *  @param[in] data The first byte, which may be NULL for an empty buffer.
 *  @param[in] format The struct-module format of one item.
 *  @param[in] itemsize Bytes one item takes.
 *  @param[in] ndim Dimensions the buffer has.
 *  @param[in] shape Items along every dimension, which must outlive the buffer.
 *  @param[in] strides Bytes between neighbours along every dimension, which must outlive the buffer.
 *  @param[in] flags What the consumer asked for.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_buffer_fill(Py_buffer* view, PyObject* owner, void const* data, char const* format, Py_ssize_t itemsize,
                          int ndim, Py_ssize_t* shape, Py_ssize_t* strides, int flags);

/**
 *  @brief Reads a non-negative count from an object CPython can index.
 *  @param[in] object The count.
 *  @param[in] field The keyword to name in a failure.
 *  @param[out] value The count read.
 *  @return 0 on success, -1 raising InvalidArgumentError for a negative count, or OverflowError for
 *      one past the range.
 */
int ustore_py_size_from_object(PyObject* object, char const* field, size_t* value);

/**
 *  @brief Reads the one optional argument of a verb, given after its required ones by position or as @p keyword.
 *  @param[in] verb The method's name, as a failure should read it.
 *  @param[in] positional_arguments_count Positional arguments the call held.
 *  @param[in] keyword_names_tuple The keyword names, or NULL when none followed.
 *  @param[in] required_positional Positional arguments the verb fixes before the optional one.
 *  @param[in] keyword The name the optional argument goes by.
 *  @param[out] argument The argument, left untouched when the call held none.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_optional_argument(char const* verb, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                PyObject* keyword_names_tuple, Py_ssize_t required_positional, char const* keyword,
                                PyObject** argument);

/**
 *  @brief Checks a fast-call's shape, takes its optional arena and reports how many keywords came.
 *  @param[in] verb The method's name, as a failure should read it.
 *  @param[in] arguments The fast-call arguments, positional ones first.
 *  @param[in] positional_arguments_count Positional arguments the call held.
 *  @param[in] keyword_names_tuple The keyword names, or NULL when none followed.
 *  @param[in] required_positional Positional arguments the verb fixes before the arena.
 *  @param[out] arena The arena, given after them or by name, untouched when the call held none, or
 *      NULL for a verb that takes none.
 *  @return The keyword count, the arena's included, or -1 with an exception set for a wrong shape.
 */
Py_ssize_t ustore_py_arena_argument(char const* verb, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                    PyObject* keyword_names_tuple, Py_ssize_t required_positional, PyObject** arena);

/** Does what @c ustore_py_arena_argument does for a verb that takes no arena. */
Py_ssize_t ustore_py_keyword_names_count_checked(char const* verb, Py_ssize_t positional_arguments_count,
                                                 PyObject* keyword_names_tuple, Py_ssize_t required_positional);

#pragma endregion Shared Helpers

#pragma region Names

/** What a lookup of a collection name found. */
typedef enum ustore_py_naming_t {

    /** The name addresses the collection written to @c collection. */
    ustore_py_naming_found_k = 0,

    /** No collection holds the name. */
    ustore_py_naming_missing_k = 1,

    /** The lookup failed and an exception is set. */
    ustore_py_naming_failed_k = 2,
} ustore_py_naming_t;

/**
 *  @brief Reads the collection a name was given at the snapshot of @p context, or at the head without one.
 *
 *  The lookup runs on the calling thread whatever executor the receiver names, so a deferred call
 *  never waits behind the calls submitted before it to learn its collection.
 *
 *  @param[in] context The receiver to resolve through.
 *  @param[in] name The name's bytes, which need no null terminator.
 *  @param[in] length The name's length in bytes.
 *  @param[out] collection The identifier the name addresses, untouched unless the name was found.
 *  @param[out] modality What the collection holds, or NULL when the caller does not ask.
 *  @return Whether the name was found, missing, or could not be looked up.
 */
ustore_py_naming_t ustore_py_collection_named(ustore_py_context_t const* context, char const* name, size_t length,
                                              ustore_collection_id_t* collection, ustore_modality_t* modality);

/**
 *  @brief Reads the collection an argument names, accepting an ID or a name.
 *  @param[in] context The receiver to resolve a name through.
 *  @param[in] object The collection, as a `uuid.UUID` ID or a string name.
 *  @param[out] collection The identifier the argument addresses.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_collection_from_object(ustore_py_context_t const* context, PyObject* object,
                                     ustore_collection_id_t* collection);

/**
 *  @brief Lists the names of collections at the head in the order of their text, up to @p limit of them.
 *  @param[in] context The database to list.
 *  @param[in] after The smallest name listed, or NULL to start at the first one.
 *  @param[in] after_length The length of @p after in bytes.
 *  @param[in] limit Most names the walk returns.
 *  @param[in] arena The @c Arena the listing lands in, held for the call.
 *  @return A new tuple of names, or NULL with an exception set.
 */
PyObject* ustore_py_collection_names(ustore_py_context_t const* context, char const* after, size_t after_length,
                                     size_t limit, PyObject* arena);

/**
 *  @brief Answers the @c Collection a receiver addresses by name, as `db['movies']` does.
 *  @param[in] view The @c Database, @c Transaction, @c Snapshot, @c On or @c DeferredOn indexed.
 *  @param[in] name The collection's name.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_collection_subscript(PyObject* view, PyObject* name);

#pragma endregion Names

#pragma region Verb Cores

/** Whether a read runs to the end of every value or stops after a limit. */
typedef enum ustore_py_read_extent_t {

    /** Every value reads to its end. */
    ustore_py_read_to_end_k = 0,

    /** Every value reads at most the limit. */
    ustore_py_read_limited_k = 1,
} ustore_py_read_extent_t;

/** A read of the values or the documents of a batch of keys, which its caller gathers in place. */
typedef struct ustore_py_read_call_t {

    /** What the call keeps until it finishes: the outcome and the arena holding the tape. */
    ustore_py_call_t kept;

    /** The keys to read. */
    ustore_py_keys_t keys;

    /** The top-level key or JSON Pointer a read of documents reads inside each, held, or NULL. */
    PyObject* field;

    /** The UTF-8 bytes @c field caches, which the accessor repeats for every key. */
    ustore_bytes_view_t field_view;

    /** Byte offset into every value the read starts at, which zero leaves whole. */
    ustore_length_t offset;

    /** Bytes of every value to read from @c offset, used when @c extent says it is limited. */
    ustore_length_t limit;

    /** Whether @c limit clips every value, or the read runs to the end of each. */
    ustore_py_read_extent_t extent;

    /** The one key a subscript named, held, whose absence raises @c KeyError, or NULL for a batch. */
    PyObject* subscript;

    /** Output slot for the presence bits, inside the arena. */
    ustore_octet_t const* presences;

    /** Output slot for the tape of values, inside the arena. */
    ustore_strings_view_t values;
} ustore_py_read_call_t;

/** A read of values answering the @c Values over its arena, as `read` does. */
extern ustore_py_verb_t const ustore_py_read_verb;

/** A read of values answering copies, as `Collection.blobs` does: bytes for a subscript, raising @c KeyError where
 *  the key is absent, or a list with None in place of every absent key. */
extern ustore_py_verb_t const ustore_py_read_copies_verb;

/** A read of values answering a dict of every key it read onto a copy of its value or None, as `Collection.sample`
 *  does. */
extern ustore_py_verb_t const ustore_py_read_drawn_verb;

/** Answers the @c Values a read of values or documents wrote into its arena. */
PyObject* ustore_py_read_answer_values(void* call);

/** Answers copies of what a read of values or documents wrote, as @c ustore_py_read_copies_verb spells them. */
PyObject* ustore_py_read_answer_copies(void* call);

/** Answers a dict of every key a read of values or documents was handed onto a copy of what it read or None. */
PyObject* ustore_py_read_answer_drawn(void* call);

/** Lets go of the keys, the field, the subscript and the arena of a read. */
void ustore_py_read_release(void* call);

/**
 *  @brief Reads the keys gathered into @p call: the core of `read`, of `Collection.blobs[key]` and of
 *      `Collection.sample`.
 *  @param[in] context The receiver the read runs through.
 *  @param[in] options The collection and knobs the read holds.
 *  @param[in] verb How the read answers, the verb @p call was opened with.
 *  @param[in,out] call What @c ustore_py_call_open answered, its keys gathered and its subscript set for one key.
 *  @param[in] arena The @c Arena the outputs land in, held here.
 *  @return The answer of @p verb, or its @c Deferred; NULL with an exception set otherwise.
 */
PyObject* ustore_py_values_read(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                                ustore_py_verb_t const* verb, ustore_py_read_call_t* call, PyObject* arena);

/**
 *  @brief Reads whether one key is present into a one-off arena: the core of `contains` and of
 *      `key in Collection.blobs`.
 *  @return True or False, or the @c Deferred of either, or NULL with an exception set.
 */
PyObject* ustore_py_value_contains(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                                   ustore_key_t const* key);

/**
 *  @brief Reads whether one document is present into a one-off arena: the core of `key in Collection.docs`.
 *  @return True or False, or the @c Deferred of either, or NULL with an exception set.
 */
PyObject* ustore_py_document_contains(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                                      ustore_key_t const* key);

/**
 *  @brief Gathers the values of a batch write, broadcasting one value to every key.
 *  @param[in] object The values: a sequence, or one buffer to broadcast.
 *  @param[in] count Keys the batch holds.
 *  @param[out] batch The viewed runs the ABI reads, and the layout they travel with.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_contents_from_object(PyObject* object, ustore_executor_t executor, size_t count,
                                   ustore_py_contents_t* batch);

/** An upsert of a batch of values, which its caller gathers in place. */
typedef struct ustore_py_write_call_t {

    /** What the call keeps until it finishes. */
    ustore_py_call_t kept;

    /** The keys to write. */
    ustore_py_keys_t keys;

    /** The viewed values, one per key or one for every key. */
    ustore_py_contents_t contents;
} ustore_py_write_call_t;

/** How a write runs. */
extern ustore_py_verb_t const ustore_py_write_verb;

/**
 *  @brief Upserts the values gathered into @p call: the core of `write`, `set` and `Collection.blobs[key] = value`.
 *  @return None, or the @c Deferred of it, or NULL with an exception set.
 */
PyObject* ustore_py_values_write(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                                 ustore_py_write_call_t* call);

/** A removal of a batch of keys, which its caller gathers in place. */
typedef struct ustore_py_remove_call_t {

    /** What the call keeps until it finishes. */
    ustore_py_call_t kept;

    /** The keys to remove, or the inclusive starts of ranges when @c ends holds any. */
    ustore_py_keys_t keys;

    /** The exclusive ends of the ranges to remove, one per key, or empty to remove keys alone. */
    ustore_py_keys_t ends;
} ustore_py_remove_call_t;

/** How a removal runs. */
extern ustore_py_verb_t const ustore_py_remove_verb;

/**
 *  @brief Gathers a batch's exclusive range ends, one key or one per start, as @p starts were.
 *  @param[in] object The ends, or NULL for none, which leaves @p ends empty.
 *  @return 0 on success, -1 with an exception set when they fail to read or count unlike @p starts.
 */
int ustore_py_ends_from_object(PyObject* object, ustore_executor_t executor, ustore_py_keys_t const* starts,
                               ustore_py_keys_t* ends);

/** The view of @p ends, or a zeroed one when it holds none. */
ustore_keys_view_t ustore_py_ends_view(ustore_py_keys_t const* ends);

/**
 *  @brief Removes the keys gathered into @p call with their values, or the documents when @p modality is docs: the
 *      core of `remove`, `docs_remove` and of `del` on every view.
 *  @return None, or the @c Deferred of it, or NULL with an exception set.
 */
PyObject* ustore_py_values_remove(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                                  ustore_modality_t modality, ustore_py_remove_call_t* call);

/**
 *  @brief Lists up to @p wanted keys from @p start upwards through the scan of @p modality: the core of `scan`,
 *      `docs_scan`, `graph_scan_vertices` and of `Collection.scan`.
 *  @param[in] mode In what order the keys come.
 *  @param[in] progress The callable the scan reports to, viewed, or NULL for none.
 *  @param[in] arena The @c Arena the keys land in, held here.
 *  @return A new @c Keys of one task, or its @c Deferred, or NULL with an exception set.
 */
PyObject* ustore_py_keys_scan(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                              ustore_modality_t modality, ustore_key_t const* start, size_t wanted,
                              ustore_scan_mode_t mode, PyObject* progress, PyObject* arena);

/** Parses the arguments of one scan, as @c scan takes them, and runs it through the scan of @p modality: the body of
 *  @c scan, @c docs_scan, @c pages_scan and @c graph_scan_vertices, whose name @p name spells. */
PyObject* ustore_py_api_scan_of(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                PyObject* keyword_names_tuple, char const* name, ustore_modality_t modality);

/**
 *  @brief Draws up to @p wanted keys at random through the sample of @p modality: the core of `sample`,
 *      `docs_sample`, `Collection.sample_keys` and `Collection.sample`.
 *  @param[in] arena The @c Arena the keys land in, held here.
 *  @return A new @c Keys of one task, or its @c Deferred, or NULL with an exception set.
 */
PyObject* ustore_py_keys_sample(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                                ustore_modality_t modality, size_t wanted, PyObject* arena);

/** Parses the arguments of one sample, as `sample` takes them, and runs it through the sample of @p modality: the
 *  body of `sample` and `docs_sample`, whose name @p name spells. */
PyObject* ustore_py_api_sample_of(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple, char const* name, ustore_modality_t modality);

/** Parses the arguments of one measurement, as @c measure takes them, and runs it through the
 *  measurement of @p modality: the body of @c measure, @c docs_measure, @c pages_measure and
 *  @c graph_measure_vertices, whose name @p name spells. */
PyObject* ustore_py_api_measure_of(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple, char const* name, ustore_modality_t modality);

/** How a write takes its documents. */
typedef enum ustore_py_documents_spelling_t {

    /** As `docs_write` and `Collection.docs_json` take them: JSON text or bytes, or a dict or list to serialize. */
    ustore_py_documents_as_json_k = 0,

    /** As `Collection.docs` takes them: one Python object per key, serialized whole. */
    ustore_py_documents_as_objects_k = 1,
} ustore_py_documents_spelling_t;

/** A read of documents answering the @c Values over its arena, as `docs_read` does. */
extern ustore_py_verb_t const ustore_py_docs_read_verb;

/** A read of documents answering copies of their JSON text, as `Collection.docs_json` does. */
extern ustore_py_verb_t const ustore_py_docs_read_copies_verb;

/** A read of documents answering a dict of every key it read onto a copy of its JSON or None, as `Collection.sample`
 *  does over documents. */
extern ustore_py_verb_t const ustore_py_docs_read_drawn_verb;

/** A read of documents answering them parsed into Python objects, as `Collection.docs` does. */
extern ustore_py_verb_t const ustore_py_docs_read_objects_verb;

/**
 *  @brief Reads the documents gathered into @p call: the core of `docs_read` and of `Collection.docs[key]`.
 *  @param[in] type How every value is spelled, JSON text or a printed string.
 *  @param[in] verb How the read answers, the verb @p call was opened with.
 *  @param[in,out] call What @c ustore_py_call_open answered, its keys gathered, and its field and subscript set as the
 *      caller wants them.
 *  @param[in] arena The @c Arena the outputs land in, held here.
 *  @return The answer of @p verb, or its @c Deferred; NULL with an exception set otherwise.
 */
PyObject* ustore_py_docs_read(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                              ustore_docs_field_type_t type, ustore_py_verb_t const* verb, ustore_py_read_call_t* call,
                              PyObject* arena);

/**
 *  @brief Upserts whole documents, blocking: the core of `Collection.docs[key] = document`.
 *  @param[in] documents The documents, spelled as @p spelling says.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
int ustore_py_docs_upsert(ustore_py_context_t const* context, ustore_py_verb_options_t const* options,
                          ustore_key_t const* keys, size_t count, PyObject* documents,
                          ustore_py_documents_spelling_t spelling);

/**
 *  @brief The Python value of @p value: dict, list, str, int, float, bool or None.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_object_from_json(yyjson_val* value);

/**
 *  @brief Serializes @p object into @p document: dict, list, tuple, str, int, float, bool or None.
 *  @param[out] value The value built inside @p document.
 *  @return 0 on success, or -1 with a Python error for a type JSON cannot hold.
 */
int ustore_py_json_from_object(PyObject* object, yyjson_mut_doc* document, yyjson_mut_val** value);

#pragma endregion Verb Cores

#pragma region Verbs

extern char const doc_read[];
extern char const doc_write[];
extern char const doc_scan[];
extern char const doc_scan_batch[];
extern char const doc_sample[];
extern char const doc_sample_batch[];
extern char const doc_measure[];
extern char const doc_cursor[];
extern char const doc_next[];
extern char const doc_docs_cursor[];
extern char const doc_graph_vertices_cursor[];
extern char const doc_get[];
extern char const doc_set[];
extern char const doc_remove[];
extern char const doc_contains[];
extern char const doc_docs_write[];
extern char const doc_docs_read[];
extern char const doc_docs_gist[];
extern char const doc_docs_gather[];
extern char const doc_docs_remove[];
extern char const doc_docs_scan[];
extern char const doc_docs_sample[];
extern char const doc_docs_measure[];
extern char const doc_strings_write[];
extern char const doc_strings_remove[];
extern char const doc_strings_read[];
extern char const doc_strings_scan[];
extern char const doc_strings_sample[];
extern char const doc_strings_measure[];
extern char const doc_graph_read_edges[];
extern char const doc_graph_degrees[];
extern char const doc_graph_contains[];
extern char const doc_graph_write_edges[];
extern char const doc_graph_remove_edges[];
extern char const doc_graph_write_vertices[];
extern char const doc_graph_remove_vertices[];
extern char const doc_graph_scan_vertices[];
extern char const doc_graph_sample_vertices[];
extern char const doc_graph_measure_vertices[];
extern char const doc_pages_import[];
extern char const doc_pages_insert[];
extern char const doc_pages_remove[];
extern char const doc_pages_move[];
extern char const doc_pages_splice[];
extern char const doc_pages_set_attributes[];
extern char const doc_pages_remove_attributes[];
extern char const doc_pages_read[];
extern char const doc_pages_scan[];
extern char const doc_pages_sample[];
extern char const doc_pages_measure[];
extern char const doc_pages_cursor[];
extern char const doc_changes_cursor[];
extern char const doc_import_arrow[];
extern char const doc_ingest_arrow[];

PyObject* ustore_py_api_read(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                             PyObject* keyword_names_tuple);
PyObject* ustore_py_api_write(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                              PyObject* keyword_names_tuple);
PyObject* ustore_py_api_scan(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                             PyObject* keyword_names_tuple);
PyObject* ustore_py_api_scan_batch(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple);
PyObject* ustore_py_api_sample(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                               PyObject* keyword_names_tuple);
PyObject* ustore_py_api_sample_batch(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_measure(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_cursor(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                    PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_vertices_cursor(PyObject* self, PyObject* const* arguments,
                                              Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_cursor(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                               PyObject* keyword_names_tuple);
PyObject* ustore_py_api_next(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                             PyObject* keyword_names_tuple);
PyObject* ustore_py_api_changes_cursor(PyObject* self, PyObject* const* arguments,
                                       Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_get(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                            PyObject* keyword_names_tuple);
PyObject* ustore_py_api_set(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                            PyObject* keyword_names_tuple);
PyObject* ustore_py_api_remove(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                               PyObject* keyword_names_tuple);
PyObject* ustore_py_api_contains(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                 PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_write(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_read(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_gist(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_gather(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                    PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_remove(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                    PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_scan(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_sample(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                    PyObject* keyword_names_tuple);
PyObject* ustore_py_api_docs_measure(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_strings_write(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                      PyObject* keyword_names_tuple);
PyObject* ustore_py_api_strings_remove(PyObject* self, PyObject* const* arguments,
                                       Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_strings_read(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_strings_scan(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_strings_sample(PyObject* self, PyObject* const* arguments,
                                       Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_strings_measure(PyObject* self, PyObject* const* arguments,
                                        Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_read_edges(PyObject* self, PyObject* const* arguments,
                                         Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_degrees(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                      PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_contains(PyObject* self, PyObject* const* arguments,
                                       Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_write_edges(PyObject* self, PyObject* const* arguments,
                                          Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_remove_edges(PyObject* self, PyObject* const* arguments,
                                           Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_write_vertices(PyObject* self, PyObject* const* arguments,
                                             Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_remove_vertices(PyObject* self, PyObject* const* arguments,
                                              Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_scan_vertices(PyObject* self, PyObject* const* arguments,
                                            Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_sample_vertices(PyObject* self, PyObject* const* arguments,
                                              Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_graph_measure_vertices(PyObject* self, PyObject* const* arguments,
                                               Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_import(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_insert(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_remove(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_move(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_splice(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_set_attributes(PyObject* self, PyObject* const* arguments,
                                             Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_remove_attributes(PyObject* self, PyObject* const* arguments,
                                                Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_read(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_scan(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_sample(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_measure(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                      PyObject* keyword_names_tuple);
PyObject* ustore_py_api_pages_cursor(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_import_arrow(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);
PyObject* ustore_py_api_ingest_arrow(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                     PyObject* keyword_names_tuple);

/**
 *  @brief Exports @p collection through what @p context reads as an @c arrow_array_stream capsule, whose destructor
 *      releases the stream unless a consumer moved it out.
 *  @return A new reference, or NULL with an exception set.
 */
PyObject* ustore_py_stream_export(ustore_py_context_t const* context, ustore_collection_id_t collection);

#pragma endregion Verbs

#ifdef __cplusplus
}
#endif

#endif // UNUM_USTORE_PYTHON_LIB_H
