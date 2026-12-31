/**
 *  @file python/types.c
 *  @author Ash Vardanian
 *  @date September 16, 2026
 *  @brief The vocabulary every modality shares: failures, arenas, batches, result tapes, executors and deferred
 *      calls.
 *
 *  Keys, values and the arenas holding them live here rather than inside any one modality, so a
 *  tape a binary read exported is the very object a later verb can slice, because there is one
 *  definition and one address. Every call runs through one driver here too, which keeps a blocking
 *  call on the stack and a deferred one inside its @c Deferred.
 */
#include "lib.h"

/** What one exported capsule keeps until its consumer deletes it: the buffer pinning the arena and
 *  the geometry. */
typedef struct dlpack_export_t {

    /** The tensor as the consumer asked for it, legacy or versioned. */
    union {
        DLManagedTensor legacy;
        DLManagedTensorVersioned versioned;
    } managed;

    /** The buffer the exporter answered, held until released. */
    Py_buffer view;

    /** The stream the consumer's kernels read the tensor on, which the arena's stream follows
     *  before the export releases the outputs, or NULL when the consumer named none. */
    void* consumer_stream;

    /** The next export on the arena's @c unfollowed stack, once this one waits there. */
    struct dlpack_export_t* next;

    /** Items along every dimension. */
    int64_t shape[3];

    /** Items between neighbours along every dimension. */
    int64_t strides[3];
} dlpack_export_t;

/** Whether a batch of keys travels as a viewed buffer, converts from one, or reads
 *  element by element. */
typedef enum keys_route_t {

    /** A contiguous run of 16-byte keys the batch views outright. */
    keys_route_viewed_k,

    /** A contiguous run of 64-bit integers, converted into keys and released. */
    keys_route_converted_k,

    /** Not a buffer of either layout, so each element converts on its own terms. */
    keys_route_sequence_k,

    /** The conversion failed, with an exception set. */
    keys_route_failed_k,
} keys_route_t;

/** The one Arrow array an object exports, with its device and the capsules owning it. */
typedef struct arrow_import_t {
    struct ArrowSchema const* schema;
    struct ArrowArray const* array;
    DLDevice device;
    PyObject* capsules;
} arrow_import_t;

/** What one exported array holds until its consumer releases it: the @c Values and its buffers. */
typedef struct values_export_t {

    /** The @c Values viewing the tape and its spans, held by a strong
     *  reference, its arena pinned. */
    Values* owner;

    /** The presence bits, the offsets and the bytes, in the order <tt>binary</tt>
     *  and <tt>large_binary</tt> list them. */
    void const* buffers[3];
} values_export_t;

/** What one Arrow array over the buffer of an output view keeps until Arrow releases it. */
typedef struct buffer_export_t {

    /** The buffer the view answered, holding the view and its arena. */
    Py_buffer view;

    /** No validity, then the bytes of every row. */
    void const* buffers[2];
} buffer_export_t;

/** A batch predicate: the handler answering a page of keys per call, and where a scan asks it. */
typedef struct Batch {
    PyObject ob_base;

    /** The callable taking the keys and the admissions to write, held. */
    PyObject* handler;

    /** Where in a scan @c handler is asked, fixed at construction. */
    ustore_predicate_cost_t cost;
} Batch;

_Static_assert(sizeof(ustore_admission_t) == sizeof(unsigned int), "admissions cross as an 'I' memoryview");

/** One GPU this process can drive, as @c ustore_gpu_devices wrote it, and its place there. */
typedef struct GPUDevice {

    /** The object header every instance holds. */
    PyObject ob_base;

    /** The device's position in the listing. */
    int32_t position;

    /** The device as the library reports it. */
    ustore_gpu_device_t device;
} GPUDevice;

#pragma region Failures

/** The failure every other one specializes, subclassing @c RuntimeError. */
static PyObject* ErrorType = NULL;

/** The one base of the three conflicts, which a retry loop catches. */
static PyObject* ConflictErrorType = NULL;

/** The class each failing status raises, indexed by status; success and deferred never raise. */
static PyObject* status_error_types[ustore_status_capacity_exhausted_k + 1];

/** One failing status, the dotted name of the class it raises, the bases it derives, and its doc. */
static struct {
    ustore_status_t status;
    char const* name;

    /** @c ErrorType, or @c ConflictErrorType for the three conflicts. */
    PyObject** base;

    /** The built-in naming the same fault, or NULL when none does. */
    PyObject** builtin;
    char const* doc;
} const status_errors[] = {
    {ustore_status_out_of_memory_k, "ustore.OutOfMemoryError", &ErrorType, &PyExc_MemoryError,
     "An allocation could not be satisfied."},
    {ustore_status_read_only_k, "ustore.ReadOnlyError", &ErrorType, NULL,
     "The call would change a database opened read-only, as Database.view_rocksdb opens one."},
    {ustore_status_io_k, "ustore.InputOutputError", &ErrorType, &PyExc_OSError,
     "A file or directory could not be opened, read, written, or closed."},
    {ustore_status_device_k, "ustore.DeviceError", &ErrorType, NULL,
     "A device could not be selected or claimed, or the call's executor, database and arena live apart."},
    {ustore_status_malformed_k, "ustore.MalformedError", &ErrorType, &PyExc_ValueError,
     "Stored or supplied data could not be decoded, like a corrupted file or an invalid document."},
    {ustore_status_internal_k, "ustore.InternalError", &ErrorType, NULL,
     "The engine failed in a way no other status names, which points at a defect."},
    {ustore_status_uninitialized_k, "ustore.UninitializedError", &ErrorType, NULL,
     "The call needs a handle that is closed or was never opened."},
    {ustore_status_config_mismatch_k, "ustore.ConfigMismatchError", &ErrorType, &PyExc_ValueError,
     "The handles or arguments are each well-formed but cannot be joined, like devices of two vendors."},
    {ustore_status_contended_k, "ustore.ContendedError", &ErrorType, &PyExc_BufferError,
     "An executor, arena or transaction serving another call refused the call instead of waiting."},
    {ustore_status_cancelled_k, "ustore.CancelledError", &ErrorType, NULL,
     "A progress callback stopped the call, which unwound and published nothing."},
    {ustore_status_overflow_k, "ustore.CapacityOverflowError", &ErrorType, &PyExc_OverflowError,
     "A count or size outgrew the integer holding it, like the views holding one arena's outputs."},
    {ustore_status_unsupported_k, "ustore.UnsupportedError", &ErrorType, &PyExc_NotImplementedError,
     "The engine or this build does not implement what the call asks for."},
    {ustore_status_invalid_argument_k, "ustore.InvalidArgumentError", &ErrorType, &PyExc_ValueError,
     "An argument is null, contradicts another one, or holds a choice the call does not accept."},
    {ustore_status_not_found_k, "ustore.NotFoundError", &ErrorType, &PyExc_KeyError,
     "A collection, a directory, or a document a modification needs does not exist."},
    {ustore_status_already_exists_k, "ustore.AlreadyExistsError", &ErrorType, &PyExc_ValueError,
     "A collection name or a document the call creates is already taken, or a raw medium's first slot is not free."},
    {ustore_status_write_conflict_k, "ustore.WriteConflictError", &ConflictErrorType, NULL,
     "A concurrent writer changed a key this transaction wrote; retry the transaction."},
    {ustore_status_read_conflict_k, "ustore.ReadConflictError", &ConflictErrorType, NULL,
     "A concurrent writer changed a key this transaction read; retry the transaction."},
    {ustore_status_phantom_conflict_k, "ustore.PhantomConflictError", &ConflictErrorType, NULL,
     "A concurrent writer inserted into a range this transaction scanned; retry the transaction."},
    {ustore_status_capacity_exhausted_k, "ustore.CapacityExhaustedError", &ErrorType, &PyExc_OverflowError,
     "A hard design ceiling was reached."},
};

int ustore_py_raise(ustore_status_t status, char const* format, ...) {
    // A status this specific supersedes whatever the caller was holding, and building the
    // instance below must not start with an exception already set.
    PyErr_Clear();
    PyObject* type = (size_t)status < ustore_py_table_size_(status_error_types) ? status_error_types[status] : NULL;
    if (!type) {
        status = ustore_status_internal_k;
        type = status_error_types[status];
    }

    va_list arguments;
    va_start(arguments, format);
    PyObject* const message = PyUnicode_FromFormatV(format ? format : "", arguments);
    va_end(arguments);
    if (!message) return -1;

    PyObject* const member = ustore_py_enum_to_object(ustore_py_enum_status_k, (int)status);
    PyObject* const instance = member ? PyObject_CallFunctionObjArgs(type, member, message, NULL) : NULL;
    Py_XDECREF(member);
    Py_DECREF(message);
    if (!instance) return -1;
    PyErr_SetObject(type, instance); // chains what a `with` block raised before its exit failed too
    Py_DECREF(instance);
    return -1;
}

int ustore_py_raise_on_outcome(ustore_outcome_t* outcome) {
    ustore_status_t const status = ustore_outcome_status(outcome);
    if (status == ustore_status_success_k) return 0;
    // The message is static and never freed, so it is handed to the formatter as a `%s` argument.
    return ustore_py_raise(status, "%s", outcome->message ? outcome->message : "the engine named no detail");
}

int ustore_py_raise_from_cause(PyObject* kind, char const* format, ...) {
    PyObject* const cause = PyErr_GetRaisedException();
    va_list arguments;
    va_start(arguments, format);
    PyObject* const message = PyUnicode_FromFormatV(format, arguments);
    va_end(arguments);
    if (!message) {
        Py_XDECREF(cause);
        return -1;
    }

    PyErr_SetObject(kind, message);
    Py_DECREF(message);
    if (cause) {
        // Both setters steal, so the cause needs a second reference before it is handed over twice.
        PyObject* const raised = PyErr_GetRaisedException();
        PyException_SetCause(raised, Py_NewRef(cause));
        PyException_SetContext(raised, cause);
        PyErr_SetRaisedException(raised);
    }
    return -1;
}

static char const doc_Error[] =                                                                  //
    "Error(status, message, /)\n"                                                                //
    "\n"                                                                                         //
    "Every failure the engine reports, raised with the `Status` shared with the C ABI and its\n" //
    "detail, printing as `STATUS_NAME: message`.\n"                                              //
    "\n"                                                                                         //
    "Each failing status raises a subclass of its own, such as `NotFoundError`, which also\n"    //
    "derives the built-in naming the same fault where one exists, so `except KeyError` still\n"  //
    "catches a `NotFoundError`. The three conflicts share `ConflictError`, the one base a\n"     //
    "retry loop catches. A failure caught before the boundary raises the class the engine\n"     //
    "would have raised for the same fault.\n"                                                    //
    "\n"                                                                                         //
    "Args:\n"                                                                                    //
    "  status (Status): The failure, such as `Status.WRITE_CONFLICT`.\n"                         //
    "  message (str): The detail the status cannot hold.";

static PyObject* Error_get_status(PyObject* self, void* Py_UNUSED(closure)) {
    PyObject* const arguments = PyException_GetArgs(self);
    PyObject* const status = Py_NewRef(arguments && PyTuple_Size(arguments) >= 1 ? PyTuple_GetItem(arguments, 0)
                                                                                 : Py_None);
    Py_XDECREF(arguments);
    return status;
}

static PyObject* Error_get_message(PyObject* self, void* Py_UNUSED(closure)) {
    PyObject* const arguments = PyException_GetArgs(self);
    PyObject* const message = Py_NewRef(arguments && PyTuple_Size(arguments) >= 2 ? PyTuple_GetItem(arguments, 1)
                                                                                  : Py_None);
    Py_XDECREF(arguments);
    return message;
}

static PyObject* Error_text(PyObject* self) {
    PyObject* const arguments = PyException_GetArgs(self);
    if (!arguments || PyTuple_Size(arguments) != 2) {
        PyObject* const text = PyObject_Str(arguments ? arguments : Py_None);
        Py_XDECREF(arguments);
        return text;
    }
    PyObject* const status = PyTuple_GetItem(arguments, 0);
    PyObject* const name = PyLong_Check(status) ? PyObject_GetAttrString(status, "name") : NULL;
    if (!name) PyErr_Clear();
    PyObject* const text = PyUnicode_FromFormat("%S: %S", name ? name : status, PyTuple_GetItem(arguments, 1));
    Py_XDECREF(name);
    Py_DECREF(arguments);
    return text;
}

/** Collects through @c RuntimeError, visiting the heap type every instance holds. */
static int Error_traverse(PyObject* self, visitproc visit, void* arg) {
    Py_VISIT(Py_TYPE(self));
    return ((traverseproc)PyType_GetSlot((PyTypeObject*)PyExc_RuntimeError, Py_tp_traverse))(self, visit, arg);
}

/** Frees through @c RuntimeError, which leaves the reference to the heap type to this one. */
static void Error_dealloc(PyObject* self) {
    PyTypeObject* const type = Py_TYPE(self);
    ((destructor)PyType_GetSlot((PyTypeObject*)PyExc_RuntimeError, Py_tp_dealloc))(self);
    Py_DECREF(type);
}

static PyGetSetDef Error_getset[] = {
    {"status", Error_get_status, NULL, "The `Status` of the failure.", NULL},
    {"message", Error_get_message, NULL, "The detail of the failure.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot Error_slots[] = {
    {Py_tp_doc, (void*)doc_Error},         {Py_tp_str, (void*)Error_text}, {Py_tp_traverse, (void*)Error_traverse},
    {Py_tp_dealloc, (void*)Error_dealloc}, {Py_tp_getset, Error_getset},   {0, NULL},
};

static PyType_Spec Error_spec = {
    .name = "ustore.Error",
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE | Py_TPFLAGS_HAVE_GC | Py_TPFLAGS_IMMUTABLETYPE,
    .slots = Error_slots,
};

static char const doc_ConflictError[] =
    "A concurrent writer touched what this transaction wrote, read or scanned; retry the transaction.";

int ustore_py_register_errors(PyObject* module) {
    ErrorType = PyType_FromSpecWithBases(&Error_spec, PyExc_RuntimeError);
    if (!ErrorType || PyModule_AddObjectRef(module, "Error", ErrorType) < 0) return -1;
    ConflictErrorType = PyErr_NewExceptionWithDoc("ustore.ConflictError", (char*)doc_ConflictError, ErrorType, NULL);
    if (!ConflictErrorType || PyModule_AddObjectRef(module, "ConflictError", ConflictErrorType) < 0) return -1;

    for (size_t row = 0; row != ustore_py_table_size_(status_errors); ++row) {
        PyObject* const bases = status_errors[row].builtin
                                    ? PyTuple_Pack(2, *status_errors[row].base, *status_errors[row].builtin)
                                    : Py_NewRef(*status_errors[row].base);
        if (!bases) return -1;
        PyObject* const type = PyErr_NewExceptionWithDoc(status_errors[row].name, (char*)status_errors[row].doc, bases,
                                                         NULL);
        Py_DECREF(bases);
        if (!type) return -1;
        status_error_types[status_errors[row].status] = type;
        if (PyModule_AddObjectRef(module, status_errors[row].name + sizeof("ustore.") - 1, type) < 0) return -1;
    }
    return 0;
}

#pragma endregion Failures

#pragma region Enums

/** The name of the <tt>enum.IntEnum</tt> mirroring each C enum, as <tt>ustore</tt> exports it. */
static char const* const enum_names[ustore_py_enums_count_k] = {
    [ustore_py_enum_status_k] = "Status",
    [ustore_py_enum_mood_k] = "Mood",
    [ustore_py_enum_cpu_class_k] = "CPUClass",
    [ustore_py_enum_watch_k] = "Watch",
    [ustore_py_enum_durability_k] = "Durability",
    [ustore_py_enum_drop_mode_k] = "DropMode",
    [ustore_py_enum_scan_mode_k] = "ScanMode",
    [ustore_py_enum_scan_direction_k] = "ScanDirection",
    [ustore_py_enum_modality_k] = "Modality",
    [ustore_py_enum_isolation_k] = "Isolation",
    [ustore_py_enum_nvme_class_k] = "NVMEClass",
    [ustore_py_enum_gds_k] = "GDS",
    [ustore_py_enum_residency_k] = "Residency",
    [ustore_py_enum_gpu_vendor_k] = "GPUVendor",
    [ustore_py_enum_gpu_class_k] = "GPUClass",
    [ustore_py_enum_pattern_kind_k] = "PatternKind",
    [ustore_py_enum_case_sensitivity_k] = "CaseSensitivity",
    [ustore_py_enum_predicate_cost_k] = "PredicateCost",
    [ustore_py_enum_engine_k] = "Engine",
    [ustore_py_enum_role_k] = "Role",
    [ustore_py_enum_field_type_k] = "FieldType",
    [ustore_py_enum_modification_k] = "Modification",
    [ustore_py_enum_page_encoding_k] = "PageEncoding",
    [ustore_py_enum_change_kind_k] = "ChangeKind",
    [ustore_py_enum_phase_k] = "Phase",
    [ustore_py_enum_ingest_order_k] = "IngestOrder",
};

/** What the C <tt>_name</tt> functions answer for a value no enumerator holds. */
static char const enum_unrecognized_k[] = "unrecognized";

/** The canonical spelling of @p value as an enumerator of @p kind, or "unrecognized"
 *  where it is none. */
static char const* enum_spelling(ustore_py_enum_t kind, int value) {
    switch (kind) {
    case ustore_py_enum_status_k: return ustore_status_name((ustore_status_t)value);
    case ustore_py_enum_mood_k: return ustore_mood_name((ustore_mood_t)value);
    case ustore_py_enum_cpu_class_k: return ustore_cpu_class_name((ustore_cpu_class_t)value);
    case ustore_py_enum_watch_k: return ustore_watch_name((ustore_watch_t)value);
    case ustore_py_enum_durability_k: return ustore_durability_name((ustore_durability_t)value);
    case ustore_py_enum_drop_mode_k: return ustore_drop_mode_name((ustore_drop_mode_t)value);
    case ustore_py_enum_scan_mode_k: return ustore_scan_mode_name((ustore_scan_mode_t)value);
    case ustore_py_enum_scan_direction_k: return ustore_scan_direction_name((ustore_scan_direction_t)value);
    case ustore_py_enum_modality_k: return ustore_modality_name((ustore_modality_t)value);
    case ustore_py_enum_isolation_k: return ustore_isolation_name((ustore_isolation_t)value);
    case ustore_py_enum_nvme_class_k: return ustore_nvme_class_name((ustore_nvme_class_t)value);
    case ustore_py_enum_gds_k: return ustore_gds_name((ustore_gds_t)value);
    case ustore_py_enum_residency_k: return ustore_residency_name((ustore_residency_t)value);
    case ustore_py_enum_gpu_vendor_k: return ustore_gpu_vendor_name((ustore_gpu_vendor_t)value);
    case ustore_py_enum_gpu_class_k: return ustore_gpu_class_name((ustore_gpu_class_t)value);
    case ustore_py_enum_pattern_kind_k: return ustore_pattern_kind_name((ustore_pattern_kind_t)value);
    case ustore_py_enum_case_sensitivity_k: return ustore_case_sensitivity_name((ustore_case_sensitivity_t)value);
    case ustore_py_enum_predicate_cost_k: return ustore_predicate_cost_name((ustore_predicate_cost_t)value);
    case ustore_py_enum_engine_k: return ustore_engine_name((ustore_engine_t)value);
    case ustore_py_enum_role_k: return ustore_vertex_role_name((ustore_vertex_role_t)value);
    case ustore_py_enum_field_type_k: return ustore_docs_field_type_name((ustore_docs_field_type_t)value);
    case ustore_py_enum_modification_k: return ustore_docs_modification_name((ustore_docs_modification_t)value);
    case ustore_py_enum_page_encoding_k: return ustore_page_encoding_name((ustore_page_encoding_t)value);
    case ustore_py_enum_change_kind_k: return ustore_change_kind_name((ustore_change_kind_t)value);
    case ustore_py_enum_phase_k: return ustore_phase_name((ustore_phase_t)value);
    case ustore_py_enum_ingest_order_k: return ustore_ingest_order_name((ustore_ingest_order_t)value);
    case ustore_py_enums_count_k: break;
    }
    return enum_unrecognized_k;
}

/** Every enumerator of every closed set fits a byte, as the C suite checks, so walks find all. */
enum { enum_values_limit_k = 256 };

/** Whether @p value is an enumerator of @p kind, which the library spells. */
static int enum_spelled(ustore_py_enum_t kind, long value) {
    return value >= 0 && value < enum_values_limit_k &&
           strcmp(enum_spelling(kind, (int)value), enum_unrecognized_k) != 0;
}

/** The module whose attributes hold the enum classes, once <tt>ustore/__init__.py</tt> built them. */
static PyObject* enums_module = NULL;

/** The members of @p kind, each named by its spelling in upper case with dashes as
 *  underscores, onto its value; a class enum leaves out zero, which Python spells None. */
static PyObject* enum_members(ustore_py_enum_t kind) {
    int const classes = kind == ustore_py_enum_cpu_class_k || kind == ustore_py_enum_gpu_class_k ||
                        kind == ustore_py_enum_gpu_vendor_k || kind == ustore_py_enum_nvme_class_k ||
                        kind == ustore_py_enum_residency_k;
    PyObject* members = PyDict_New();
    for (int value = classes; members && value != enum_values_limit_k; ++value) {
        if (!enum_spelled(kind, value)) continue;
        char const* const spelling = enum_spelling(kind, value);
        char name[32] = {0};
        for (size_t index = 0; spelling[index] && index + 1 != sizeof(name); ++index) {
            char const letter = spelling[index];
            name[index] = letter == '-' ? '_' : letter >= 'a' && letter <= 'z' ? (char)(letter - 'a' + 'A') : letter;
        }
        PyObject* const number = PyLong_FromLong(value);
        if (!number || PyDict_SetItemString(members, name, number) != 0) Py_CLEAR(members);
        Py_XDECREF(number);
    }
    return members;
}

int ustore_py_register_enums(PyObject* module) {
    PyObject* enums = PyDict_New();
    for (int kind = 0; enums && kind != ustore_py_enums_count_k; ++kind) {
        PyObject* const members = enum_members((ustore_py_enum_t)kind);
        if (!members || PyDict_SetItemString(enums, enum_names[kind], members) != 0) Py_CLEAR(enums);
        Py_XDECREF(members);
    }
    if (!enums) return -1;
    int const added = PyModule_AddObjectRef(module, "_enumerators", enums);
    Py_DECREF(enums);
    if (added != 0) return -1;
    enums_module = Py_NewRef(module);
    return 0;
}

int ustore_py_enum_from_object(PyObject* object, char const* field, ustore_py_enum_t kind, int* value) {
    if (!PyLong_Check(object) || PyBool_Check(object)) {
        PyErr_Format(PyExc_TypeError, "The '%s' option takes a ustore.%s, got %S", field, enum_names[kind],
                     Py_TYPE(object));
        return -1;
    }
    int overflow = 0;
    long const read = PyLong_AsLongAndOverflow(object, &overflow);
    if (read == -1 && PyErr_Occurred()) return -1;
    if (overflow || read < INT_MIN || read > INT_MAX) {
        PyErr_Format(PyExc_OverflowError, "The '%s' option is past a C int", field);
        return -1;
    }
    *value = (int)read;
    return 0;
}

PyObject* ustore_py_enum_to_object(ustore_py_enum_t kind, int value) {
    PyObject* const type = PyObject_GetAttrString(enums_module, enum_names[kind]);
    if (!type) return NULL;
    PyObject* const member = PyObject_CallFunction(type, "i", value);
    Py_DECREF(type);
    return member;
}

int ustore_py_class_from_object(PyObject* object, char const* field, ustore_py_enum_t kind, int* value) {
    *value = 0;
    if (!object || object == Py_None) return 0;
    return ustore_py_enum_from_object(object, field, kind, value);
}

PyObject* ustore_py_class_to_object(ustore_py_enum_t kind, int value) {
    return value ? ustore_py_enum_to_object(kind, value) : Py_NewRef(Py_None);
}

#pragma endregion Enums

#pragma region DLPack

/**
 *  @brief The DLPack device of the outputs @p arena keeps, which Arrow numbers alike.
 *
 *  NVIDIA and AMD memory is @c kDLCUDA or @c kDLROCM with the vendor's own ordinal. All the host
 *  reads is @c kDLCPU: page-locked pages, as PyTorch refuses @c kDLCUDAHost, and Apple's shared
 *  memory, as no Metal exchange is spoken yet.
 */
static DLDevice arena_device(PyObject* arena) {
    int32_t device_type = 0;
    int64_t device_id = 0;
    ustore_arena_device(((Arena*)arena)->handle, &device_type, &device_id);
    if (device_type != kDLCUDA && device_type != kDLROCM) return (DLDevice) {kDLCPU, 0};
    return (DLDevice) {(DLDeviceType)device_type, (int32_t)device_id};
}

/** 0 when the host may read the outputs of @p arena, or -1 raising a DeviceError. */
static int arena_readable(PyObject* arena) {
    DLDevice const device = arena_device(arena);
    if (device.device_type == kDLCPU) return 0;
    return ustore_py_raise(ustore_status_device_k,
                           "The arena lives in %s:%d, which Python cannot read; make it in Residency.RAM",
                           device.device_type == kDLCUDA ? "cuda" : "rocm", (int)device.device_id);
}

/** Whether the host may read memory on @p device in place. */
static int dlpack_host_readable(DLDevice device) {
    return device.device_type == kDLCPU || device.device_type == kDLCUDAHost || device.device_type == kDLROCMHost ||
           device.device_type == kDLCUDAManaged;
}

/** The @c Arena an output view reads, which every view keeps alive. */
static PyObject* view_arena(PyObject* view) {
    PyTypeObject const* const type = Py_TYPE(view);
    if (type == ValuesType) return ((Values*)view)->arena;
    if (type == KeysType) return ((Keys*)view)->arena;
    if (type == PageType) return ((Page*)view)->arena;
    if (type == NeighborhoodsType) return ((Neighborhoods*)view)->arena;
    if (type == ColumnsType) return ((Columns*)view)->arena;
    return ((Span*)view)->arena;
}

/** The arena generation @p view was made under. */
static uint64_t view_generation(PyObject* view) {
    PyTypeObject const* const type = Py_TYPE(view);
    if (type == ValuesType) return ((Values*)view)->generation;
    if (type == KeysType) return ((Keys*)view)->generation;
    if (type == PageType) return ((Page*)view)->generation;
    if (type == NeighborhoodsType) return ((Neighborhoods*)view)->generation;
    if (type == ColumnsType) return ((Columns*)view)->generation;
    return ((Span*)view)->generation;
}

/** The count of @c __cuda_array_interface__ reads of @p view, or NULL for a view answering none. */
static atomic_size_t* view_cuda_array_interface_reads(PyObject* view) {
    PyTypeObject const* const type = Py_TYPE(view);
    if (type == ValuesType) return &((Values*)view)->cuda_array_interface_reads;
    if (type == KeysType) return &((Keys*)view)->cuda_array_interface_reads;
    if (type == PageType) return &((Page*)view)->cuda_array_interface_reads;
    if (type == NeighborhoodsType) return &((Neighborhoods*)view)->cuda_array_interface_reads;
    return NULL;
}

/** Raises the ValueError of a result a later call made stale; always -1. */
static int result_stale(void) {
    PyErr_SetString(PyExc_ValueError, "the arena was reused by a later call");
    return -1;
}

ustore_arena_t ustore_py_arena_handle(PyObject* arena) { return ((Arena*)arena)->handle; }

int ustore_py_arena_hold_outputs(PyObject* arena, uint64_t generation) {
    ustore_arena_t const handle = ustore_py_arena_handle(arena);
    ustore_outcome_t outcome = {0};
    ustore_arena_hold_outputs(&(ustore_arena_hold_outputs_t) {.arena = handle, .outcome = &outcome});
    // A call holding the arena has moved it past every earlier result, or is about to
    if (outcome.status == ustore_status_contended_k) return result_stale();
    if (ustore_py_raise_on_outcome(&outcome) != 0) return -1;
    if (ustore_arena_generation(handle) == generation) return 0;
    ustore_arena_release_outputs(handle);
    return result_stale();
}

int ustore_py_view_hold(PyObject* view) {
    return ustore_py_arena_hold_outputs(view_arena(view), view_generation(view));
}

int ustore_py_view_readable(PyObject* view) { return arena_readable(view_arena(view)); }

int ustore_py_view_buffer_readable(PyObject* view) {
    if (ustore_py_view_readable(view) == 0) return 0;
    return ustore_py_raise_from_cause(PyExc_BufferError, "The outputs lie where Python cannot read them");
}

int ustore_py_view_hold_for_host(PyObject* view) {
    return ustore_py_view_readable(view) == 0 ? ustore_py_view_hold(view) : -1;
}

void ustore_py_view_release(PyObject* view) { ustore_arena_release_outputs(ustore_py_arena_handle(view_arena(view))); }

void ustore_py_view_releasebuffer(PyObject* view, Py_buffer* Py_UNUSED(buffer)) { ustore_py_view_release(view); }

/** Orders the first stream of @p arena 's executor after the consumer's @p stream, if any. */
static ustore_status_t arena_follow(Arena* arena, void* stream) {
    if (!stream) return ustore_status_success_k;
    ustore_outcome_t outcome = {0};
    ustore_executor_follow_t follow = {
        .executor = arena->executor ? arena->executor->handle : NULL,
        .position = 0,
        .stream = stream,
        .outcome = &outcome,
    };
    ustore_executor_follow(&follow);
    return outcome.status;
}

/** Pushes the exports @p first through @p last onto the @c unfollowed stack of @p arena. */
static void arena_push_unfollowed(Arena* arena, dlpack_export_t* first, dlpack_export_t* last) {
    last->next = atomic_load(&arena->unfollowed);
    while (!atomic_compare_exchange_weak(&arena->unfollowed, &last->next, first)) {}
}

/** Releases the outputs the export holds, or leaves them held until the arena's next user follows
 *  its stream, taking the interpreter, as a consumer may delete from a thread of its own. */
static void dlpack_export_free(dlpack_export_t* exported) {
    PyGILState_STATE const state = PyGILState_Ensure();
    // The consumer's kernels may still read the memory, so the arena's stream waits for them first
    PyObject* const owner = exported->view.obj;
    Arena* const arena = (Arena*)view_arena(owner);
    if (arena_follow(arena, exported->consumer_stream) != ustore_status_success_k) {
        // A busy or closed executor follows none: the export holds the outputs until the arena's
        // next user follows it, and the buffer goes, as the stack must not keep the arena alive
        Py_buffer view = exported->view;
        arena_push_unfollowed(arena, exported, exported);
        PyBuffer_Release(&view);
    }
    else {
        ustore_py_view_release(owner);
        PyBuffer_Release(&exported->view);
        free(exported);
    }
    PyGILState_Release(state);
}

static void dlpack_legacy_deleter(DLManagedTensor* self) { dlpack_export_free((dlpack_export_t*)self->manager_ctx); }

static void dlpack_versioned_deleter(DLManagedTensorVersioned* self) {
    dlpack_export_free((dlpack_export_t*)self->manager_ctx);
}

/** Deletes a capsule no consumer took, which a consumer renames once it does. */
static void dlpack_capsule_free(PyObject* capsule) {
    if (PyCapsule_IsValid(capsule, "dltensor")) {
        DLManagedTensor* const managed = (DLManagedTensor*)PyCapsule_GetPointer(capsule, "dltensor");
        managed->deleter(managed);
    }
    else if (PyCapsule_IsValid(capsule, "dltensor_versioned")) {
        DLManagedTensorVersioned* const managed = (DLManagedTensorVersioned*)PyCapsule_GetPointer(capsule,
                                                                                                  "dltensor_versioned");
        managed->deleter(managed);
    }
}

/** Fills @p buffer with the memory and shape of the output view @p view for an export handing out
 *  its pointer, reading the arena only for a tape, whose shape lies there. */
static int view_geometry(PyObject* view, Py_buffer* buffer) {
    if (Py_TYPE(view) != PageType) return PyObject_GetBuffer(view, buffer, PyBUF_RECORDS_RO);
    Page* const page = (Page*)view;
    if (ustore_py_buffer_fill(buffer, view, page->keys, "B", 1, 2, page->shape, page->strides, PyBUF_RECORDS_RO) != 0)
        return -1;
    // The address standing in for a page of no keys is the host's, which names nothing on a device
    if (!page->keys && arena_device(page->arena).device_type != kDLCPU) buffer->buf = NULL;
    return 0;
}

char const ustore_py_dlpack_doc[] =                                                          //
    "__dlpack__(*, stream=None, max_version=None, dl_device=None, copy=None) answers a\n"    //
    "DLPack capsule over the same memory the buffer protocol exports.\n"                     //
    "\n"                                                                                     //
    "The capsule holds this object and its arena until the consumer deletes it, so\n"        //
    "`numpy.from_dlpack`, `torch.from_dlpack` and their peers read the outputs in place.\n"  //
    "A `max_version` of 1 or above answers a versioned capsule flagged read-only. The\n"     //
    "call that wrote the outputs is final, so no `stream` waits on anything. Once the\n"     //
    "consumer deletes the capsule, the arena's next call waits for the work queued on its\n" //
    "`stream`: a handle on the outputs' device, or the default stream as None, 1 on CUDA\n"  //
    "or 0 on ROCm. It waits for none after -1.\n"                                            //
    "\n"                                                                                     //
    "Raises:\n"                                                                              //
    "  BufferError: A copy was asked for, a device other than the outputs' own, or Values\n" //
    "    whose length Python cannot read in the memory of a device.\n"                       //
    "  TypeError: The stream is not an integer.\n"                                           //
    "  ValueError: The stream names nothing on the outputs' device, or CUDA's per-thread\n"  //
    "    stream, 2, as another thread may delete the capsule.";

char const ustore_py_dlpack_device_doc[] =                                                    //
    "__dlpack_device__() answers the DLPack device type and ordinal of the outputs: (1, 0)\n" //
    "for host pages, page-locked ones too, (2, ordinal) or (10, ordinal) for the memory of\n" //
    "an NVIDIA or AMD device, the ordinal being the vendor's own. Apple's shared memory\n"    //
    "answers (1, 0), as no Metal exchange is spoken yet.";

/** A tuple of two integers, @p first and @p second, or NULL raising. */
static PyObject* integers_pair(long first, long second) {
    PyObject* const pair = PyTuple_New(2);
    if (!pair) return NULL;
    PyTuple_SetItem(pair, 0, PyLong_FromLong(first));
    PyTuple_SetItem(pair, 1, PyLong_FromLong(second));
    if (PyTuple_GetItem(pair, 0) && PyTuple_GetItem(pair, 1)) return pair;
    Py_DECREF(pair);
    return NULL;
}

PyObject* ustore_py_dlpack_device_answer(PyObject* self, PyObject* Py_UNUSED(unused)) {
    if (ustore_py_view_hold(self) != 0) return NULL;
    DLDevice const device = arena_device(view_arena(self));
    ustore_py_view_release(self);
    return integers_pair((long)device.device_type, (long)device.device_id);
}

/** Reads one keyword of @c __dlpack__ into @p values, in the order stream, max_version, dl_device,
 *  copy. */
static int dlpack_arguments(PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                            PyObject* keyword_names_tuple, PyObject* values[4]) {
    static char const* const names[4] = {"stream", "max_version", "dl_device", "copy"};
    if (positional_arguments_count) {
        PyErr_SetString(PyExc_TypeError, "__dlpack__() takes keyword arguments only");
        return -1;
    }
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    for (Py_ssize_t index = 0; index != keyword_names_count; ++index) {
        PyObject* const name = PyTuple_GetItem(keyword_names_tuple, index);
        size_t slot = 0;
        while (slot != 4 && PyUnicode_CompareWithASCIIString(name, names[slot]) != 0) ++slot;
        if (slot == 4) {
            PyErr_Format(PyExc_TypeError, "__dlpack__() got an unexpected keyword argument '%S'", name);
            return -1;
        }
        values[slot] = arguments[index];
    }
    return 0;
}

/**
 *  @brief Checks the @p stream a consumer passes for outputs of @p arena on @p device, as the
 *      DLPack standard spells it, and that a stream handle sits on the arena's device.
 *  @param[out] consumer_stream The stream the consumer's kernels read on, None being the default
 *      one, or NULL for -1 and in host memory.
 *  @return 0, or -1 raising.
 */
static int dlpack_stream_check(PyObject* stream, PyObject* arena, DLDevice device, void** consumer_stream) {
    *consumer_stream = NULL;
    int const cuda = device.device_type == kDLCUDA;
    int const rocm = device.device_type == kDLROCM;
    long long const default_stream = cuda ? 1 : rocm ? 0 : -1;
    if (stream != Py_None && (!PyLong_Check(stream) || PyBool_Check(stream))) {
        PyErr_Format(PyExc_TypeError, "stream must be an integer or None, got %S", Py_TYPE(stream));
        return -1;
    }
    int overflowed = 0;
    long long const handle = stream == Py_None ? default_stream : PyLong_AsLongLongAndOverflow(stream, &overflowed);
    if (handle == -1 && PyErr_Occurred()) return -1;
    if (handle == -1 && !overflowed) return 0;
    // CUDA's 2 names the stream of whichever thread asks, and the consumer may delete on another
    if (!(cuda || rocm) || overflowed < 0 || (!overflowed && handle <= 2 && handle != default_stream)) {
        PyErr_Format(PyExc_ValueError, "stream %S cannot be followed on DLPack device (%d, %d)", stream,
                     (int)device.device_type, (int)device.device_id);
        return -1;
    }
    // Both runtimes name the default stream 1 too, while a follow takes no null
    void* const named = handle == default_stream ? (void*)1 : PyLong_AsVoidPtr(stream);
    if (!named) return -1;
    Executor* const executor = ((Arena*)arena)->executor;
    if (!executor) return ustore_py_raise(ustore_status_uninitialized_k, "the executor is closed");
    if (overflowed || handle > 2) { // a handle rather than a default stream
        ustore_outcome_t outcome = {0};
        ustore_executor_accepts_t accepts = {.executor = executor->handle,
                                             .position = 0,
                                             .stream = named,
                                             .outcome = &outcome};
        // The check waits for the call holding the executor, whose callbacks may need the GIL
        Py_BEGIN_ALLOW_THREADS;
        ustore_executor_accepts(&accepts);
        Py_END_ALLOW_THREADS;
        if (outcome.status == ustore_status_config_mismatch_k) {
            PyErr_Format(PyExc_ValueError, "stream %S sits on another device than the outputs", stream);
            return -1;
        }
        if (ustore_py_raise_on_outcome(&outcome) != 0) return -1;
    }
    *consumer_stream = named;
    return 0;
}

/** The DLPack type of items spelled by the struct-module @p format, @p itemsize bytes each. */
static DLDataType dlpack_type_of(char const* format, Py_ssize_t itemsize) {
    char const kind = format ? format[0] : 'B';
    uint8_t const code = kind == '?'              ? kDLBool
                         : strchr("efd", kind)    ? kDLFloat
                         : strchr("bhilqn", kind) ? kDLInt
                                                  : kDLUInt;
    return (DLDataType) {code, (uint8_t)(itemsize * 8), 1};
}

PyObject* ustore_py_dlpack(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                           PyObject* keyword_names_tuple) {
    PyObject* values[4] = {Py_None, Py_None, Py_None, Py_None};
    if (dlpack_arguments(arguments, positional_arguments_count, keyword_names_tuple, values) != 0) return NULL;
    PyObject* const max_version = values[1];
    PyObject* const dl_device = values[2];
    DLDevice const device = arena_device(view_arena(self));
    void* consumer_stream = NULL;
    if (dlpack_stream_check(values[0], view_arena(self), device, &consumer_stream) != 0) return NULL;
    int const copied = values[3] == Py_None ? 0 : PyObject_IsTrue(values[3]);
    if (copied < 0) return NULL;
    if (copied) {
        PyErr_SetString(PyExc_BufferError, "The outputs export in place, never as a copy");
        return NULL;
    }
    if (dl_device != Py_None) {
        int const paired = PyTuple_Check(dl_device) && PyTuple_Size(dl_device) == 2;
        long const type = paired ? PyLong_AsLong(PyTuple_GetItem(dl_device, 0)) : -1;
        long const ordinal = paired ? PyLong_AsLong(PyTuple_GetItem(dl_device, 1)) : -1;
        if (!paired || PyErr_Occurred()) {
            PyErr_Clear();
            PyErr_SetString(PyExc_TypeError, "dl_device must be a (device type, ordinal) tuple");
            return NULL;
        }
        if (type != (long)device.device_type || ordinal != (long)device.device_id) {
            PyErr_Format(PyExc_BufferError, "The outputs export only on the device they live on, (%d, %d)",
                         (int)device.device_type, (int)device.device_id);
            return NULL;
        }
    }
    long major = 0;
    if (max_version != Py_None) {
        major = PyTuple_Check(max_version) && PyTuple_Size(max_version) >= 1
                    ? PyLong_AsLong(PyTuple_GetItem(max_version, 0))
                    : -1;
        if (major == -1 && !PyErr_Occurred())
            PyErr_SetString(PyExc_TypeError, "max_version must be a (major, minor) tuple");
        if (PyErr_Occurred()) return NULL;
    }
    int const versioned = major >= DLPACK_MAJOR_VERSION;

    dlpack_export_t* const exported = (dlpack_export_t*)calloc(1, sizeof(dlpack_export_t));
    if (!exported) return PyErr_NoMemory();
    // A second hold outlives the buffer's when a contended free leaves the capsule to the next user
    if (ustore_py_view_hold(self) != 0) {
        free(exported);
        return NULL;
    }
    if (view_geometry(self, &exported->view) != 0) {
        ustore_py_view_release(self);
        free(exported);
        return NULL;
    }
    exported->consumer_stream = consumer_stream;
    Py_buffer const* const view = &exported->view;
    for (int dimension = 0; dimension != view->ndim; ++dimension) {
        exported->shape[dimension] = (int64_t)view->shape[dimension];
        exported->strides[dimension] = (int64_t)(view->strides[dimension] / view->itemsize);
    }
    DLTensor* const tensor = versioned ? &exported->managed.versioned.dl_tensor : &exported->managed.legacy.dl_tensor;
    *tensor = (DLTensor) {
        .data = view->buf,
        .device = device,
        .ndim = view->ndim,
        .dtype = dlpack_type_of(view->format, view->itemsize),
        .shape = exported->shape,
        .strides = exported->strides,
        .byte_offset = 0,
    };
    if (versioned) {
        exported->managed.versioned.version = (DLPackVersion) {DLPACK_MAJOR_VERSION, DLPACK_MINOR_VERSION};
        exported->managed.versioned.manager_ctx = exported;
        exported->managed.versioned.deleter = dlpack_versioned_deleter;
        exported->managed.versioned.flags = DLPACK_FLAG_BITMASK_READ_ONLY;
    }
    else {
        exported->managed.legacy.manager_ctx = exported;
        exported->managed.legacy.deleter = dlpack_legacy_deleter;
    }
    PyObject* const capsule = PyCapsule_New(&exported->managed, versioned ? "dltensor_versioned" : "dltensor",
                                            dlpack_capsule_free);
    if (!capsule) dlpack_export_free(exported);
    return capsule;
}

/** Deletes the tensor of a capsule @c dlpack_import consumed, once its holder drops it. */
static void dlpack_import_free(PyObject* capsule) {
    if (PyCapsule_IsValid(capsule, "used_dltensor_versioned")) {
        DLManagedTensorVersioned* const managed = (DLManagedTensorVersioned*)PyCapsule_GetPointer(
            capsule, "used_dltensor_versioned");
        if (managed->deleter) managed->deleter(managed);
    }
    else if (PyCapsule_IsValid(capsule, "used_dltensor")) {
        DLManagedTensor* const managed = (DLManagedTensor*)PyCapsule_GetPointer(capsule, "used_dltensor");
        if (managed->deleter) managed->deleter(managed);
    }
}

/** The DLPack @c stream a consumer running on @p executor passes to @p producer: the native handle
 *  of its first stream, so a producer still writing is ordered before the call reads, or None
 *  without one, and for a producer naming host memory, which takes no other. */
static PyObject* producer_stream_object(PyObject* producer, ustore_executor_t executor) {
    if (!executor) return Py_NewRef(Py_None);
    PyObject* const device = PyObject_CallMethod(producer, "__dlpack_device__", NULL);
    // A producer that cannot name its device may be writing on one, so it takes the stream too
    long type = kDLCUDA;
    if (device && PyTuple_Check(device) && PyTuple_Size(device) == 2) type = PyLong_AsLong(PyTuple_GetItem(device, 0));
    else if (!device && PyErr_ExceptionMatches(PyExc_AttributeError)) PyErr_Clear();
    Py_XDECREF(device);
    if (PyErr_Occurred()) return NULL;
    if (type != kDLCUDA && type != kDLCUDAManaged && type != kDLROCM) return Py_NewRef(Py_None);
    void* stream = NULL;
    ustore_outcome_t outcome = {0};
    ustore_executor_stream_t named = {.executor = executor, .position = 0, .outcome = &outcome, .stream = &stream};
    // The lookup waits for the call holding the executor, whose callbacks may need the GIL
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_stream(&named);
    Py_END_ALLOW_THREADS;
    if (outcome.status == ustore_status_unsupported_k || (outcome.status == ustore_status_success_k && !stream))
        return Py_NewRef(Py_None);
    if (ustore_py_raise_on_outcome(&outcome) != 0) return NULL;
    return PyLong_FromVoidPtr(stream);
}

int ustore_py_executor_follow_and_drain(ustore_executor_t executor, void* event, void* stream) {
    if (!executor)
        return ustore_py_raise(ustore_status_unsupported_k, "Data still being produced needs a GPU executor to wait");
    ustore_outcome_t outcome = {0};
    ustore_executor_follow_t follow = {.executor = executor,
                                       .position = 0,
                                       .event = event,
                                       .stream = stream,
                                       .outcome = &outcome};
    ustore_executor_drain_t drain = {.executor = executor, .outcome = &outcome, .mood = ustore_mood_parked_k};
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_follow(&follow);
    if (outcome.status == ustore_status_success_k) ustore_executor_drain(&drain);
    Py_END_ALLOW_THREADS;
    return ustore_py_raise_on_outcome(&outcome);
}

/** Calls @p exporter with @p stream for a versioned capsule when @p versioned, or NULL raising. */
static PyObject* dlpack_call(PyObject* exporter, PyObject* stream, int versioned) {
    PyObject* const max_version = versioned ? integers_pair(DLPACK_MAJOR_VERSION, DLPACK_MINOR_VERSION) : NULL;
    PyObject* const stream_name = PyUnicode_InternFromString("stream");
    PyObject* const version_name = versioned ? PyUnicode_InternFromString("max_version") : NULL;
    PyObject* const names = !stream_name ? NULL
                            : versioned  ? (version_name ? PyTuple_Pack(2, stream_name, version_name) : NULL)
                                         : PyTuple_Pack(1, stream_name);
    PyObject* const values[2] = {stream, max_version};
    PyObject* const capsule = names && (max_version || !versioned) ? PyObject_Vectorcall(exporter, values, 0, names)
                                                                   : NULL;
    Py_XDECREF(names);
    Py_XDECREF(version_name);
    Py_XDECREF(stream_name);
    Py_XDECREF(max_version);
    return capsule;
}

/**
 *  @brief Takes the DLPack tensor @p object exports, asking for a versioned capsule first and a
 *      legacy one from an exporter older than DLPack 1.0, from the host or an NVIDIA or AMD GPU.
 *  @param[out] tensor The tensor, alive until the answer is dropped.
 *  @return The renamed capsule owning the tensor; NULL and no exception for an object without a
 *      DLPack export or one refusing this layout, which leaves the batch to the next route; NULL
 *      raising when the export fails otherwise.
 */
static PyObject* dlpack_import(PyObject* object, ustore_executor_t executor, DLTensor const** tensor) {
    PyObject* const exporter = PyObject_GetAttrString(object, "__dlpack__");
    if (!exporter) {
        if (!PyErr_ExceptionMatches(PyExc_AttributeError)) return NULL;
        PyErr_Clear();
        return NULL;
    }
    PyObject* const stream = producer_stream_object(object, executor);
    if (!stream) {
        Py_DECREF(exporter);
        return NULL;
    }
    PyObject* capsule = dlpack_call(exporter, stream, 1);
    // An exporter older than DLPack 1.0 knows no `max_version`, and says so with a plain TypeError.
    PyObject* const refusal = capsule ? NULL : PyErr_GetRaisedException();
    if (refusal && Py_IS_TYPE(refusal, (PyTypeObject*)PyExc_TypeError)) {
        Py_DECREF(refusal);
        capsule = dlpack_call(exporter, stream, 0);
    }
    else if (refusal) PyErr_SetRaisedException(refusal);
    Py_DECREF(stream);
    Py_DECREF(exporter);
    // NumPy refuses 16-byte items and PyArrow fixed-size binary, which leaves the next route.
    if (!capsule) {
        if (PyErr_ExceptionMatches(PyExc_BufferError) || PyErr_ExceptionMatches(PyExc_TypeError)) PyErr_Clear();
        return NULL;
    }
    int const versioned = PyCapsule_IsValid(capsule, "dltensor_versioned");
    if (!versioned && !PyCapsule_IsValid(capsule, "dltensor")) {
        Py_DECREF(capsule);
        PyErr_SetString(PyExc_TypeError, "__dlpack__ must answer a capsule named 'dltensor' or 'dltensor_versioned'");
        return NULL;
    }
    void* const managed = PyCapsule_GetPointer(capsule, versioned ? "dltensor_versioned" : "dltensor");
    // Renamed, the capsule is ours, and dropping it deletes the tensor.
    if (PyCapsule_SetName(capsule, versioned ? "used_dltensor_versioned" : "used_dltensor") != 0 ||
        PyCapsule_SetDestructor(capsule, dlpack_import_free) != 0) {
        Py_DECREF(capsule);
        return NULL;
    }
    DLPackVersion const version = versioned ? ((DLManagedTensorVersioned*)managed)->version
                                            : (DLPackVersion) {DLPACK_MAJOR_VERSION, 0};
    if (version.major != DLPACK_MAJOR_VERSION) {
        Py_DECREF(capsule);
        PyErr_Format(PyExc_BufferError, "A DLPack %u.%u tensor has a major version this build cannot read",
                     (unsigned)version.major, (unsigned)version.minor);
        return NULL;
    }
    // Every import only reads the tensor, so a read-only one passes as it is.
    DLTensor const* const found = versioned ? &((DLManagedTensorVersioned*)managed)->dl_tensor
                                            : &((DLManagedTensor*)managed)->dl_tensor;
    switch (found->device.device_type) {
    case kDLCPU:
    case kDLCUDA:
    case kDLCUDAHost:
    case kDLCUDAManaged:
    case kDLROCM:
    case kDLROCMHost: *tensor = found; return capsule;
    case kDLMetal:
        ustore_py_raise(ustore_status_unsupported_k, "Metal exchange through DLPack is not supported yet");
        break;
    default:
        ustore_py_raise(ustore_status_device_k, "A DLPack tensor on device type %d is none UStore reads",
                        (int)found->device.device_type);
        break;
    }
    Py_DECREF(capsule);
    return NULL;
}

#pragma endregion DLPack

#pragma region Keys

PyObject* UUIDType = NULL;

/** Writes @p high then @p low big-endian into @p uuid, which is how an integer spells as a UUID. */
static void uuid_from_halves(unsigned long long high, unsigned long long low, ustore_uuid_t* uuid) {
    for (int byte_index = 7; byte_index >= 0; --byte_index, high >>= 8, low >>= 8) {
        uuid->bytes[byte_index] = (uint8_t)(high & 0xFF);
        uuid->bytes[byte_index + 8] = (uint8_t)(low & 0xFF);
    }
}

/** Reads a non-negative integer below 2**128 into @p uuid, as `uuid.UUID(int=n)` spells it. */
static int uuid_from_integer(PyObject* object, ustore_uuid_t* uuid) {
    PyObject* const integer = PyNumber_Index(object);
    if (!integer) return -1;
    unsigned long long low = PyLong_AsUnsignedLongLong(integer);
    unsigned long long high = 0;
    if (low == (unsigned long long)-1 && PyErr_Occurred()) {
        if (!PyErr_ExceptionMatches(PyExc_OverflowError)) {
            Py_DECREF(integer);
            return -1;
        }
        // Past 64 bits or negative, and a negative integer keeps a negative upper half, which refuses too
        PyErr_Clear();
        PyObject* const shift = PyLong_FromLong(64);
        PyObject* const upper = shift ? PyNumber_Rshift(integer, shift) : NULL;
        Py_XDECREF(shift);
        high = upper ? PyLong_AsUnsignedLongLong(upper) : (unsigned long long)-1;
        Py_XDECREF(upper);
        if (high == (unsigned long long)-1 && PyErr_Occurred()) {
            Py_DECREF(integer);
            return ustore_py_raise_from_cause(PyExc_OverflowError, "A key must be an integer in [0, 2**128)");
        }
        low = PyLong_AsUnsignedLongLongMask(integer);
    }
    Py_DECREF(integer);
    if (low == (unsigned long long)-1 && PyErr_Occurred()) return -1;
    uuid_from_halves(high, low, uuid);
    return 0;
}

/** Copies the sixteen bytes a `uuid.UUID` holds, which its `bytes` attribute spells big-endian. */
static int uuid_from_uuid(PyObject* object, ustore_uuid_t* uuid) {
    PyObject* const bytes = PyObject_GetAttrString(object, "bytes");
    if (!bytes) return -1;
    int const sized = PyBytes_Check(bytes) && PyBytes_Size(bytes) == (Py_ssize_t)sizeof(uuid->bytes);
    if (sized) memcpy(uuid->bytes, PyBytes_AsString(bytes), sizeof(uuid->bytes));
    Py_DECREF(bytes);
    if (!sized) PyErr_SetString(PyExc_TypeError, "A UUID must hold sixteen bytes");
    return sized ? 0 : -1;
}

int ustore_py_uuid_from_object(PyObject* object, ustore_uuid_t* uuid) {
    if (PyObject_TypeCheck(object, (PyTypeObject*)UUIDType)) return uuid_from_uuid(object, uuid);
    if (PyUnicode_Check(object)) {
        // `uuid.UUID` parses every spelling Python itself accepts, so the text is handed to it
        PyObject* const parsed = PyObject_Vectorcall(UUIDType, &object, 1, NULL);
        if (!parsed) return ustore_py_raise_from_cause(PyExc_ValueError, "Cannot read a UUID from %R", object);
        int const read = uuid_from_uuid(parsed, uuid);
        Py_DECREF(parsed);
        return read;
    }
    // `PyIndex_Check` rather than `PyLong_Check`, so a NumPy scalar - which is not a Python
    // integer but knows how to become one - is read the same way a literal is, while an array,
    // which exports an index too, is a sequence and falls through to the bytes it holds.
    if (PyIndex_Check(object) && !PySequence_Check(object)) return uuid_from_integer(object, uuid);
    if (PyObject_CheckBuffer(object)) {
        Py_buffer buffer;
        if (PyObject_GetBuffer(object, &buffer, PyBUF_SIMPLE) != 0) return -1;
        int const sized = buffer.len == (Py_ssize_t)sizeof(uuid->bytes);
        if (sized) memcpy(uuid->bytes, buffer.buf, sizeof(uuid->bytes));
        PyBuffer_Release(&buffer);
        if (sized) return 0;
        PyErr_Format(PyExc_ValueError, "A UUID spelled as bytes takes sixteen of them, not %zd", buffer.len);
        return -1;
    }
    PyErr_Format(PyExc_TypeError, "Cannot read a UUID from %S", Py_TYPE(object));
    return -1;
}

/** The keyword `uuid.UUID` reads raw bytes through, built once beside @c UUIDType. */
static PyObject* uuid_bytes_keyword = NULL;

int ustore_py_uuid_import(void) {
    if (UUIDType) return 0;
    PyObject* const uuid_module = PyImport_ImportModule("uuid");
    if (!uuid_module) return -1;
    UUIDType = PyObject_GetAttrString(uuid_module, "UUID");
    Py_DECREF(uuid_module);
    if (!UUIDType) return -1;
    PyObject* const keyword = PyUnicode_InternFromString("bytes");
    uuid_bytes_keyword = keyword ? PyTuple_Pack(1, keyword) : NULL;
    Py_XDECREF(keyword);
    if (uuid_bytes_keyword) return 0;
    Py_CLEAR(UUIDType);
    return -1;
}

PyObject* ustore_py_uuid_to_object(ustore_uuid_t const* uuid) {
    PyObject* const bytes = PyBytes_FromStringAndSize((char const*)uuid->bytes, (Py_ssize_t)sizeof(uuid->bytes));
    if (!bytes) return NULL;
    // The slot before the arguments is scratch the callee may view, as the offset flag permits.
    PyObject* arguments[2] = {NULL, bytes};
    PyObject* const object = PyObject_Vectorcall(UUIDType, arguments + 1, PY_VECTORCALL_ARGUMENTS_OFFSET,
                                                 uuid_bytes_keyword);
    Py_DECREF(bytes);
    return object;
}

int ustore_py_key_from_object(PyObject* object, ustore_key_t* key) {
    return ustore_py_uuid_from_object(object, &key->uuid);
}

int ustore_py_is_one_key(PyObject* object) {
    if (PyObject_TypeCheck(object, (PyTypeObject*)UUIDType)) return 1;
    if (PyUnicode_Check(object) || PyBytes_Check(object) || PyByteArray_Check(object)) return 1;
    // An array exports an index too, so only something that is not a sequence reads as one key.
    return PyIndex_Check(object) && !PySequence_Check(object);
}

/** Whether a buffer lays out 16-byte keys, one per item or one per row of sixteen bytes. */
static int buffer_holds_keys(Py_buffer const* buffer) {
    if (buffer->ndim == 1) return buffer->itemsize == (Py_ssize_t)sizeof(ustore_key_t);
    return buffer->ndim == 2 && buffer->itemsize == 1 && buffer->shape[1] == (Py_ssize_t)sizeof(ustore_key_t);
}

/** Whether a buffer lays out 64-bit integers, which convert into keys one by one. */
static int buffer_holds_integers(Py_buffer const* buffer) {
    if (buffer->ndim != 1 || buffer->itemsize != 8 || !buffer->format) return 0;
    char const* const format = buffer->format[0] == '@' || buffer->format[0] == '=' ? buffer->format + 1
                                                                                    : buffer->format;
    static char const readable[] = "qQlLnN";
    return format[0] != '\0' && format[1] == '\0' && strchr(readable, format[0]) != NULL;
}

/** Points @p batch at storage for @p count keys: the inline run, or one allocation past it. */
static int keys_reserve(ustore_py_keys_t* batch, size_t count) {
    if (count == 0) batch->keys = NULL;
    else if (count <= ustore_py_keys_inline_k) batch->keys = batch->inline_keys;
    else {
        batch->owned = (ustore_key_t*)PyMem_Malloc(count * sizeof(ustore_key_t));
        if (!batch->owned) {
            PyErr_NoMemory();
            return -1;
        }
        batch->keys = batch->owned;
    }
    batch->count = count;
    return 0;
}

/** Converts @p count packed 64-bit integers into keys, refusing a negative signed one. */
static int keys_from_integers(void const* data, size_t count, int is_signed, ustore_py_keys_t* batch) {
    if (keys_reserve(batch, count) != 0) return -1;
    char const* const items = (char const*)data;
    for (size_t index = 0; index != count; ++index) {
        uint64_t value = 0;
        memcpy(&value, items + index * 8, sizeof(value));
        if (is_signed && (int64_t)value < 0) {
            PyErr_SetString(PyExc_OverflowError, "A key must be an integer in [0, 2**128)");
            return -1;
        }
        uuid_from_halves(0, value, &batch->keys[index].uuid);
    }
    return 0;
}

/** Tries the DLPack routes: packed 16-byte keys are viewed wherever they live, as the library
 *  classifies the address, and packed 64-bit integers convert where the host reads them. */
static keys_route_t keys_from_dlpack(PyObject* object, ustore_executor_t executor, ustore_py_keys_t* batch) {
    DLTensor const* tensor = NULL;
    PyObject* const capsule = dlpack_import(object, executor, &tensor);
    if (!capsule) return PyErr_Occurred() ? keys_route_failed_k : keys_route_sequence_k;
    int64_t const rows = tensor->ndim >= 1 ? tensor->shape[0] : 0;
    int64_t const* const strides = tensor->strides;
    int const integral = (tensor->dtype.code == kDLInt || tensor->dtype.code == kDLUInt) && tensor->dtype.lanes == 1;
    void const* const data = ustore_py_advance_bytes_const_(tensor->data, tensor->byte_offset);
    if (integral && tensor->dtype.bits == 8 && tensor->ndim == 2 && tensor->shape[1] == (int64_t)sizeof(ustore_key_t) &&
        (!strides || (strides[1] == 1 && (strides[0] == (int64_t)sizeof(ustore_key_t) || rows <= 1)))) {
        batch->held = capsule;
        batch->count = (size_t)rows;
        batch->keys = rows ? (ustore_key_t*)data : NULL;
        return keys_route_viewed_k;
    }
    if (!dlpack_host_readable(tensor->device) || !integral || tensor->dtype.bits != 64 || tensor->ndim != 1 ||
        (strides && strides[0] != 1 && rows > 1)) {
        Py_DECREF(capsule);
        return keys_route_sequence_k;
    }
    int const converted = keys_from_integers(data, (size_t)rows, tensor->dtype.code == kDLInt, batch);
    Py_DECREF(capsule);
    return converted == 0 ? keys_route_converted_k : keys_route_failed_k;
}

/**
 *  @brief Takes the one Arrow array @p object exports, through @c __arrow_c_device_array__ first
 *      and @c __arrow_c_array__ otherwise, from host memory or an NVIDIA or AMD device. A device
 *      array still producing on its sync event is waited for through @p executor.
 *  @return 1 with @p imported filled, its capsules owned by the caller; 0 when @p object exports
 *      neither; -1 raising when the export fails or its producer cannot be waited for.
 */
static int arrow_import(PyObject* object, ustore_executor_t executor, arrow_import_t* imported) {
    static char const* const methods[2] = {"__arrow_c_device_array__", "__arrow_c_array__"};
    for (int host = 0; host != 2; ++host) {
        PyObject* const exporter = PyObject_GetAttrString(object, methods[host]);
        if (!exporter) {
            if (!PyErr_ExceptionMatches(PyExc_AttributeError)) return -1;
            PyErr_Clear();
            continue;
        }
        PyObject* const capsules = PyObject_CallNoArgs(exporter);
        Py_DECREF(exporter);
        if (!capsules) return -1;
        char const* const name = host ? "arrow_array" : "arrow_device_array";
        int const paired = PyTuple_Check(capsules) && PyTuple_Size(capsules) == 2 &&
                           PyCapsule_IsValid(PyTuple_GetItem(capsules, 0), "arrow_schema") &&
                           PyCapsule_IsValid(PyTuple_GetItem(capsules, 1), name);
        if (!paired) {
            Py_DECREF(capsules);
            PyErr_Format(PyExc_TypeError, "%s must answer an 'arrow_schema' capsule and an '%s' capsule", methods[host],
                         name);
            return -1;
        }
        imported->schema = PyCapsule_GetPointer(PyTuple_GetItem(capsules, 0), "arrow_schema");
        void* const pointer = PyCapsule_GetPointer(PyTuple_GetItem(capsules, 1), name);
        imported->capsules = capsules;
        if (host) {
            imported->array = (struct ArrowArray const*)pointer;
            imported->device = (DLDevice) {kDLCPU, 0};
            return 1;
        }
        struct ArrowDeviceArray const* const device_array = (struct ArrowDeviceArray const*)pointer;
        imported->array = &device_array->array;
        imported->device = (DLDevice) {(DLDeviceType)device_array->device_type, (int32_t)device_array->device_id};
        int failed = 0;
        switch (imported->device.device_type) {
        case kDLCPU: imported->device.device_id = 0; break;
        case kDLCUDA:
        case kDLCUDAHost:
        case kDLCUDAManaged:
        case kDLROCM:
        case kDLROCMHost: break;
        case kDLMetal:
            failed = ustore_py_raise(ustore_status_unsupported_k, "Metal exchange through Arrow is not supported yet");
            break;
        default:
            failed = ustore_py_raise(ustore_status_device_k, "An Arrow array on device type %d is none UStore reads",
                                     (int)imported->device.device_type);
            break;
        }
        if (!failed && device_array->sync_event)
            failed = ustore_py_executor_follow_and_drain(executor, device_array->sync_event, NULL);
        if (!failed) return 1;
        Py_DECREF(capsules);
        return -1;
    }
    return 0;
}

/** Whether the Arrow @p array holds a null, which only a validity bitmap with a zero bit spells. */
static int arrow_holds_null(struct ArrowArray const* array) {
    uint8_t const* const validities = array->n_buffers ? (uint8_t const*)array->buffers[0] : NULL;
    if (!validities || array->null_count == 0) return 0;
    for (int64_t index = array->offset; index != array->offset + array->length; ++index)
        if (!((validities[index / 8] >> (index % 8)) & 1)) return 1;
    return 0;
}

/** Tries the Arrow routes: <tt>fixed_size_binary(16)</tt> keys are viewed where they live, as the
 *  library classifies their address, and 64-bit integers convert where the host reads them. */
static keys_route_t keys_from_arrow(PyObject* object, ustore_executor_t executor, ustore_py_keys_t* batch) {
    arrow_import_t imported = {0};
    int const found = arrow_import(object, executor, &imported);
    if (found <= 0) return found ? keys_route_failed_k : keys_route_sequence_k;
    struct ArrowArray const* const array = imported.array;
    char const* const format = imported.schema->format;
    int const records = strcmp(format, "w:16") == 0;
    int const integers = strcmp(format, "l") == 0 || strcmp(format, "L") == 0;
    keys_route_t route = keys_route_sequence_k;
    if ((!records && !integers) || array->n_buffers != 2) route = keys_route_sequence_k;
    else if (dlpack_host_readable(imported.device) && arrow_holds_null(array)) {
        ustore_py_raise(ustore_status_invalid_argument_k, "An Arrow array of keys holds a null");
        route = keys_route_failed_k;
    }
    else if (records) {
        batch->count = (size_t)array->length;
        batch->keys = array->length ? (ustore_key_t*)array->buffers[1] + array->offset : NULL;
        batch->held = Py_NewRef(imported.capsules);
        route = keys_route_viewed_k;
    }
    else if (dlpack_host_readable(imported.device))
        route = keys_from_integers((int64_t const*)array->buffers[1] + array->offset, (size_t)array->length,
                                   format[0] == 'l', batch) == 0
                    ? keys_route_converted_k
                    : keys_route_failed_k;
    Py_DECREF(imported.capsules);
    return route;
}

/** Tries the CUDA Array Interface, viewing packed 16-byte keys wherever they live, as the library
 *  classifies the address: <tt>(keys, 16)</tt> bytes or <tt>(keys,)</tt> 16-byte records. */
static keys_route_t keys_from_cuda_array_interface(PyObject* object, ustore_executor_t executor,
                                                   ustore_py_keys_t* batch) {
    PyObject* const described = PyObject_GetAttrString(object, "__cuda_array_interface__");
    if (!described) {
        if (!PyErr_ExceptionMatches(PyExc_AttributeError)) return keys_route_failed_k;
        PyErr_Clear();
        return keys_route_sequence_k;
    }
    PyObject* const data = PyDict_Check(described) ? PyDict_GetItemString(described, "data") : NULL;
    PyObject* const shape = PyDict_Check(described) ? PyDict_GetItemString(described, "shape") : NULL;
    PyObject* const typestr = PyDict_Check(described) ? PyDict_GetItemString(described, "typestr") : NULL;
    PyObject* const strides = PyDict_Check(described) ? PyDict_GetItemString(described, "strides") : NULL;
    PyObject* const stream = PyDict_Check(described) ? PyDict_GetItemString(described, "stream") : NULL;
    keys_route_t route = keys_route_sequence_k;
    if (!data || !shape || !typestr || !PyTuple_Check(data) || PyTuple_Size(data) != 2 || !PyTuple_Check(shape) ||
        !PyUnicode_Check(typestr)) {
        PyErr_SetString(PyExc_TypeError, "__cuda_array_interface__ must hold data, shape and typestr");
        route = keys_route_failed_k;
    }
    else if (stream && stream != Py_None &&
             (!PyLong_Check(stream) ||
              ustore_py_executor_follow_and_drain(executor, NULL, PyLong_AsVoidPtr(stream)) != 0)) {
        if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "A CUDA Array Interface stream is an integer");
        route = keys_route_failed_k;
    }
    else {
        Py_ssize_t const dimensions = PyTuple_Size(shape);
        long long const rows = dimensions ? PyLong_AsLongLong(PyTuple_GetItem(shape, 0)) : 0;
        long long const width = dimensions == 2 ? PyLong_AsLongLong(PyTuple_GetItem(shape, 1)) : 0;
        int const bytes = dimensions == 2 && width == (long long)sizeof(ustore_key_t) &&
                          PyUnicode_CompareWithASCIIString(typestr, "|u1") == 0;
        int const records = dimensions == 1 && PyUnicode_CompareWithASCIIString(typestr, "|V16") == 0;
        void* const address = PyLong_AsVoidPtr(PyTuple_GetItem(data, 0));
        if (PyErr_Occurred()) route = keys_route_failed_k;
        else if ((bytes || records) && (!strides || strides == Py_None)) {
            batch->count = (size_t)rows;
            batch->keys = rows ? (ustore_key_t*)address : NULL;
            batch->held = Py_NewRef(object);
            route = keys_route_viewed_k;
        }
    }
    Py_DECREF(described);
    return route;
}

/**
 *  @brief Tries the buffer routes, falling back to a per-element conversion otherwise.
 *
 *  Only the failure the buffer request itself provoked is cleared, so nothing an exporter raised on
 *  its own behalf is swallowed.
 */
static keys_route_t keys_from_buffer(PyObject* object, ustore_py_keys_t* batch) {
    if (!PyObject_CheckBuffer(object)) return keys_route_sequence_k;
    if (PyObject_GetBuffer(object, &batch->buffer, PyBUF_C_CONTIGUOUS | PyBUF_FORMAT) != 0) {
        PyErr_Clear();
        return keys_route_sequence_k;
    }
    batch->viewed = 1;
    Py_buffer const* const buffer = &batch->buffer;
    if (buffer_holds_keys(buffer)) {
        batch->count = (size_t)buffer->shape[0];
        // The ABI spells an empty batch with no keys at all, and refuses an address for no tasks.
        batch->keys = batch->count ? (ustore_key_t*)buffer->buf : NULL;
        return keys_route_viewed_k;
    }
    if (buffer_holds_integers(buffer)) {
        char const kind = buffer->format[0] == '@' || buffer->format[0] == '=' ? buffer->format[1] : buffer->format[0];
        int const is_signed = kind == 'q' || kind == 'l' || kind == 'n';
        int const converted = keys_from_integers(buffer->buf, (size_t)buffer->shape[0], is_signed, batch);
        PyBuffer_Release(&batch->buffer);
        batch->viewed = 0;
        return converted == 0 ? keys_route_converted_k : keys_route_failed_k;
    }
    PyBuffer_Release(&batch->buffer);
    batch->viewed = 0;
    return keys_route_sequence_k;
}

int ustore_py_keys_from_object(PyObject* object, ustore_executor_t executor, ustore_py_keys_t* batch) {
    memset(batch, 0, sizeof(*batch));
    // Text and bytes are sequences too, and iterating one would answer a key per character
    if (ustore_py_is_one_key(object)) {
        PyErr_Format(PyExc_TypeError, "A batch of keys takes a sequence or a buffer, not one %S", Py_TYPE(object));
        return -1;
    }

    // DLPack, Arrow, the CUDA Array Interface, then the buffer protocol, as USearch and UForm.
    keys_route_t route = keys_from_dlpack(object, executor, batch);
    if (route == keys_route_sequence_k) route = keys_from_arrow(object, executor, batch);
    if (route == keys_route_sequence_k) route = keys_from_cuda_array_interface(object, executor, batch);
    if (route == keys_route_sequence_k) route = keys_from_buffer(object, batch);
    switch (route) {
    case keys_route_viewed_k:
    case keys_route_converted_k: return 0;
    case keys_route_failed_k: ustore_py_keys_release(batch); return -1;
    case keys_route_sequence_k: break;
    }

    PyObject* const sequence = PySequence_Fast(object, "Expected a sequence of keys or a buffer of keys");
    if (!sequence) return -1;
    Py_ssize_t const count = PySequence_Size(sequence);
    if (keys_reserve(batch, (size_t)count) != 0) {
        Py_DECREF(sequence);
        return -1;
    }
    for (Py_ssize_t entry_index = 0; entry_index != count; ++entry_index) {
        PyObject* const entry = PySequence_GetItem(sequence, entry_index);
        int const read = entry ? ustore_py_key_from_object(entry, &batch->keys[entry_index]) : -1;
        Py_XDECREF(entry);
        if (read != 0) {
            Py_DECREF(sequence);
            ustore_py_keys_release(batch);
            return -1;
        }
    }
    Py_DECREF(sequence);
    return 0;
}

int ustore_py_keys_from_subscript(PyObject* object, ustore_executor_t executor, ustore_py_keys_t* batch) {
    if (!ustore_py_is_one_key(object)) return ustore_py_keys_from_object(object, executor, batch) == 0 ? 0 : -1;
    memset(batch, 0, sizeof(*batch));
    if (ustore_py_key_from_object(object, &batch->inline_keys[0]) != 0) return -1;
    batch->keys = batch->inline_keys;
    batch->count = 1;
    return 1;
}

void ustore_py_keys_release(ustore_py_keys_t* batch) {
    if (batch->viewed) PyBuffer_Release(&batch->buffer);
    Py_CLEAR(batch->held);
    if (batch->owned) PyMem_Free(batch->owned);
    batch->viewed = 0;
    batch->owned = NULL;
    batch->keys = NULL;
    batch->count = 0;
}

#pragma endregion Keys

#pragma region Strings Views

/** Writes the view of every requested string out of the views the call pinned when it was gathered. */
static void strings_get_each(void const* handle, ustore_size_t const* indices, ustore_size_t count,
                             ustore_bytes_view_t* views) {
    ustore_bytes_view_t const* const pinned = (ustore_bytes_view_t const*)handle;
    for (ustore_size_t index = 0; index != count; ++index) views[index] = pinned[indices[index]];
}

/** Writes the one view the call pinned for every requested string. */
static void strings_get_repeated(void const* handle, ustore_size_t const* Py_UNUSED(indices), ustore_size_t count,
                                 ustore_bytes_view_t* views) {
    ustore_bytes_view_t const repeated = *(ustore_bytes_view_t const*)handle;
    for (ustore_size_t index = 0; index != count; ++index) views[index] = repeated;
}

ustore_strings_view_t ustore_py_strings_each(ustore_bytes_view_t const* views) {
    ustore_strings_view_t strings = {.layout = ustore_strings_layout_accessor_k};
    strings.data.accessor.get = strings_get_each;
    strings.data.accessor.handle = views;
    return strings;
}

ustore_strings_view_t ustore_py_strings_repeated(ustore_bytes_view_t const* view) {
    ustore_strings_view_t strings = {.layout = ustore_strings_layout_accessor_k};
    strings.data.accessor.get = strings_get_repeated;
    strings.data.accessor.handle = view;
    return strings;
}

ustore_bytes_view_t ustore_py_tape_string(ustore_strings_view_t const* tape, size_t index) {
    uint8_t const* data = tape->data.u64_tape.data;
    uint64_t begin = 0, end = 0;
    if (tape->layout == ustore_strings_layout_u32_tape_k) {
        data = tape->data.u32_tape.data;
        begin = tape->data.u32_tape.offsets[index], end = tape->data.u32_tape.offsets[index + 1];
    }
    else begin = tape->data.u64_tape.offsets[index], end = tape->data.u64_tape.offsets[index + 1];
    // A tape of empty strings may hold no bytes at all, and no address may be offset from NULL.
    ustore_bytes_view_t const string = {data ? data + begin : data, end - begin};
    return string;
}

ustore_size_t ustore_py_tape_bytes(ustore_strings_view_t const* tape, size_t count) {
    if (tape->layout == ustore_strings_layout_u32_tape_k)
        return tape->data.u32_tape.offsets ? tape->data.u32_tape.offsets[count] : 0;
    return tape->data.u64_tape.offsets ? tape->data.u64_tape.offsets[count] : 0;
}

#pragma endregion Strings Views

#pragma region Contents

int ustore_py_contents_reserve(ustore_py_contents_t* batch, size_t count, ustore_py_contents_spread_t spread) {
    memset(batch, 0, sizeof(*batch));
    batch->spread = spread;
    if (count <= ustore_py_contents_inline_k) {
        batch->views = batch->inline_views;
        batch->buffers = batch->inline_buffers;
    }
    else {
        // One block carves into both runs, the views leading, so a batch of any width is one allocation.
        size_t const widest = sizeof(ustore_bytes_view_t) + sizeof(Py_buffer);
        if (count > (size_t)PY_SSIZE_T_MAX / widest) {
            PyErr_NoMemory();
            return -1;
        }
        batch->block = PyMem_Malloc(count * widest);
        if (!batch->block) {
            PyErr_NoMemory();
            return -1;
        }
        batch->views = (ustore_bytes_view_t*)batch->block;
        batch->buffers = (Py_buffer*)(void*)(batch->views + count);
    }
    batch->view = spread == ustore_py_contents_broadcast_k ? ustore_py_strings_repeated(batch->views)
                                                           : ustore_py_strings_each(batch->views);
    return 0;
}

int ustore_py_contents_view(PyObject* object, ustore_py_contents_t* batch) {
    Py_buffer* const buffer = &batch->buffers[batch->viewed];
    if (PyObject_GetBuffer(object, buffer, PyBUF_SIMPLE) != 0)
        return ustore_py_raise_from_cause(PyExc_TypeError, "A value must be bytes-like, not %S; remove() removes keys",
                                          Py_TYPE(object));
    ++batch->viewed;
    batch->views[batch->count].data = (uint8_t const*)buffer->buf;
    batch->views[batch->count].length = (ustore_size_t)buffer->len;
    ++batch->count;
    return 0;
}

/** The width of the unsigned offsets @p buffer lays out, four or eight bytes, or zero for anything else. */
static size_t buffer_offsets_width(Py_buffer const* buffer) {
    if (buffer->ndim != 1 || (buffer->itemsize != 4 && buffer->itemsize != 8) || !buffer->format) return 0;
    char const* const format = buffer->format[0] == '@' || buffer->format[0] == '=' ? buffer->format + 1
                                                                                    : buffer->format;
    static char const readable[] = "ILQN";
    int const offsets = format[0] != '\0' && format[1] == '\0' && strchr(readable, format[0]) != NULL;
    return offsets ? (size_t)buffer->itemsize : 0;
}

/** Reads a `(data, offsets)` tuple as a tape: 1 for one, 0 when its second item lays out no offsets, -1 failing. */
static int contents_from_pair(PyObject* object, ustore_py_contents_t* batch) {
    if (PyTuple_Size(object) != 2) return 0;
    PyObject* const offsets_object = PyTuple_GetItem(object, 1);
    if (!PyObject_CheckBuffer(offsets_object)) return 0;
    Py_buffer* const data = &batch->buffers[0];
    Py_buffer* const offsets = &batch->buffers[1];
    // Only a buffer of unsigned offsets makes the pair a tape, so one that exports none leaves it two values.
    if (PyObject_GetBuffer(offsets_object, offsets, PyBUF_C_CONTIGUOUS | PyBUF_FORMAT) != 0) {
        PyErr_Clear();
        return 0;
    }
    size_t const width = buffer_offsets_width(offsets);
    if (!width || offsets->shape[0] == 0) {
        PyBuffer_Release(offsets);
        return 0;
    }
    if (PyObject_GetBuffer(PyTuple_GetItem(object, 0), data, PyBUF_SIMPLE) != 0) {
        PyBuffer_Release(offsets);
        return ustore_py_raise_from_cause(PyExc_TypeError, "The data of a tape must be bytes-like, not %S",
                                          Py_TYPE(PyTuple_GetItem(object, 0)));
    }
    batch->viewed = 2;
    batch->count = (size_t)offsets->shape[0] - 1;

    // The engine reads every string as the difference of two neighbouring offsets, so they must climb within the data.
    uint64_t previous = 0;
    for (size_t index = 0; index <= batch->count; ++index) {
        uint64_t const offset = width == 4 ? ((uint32_t const*)offsets->buf)[index]
                                           : ((uint64_t const*)offsets->buf)[index];
        if (offset < previous || offset > (uint64_t)data->len)
            return ustore_py_raise(ustore_status_invalid_argument_k,
                                   "The offsets of a tape must climb within its %zd bytes", data->len);
        previous = offset;
    }
    batch->view.layout = width == 4 ? ustore_strings_layout_u32_tape_k : ustore_strings_layout_u64_tape_k;
    if (width == 4) batch->view.data.u32_tape.data = data->buf, batch->view.data.u32_tape.offsets = offsets->buf;
    else batch->view.data.u64_tape.data = data->buf, batch->view.data.u64_tape.offsets = offsets->buf;
    return 1;
}

/** Reads an Arrow array of binary or text as a tape: 1 for one, 0 when @p object exports none, -1 failing. */
static int contents_from_arrow(PyObject* object, ustore_executor_t executor, ustore_py_contents_t* batch) {
    arrow_import_t imported = {0};
    int const found = arrow_import(object, executor, &imported);
    if (found <= 0) return found;
    struct ArrowArray const* const array = imported.array;
    char const* const format = imported.schema->format;
    int const narrow = strcmp(format, "z") == 0 || strcmp(format, "u") == 0;
    int const wide = strcmp(format, "Z") == 0 || strcmp(format, "U") == 0;
    int read = -1;
    if (!dlpack_host_readable(imported.device))
        ustore_py_raise(ustore_status_device_k, "An Arrow array of values on device type %d is none the host reads",
                        (int)imported.device.device_type);
    else if (!narrow && !wide)
        PyErr_Format(PyExc_TypeError,
                     "An Arrow array of values is binary, large_binary, string or large_string, not of format '%s'",
                     format);
    else if (array->n_buffers != 3)
        PyErr_Format(PyExc_TypeError, "An Arrow array of values holds three buffers, not %lld",
                     (long long)array->n_buffers);
    else if (arrow_holds_null(array))
        ustore_py_raise(ustore_status_invalid_argument_k,
                        "An Arrow array of values holds a null; remove() removes keys");
    else {
        // The capsules free the array's buffers once they die, so holding them keeps it readable.
        batch->held = Py_NewRef(imported.capsules);
        batch->count = (size_t)array->length;
        uint8_t const* const data = (uint8_t const*)array->buffers[2];
        if (narrow) {
            batch->view.layout = ustore_strings_layout_u32_tape_k;
            batch->view.data.u32_tape.data = data;
            batch->view.data.u32_tape.offsets = (uint32_t const*)array->buffers[1] + array->offset;
        }
        else {
            batch->view.layout = ustore_strings_layout_u64_tape_k;
            batch->view.data.u64_tape.data = data;
            batch->view.data.u64_tape.offsets = (uint64_t const*)array->buffers[1] + array->offset;
        }
        read = 1;
    }
    Py_DECREF(imported.capsules);
    return read;
}

int ustore_py_contents_from_tape(PyObject* object, ustore_executor_t executor, ustore_py_contents_t* batch) {
    // The common batches are builtins no Arrow exporter derives from, so they skip the lookup of its method.
    if (PyList_CheckExact(object) || PyBytes_CheckExact(object) || PyByteArray_CheckExact(object) ||
        PyUnicode_CheckExact(object) || PyDict_CheckExact(object))
        return 0;
    memset(batch, 0, sizeof(*batch));
    batch->views = batch->inline_views;
    batch->buffers = batch->inline_buffers;
    int const read = PyTuple_CheckExact(object) ? contents_from_pair(object, batch)
                                                : contents_from_arrow(object, executor, batch);
    if (read < 0) ustore_py_contents_release(batch);
    return read;
}

void ustore_py_contents_release(ustore_py_contents_t* batch) {
    for (size_t buffer_index = 0; buffer_index != batch->viewed; ++buffer_index)
        PyBuffer_Release(&batch->buffers[buffer_index]);
    batch->viewed = 0;
    if (batch->block) PyMem_Free(batch->block);
    batch->block = NULL;
    batch->count = 0;
    Py_CLEAR(batch->held);
}

/** Views one text into the next view of @p texts: a string as the UTF-8 bytes it caches, a
 *  bytes-like object as it is, None refused, and any other item through @p serializer where
 *  there is one. */
static int text_view(PyObject* object, ustore_py_text_serializer_t serializer, void* state, ustore_py_texts_t* texts) {
    ustore_py_contents_t* const batch = &texts->contents;
    if (!PyUnicode_Check(object)) {
        if (!serializer || object == Py_None || PyObject_CheckBuffer(object))
            return ustore_py_contents_view(object, batch);
        return serializer(object, state);
    }
    Py_ssize_t length = 0;
    char const* const text = PyUnicode_AsUTF8AndSize(object, &length);
    if (!text) return -1;
    batch->views[batch->count].data = (uint8_t const*)text;
    batch->views[batch->count].length = (ustore_size_t)length;
    ++batch->count;
    return 0;
}

int ustore_py_texts_from_object(PyObject* object, char const* argument, ustore_py_text_serializer_t serializer,
                                void* state, ustore_py_texts_t* texts) {
    memset(texts, 0, sizeof(*texts));
    int const tape = ustore_py_contents_from_tape(object, NULL, &texts->contents);
    if (tape != 0) return tape < 0 ? -1 : 0;

    int const one = PyUnicode_Check(object) || PyObject_CheckBuffer(object) || PyDict_Check(object);
    texts->held = one ? Py_NewRef(object) : PySequence_Tuple(object);
    if (!texts->held)
        return ustore_py_raise_from_cause(PyExc_TypeError, "The %s are a tape, a sequence of them or one, not %S",
                                          argument, Py_TYPE(object));
    size_t const count = one ? 1 : (size_t)PyTuple_Size(texts->held);
    if (ustore_py_contents_reserve(&texts->contents, count,
                                   one ? ustore_py_contents_broadcast_k : ustore_py_contents_per_task_k) != 0) {
        Py_CLEAR(texts->held);
        return -1;
    }
    for (size_t task_index = 0; task_index != count; ++task_index)
        if (text_view(one ? object : PyTuple_GetItem(texts->held, (Py_ssize_t)task_index), serializer, state, texts) !=
            0) {
            ustore_py_texts_release(texts);
            return -1;
        }
    return 0;
}

void ustore_py_texts_release(ustore_py_texts_t* texts) {
    ustore_py_contents_release(&texts->contents);
    Py_CLEAR(texts->held);
}

#pragma endregion Contents

#pragma region Spans

static char const doc_Span[] = "A read-only window into an arena, which a memoryview is built over.";

int ustore_py_buffer_fill(Py_buffer* view, PyObject* owner, void const* data, char const* format, Py_ssize_t itemsize,
                          int ndim, Py_ssize_t* shape, Py_ssize_t* strides, int flags) {
    if ((flags & PyBUF_WRITABLE) == PyBUF_WRITABLE) {
        view->obj = NULL;
        PyErr_SetString(PyExc_BufferError, "The outputs a call wrote into an arena are read-only");
        return -1;
    }
    // The buffer holds the arena's outputs, which refuses every call naming it until released.
    if (ustore_py_view_hold(owner) != 0) {
        view->obj = NULL;
        return -1;
    }
    Py_ssize_t items = 1;
    for (int dimension = 0; dimension != ndim; ++dimension) items *= shape[dimension];

    // An empty run may hold no address at all, and a buffer must still point somewhere.
    view->buf = data ? (void*)data : (void*)owner;
    view->obj = Py_NewRef(owner);
    view->len = items * itemsize;
    view->readonly = 1;
    view->itemsize = itemsize;
    view->format = (flags & PyBUF_FORMAT) == PyBUF_FORMAT ? (char*)format : NULL;
    // A consumer that asks for no shape reads the buffer as one run of bytes.
    view->ndim = (flags & PyBUF_ND) == PyBUF_ND ? ndim : 1;
    view->shape = (flags & PyBUF_ND) == PyBUF_ND ? shape : NULL;
    view->strides = (flags & PyBUF_STRIDES) == PyBUF_STRIDES ? strides : NULL;
    view->suboffsets = NULL;
    view->internal = NULL;
    return 0;
}

PyObject* ustore_py_span_view(PyObject* arena, uint64_t generation, void const* data, char const* format,
                              Py_ssize_t itemsize, int ndim, Py_ssize_t const* shape) {
    Span* const span = PyObject_New(Span, SpanType);
    if (!span) return NULL;
    span->arena = Py_NewRef(arena);
    span->generation = generation;
    span->data = data;
    span->format = format;
    span->itemsize = itemsize;
    span->ndim = ndim;
    span->shape[0] = shape[0];
    span->shape[1] = ndim == 2 ? shape[1] : 1;
    span->strides[0] = ndim == 2 ? itemsize * shape[1] : itemsize;
    span->strides[1] = itemsize;
    // The view holds the span through its buffer, and the span holds the owner.
    PyObject* const view = PyMemoryView_FromObject((PyObject*)span);
    Py_DECREF(span);
    return view;
}

static void Span_dealloc(Span* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    Py_XDECREF(self->arena);
    PyObject_Free(self);
    Py_DECREF(type);
}

static int Span_getbuffer(Span* self, Py_buffer* view, int flags) {
    view->obj = NULL;
    return ustore_py_buffer_fill(view, (PyObject*)self, self->data, self->format, self->itemsize, self->ndim,
                                 self->shape, self->strides, flags);
}

static PyMethodDef Span_methods[] = {
    {"__dlpack__", (PyCFunction)(void (*)(void))ustore_py_dlpack, ustore_py_method_flags_k, ustore_py_dlpack_doc},
    {"__dlpack_device__", ustore_py_dlpack_device_answer, METH_NOARGS, ustore_py_dlpack_device_doc},
    {NULL, NULL, 0, NULL},
};

static PyType_Slot Span_slots[] = {
    {Py_tp_doc, (void*)doc_Span},
    {Py_tp_dealloc, (void*)Span_dealloc},
    {Py_bf_getbuffer, (void*)Span_getbuffer},
    {Py_bf_releasebuffer, (void*)ustore_py_view_releasebuffer},
    {Py_tp_methods, Span_methods},
    {0, NULL},
};

PyType_Spec Span_spec = {
    .name = "ustore.Span",
    .basicsize = sizeof(Span),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Span_slots,
};

PyTypeObject* SpanType;

#pragma endregion Spans

#pragma region Value Tapes

static char const doc_Values[] =                                                                //
    "The values one batch read wrote into an `Arena`, viewing it until it rewinds.\n"           //
    "\n"                                                                                        //
    "Indexing answers a `memoryview` over the stored bytes, or None where the key was\n"        //
    "absent; nothing is copied, and `bytes(values[index])` is where a copy happens. The\n"      //
    "whole batch exports through the Arrow C data interface as `binary`, or as\n"               //
    "`large_binary` once its bytes outgrow 32-bit offsets, so `pyarrow.array(values)` reads\n"  //
    "the arena in place too, and a write takes it back as the tape it is. Read after a later\n" //
    "call rewound the arena, it reads whatever the arena then holds.";

PyObject* ustore_py_values_new(PyObject* arena, uint64_t generation, ustore_octet_t const* presences,
                               ustore_strings_view_t const* tape, size_t count) {
    Values* const instance = PyObject_New(Values, ValuesType);
    if (!instance) return NULL;
    instance->arena = Py_NewRef(arena);
    instance->generation = generation;
    instance->cuda_array_interface_reads = 0;
    instance->presences = presences;
    instance->tape = *tape;
    instance->count = count;
    return (PyObject*)instance;
}

static void Values_dealloc(Values* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    // Each read of the CUDA Array Interface handed a consumer the address, which counts until now.
    for (; self->cuda_array_interface_reads; --self->cuda_array_interface_reads)
        ustore_py_view_release((PyObject*)self);
    Py_XDECREF(self->arena);
    PyObject_Free(self);
    Py_DECREF(type);
}

int ustore_py_present(ustore_octet_t const* presences, size_t task_index) {
    return presences && ((presences[task_index / 8] >> (task_index % 8)) & 1);
}

/** Whether task @p task_index of @p values found its key, where a tape without presence bits holds every value. */
static int values_present(Values const* values, size_t task_index) {
    return !values->presences || ustore_py_present(values->presences, task_index);
}

/** The bytes of every value of @p values, back to back, which a read of no values may leave without an address. */
static uint8_t const* values_data(Values const* values) {
    return values->tape.layout == ustore_strings_layout_u32_tape_k ? values->tape.data.u32_tape.data
                                                                   : values->tape.data.u64_tape.data;
}

static Py_ssize_t Values_length(Values* self) { return (Py_ssize_t)self->count; }

static PyObject* Values_item(Values* self, Py_ssize_t task_index) {
    // `PySequence_GetItem` normalizes a negative index before reaching here.
    if (task_index < 0 || (size_t)task_index >= self->count) {
        PyErr_SetString(PyExc_IndexError, "Task index out of range");
        return NULL;
    }
    if (ustore_py_view_hold_for_host((PyObject*)self) != 0) return NULL;
    PyObject* item = NULL;
    if (!values_present(self, (size_t)task_index)) item = Py_NewRef(Py_None);
    else {
        ustore_bytes_view_t const value = ustore_py_tape_string(&self->tape, (size_t)task_index);
        Py_ssize_t const shape = (Py_ssize_t)value.length;
        item = ustore_py_span_view(self->arena, self->generation, value.data, "B", 1, 1, &shape);
    }
    ustore_py_view_release((PyObject*)self);
    return item;
}

static int Values_getbuffer(Values* self, Py_buffer* view, int flags) {
    view->obj = NULL;
    if (ustore_py_view_buffer_readable((PyObject*)self) != 0) return -1;
    if (ustore_py_view_hold((PyObject*)self) != 0) return -1;
    // A tape of no values still answers a buffer, so a caller need not special-case an empty read.
    void* const data = values_data(self) ? (void*)values_data(self) : (void*)self;
    Py_ssize_t const bytes = (Py_ssize_t)ustore_py_tape_bytes(&self->tape, self->count);
    int const filled = PyBuffer_FillInfo(view, (PyObject*)self, data, bytes, 1, flags);
    if (filled != 0) ustore_py_view_release((PyObject*)self);
    return filled;
}

static PyObject* Values_repr(Values* self) { return PyUnicode_FromFormat("Values(count=%zu)", self->count); }

static char const doc_Values_lengths[] = "The length of every value, with None where the key was absent, as a tuple.";

static PyObject* Values_get_lengths(Values* self, void* Py_UNUSED(closure)) {
    if (ustore_py_view_hold_for_host((PyObject*)self) != 0) return NULL;
    PyObject* lengths = PyTuple_New((Py_ssize_t)self->count);
    for (size_t task_index = 0; lengths && task_index != self->count; ++task_index) {
        ustore_size_t const length = ustore_py_tape_string(&self->tape, task_index).length;
        PyObject* const entry = !values_present(self, task_index) ? Py_NewRef(Py_None)
                                                                  : PyLong_FromUnsignedLongLong(length);
        if (!entry) Py_CLEAR(lengths);
        else PyTuple_SetItem(lengths, (Py_ssize_t)task_index, entry);
    }
    ustore_py_view_release((PyObject*)self);
    return lengths;
}

/** Any readable address, for offsets or a tape of no bytes that a host consumer dereferences. */
static int64_t const values_export_empty_k[1] = {0};

static void values_schema_release(struct ArrowSchema* schema) { schema->release = NULL; }

/** Lets go of the exported @c Values, taking the interpreter, as a consumer may release from a
 *  thread of its own. */
static void values_array_release(struct ArrowArray* array) {
    values_export_t* const exported = (values_export_t*)array->private_data;
    PyGILState_STATE const state = PyGILState_Ensure();
    ustore_py_view_release((PyObject*)exported->owner);
    Py_DECREF(exported->owner);
    PyGILState_Release(state);
    free(exported);
    array->release = NULL;
}

static void values_schema_capsule_free(PyObject* capsule) {
    struct ArrowSchema* const schema = (struct ArrowSchema*)PyCapsule_GetPointer(capsule, "arrow_schema");
    if (schema->release) schema->release(schema);
    free(schema);
}

static void values_array_capsule_free(PyObject* capsule) {
    struct ArrowArray* const array = (struct ArrowArray*)PyCapsule_GetPointer(capsule, "arrow_array");
    if (array->release) array->release(array);
    free(array);
}

static char const doc_Values_arrow_c_array[] =                                             //
    "__arrow_c_array__(requested_schema=None) answers the schema and array PyCapsules.\n"  //
    "\n"                                                                                   //
    "Exports the batch as Arrow `binary` with the 32-bit offsets the read wrote, or as\n"  //
    "`large_binary` with 64-bit ones once its bytes outgrow 4 GiB, with a value missing\n" //
    "where the key was absent. The presence bits, offsets and bytes the read wrote are\n"  //
    "exported in place, and the array keeps this object and its arena alive until Arrow\n" //
    "releases it. A requested schema is ignored, and Arrow casts from the exported type\n" //
    "where it asked for another.";

/** The schema and array capsules pointing at the tape @p self views, wherever its arena lives. */
static PyObject* values_arrow_capsules(Values* self) {
    DLDevice const device = arena_device(self->arena);
    struct ArrowSchema* const schema = (struct ArrowSchema*)calloc(1, sizeof(struct ArrowSchema));
    struct ArrowArray* const array = (struct ArrowArray*)calloc(1, sizeof(struct ArrowArray));
    values_export_t* const exported = (values_export_t*)calloc(1, sizeof(values_export_t));
    if (!schema || !array || !exported) {
        free(exported);
        free(array);
        free(schema);
        PyErr_NoMemory();
        return NULL;
    }
    if (ustore_py_view_hold((PyObject*)self) != 0) {
        free(exported);
        free(array);
        free(schema);
        return NULL;
    }

    int const narrow = self->tape.layout == ustore_strings_layout_u32_tape_k;
    void const* const offsets = narrow ? (void const*)self->tape.data.u32_tape.offsets
                                       : (void const*)self->tape.data.u64_tape.offsets;
    void const* const empty = dlpack_host_readable(device) ? (void const*)values_export_empty_k : NULL;
    schema->format = narrow ? "z" : "Z";
    schema->name = "";
    schema->flags = ARROW_FLAG_NULLABLE;
    schema->release = values_schema_release;

    exported->owner = (Values*)Py_NewRef((PyObject*)self);
    exported->buffers[0] = self->presences;
    exported->buffers[1] = offsets ? offsets : empty;
    exported->buffers[2] = values_data(self) ? (void const*)values_data(self) : empty;
    array->length = (int64_t)self->count;
    // The count of absent keys is left for the consumer to take from the presence bits, where there are any.
    array->null_count = self->presences ? -1 : 0;
    array->n_buffers = 3;
    array->buffers = exported->buffers;
    array->release = values_array_release;
    array->private_data = exported;

    PyObject* const schema_capsule = PyCapsule_New(schema, "arrow_schema", values_schema_capsule_free);
    if (!schema_capsule) {
        free(schema);
        values_array_release(array);
        free(array);
        return NULL;
    }
    PyObject* const array_capsule = PyCapsule_New(array, "arrow_array", values_array_capsule_free);
    if (!array_capsule) {
        Py_DECREF(schema_capsule);
        values_array_release(array);
        free(array);
        return NULL;
    }
    PyObject* const capsules = PyTuple_Pack(2, schema_capsule, array_capsule);
    Py_DECREF(schema_capsule);
    Py_DECREF(array_capsule);
    return capsules;
}

static PyMethodDef Values_methods[] = {
    {"__arrow_c_array__", (PyCFunction)(void (*)(void))ustore_py_arrow_c_array, ustore_py_method_flags_k,
     doc_Values_arrow_c_array},
    {"__arrow_c_device_array__", (PyCFunction)(void (*)(void))ustore_py_arrow_c_device_array, ustore_py_method_flags_k,
     ustore_py_arrow_c_device_array_doc},
    {"__dlpack__", (PyCFunction)(void (*)(void))ustore_py_dlpack, ustore_py_method_flags_k, ustore_py_dlpack_doc},
    {"__dlpack_device__", ustore_py_dlpack_device_answer, METH_NOARGS, ustore_py_dlpack_device_doc},
    {NULL, NULL, 0, NULL},
};

static PyGetSetDef Values_getset[] = {
    {"lengths", (getter)Values_get_lengths, NULL, doc_Values_lengths, NULL},
    {"__cuda_array_interface__", (getter)ustore_py_cuda_array_interface, NULL, ustore_py_cuda_array_interface_doc,
     NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot Values_slots[] = {
    {Py_tp_doc, (void*)doc_Values},
    {Py_tp_dealloc, (void*)Values_dealloc},
    {Py_tp_repr, (void*)Values_repr},
    {Py_sq_length, (void*)Values_length},
    {Py_sq_item, (void*)Values_item},
    {Py_bf_getbuffer, (void*)Values_getbuffer},
    {Py_bf_releasebuffer, (void*)ustore_py_view_releasebuffer},
    {Py_tp_methods, Values_methods},
    {Py_tp_getset, Values_getset},
    {0, NULL},
};

PyType_Spec Values_spec = {
    .name = "ustore.Values",
    .basicsize = sizeof(Values),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Values_slots,
};

PyTypeObject* ValuesType;

#pragma endregion Value Tapes

#pragma region Key Tapes

static char const doc_Keys[] =                                                                 //
    "The keys one batch scan or sample wrote into an `Arena`, viewing it until it rewinds.\n"  //
    "\n"                                                                                       //
    "Indexing answers a tuple of `uuid.UUID` keys for one task, which is where a copy\n"       //
    "happens. The whole tape exports through the buffer protocol as an array of shape\n"       //
    "`(keys, 16)` bytes, so `np.asarray(keys)` reads it without copying. Read after a later\n" //
    "call rewound the arena, it reads whatever the arena then holds.";

PyObject* ustore_py_keys_new(PyObject* arena, uint64_t generation, ustore_length_t const* offsets,
                             ustore_key_t const* tape, size_t count, float const* scores) {
    Keys* const instance = PyObject_New(Keys, KeysType);
    if (!instance) return NULL;
    instance->arena = Py_NewRef(arena);
    instance->generation = generation;
    instance->cuda_array_interface_reads = 0;
    instance->offsets = offsets;
    instance->tape = tape;
    instance->scores = scores;
    instance->count = count;
    // The keys found are known once the call wrote the last offset, while the call still holds the arena.
    instance->shape[0] = offsets ? (Py_ssize_t)offsets[count] : 0;
    instance->shape[1] = (Py_ssize_t)sizeof(ustore_key_t);
    instance->strides[0] = (Py_ssize_t)sizeof(ustore_key_t);
    instance->strides[1] = 1;
    return (PyObject*)instance;
}

static void Keys_dealloc(Keys* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    // Each read of the CUDA Array Interface handed a consumer the address, which counts until now.
    for (; self->cuda_array_interface_reads; --self->cuda_array_interface_reads)
        ustore_py_view_release((PyObject*)self);
    Py_XDECREF(self->arena);
    PyObject_Free(self);
    Py_DECREF(type);
}

static Py_ssize_t Keys_length(Keys* self) { return (Py_ssize_t)self->count; }

static PyObject* Keys_item(Keys* self, Py_ssize_t task_index) {
    if (task_index < 0 || (size_t)task_index >= self->count) {
        PyErr_SetString(PyExc_IndexError, "Task index out of range");
        return NULL;
    }
    if (ustore_py_view_hold((PyObject*)self) != 0) return NULL;
    ustore_key_t const* const run = self->tape + self->offsets[task_index];
    Py_ssize_t const found = (Py_ssize_t)(self->offsets[task_index + 1] - self->offsets[task_index]);
    PyObject* keys = PyTuple_New(found);
    for (Py_ssize_t key_index = 0; keys && key_index != found; ++key_index) {
        PyObject* const key = ustore_py_uuid_to_object(&run[key_index].uuid);
        if (!key) Py_CLEAR(keys);
        else PyTuple_SetItem(keys, key_index, key);
    }
    ustore_py_view_release((PyObject*)self);
    return keys;
}

static int Keys_getbuffer(Keys* self, Py_buffer* view, int flags) {
    view->obj = NULL;
    return ustore_py_buffer_fill(view, (PyObject*)self, self->tape, "B", 1, 2, self->shape, self->strides, flags);
}

static PyObject* Keys_repr(Keys* self) {
    return PyUnicode_FromFormat("Keys(tasks=%zu, keys=%zd)", self->count, self->shape[0]);
}

static char const doc_Keys_counts[] = "The number of keys every task found, as a tuple.";

static PyObject* Keys_get_counts(Keys* self, void* Py_UNUSED(closure)) {
    if (ustore_py_view_hold((PyObject*)self) != 0) return NULL;
    PyObject* counts = PyTuple_New((Py_ssize_t)self->count);
    for (size_t task_index = 0; counts && task_index != self->count; ++task_index) {
        PyObject* const entry = PyLong_FromUnsignedLongLong(self->offsets[task_index + 1] - self->offsets[task_index]);
        if (!entry) Py_CLEAR(counts);
        else PyTuple_SetItem(counts, (Py_ssize_t)task_index, entry);
    }
    ustore_py_view_release((PyObject*)self);
    return counts;
}

static char const doc_Keys_scores[] =
    "One BM25 score per key, in the order of the tape, when the scan's patterns held weights, or None.";

static PyObject* Keys_get_scores(Keys* self, void* Py_UNUSED(closure)) {
    if (!self->scores) Py_RETURN_NONE;
    if (ustore_py_view_hold((PyObject*)self) != 0) return NULL;
    PyObject* scores = PyTuple_New(self->shape[0]);
    for (Py_ssize_t key_index = 0; scores && key_index != self->shape[0]; ++key_index) {
        PyObject* const score = PyFloat_FromDouble((double)self->scores[key_index]);
        if (!score) Py_CLEAR(scores);
        else PyTuple_SetItem(scores, key_index, score);
    }
    ustore_py_view_release((PyObject*)self);
    return scores;
}

static PyMethodDef Keys_methods[] = {
    {"__arrow_c_array__", (PyCFunction)(void (*)(void))ustore_py_arrow_c_array, ustore_py_method_flags_k,
     ustore_py_arrow_c_array_doc},
    {"__arrow_c_device_array__", (PyCFunction)(void (*)(void))ustore_py_arrow_c_device_array, ustore_py_method_flags_k,
     ustore_py_arrow_c_device_array_doc},
    {"__dlpack__", (PyCFunction)(void (*)(void))ustore_py_dlpack, ustore_py_method_flags_k, ustore_py_dlpack_doc},
    {"__dlpack_device__", ustore_py_dlpack_device_answer, METH_NOARGS, ustore_py_dlpack_device_doc},
    {NULL, NULL, 0, NULL},
};

static PyGetSetDef Keys_getset[] = {
    {"counts", (getter)Keys_get_counts, NULL, doc_Keys_counts, NULL},
    {"scores", (getter)Keys_get_scores, NULL, doc_Keys_scores, NULL},
    {"__cuda_array_interface__", (getter)ustore_py_cuda_array_interface, NULL, ustore_py_cuda_array_interface_doc,
     NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot Keys_slots[] = {
    {Py_tp_doc, (void*)doc_Keys},
    {Py_tp_dealloc, (void*)Keys_dealloc},
    {Py_tp_repr, (void*)Keys_repr},
    {Py_sq_length, (void*)Keys_length},
    {Py_sq_item, (void*)Keys_item},
    {Py_bf_getbuffer, (void*)Keys_getbuffer},
    {Py_bf_releasebuffer, (void*)ustore_py_view_releasebuffer},
    {Py_tp_methods, Keys_methods},
    {Py_tp_getset, Keys_getset},
    {0, NULL},
};

PyType_Spec Keys_spec = {
    .name = "ustore.Keys",
    .basicsize = sizeof(Keys),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Keys_slots,
};

PyTypeObject* KeysType;

#pragma endregion Key Tapes

#pragma region Interchange Exports

/** Frees the <tt>fixed_size_binary</tt> format the schema spells. */
static void buffer_schema_release(struct ArrowSchema* schema) {
    free(schema->private_data);
    schema->release = NULL;
}

/** Releases the buffer, taking the interpreter, as a consumer may release from any thread. */
static void buffer_array_release(struct ArrowArray* array) {
    buffer_export_t* const exported = (buffer_export_t*)array->private_data;
    PyGILState_STATE const state = PyGILState_Ensure();
    PyBuffer_Release(&exported->view);
    PyGILState_Release(state);
    free(exported);
    array->release = NULL;
}

/** The capsules @c __arrow_c_array__ answers over @p schema and @p array, or NULL raising. */
static PyObject* arrow_capsules(struct ArrowSchema* schema, struct ArrowArray* array) {
    PyObject* const schema_capsule = PyCapsule_New(schema, "arrow_schema", values_schema_capsule_free);
    PyObject* const array_capsule = schema_capsule ? PyCapsule_New(array, "arrow_array", values_array_capsule_free)
                                                   : NULL;
    if (!schema_capsule) {
        schema->release(schema);
        free(schema);
    }
    if (!array_capsule) {
        array->release(array);
        free(array);
    }
    PyObject* const capsules = array_capsule ? PyTuple_Pack(2, schema_capsule, array_capsule) : NULL;
    Py_XDECREF(schema_capsule);
    Py_XDECREF(array_capsule);
    return capsules;
}

/** 0 when an Arrow export got at most the ignored @c requested_schema, or -1 raising. */
static int arrow_export_arguments(char const* method, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple) {
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    int const named = keyword_names_count == 1 && PyUnicode_CompareWithASCIIString(
                                                      PyTuple_GetItem(keyword_names_tuple, 0), "requested_schema") == 0;
    if (positional_arguments_count + keyword_names_count <= 1 && (!keyword_names_count || named)) return 0;
    PyErr_Format(PyExc_TypeError, "%s() takes at most the 'requested_schema' argument", method);
    return -1;
}

char const ustore_py_arrow_c_array_doc[] =                                                   //
    "__arrow_c_array__(requested_schema=None) answers the schema and array PyCapsules.\n"    //
    "\n"                                                                                     //
    "Exports every row of the buffer as one Arrow `fixed_size_binary` item: 16 bytes per\n"  //
    "key, or 48 per edge of three keys. The array reads the arena in place and keeps this\n" //
    "object and its arena alive until Arrow releases it. A requested schema is ignored.";

/** The schema and array capsules pointing at the rows @p self views, wherever its arena lives. */
static PyObject* rows_arrow_capsules(PyObject* self) {
    struct ArrowSchema* const schema = (struct ArrowSchema*)calloc(1, sizeof(struct ArrowSchema));
    struct ArrowArray* const array = (struct ArrowArray*)calloc(1, sizeof(struct ArrowArray));
    buffer_export_t* const exported = (buffer_export_t*)calloc(1, sizeof(buffer_export_t));
    char* const format = (char*)calloc(1, 32);
    if (!schema || !array || !exported || !format) {
        free(format);
        free(exported);
        free(array);
        free(schema);
        return PyErr_NoMemory();
    }
    if (view_geometry(self, &exported->view) != 0) {
        free(format);
        free(exported);
        free(array);
        free(schema);
        return NULL;
    }
    Py_buffer const* const view = &exported->view;
    // Every view exporting no Arrow type of its own is rows of bytes, laid out in C order.
    Py_ssize_t const rows = view->ndim ? view->shape[0] : 0;
    snprintf(format, 32, "w:%zd", view->ndim > 1 ? view->strides[0] : view->itemsize);
    *schema =
        (struct ArrowSchema) {.format = format, .name = "", .release = buffer_schema_release, .private_data = format};
    exported->buffers[1] = view->buf;
    *array = (struct ArrowArray) {.length = (int64_t)rows,
                                  .null_count = 0,
                                  .n_buffers = 2,
                                  .buffers = exported->buffers,
                                  .release = buffer_array_release,
                                  .private_data = exported};
    return arrow_capsules(schema, array);
}

/** The schema and array capsules pointing at the outputs @p view reads, wherever they live. */
static PyObject* view_arrow_capsules(PyObject* view) {
    PyTypeObject const* const type = Py_TYPE(view);
    if (type == ValuesType) return values_arrow_capsules((Values*)view);
    if (type == ColumnsType) return ustore_py_columns_arrow_capsules((Columns*)view);
    return rows_arrow_capsules(view);
}

PyObject* ustore_py_arrow_c_array(PyObject* self, PyObject* const* Py_UNUSED(arguments),
                                  Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple) {
    if (arrow_export_arguments("__arrow_c_array__", positional_arguments_count, keyword_names_tuple) != 0) return NULL;
    // The consumer of a host array reads it on the host
    return ustore_py_view_readable(self) == 0 ? view_arrow_capsules(self) : NULL;
}

/** Releases the array a device array holds, unless a consumer moved it out, and frees it. */
static void device_array_capsule_free(PyObject* capsule) {
    struct ArrowDeviceArray* const device_array = (struct ArrowDeviceArray*)PyCapsule_GetPointer(capsule,
                                                                                                 "arrow_device_array");
    if (device_array->array.release) device_array->array.release(&device_array->array);
    free(device_array);
}

char const ustore_py_arrow_c_device_array_doc[] =                                               //
    "__arrow_c_device_array__(requested_schema=None, **kwargs) answers the schema and device\n" //
    "array PyCapsules.\n"                                                                       //
    "\n"                                                                                        //
    "Exports what `__arrow_c_array__` exports, tagged with the device `__dlpack_device__`\n"    //
    "names: the CPU with ordinal -1 for host pages, page-locked ones too, since PyArrow\n"      //
    "refuses CUDA_HOST and ROCM_HOST, and the vendor's device type and ordinal otherwise.\n"    //
    "The call that wrote the outputs is final, so no sync event is set.";

PyObject* ustore_py_arrow_c_device_array(PyObject* self, PyObject* const* Py_UNUSED(arguments),
                                         Py_ssize_t Py_UNUSED(positional_arguments_count),
                                         PyObject* Py_UNUSED(keyword_names_tuple)) {
    DLDevice const device = arena_device(view_arena(self));
    PyObject* const capsules = view_arrow_capsules(self);
    if (!capsules) return NULL;
    struct ArrowDeviceArray* const device_array = (struct ArrowDeviceArray*)calloc(1, sizeof(struct ArrowDeviceArray));
    if (!device_array) {
        Py_DECREF(capsules);
        return PyErr_NoMemory();
    }
    struct ArrowArray* const array = (struct ArrowArray*)PyCapsule_GetPointer(PyTuple_GetItem(capsules, 1),
                                                                              "arrow_array");
    device_array->array = *array;
    array->release = NULL;
    device_array->device_type = (ArrowDeviceType)device.device_type;
    device_array->device_id = device.device_type == kDLCPU ? -1 : (int64_t)device.device_id;
    PyObject* const device_capsule = PyCapsule_New(device_array, "arrow_device_array", device_array_capsule_free);
    if (!device_capsule) {
        device_array->array.release(&device_array->array);
        free(device_array);
        Py_DECREF(capsules);
        return NULL;
    }
    PyObject* const answer = PyTuple_Pack(2, PyTuple_GetItem(capsules, 0), device_capsule);
    Py_DECREF(device_capsule);
    Py_DECREF(capsules);
    return answer;
}

char const ustore_py_cuda_array_interface_doc[] =                                               //
    "The CUDA Array Interface, version 3, of outputs in the memory of an NVIDIA device, with\n" //
    "no stream, as the call that wrote them is final; any other memory has none, and reading\n" //
    "the attribute raises AttributeError.";

PyObject* ustore_py_cuda_array_interface(PyObject* self, void* Py_UNUSED(closure)) {
    if (arena_device(view_arena(self)).device_type != kDLCUDA) {
        PyErr_SetString(PyExc_AttributeError, "Only NVIDIA device memory has __cuda_array_interface__");
        return NULL;
    }
    // Held before the buffer, whose own hold ends below, so no call rewinds in between
    if (ustore_py_view_hold(self) != 0) return NULL;
    Py_buffer view;
    if (view_geometry(self, &view) != 0) return ustore_py_view_release(self), NULL;
    char const kind = view.format ? view.format[0] : 'B';
    char const code = kind == '?' ? 'b' : strchr("efd", kind) ? 'f' : strchr("bhilqn", kind) ? 'i' : 'u';
    char typestr[8];
    snprintf(typestr, sizeof(typestr), "%c%c%zd", view.itemsize == 1 ? '|' : '<', code, view.itemsize);
    PyObject* shape = PyTuple_New(view.ndim);
    for (int dimension = 0; shape && dimension != view.ndim; ++dimension) {
        PyObject* const items = PyLong_FromSsize_t(view.shape[dimension]);
        if (!items) Py_CLEAR(shape);
        else PyTuple_SetItem(shape, dimension, items);
    }
    PyObject* const address = PyLong_FromVoidPtr(view.buf);
    PyBuffer_Release(&view);
    PyObject* const data = address ? PyTuple_Pack(2, address, Py_True) : NULL;
    PyObject* const typestr_object = PyUnicode_FromString(typestr);
    PyObject* const version = PyLong_FromLong(3);
    PyObject* described = shape && data && typestr_object && version ? PyDict_New() : NULL;
    if (described && (PyDict_SetItemString(described, "shape", shape) != 0 ||
                      PyDict_SetItemString(described, "typestr", typestr_object) != 0 ||
                      PyDict_SetItemString(described, "data", data) != 0 ||
                      PyDict_SetItemString(described, "strides", Py_None) != 0 ||
                      PyDict_SetItemString(described, "version", version) != 0 ||
                      PyDict_SetItemString(described, "stream", Py_None) != 0))
        Py_CLEAR(described);
    Py_XDECREF(version);
    Py_XDECREF(typestr_object);
    Py_XDECREF(data);
    Py_XDECREF(address);
    Py_XDECREF(shape);
    if (described) atomic_fetch_add(view_cuda_array_interface_reads(self), 1);
    else ustore_py_view_release(self);
    return described;
}

#pragma endregion Interchange Exports

#pragma region Arguments

int ustore_py_size_from_object(PyObject* object, char const* field, size_t* value) {
    Py_ssize_t const signed_value = PyNumber_AsSsize_t(object, PyExc_OverflowError);
    if (signed_value == -1 && PyErr_Occurred()) return -1;
    if (signed_value < 0)
        return ustore_py_raise(ustore_status_invalid_argument_k, "The '%s' option must not be negative", field);
    *value = (size_t)signed_value;
    return 0;
}

int ustore_py_optional_argument(char const* verb, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                PyObject* keyword_names_tuple, Py_ssize_t required_positional, char const* keyword,
                                PyObject** argument) {
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    int const named = keyword_names_count == 1 &&
                      PyUnicode_CompareWithASCIIString(PyTuple_GetItem(keyword_names_tuple, 0), keyword) == 0;
    Py_ssize_t const given = positional_arguments_count + keyword_names_count;
    if (positional_arguments_count < required_positional || given > required_positional + 1 ||
        (keyword_names_count && !named)) {
        PyErr_Format(PyExc_TypeError, "%s() takes %zd positional arguments and then '%s', received %zd arguments", verb,
                     required_positional, keyword, given);
        return -1;
    }
    if (given > required_positional) *argument = arguments[required_positional];
    return 0;
}

Py_ssize_t ustore_py_arena_argument(char const* verb, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                    PyObject* keyword_names_tuple, Py_ssize_t required_positional, PyObject** arena) {
    int const placed = arena && positional_arguments_count == required_positional + 1;
    if (!placed && positional_arguments_count != required_positional) {
        PyErr_Format(PyExc_TypeError, "%s() takes %zd positional arguments%s, received %zd", verb, required_positional,
                     arena ? " and then 'arena'" : "", positional_arguments_count);
        return -1;
    }
    if (placed) *arena = arguments[required_positional];
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    for (Py_ssize_t index = 0; index != keyword_names_count; ++index) {
        if (PyUnicode_CompareWithASCIIString(PyTuple_GetItem(keyword_names_tuple, index), "arena") != 0) continue;
        if (!arena || placed) {
            PyErr_Format(PyExc_TypeError, "%s() %s", verb, arena ? "got its 'arena' twice" : "takes no 'arena'");
            return -1;
        }
        *arena = arguments[positional_arguments_count + index];
    }
    return keyword_names_count;
}

Py_ssize_t ustore_py_keyword_names_count_checked(char const* verb, Py_ssize_t positional_arguments_count,
                                                 PyObject* keyword_names_tuple, Py_ssize_t required_positional) {
    return ustore_py_arena_argument(verb, NULL, positional_arguments_count, keyword_names_tuple, required_positional,
                                    NULL);
}

/** Fills @p context with what @p origin, a @c Database, @c Transaction or @c Snapshot, addresses under @p watch. */
static int context_from_origin(PyObject* origin, ustore_watch_t watch, ustore_py_context_t* context) {
    if (PyObject_TypeCheck(origin, DatabaseType)) context->database_handle = ((Database*)origin)->handle;
    else if (PyObject_TypeCheck(origin, TransactionType)) {
        Transaction* const transaction = (Transaction*)origin;
        context->database_handle = ((Database*)transaction->database)->handle;
        context->transaction = transaction->handle;
        context->watch = watch;
        context->view = ustore_transaction_view(transaction->handle, watch);
    }
    else if (PyObject_TypeCheck(origin, SnapshotType)) {
        Snapshot* const snapshot = (Snapshot*)origin;
        context->database_handle = ((Database*)snapshot->database)->handle;
        context->snapshot = snapshot->handle;
        context->view = ustore_snapshot_view(snapshot->handle);
    }
    else {
        PyErr_Format(PyExc_TypeError, "Expected a Database, Transaction, Snapshot or On, got %S", Py_TYPE(origin));
        return -1;
    }
    context->origin = origin;
    return 0;
}

int ustore_py_context_from_object(PyObject* self, ustore_py_context_t* context) {
    memset(context, 0, sizeof(*context));
    if (!PyObject_TypeCheck(self, OnType) && !PyObject_TypeCheck(self, DeferredOnType)) {
        ustore_watch_t const watch = PyObject_TypeCheck(self, TransactionType) ? ((Transaction*)self)->watch
                                                                               : ustore_watch_keys_k;
        return context_from_origin(self, watch, context);
    }
    On const* const view = (On const*)self;
    context->executor = view->executor;
    context->completion = PyObject_TypeCheck(self, DeferredOnType) ? ustore_completion_deferred_k
                                                                   : ustore_completion_blocking_k;
    return context_from_origin(view->origin, view->watch, context);
}

ustore_executor_t ustore_py_context_executor(ustore_py_context_t const* context) {
    return context->executor ? context->executor->handle : NULL;
}

int ustore_py_context_writable(ustore_py_context_t const* context) {
    if (!context->snapshot) return 0;
    PyErr_SetString(PyExc_TypeError, "A snapshot only reads, so it takes no writes");
    return -1;
}

int ustore_py_context_blocking(ustore_py_context_t const* context, char const* operation, char const* instead) {
    if (context->completion == ustore_completion_blocking_k) return 0;
    PyErr_Format(PyExc_TypeError, "%s, so a deferred view refuses it; call %s instead", operation, instead);
    return -1;
}

#pragma endregion Arguments

#pragma region Verb Options

void ustore_py_verb_options_init(ustore_py_verb_options_t* options) {
    options->collection = (ustore_collection_id_t) {{{0}}};
    options->durability = ustore_durability_buffered_k;
}

int ustore_py_verb_option_from_keyword(ustore_py_context_t const* context, PyObject* name, PyObject* value,
                                       ustore_py_verb_options_t* options) {
    if (PyUnicode_CompareWithASCIIString(name, "arena") == 0) return 1;
    if (PyUnicode_CompareWithASCIIString(name, "collection") == 0)
        return ustore_py_collection_from_object(context, value, &options->collection) == 0 ? 1 : -1;
    if (PyUnicode_CompareWithASCIIString(name, "durability") == 0) {
        int durability = ustore_durability_buffered_k;
        if (ustore_py_enum_from_object(value, "durability", ustore_py_enum_durability_k, &durability) != 0) return -1;
        options->durability = (ustore_durability_t)durability;
        return 1;
    }
    return 0;
}

int ustore_py_verb_options_from_keywords(ustore_py_context_t const* context, PyObject* const* arguments,
                                         Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple,
                                         ustore_py_verb_options_t* options) {
    ustore_py_verb_options_init(options);
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    for (Py_ssize_t names_progress = 0, arguments_progress = positional_arguments_count;
         names_progress != keyword_names_count; ++arguments_progress, ++names_progress) {
        PyObject* const name = PyTuple_GetItem(keyword_names_tuple, names_progress);
        int const consumed = ustore_py_verb_option_from_keyword(context, name, arguments[arguments_progress], options);
        if (consumed < 0) return -1;
        if (consumed == 0) {
            PyErr_Format(PyExc_TypeError, "Got unexpected keyword argument: %S", name);
            return -1;
        }
    }
    return 0;
}

int ustore_py_verb_keywords_from_arguments(ustore_py_context_t const* context, PyObject* const* arguments,
                                           Py_ssize_t positional_arguments_count, PyObject* keyword_names_tuple,
                                           char const* const* names, ustore_py_verb_options_t* options,
                                           PyObject** values) {
    ustore_py_verb_options_init(options);
    for (size_t index = 0; names[index]; ++index) values[index] = NULL;
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    for (Py_ssize_t names_progress = 0, arguments_progress = positional_arguments_count;
         names_progress != keyword_names_count; ++arguments_progress, ++names_progress) {
        PyObject* const name = PyTuple_GetItem(keyword_names_tuple, names_progress);
        PyObject* const value = arguments[arguments_progress];
        int const consumed = ustore_py_verb_option_from_keyword(context, name, value, options);
        if (consumed < 0) return -1;
        if (consumed > 0) continue;
        size_t index = 0;
        while (names[index] && PyUnicode_CompareWithASCIIString(name, names[index]) != 0) ++index;
        if (!names[index]) {
            PyErr_Format(PyExc_TypeError, "Got unexpected keyword argument: %S", name);
            return -1;
        }
        values[index] = value == Py_None ? NULL : value;
    }
    return 0;
}

#pragma endregion Verb Options

#pragma region Callbacks

int ustore_py_progress_from_object(PyObject* object, PyObject** progress) {
    *progress = NULL;
    if (object == Py_None) return 0;
    if (!PyCallable_Check(object)) {
        PyErr_Format(PyExc_TypeError, "The 'progress' option takes a callable or None, got %S", Py_TYPE(object));
        return -1;
    }
    *progress = object;
    return 0;
}

/**
 *  @brief Re-enters Python for one report of the call whose header is @p state, from
 *      whichever thread runs it.
 *
 *  Reports never overlap and never follow the final status, but nothing places them on the
 *  calling thread, so the interpreter is attached here rather than assumed. An answer of None
 *  continues, as does a truthy one, while a falsy one cancels, and a raise reports through the
 *  unraisable hook and cancels.
 */
static ustore_continuation_t progress_trampoline(ustore_size_t finished, ustore_size_t total, void* state) {
    ustore_py_call_t* const call = (ustore_py_call_t*)state;
    PyGILState_STATE const interpreter = PyGILState_Ensure();
    PyObject* const finished_object = PyLong_FromUnsignedLongLong(finished);
    PyObject* const total_object = finished_object ? PyLong_FromUnsignedLongLong(total) : NULL;
    PyObject* const arguments[2] = {finished_object, total_object};
    PyObject* const verdict = total_object ? PyObject_Vectorcall(call->progress, arguments, 2, NULL) : NULL;
    int const truth = !verdict ? -1 : verdict == Py_None ? 1 : PyObject_IsTrue(verdict);
    Py_XDECREF(verdict);
    Py_XDECREF(total_object);
    Py_XDECREF(finished_object);
    if (truth < 0) PyErr_WriteUnraisable(call->progress);
    PyGILState_Release(interpreter);
    return truth > 0 ? ustore_continue_k : ustore_cancel_k;
}

ustore_progress_t ustore_py_progress(ustore_py_call_t* call) {
    ustore_progress_t const nothing = {0};
    return call->progress ? (ustore_progress_t) {progress_trampoline, call, call->progress_steps} : nothing;
}

int ustore_py_predicate_from_object(PyObject* object, PyObject** handler) {
    *handler = NULL;
    if (object == Py_None) return 0;
    if (!PyCallable_Check(object) && !Py_IS_TYPE(object, BatchType)) {
        PyErr_Format(PyExc_TypeError, "The 'predicate' option takes a callable, a ustore.Batch or None, got %S",
                     Py_TYPE(object));
        return -1;
    }
    *handler = object;
    return 0;
}

/**
 *  @brief Re-enters Python for one page of the scan whose predicate is @p state, asking its
 *      callable about each key in turn as a <tt>uuid.UUID</tt>, from whichever thread runs it.
 *
 *  A callable that raises reports through the unraisable hook, and its key and the rest of the
 *  page are rejected.
 */
static void predicate_each_trampoline(ustore_key_t const* keys, ustore_admission_t* admissions, ustore_size_t count,
                                      void* state) {
    PyObject* const callable = ((ustore_py_predicate_t const*)state)->handler;
    PyGILState_STATE const interpreter = PyGILState_Ensure();
    ustore_size_t index = 0;
    for (; index != count; ++index) {
        PyObject* const key = ustore_py_uuid_to_object(&keys[index].uuid);
        PyObject* const verdict = key ? PyObject_Vectorcall(callable, &key, 1, NULL) : NULL;
        Py_XDECREF(key);
        int const truth = verdict ? PyObject_IsTrue(verdict) : -1;
        Py_XDECREF(verdict);
        if (truth < 0) break;
        admissions[index] = truth ? ustore_admit_k : ustore_reject_k;
    }
    if (index != count) PyErr_WriteUnraisable(callable);
    for (; index != count; ++index) admissions[index] = ustore_reject_k;
    PyGILState_Release(interpreter);
}

/** Closes @p view, stolen, so a handler keeping it past its call reads nothing; one still
 *  exporting it reports through the unraisable hook. @return 0 on success, -1 otherwise. */
static int predicate_view_close(PyObject* view, PyObject* handler) {
    if (!view) return 0;
    PyObject* const closed = PyObject_CallMethod(view, "release", NULL);
    Py_DECREF(view);
    if (closed) {
        Py_DECREF(closed);
        return 0;
    }
    PyErr_WriteUnraisable(handler);
    return -1;
}

/**
 *  @brief Re-enters Python for one page of the scan whose predicate is @p state, handing its
 *      @c Batch handler the keys and the admissions as memoryviews over the library's buffers.
 *
 *  The keys are a read-only "B" view of @p count rows of 16 bytes, and the admissions a writable
 *  "I" view of @p count entries the library pre-filled with rejections. Both close when the handler
 *  returns. A handler that raises, or keeps a view exported past its call, reports through the
 *  unraisable hook, and the whole page is rejected.
 */
static void predicate_batch_trampoline(ustore_key_t const* keys, ustore_admission_t* admissions, ustore_size_t count,
                                       void* state) {
    PyObject* const handler = ((Batch const*)((ustore_py_predicate_t const*)state)->handler)->handler;
    PyGILState_STATE const interpreter = PyGILState_Ensure();
    Py_ssize_t keys_shape[2] = {(Py_ssize_t)count, (Py_ssize_t)sizeof(ustore_key_t)};
    Py_ssize_t admissions_shape[1] = {(Py_ssize_t)count};
    Py_buffer keys_buffer = {.buf = (void*)keys,
                             .len = (Py_ssize_t)(count * sizeof(ustore_key_t)),
                             .itemsize = 1,
                             .readonly = 1,
                             .ndim = 2,
                             .format = "B",
                             .shape = keys_shape};
    Py_buffer admissions_buffer = {.buf = admissions,
                                   .len = (Py_ssize_t)(count * sizeof(ustore_admission_t)),
                                   .itemsize = sizeof(ustore_admission_t),
                                   .ndim = 1,
                                   .format = "I",
                                   .shape = admissions_shape};
    PyObject* const keys_view = PyMemoryView_FromBuffer(&keys_buffer);
    PyObject* const admissions_view = keys_view ? PyMemoryView_FromBuffer(&admissions_buffer) : NULL;
    PyObject* const arguments[2] = {keys_view, admissions_view};
    PyObject* const answered = admissions_view ? PyObject_Vectorcall(handler, arguments, 2, NULL) : NULL;
    if (!answered) PyErr_WriteUnraisable(handler);
    Py_XDECREF(answered);
    int const kept = predicate_view_close(keys_view, handler) | predicate_view_close(admissions_view, handler);
    if (!answered || kept)
        for (ustore_size_t index = 0; index != count; ++index) admissions[index] = ustore_reject_k;
    PyGILState_Release(interpreter);
}

ustore_predicate_t ustore_py_predicate_of(ustore_py_predicate_t* predicate) {
    PyObject* const handler = predicate->handler;
    if (!handler) return (ustore_predicate_t) {0};
    if (Py_IS_TYPE(handler, BatchType))
        return (ustore_predicate_t) {predicate_batch_trampoline, predicate, ((Batch const*)handler)->cost};
    return (ustore_predicate_t) {predicate_each_trampoline, predicate, ustore_predicate_cost_cheap_k};
}

static char const doc_Batch[] =                                                                      //
    "Batch(handler, /, *, cost=PredicateCost.EXPENSIVE)\n"                                           //
    "\n"                                                                                             //
    "A `predicate=` that answers a page of keys in one call, for handlers that pay per call, such\n" //
    "as a lookup in an external database. `handler(keys, admissions)` reads a `(count, 16)`\n"       //
    "memoryview of key bytes and writes 1 into a `(count,)` memoryview of admissions for every\n"    //
    "key it keeps, the rest staying rejected. Both views are valid only for the call. An\n"          //
    "expensive batch is asked about the keys patterns and filters kept, and a cheap one before\n"    //
    "they read any value. Wraps `ustore_predicate_t`.\n"                                             //
    "\n"                                                                                             //
    "Example:\n"                                                                                     //
    "  >>> def even(keys, admissions):\n"                                                            //
    "  ...     for row in range(len(admissions)):\n"                                                 //
    "  ...         admissions[row] = keys[row, 15] % 2 == 0\n"                                       //
    "  >>> database.scan(None, 100, arena, collection='posters', predicate=ustore.Batch(even))";

static PyObject* Batch_tp_new(PyTypeObject* type, PyObject* args, PyObject* keywords) {
    PyObject* const cost_object = keywords ? PyDict_GetItemString(keywords, "cost") : NULL;
    if (PyTuple_Size(args) != 1 || (keywords && PyDict_Size(keywords) != (cost_object != NULL))) {
        PyErr_SetString(PyExc_TypeError, "Batch() takes one positional handler and an optional cost=");
        return NULL;
    }
    PyObject* const handler = PyTuple_GetItem(args, 0);
    if (!PyCallable_Check(handler)) {
        PyErr_Format(PyExc_TypeError, "Batch() takes a callable handler, got %S", Py_TYPE(handler));
        return NULL;
    }
    int cost = ustore_predicate_cost_expensive_k;
    if (cost_object && ustore_py_enum_from_object(cost_object, "cost", ustore_py_enum_predicate_cost_k, &cost) != 0)
        return NULL;
    Batch* const batch = (Batch*)PyType_GenericAlloc(type, 0);
    if (!batch) return NULL;
    batch->handler = Py_NewRef(handler);
    batch->cost = (ustore_predicate_cost_t)cost;
    return (PyObject*)batch;
}

static int Batch_traverse(Batch* self, visitproc visit, void* arg) {
    Py_VISIT(Py_TYPE((PyObject*)self));
    Py_VISIT(self->handler);
    return 0;
}

static int Batch_clear(Batch* self) {
    Py_CLEAR(self->handler);
    return 0;
}

static void Batch_dealloc(Batch* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    PyObject_GC_UnTrack(self);
    Batch_clear(self);
    ((freefunc)PyType_GetSlot(type, Py_tp_free))(self);
    Py_DECREF(type);
}

static PyObject* Batch_get_handler(Batch* self, void* Py_UNUSED(closure)) { return Py_NewRef(self->handler); }

static PyObject* Batch_get_cost(Batch* self, void* Py_UNUSED(closure)) {
    return ustore_py_enum_to_object(ustore_py_enum_predicate_cost_k, (int)self->cost);
}

static PyGetSetDef Batch_getset[] = {
    {"handler", (getter)Batch_get_handler, NULL, "The callable taking the keys and the admissions.", NULL},
    {"cost", (getter)Batch_get_cost, NULL, "The `PredicateCost` placing the handler in a scan.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot Batch_slots[] = {
    {Py_tp_doc, (void*)doc_Batch},
    {Py_tp_new, (void*)Batch_tp_new},
    {Py_tp_dealloc, (void*)Batch_dealloc},
    {Py_tp_traverse, (void*)Batch_traverse},
    {Py_tp_clear, (void*)Batch_clear},
    {Py_tp_getset, Batch_getset},
    {0, NULL},
};

PyType_Spec Batch_spec = {
    .name = "ustore.Batch",
    .basicsize = sizeof(Batch),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC | Py_TPFLAGS_IMMUTABLETYPE,
    .slots = Batch_slots,
};

PyTypeObject* BatchType;

#pragma endregion Callbacks

#pragma region GPU Devices

/** Reads one 32-bit integer of the option @p option ; 0, or -1 with an exception set. */
static int identifier_from_item(PyObject* item, char const* option, int32_t* identifier) {
    long const value = PyLong_AsLong(item);
    if (value == -1 && PyErr_Occurred()) return -1;
    if (value < INT32_MIN || value > INT32_MAX) {
        PyErr_Format(PyExc_OverflowError, "Every entry of '%s' fits 32 bits, unlike %ld", option, value);
        return -1;
    }
    *identifier = (int32_t)value;
    return 0;
}

/** Reads the position of the GPU @p item is: a listed one, a name such as "cuda:0", or the position
 *  itself; 0, or -1 with an exception set. */
static int device_from_item(PyObject* item, char const* option, int32_t* position) {
    if (PyObject_TypeCheck(item, GPUDeviceType)) {
        *position = ((GPUDevice*)item)->position;
        return 0;
    }
    if (!PyUnicode_Check(item)) return identifier_from_item(item, option, position);
    Py_ssize_t length = 0;
    char const* const name = PyUnicode_AsUTF8AndSize(item, &length);
    if (!name) return -1;
    ustore_status_t const status = ustore_device_from_name(
        (ustore_bytes_view_t) {(uint8_t const*)name, (ustore_size_t)length}, position);
    if (status == ustore_status_success_k) return 0;
    return ustore_py_raise(status,
                           status == ustore_status_device_k
                               ? "The process drives no GPU named %R"
                               : "A GPU is named 'cuda:N', 'rocm:N' or 'metal:N', unlike %R",
                           item);
}

/**
 *  @brief Copies @p object, None or a sequence of identifiers, such as NUMA nodes or GPU positions,
 *      into a new block the caller frees.
 *  @param[in] option The keyword the sequence came in, as a failure names it.
 *  @param[in] read Reads one entry of the sequence, or fails with an exception set.
 *  @param[out] identifiers The identifiers, or NULL for None, which derives every one.
 *  @param[out] count Identifiers the block holds.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
static int identifiers_from_object(PyObject* object, char const* option,
                                   int (*read)(PyObject* item, char const* option, int32_t* identifier),
                                   int32_t** identifiers, size_t* count) {
    *identifiers = NULL;
    *count = 0;
    if (!object || object == Py_None) return 0;
    PyObject* const items = PySequence_Fast(object, "The option takes a sequence");
    if (!items) return -1;
    Py_ssize_t const length = PySequence_Size(items);
    *identifiers = PyMem_New(int32_t, (size_t)length + 1);
    if (!*identifiers) {
        Py_DECREF(items);
        PyErr_NoMemory();
        return -1;
    }
    for (Py_ssize_t index = 0; index != length; ++index) {
        PyObject* const item = PySequence_GetItem(items, index);
        int const failed = !item || read(item, option, &(*identifiers)[index]) != 0;
        Py_XDECREF(item);
        if (failed) break;
    }
    Py_DECREF(items);
    if (PyErr_Occurred()) {
        PyMem_Free(*identifiers);
        *identifiers = NULL;
        return -1;
    }
    *count = (size_t)length;
    return 0;
}

/** Reads the @c devices option, refusing one GPU in place of a sequence. */
static int devices_from_object(PyObject* object, int32_t** positions, size_t* count) {
    if (object && (PyUnicode_Check(object) || PyObject_TypeCheck(object, GPUDeviceType))) {
        PyErr_Format(PyExc_TypeError, "the 'devices' option takes a sequence of GPUs, got one %S", Py_TYPE(object));
        return -1;
    }
    return identifiers_from_object(object, "devices", device_from_item, positions, count);
}

PyObject* ustore_py_report_new(PyTypeObject* type) { return PyType_GenericAlloc(type, 0); }

/** Answers <tt>Type(field=value, ...)</tt> over every getter, then every member, of @p self. */
static PyObject* report_repr(PyObject* self) {
    PyTypeObject* const type = Py_TYPE(self);
    PyObject* const parts = PyList_New(0);
    int failed = !parts;
    for (PyGetSetDef const* getter = PyType_GetSlot(type, Py_tp_getset); !failed && getter && getter->name; ++getter) {
        PyObject* const value = PyObject_GetAttrString(self, getter->name);
        PyObject* const part = value ? PyUnicode_FromFormat("%s=%R", getter->name, value) : NULL;
        failed = !part || PyList_Append(parts, part) != 0;
        Py_XDECREF(part);
        Py_XDECREF(value);
    }
    for (PyMemberDef const* member = PyType_GetSlot(type, Py_tp_members); !failed && member && member->name; ++member) {
        PyObject* const value = PyObject_GetAttrString(self, member->name);
        PyObject* const part = value ? PyUnicode_FromFormat("%s=%R", member->name, value) : NULL;
        failed = !part || PyList_Append(parts, part) != 0;
        Py_XDECREF(part);
        Py_XDECREF(value);
    }
    PyObject* const separator = failed ? NULL : PyUnicode_FromString(", ");
    PyObject* const joined = separator ? PyUnicode_Join(separator, parts) : NULL;
    PyObject* const name = joined ? PyType_GetName(type) : NULL;
    PyObject* const repr = name ? PyUnicode_FromFormat("%U(%U)", name, joined) : NULL;
    Py_XDECREF(name);
    Py_XDECREF(joined);
    Py_XDECREF(separator);
    Py_XDECREF(parts);
    return repr;
}

static char const doc_GPUDevice[] = "One GPU this process can drive, as `gpu_devices` lists it.";

static PyObject* GPUDevice_get_vendor(GPUDevice* self, void* Py_UNUSED(closure)) {
    return ustore_py_class_to_object(ustore_py_enum_gpu_vendor_k, (int)self->device.vendor);
}

static PyObject* GPUDevice_get_gpu_class(GPUDevice* self, void* Py_UNUSED(closure)) {
    return ustore_py_class_to_object(ustore_py_enum_gpu_class_k, (int)self->device.gpu_class);
}

static PyObject* GPUDevice_get_name(GPUDevice* self, void* Py_UNUSED(closure)) {
    return PyUnicode_DecodeUTF8(self->device.name, (Py_ssize_t)strnlen(self->device.name, sizeof(self->device.name)),
                                "replace");
}

static PyMemberDef GPUDevice_members[] = {
    {"vendor_ordinal", Py_T_UINT, offsetof(GPUDevice, device.vendor_ordinal), Py_READONLY,
     "The device's ordinal in its vendor's runtime, as `nvidia-smi` or `rocm-smi` list it."},
    {"compute_units", Py_T_UINT, offsetof(GPUDevice, device.compute_units), Py_READONLY,
     "Streaming multiprocessors or compute units."},
    {"memory_bytes", Py_T_ULONGLONG, offsetof(GPUDevice, device.memory_bytes), Py_READONLY, "Device memory in bytes."},
    {NULL, 0, 0, 0, NULL},
};

static PyGetSetDef GPUDevice_getset[] = {
    {"vendor", (getter)GPUDevice_get_vendor, NULL, "The vendor whose runtime drives the device, a GPUVendor.", NULL},
    {"gpu_class", (getter)GPUDevice_get_gpu_class, NULL, "The class of the device, a GPUClass.", NULL},
    {"name", (getter)GPUDevice_get_name, NULL, "The vendor's own name for the device.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot GPUDevice_slots[] = {
    {Py_tp_doc, (void*)doc_GPUDevice},
    {Py_tp_repr, (void*)report_repr},
    {Py_tp_members, GPUDevice_members},
    {Py_tp_getset, GPUDevice_getset},
    {0, NULL},
};

PyType_Spec GPUDevice_spec = {
    .name = "ustore.GPUDevice",
    .basicsize = sizeof(GPUDevice),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = GPUDevice_slots,
};

PyTypeObject* GPUDeviceType;

PyObject* ustore_py_gpu_devices(void) {
    ustore_gpu_device_t devices[128];
    ustore_size_t count = 0;
    ustore_outcome_t outcome = {0};
    ustore_gpu_devices_t listing = {
        .outcome = &outcome,
        .devices = devices,
        .devices_capacity = sizeof(devices) / sizeof(devices[0]),
        .devices_count = &count,
    };
    Py_BEGIN_ALLOW_THREADS;
    ustore_gpu_devices(&listing);
    Py_END_ALLOW_THREADS;
    if (ustore_py_raise_on_outcome(&outcome) != 0) return NULL;
    if (count > listing.devices_capacity) count = listing.devices_capacity;
    PyObject* const listed = PyTuple_New((Py_ssize_t)count);
    for (ustore_size_t index = 0; listed && index != count; ++index) {
        GPUDevice* const entry = (GPUDevice*)ustore_py_report_new(GPUDeviceType);
        if (!entry) {
            Py_DECREF(listed);
            return NULL;
        }
        entry->position = (int32_t)index;
        entry->device = devices[index];
        PyTuple_SetItem(listed, (Py_ssize_t)index, (PyObject*)entry);
    }
    return listed;
}

char const ustore_py_doc_device_from_name[] =                                                  //
    "device_from_name(name, /) -> int\n"                                                       //
    "\n"                                                                                       //
    "The position in `gpu_devices` of the GPU its vendor's runtime calls `cuda:N`, `rocm:N`\n" //
    "or `metal:N`, opening none. Raises `InvalidArgumentError` on any other spelling and\n"    //
    "`DeviceError` on a GPU this process cannot drive. Calls `ustore_device_from_name`.";

PyObject* ustore_py_device_from_name(PyObject* Py_UNUSED(module), PyObject* name) {
    if (!PyUnicode_Check(name)) return PyErr_Format(PyExc_TypeError, "a GPU's name is a str, got %S", Py_TYPE(name));
    int32_t position = 0;
    return device_from_item(name, "name", &position) == 0 ? PyLong_FromLong(position) : NULL;
}

#pragma endregion GPU Devices

#pragma region Executors

static char const doc_Executor[] =                                                              //
    "The threads that run calls, shared by any number of databases.\n"                          //
    "\n"                                                                                        //
    "Built through `Executor.for_ram()`, `for_nvme()` or `for_vram()`, never by name.\n"        //
    "A receiver names it through `on(executor)`, whose calls block on it, or\n"                 //
    "`deferred(executor)`, whose calls its own first thread runs while the caller continues,\n" //
    "so polling alone finishes them. It serves one call at a time: a second call while one\n"   //
    "runs raises ContendedError once waited for. Progress callbacks run on its threads.\n"      //
    "\n"                                                                                        //
    "Used as a context manager, it closes on exit, refusing further verbs and releasing its\n"  //
    "threads or devices, while results in its arenas stay readable.";

static PyObject* Executor_tp_new(PyTypeObject* Py_UNUSED(type), PyObject* Py_UNUSED(arguments),
                                 PyObject* Py_UNUSED(keywords)) {
    PyErr_SetString(PyExc_TypeError, "An executor is built through Executor.for_ram(), .for_nvme() or .for_vram()");
    return NULL;
}

/**
 *  @brief Reads the arguments of an executor factory into @p values, each left NULL when the
 *      call held none.
 *  @param[in] names The names of the arguments, in the order they may come by position.
 *  @param[in] positional How many of @p names may come by position.
 *  @param[in] keyword The first of @p names that may come by name, so those before it come by position alone.
 *  @return 0 on success, -1 with a @c TypeError set for one too many, unknown or repeated.
 */
static int factory_arguments(char const* factory, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                             PyObject* keyword_names_tuple, char const* const* names, PyObject** values,
                             Py_ssize_t names_count, Py_ssize_t positional, Py_ssize_t keyword) {
    if (positional_arguments_count > positional) {
        PyErr_Format(PyExc_TypeError, "%s() takes at most %zd positional arguments, received %zd", factory, positional,
                     positional_arguments_count);
        return -1;
    }
    for (Py_ssize_t index = 0; index != names_count; ++index)
        values[index] = index < positional_arguments_count ? arguments[index] : NULL;
    Py_ssize_t const keyword_names_count = keyword_names_tuple ? PyTuple_Size(keyword_names_tuple) : 0;
    for (Py_ssize_t names_progress = 0; names_progress != keyword_names_count; ++names_progress) {
        PyObject* const name = PyTuple_GetItem(keyword_names_tuple, names_progress);
        Py_ssize_t index = keyword;
        while (index != names_count && PyUnicode_CompareWithASCIIString(name, names[index]) != 0) ++index;
        if (index == names_count || values[index]) {
            PyErr_Format(PyExc_TypeError, "%s() got an unexpected or repeated argument %R", factory, name);
            return -1;
        }
        values[index] = arguments[positional_arguments_count + names_progress];
    }
    return 0;
}

/** Wraps @p handle, which a factory made unless @p outcome failed, in a new @c Executor of @p type. */
static PyObject* executor_made(PyObject* type, ustore_executor_t handle, ustore_outcome_t* outcome) {
    Executor* const instance = ustore_py_raise_on_outcome(outcome) == 0
                                   ? (Executor*)PyType_GenericAlloc((PyTypeObject*)type, 0)
                                   : NULL;
    if (!instance) {
        ustore_executor_free(handle);
        return NULL;
    }
    instance->handle = handle;
    return (PyObject*)instance;
}

static char const doc_Executor_for_ram[] =                                                        //
    "for_ram(threads=0, *, memory_domains=None, cpu_class_ceiling=None,\n"                        //
    "scratch_limit=0) answers an executor of host threads.\n"                                     //
    "\n"                                                                                          //
    "Runs the calls of the RAM, RocksDB and LevelDB engines, keeping the scratch of every\n"      //
    "thread on its local memory domain and every arena it makes on the first one named. Calls\n"  //
    "`ustore_executor_for_ram`.\n"                                                                //
    "\n"                                                                                          //
    "Args:\n"                                                                                     //
    "  threads (int, optional): Threads to spawn; zero takes all but one in eight of the cores\n" //
    "    the memory domains hold, less the caller's, leaving the rest to blocking callers and\n"  //
    "    the engines' own background work.\n"                                                     //
    "  memory_domains (Sequence[int], optional): NUMA nodes the threads stay near and keep\n"     //
    "    their memory on; None derives every node the process may allocate on.\n"                 //
    "  cpu_class_ceiling (CPUClass, optional): The newest CPU class the threads may confine\n"    //
    "    their waits and atomics to, where a class the CPU lacks narrows the pick.\n"             //
    "  scratch_limit (int, optional): Bytes of scratch each thread's calls carve from, past\n"    //
    "    which a call raises OutOfMemoryError; zero takes 16 GiB.\n"                              //
    "Returns:\n"                                                                                  //
    "  Executor: The new executor.\n"                                                             //
    "Raises:\n"                                                                                   //
    "  InvalidArgumentError: A memory domain names no NUMA node, or no CPU class takes the\n"     //
    "    ceiling.\n"                                                                              //
    "  UnsupportedError: No class this build compiled fits under the ceiling on this CPU.";

static PyObject* Executor_for_ram(PyObject* type, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                  PyObject* keyword_names_tuple) {
    static char const* const names[] = {"threads", "memory_domains", "cpu_class_ceiling", "scratch_limit"};
    PyObject* values[4];
    size_t threads = 0, scratch_limit = 0, memory_domains_count = 0;
    int32_t* memory_domains = NULL;
    int ceiling = ustore_cpu_class_unknown_k;
    if (factory_arguments("for_ram", arguments, positional_arguments_count, keyword_names_tuple, names, values, 4, 1,
                          0) != 0 ||
        (values[0] && ustore_py_size_from_object(values[0], "threads", &threads) != 0) ||
        (values[3] && ustore_py_size_from_object(values[3], "scratch_limit", &scratch_limit) != 0) ||
        ustore_py_class_from_object(values[2], "cpu_class_ceiling", ustore_py_enum_cpu_class_k, &ceiling) != 0 ||
        identifiers_from_object(values[1], "memory_domains", identifier_from_item, &memory_domains,
                                &memory_domains_count) != 0)
        return NULL;

    ustore_executor_t handle = NULL;
    ustore_outcome_t outcome = {0};
    ustore_executor_for_ram_t made = {
        .executor = &handle,
        .outcome = &outcome,
        .ram = {memory_domains, (ustore_size_t)memory_domains_count},
        .threads = (ustore_size_t)threads,
        .cpu_class_ceiling = (ustore_cpu_class_t)ceiling,
        .scratch_limit = (ustore_size_t)scratch_limit,
    };
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_for_ram(&made);
    Py_END_ALLOW_THREADS;
    PyMem_Free(memory_domains);
    return executor_made(type, handle, &outcome);
}

static char const doc_Executor_for_nvme[] =                                                     //
    "for_nvme(threads=0, *, paths=None, memory_domains=None, cpu_class_ceiling=None,\n"         //
    "nvme_class=None, scratch_limit=0, **sizes) answers an executor of I/O rings.\n"            //
    "\n"                                                                                        //
    "Runs the calls of the NVMe engine, every thread submitting and polling a ring of its\n"    //
    "own, and tells every database Database.open_nvme() opens on it how to move bytes. Every\n" //
    "size keyword names a field of ustore_nvme_options_t: queue_depth, request_buffer_bytes,\n" //
    "request_buffers_count, stream_buffer_bytes or stream_buffers_count, where zero keeps\n"    //
    "the engine's default. Calls `ustore_executor_for_nvme`.\n"                                 //
    "\n"                                                                                        //
    "Args:\n"                                                                                   //
    "  threads (int, optional): Threads to spawn; zero takes the fewest hardware queues of\n"   //
    "    the disks under `paths`, capped by the cores.\n"                                       //
    "  paths (Sequence, optional): The data directories of the databases it will open, whose\n" //
    "    shared NUMA node places the threads unless `memory_domains` names one.\n"              //
    "  memory_domains (Sequence[int], optional): NUMA nodes the threads and their staging\n"    //
    "    live on, the first placing the threads.\n"                                             //
    "  cpu_class_ceiling (CPUClass, optional): The newest CPU class the threads may confine\n"  //
    "    their waits and atomics to, where a class the CPU lacks narrows the pick.\n"           //
    "  nvme_class (NVMEClass, optional): The I/O engine every thread submits through; None\n"   //
    "    tries io_uring, then Linux AIO, then blocking calls.\n"                                //
    "  scratch_limit (int, optional): Bytes of scratch each thread's calls carve from, past\n"  //
    "    which a call raises OutOfMemoryError; zero takes 16 GiB.\n"                            //
    "Returns:\n"                                                                                //
    "  Executor: The new executor.\n"                                                           //
    "Raises:\n"                                                                                 //
    "  InvalidArgumentError: A memory domain names no NUMA node, or no CPU class takes the\n"   //
    "    ceiling.\n"                                                                            //
    "  UnsupportedError: No class this build compiled fits under the ceiling on this CPU.";

/**
 *  @brief Encodes @p object, None or a sequence of paths, into views of their bytes.
 *  @param[out] encoded The list the caller releases, which keeps the encoded bytes alive, or
 *      NULL when @p object is None.
 *  @param[out] views The views into @c encoded, or NULL for None, which the caller frees.
 *  @param[out] count Entries of @c views.
 *  @return 0 on success, -1 with an exception set otherwise.
 */
static int paths_from_object(PyObject* object, PyObject** encoded, ustore_bytes_view_t** views, size_t* count) {
    *encoded = NULL;
    *views = NULL;
    *count = 0;
    if (!object || object == Py_None) return 0;
    PyObject* const items = PySequence_Fast(object, "The 'paths' option takes a sequence of paths");
    if (!items) return -1;
    Py_ssize_t const length = PySequence_Size(items);
    *encoded = PyList_New(length);
    *views = PyMem_New(ustore_bytes_view_t, (size_t)length + 1);
    int failed = !*encoded || !*views;
    if (failed && !PyErr_Occurred()) PyErr_NoMemory();
    for (Py_ssize_t index = 0; !failed && index != length; ++index) {
        PyObject* bytes = NULL;
        PyObject* const item = PySequence_GetItem(items, index);
        failed = !item || !PyUnicode_FSConverter(item, &bytes);
        Py_XDECREF(item);
        if (failed) break;
        PyList_SetItem(*encoded, index, bytes);
        (*views)[index].data = (uint8_t const*)PyBytes_AsString(bytes);
        (*views)[index].length = (ustore_size_t)PyBytes_Size(bytes);
    }
    Py_DECREF(items);
    if (failed) {
        Py_CLEAR(*encoded);
        PyMem_Free(*views);
        *views = NULL;
        return -1;
    }
    *count = (size_t)length;
    return 0;
}

/** The size keywords of @c Executor.for_nvme, in the order they follow its other arguments. */
static char const* const nvme_size_names[] = {"queue_depth", "request_buffer_bytes", "request_buffers_count",
                                              "stream_buffer_bytes", "stream_buffers_count"};

static PyObject* Executor_for_nvme(PyObject* type, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple) {
    static char const* const names[] = {"threads",
                                        "paths",
                                        "memory_domains",
                                        "cpu_class_ceiling",
                                        "nvme_class",
                                        "scratch_limit",
                                        "queue_depth",
                                        "request_buffer_bytes",
                                        "request_buffers_count",
                                        "stream_buffer_bytes",
                                        "stream_buffers_count"};
    PyObject* values[11];
    size_t threads = 0, scratch_limit = 0, sizes[5] = {0};
    int nvme_class = ustore_nvme_class_unknown_k;
    int ceiling = ustore_cpu_class_unknown_k;
    if (factory_arguments("for_nvme", arguments, positional_arguments_count, keyword_names_tuple, names, values, 11, 1,
                          0) != 0 ||
        (values[0] && ustore_py_size_from_object(values[0], "threads", &threads) != 0) ||
        ustore_py_class_from_object(values[3], "cpu_class_ceiling", ustore_py_enum_cpu_class_k, &ceiling) != 0 ||
        ustore_py_class_from_object(values[4], "nvme_class", ustore_py_enum_nvme_class_k, &nvme_class) != 0 ||
        (values[5] && ustore_py_size_from_object(values[5], "scratch_limit", &scratch_limit) != 0))
        return NULL;
    for (size_t index = 0; index != 5; ++index)
        if (values[6 + index] &&
            ustore_py_size_from_object(values[6 + index], nvme_size_names[index], &sizes[index]) != 0)
            return NULL;
    PyObject* encoded_paths = NULL;
    ustore_bytes_view_t* paths = NULL;
    size_t paths_count = 0, memory_domains_count = 0;
    int32_t* memory_domains = NULL;
    if (paths_from_object(values[1], &encoded_paths, &paths, &paths_count) != 0) return NULL;
    if (identifiers_from_object(values[2], "memory_domains", identifier_from_item, &memory_domains,
                                &memory_domains_count) != 0) {
        Py_XDECREF(encoded_paths);
        PyMem_Free(paths);
        return NULL;
    }

    ustore_executor_t handle = NULL;
    ustore_outcome_t outcome = {0};
    ustore_executor_for_nvme_t made = {
        .executor = &handle,
        .outcome = &outcome,
        .nvme =
            {
                .queue_depth = (ustore_size_t)sizes[0],
                .request_buffer_bytes = (ustore_size_t)sizes[1],
                .request_buffers_count = (ustore_size_t)sizes[2],
                .stream_buffer_bytes = (ustore_size_t)sizes[3],
                .stream_buffers_count = (ustore_size_t)sizes[4],
                .paths = paths,
                .paths_count = (ustore_size_t)paths_count,
            },
        .ram = {memory_domains, (ustore_size_t)memory_domains_count},
        .cpu_class_ceiling = (ustore_cpu_class_t)ceiling,
        .threads = (ustore_size_t)threads,
        .nvme_class = (ustore_nvme_class_t)nvme_class,
        .scratch_limit = (ustore_size_t)scratch_limit,
    };
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_for_nvme(&made);
    Py_END_ALLOW_THREADS;
    Py_XDECREF(encoded_paths);
    PyMem_Free(paths);
    PyMem_Free(memory_domains);
    return executor_made(type, handle, &outcome);
}

static char const doc_Executor_for_vram[] =                                                      //
    "for_vram(*, devices=None, gpu_class_ceiling=None, scratch_limit=0,\n"                       //
    "gds=GDS.AUTOMATIC) answers an executor of GPUs of one vendor.\n"                            //
    "\n"                                                                                         //
    "Every named device gets one stream the executor creates and destroys with it, all fed by\n" //
    "the one host thread calling the verbs. Every call computes on the first device but a\n"     //
    "filtered scan, which deals its pages across every device, and one given no arena lands\n"   //
    "its outputs in host memory page-locked for the first, which the executor keeps for the\n"   //
    "next such call once the results over it are gone.\n"                                        //
    "Database.open_nvme() takes one as its `compactions`. Calls `ustore_executor_for_vram`.\n"   //
    "\n"                                                                                         //
    "Args:\n"                                                                                    //
    "  devices (Sequence[GPUDevice | str | int], optional): The devices, as `gpu_devices`\n"     //
    "    lists them, by names such as 'cuda:0', or by their positions there; None takes every\n" //
    "    listed device of the first vendor with a known class.\n"                                //
    "  gpu_class_ceiling (GPUClass, optional): The newest GPU class the kernels may load as;\n"  //
    "    None sets no ceiling.\n"                                                                //
    "  scratch_limit (int, optional): Bytes of device scratch a call or a merge takes on each\n" //
    "    device; zero lets scratch grow as calls ask.\n"                                         //
    "  gds (GDS, optional): How bytes move between the drives and the devices.\n"                //
    "Returns:\n"                                                                                 //
    "  Executor: The new executor.\n"                                                            //
    "Raises:\n"                                                                                  //
    "  DeviceError: The process drives no such device, or its driver refuses a stream.\n"        //
    "  InvalidArgumentError: A name is no \"cuda:N\", \"rocm:N\" or \"metal:N\".\n"              //
    "  ConfigMismatchError: The devices mix vendors.\n"                                          //
    "  UnsupportedError: Some named device loads no compiled class under the ceiling.";

static PyObject* Executor_for_vram(PyObject* type, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                   PyObject* keyword_names_tuple) {
    static char const* const names[] = {"devices", "gpu_class_ceiling", "scratch_limit", "gds"};
    PyObject* values[4];
    size_t scratch_limit = 0, devices_count = 0;
    int32_t* devices = NULL;
    int gds = ustore_gds_automatic_k;
    int ceiling = ustore_gpu_class_unknown_k;
    if (factory_arguments("for_vram", arguments, positional_arguments_count, keyword_names_tuple, names, values, 4, 0,
                          0) != 0 ||
        ustore_py_class_from_object(values[1], "gpu_class_ceiling", ustore_py_enum_gpu_class_k, &ceiling) != 0 ||
        (values[2] && ustore_py_size_from_object(values[2], "scratch_limit", &scratch_limit) != 0) ||
        (values[3] && ustore_py_enum_from_object(values[3], "gds", ustore_py_enum_gds_k, &gds) != 0) ||
        devices_from_object(values[0], &devices, &devices_count) != 0)
        return NULL;

    ustore_executor_t handle = NULL;
    ustore_outcome_t outcome = {0};
    ustore_executor_for_vram_t made = {
        .executor = &handle,
        .outcome = &outcome,
        .vram = {devices, (ustore_size_t)devices_count},
        .gpu_class_ceiling = (ustore_gpu_class_t)ceiling,
        .scratch_limit = (ustore_size_t)scratch_limit,
        .gds = (ustore_gds_t)gds,
    };
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_for_vram(&made);
    Py_END_ALLOW_THREADS;
    PyMem_Free(devices);
    return executor_made(type, handle, &outcome);
}

static void Executor_dealloc(Executor* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    // Every Arena holds its Executor, so no Arena outlives the threads this frees
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_free(self->handle);
    Py_END_ALLOW_THREADS;
    ((freefunc)PyType_GetSlot(type, Py_tp_free))(self);
    Py_DECREF(type);
}

static char const doc_Executor_drain[] =                                                    //
    "drain(mood=Mood.PARKED) answers None.\n"                                               //
    "\n"                                                                                    //
    "Waits until no call holds the executor, then parks its threads or keeps them\n"        //
    "spinning, as `mood` asks.\n"                                                           //
    "\n"                                                                                    //
    "Args:\n"                                                                               //
    "  mood (Mood, optional): What the threads do once the executor next goes idle:\n"      //
    "    `Mood.PARKED` pays a wake-up on the next call, `Mood.SPINNING` trades power for\n" //
    "    its latency.";

static PyObject* Executor_drain(PyObject* self, PyObject* const* arguments, Py_ssize_t positional_arguments_count,
                                PyObject* keyword_names_tuple) {
    PyObject* mood_object = NULL;
    if (ustore_py_optional_argument("drain", arguments, positional_arguments_count, keyword_names_tuple, 0, "mood",
                                    &mood_object) != 0)
        return NULL;
    int mood = ustore_mood_parked_k;
    if (mood_object && ustore_py_enum_from_object(mood_object, "mood", ustore_py_enum_mood_k, &mood) != 0) return NULL;
    ustore_outcome_t outcome = {0};
    ustore_executor_drain_t drain = {0};
    drain.executor = ((Executor*)self)->handle;
    drain.outcome = &outcome;
    drain.mood = (ustore_mood_t)mood;
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_drain(&drain);
    Py_END_ALLOW_THREADS;
    if (ustore_py_raise_on_outcome(&outcome) != 0) return NULL;
    Py_RETURN_NONE;
}

static char const doc_Executor_close[] =                                                        //
    "close() answers None.\n"                                                                   //
    "\n"                                                                                        //
    "Waits for the call holding the executor, then releases its threads and devices at once:\n" //
    "a receiver naming it refuses calls afterwards, and closing twice is safe. Leaving a\n"     //
    "`with` block closes it. Arenas made with it keep their results readable. Never close it\n" //
    "from a callback of the call it holds: on any thread but the one serving that call, the\n"  //
    "close waits forever.\n"                                                                    //
    "\n"                                                                                        //
    "Raises:\n"                                                                                 //
    "  ContendedError: The callback runs on the thread serving that call, so the executor\n"    //
    "    stays open.\n"                                                                         //
    "  DeviceError: A device could not finish its work; the executor is closed all the same,\n" //
    "    and the memory that device may still write stays allocated.";

static PyObject* Executor_close(PyObject* self, PyObject* Py_UNUSED(ignored)) {
    ustore_outcome_t outcome = {0};
    ustore_executor_close_t close = {.executor = ((Executor*)self)->handle, .outcome = &outcome};
    Py_BEGIN_ALLOW_THREADS;
    ustore_executor_close(&close);
    Py_END_ALLOW_THREADS;
    if (ustore_py_raise_on_outcome(&outcome) != 0) return NULL;
    Py_RETURN_NONE;
}

static PyObject* Executor_enter(PyObject* self, PyObject* Py_UNUSED(ignored)) { return Py_NewRef(self); }

static PyObject* Executor_exit(PyObject* self, PyObject* const* Py_UNUSED(arguments),
                               Py_ssize_t Py_UNUSED(positional_arguments_count),
                               PyObject* Py_UNUSED(keyword_names_tuple)) {
    return Executor_close(self, NULL);
}

static PyObject* Executor_repr(Executor* self) {
    return PyUnicode_FromFormat("ustore.Executor(at=%p)", (void*)self->handle);
}

static PyObject* Executor_residency(Executor* self, void* Py_UNUSED(closure)) {
    return ustore_py_enum_to_object(ustore_py_enum_residency_k, ustore_executor_residency(self->handle));
}

static PyGetSetDef Executor_getset[] = {
    {"residency", (getter)Executor_residency, NULL, "The memory its calls compute in, closed or not.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyMethodDef Executor_methods[] = {
    {"for_ram", (PyCFunction)(void (*)(void))Executor_for_ram, ustore_py_method_flags_k | METH_CLASS,
     doc_Executor_for_ram},
    {"for_nvme", (PyCFunction)(void (*)(void))Executor_for_nvme, ustore_py_method_flags_k | METH_CLASS,
     doc_Executor_for_nvme},
    {"for_vram", (PyCFunction)(void (*)(void))Executor_for_vram, ustore_py_method_flags_k | METH_CLASS,
     doc_Executor_for_vram},
    {"drain", (PyCFunction)(void (*)(void))Executor_drain, ustore_py_method_flags_k, doc_Executor_drain},
    {"close", (PyCFunction)(void (*)(void))Executor_close, METH_NOARGS, doc_Executor_close},
    {"__enter__", (PyCFunction)(void (*)(void))Executor_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction)(void (*)(void))Executor_exit, ustore_py_method_flags_k, NULL},
    {NULL, NULL, 0, NULL},
};

static PyType_Slot Executor_slots[] = {
    {Py_tp_doc, (void*)doc_Executor},
    {Py_tp_new, (void*)Executor_tp_new},
    {Py_tp_dealloc, (void*)Executor_dealloc},
    {Py_tp_repr, (void*)Executor_repr},
    {Py_tp_methods, Executor_methods},
    {Py_tp_getset, Executor_getset},
    {0, NULL},
};

PyType_Spec Executor_spec = {
    .name = "ustore.Executor",
    .basicsize = sizeof(Executor),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE,
    .slots = Executor_slots,
};

PyTypeObject* ExecutorType;

#pragma endregion Executors

#pragma region Arenas

static char const doc_Arena[] =                                                                  //
    "Arena(executor=None, /, *, residency=None)\n"                                               //
    "\n"                                                                                         //
    "The memory every output whose length scales with a call lands in, from values and keys\n"   //
    "to columns, edges and names. Every such verb takes one as its last positional argument\n"   //
    "or as `arena=`, or makes a fresh one its result owns when given none; passing one reuses\n" //
    "it, so a steady loop allocates once.\n"                                                     //
    "\n"                                                                                         //
    "An executor needs the residency named, and none makes host pages for calls on the\n"        //
    "calling thread. Results are zero-copy views over it until the next call naming it: that\n"  //
    "call raises ContendedError, a BufferError, while a memoryview, DLPack capsule or Arrow\n"   //
    "array of a result is alive, and an earlier result read after it raises ValueError. Copy\n"  //
    "or drop results before reusing the arena, or closing it, which raises alike. A call\n"      //
    "naming it while another still fills it raises ContendedError too, so each deferred call\n"  //
    "in flight needs one of its own.\n"                                                          //
    "\n"                                                                                         //
    "Python cannot read an arena in the memory of an NVIDIA or AMD device, so indexing its\n"    //
    "results and host Arrow arrays raise DeviceError, as does a verb that copies its answer\n"   //
    "out, and their buffers BufferError; `__dlpack__`, `__arrow_c_device_array__` and the\n"     //
    "CUDA Array Interface hand out the device's memory, but only `__arrow_c_device_array__`\n"   //
    "does for Values, whose length is there too. Residency.RAM makes an arena a VRAM\n"          //
    "executor fills in page-locked host memory instead. Calls `ustore_arena_init`.\n"            //
    "\n"                                                                                         //
    "Args:\n"                                                                                    //
    "  executor (Executor, optional): The executor whose calls it serves, held by the arena,\n"  //
    "    which frees it only once the arena and every result over it are gone; None serves\n"    //
    "    the calling thread.\n"                                                                  //
    "  residency (Residency, optional): The memory the outputs land in, required beside an\n"    //
    "    executor.\n"                                                                            //
    "Raises:\n"                                                                                  //
    "  InvalidArgumentError: An executor without a residency.\n"                                 //
    "  DeviceError: Residency.VRAM without an executor of `Executor.for_vram`.";

/** A new arena of @p type at @p residency for calls on @p executor, or NULL with an exception. */
static PyObject* arena_made(PyTypeObject* type, Executor* executor, ustore_residency_t residency) {
    ustore_arena_t handle = NULL;
    ustore_outcome_t outcome = {0};
    ustore_arena_init_t init = {.arena = &handle,
                                .executor = executor ? executor->handle : NULL,
                                .residency = residency,
                                .outcome = &outcome};
    ustore_arena_init(&init);
    if (ustore_py_raise_on_outcome(&outcome) != 0) return NULL;
    Arena* const arena = (Arena*)PyType_GenericAlloc(type, 0);
    if (!arena) {
        ustore_arena_free(handle);
        return NULL;
    }
    arena->handle = handle;
    arena->executor = (Executor*)Py_XNewRef((PyObject*)executor);
    return (PyObject*)arena;
}

static PyObject* Arena_tp_new(PyTypeObject* type, PyObject* arguments, PyObject* keywords) {
    PyObject* const residency_object = keywords ? PyDict_GetItemString(keywords, "residency") : NULL;
    Py_ssize_t const positional_arguments_count = PyTuple_Size(arguments);
    if (positional_arguments_count > 1 || (keywords && PyDict_Size(keywords) != (residency_object != NULL))) {
        PyErr_SetString(PyExc_TypeError,
                        "Arena() takes one optional positional argument, the executor, and residency=");
        return NULL;
    }
    int residency = ustore_residency_unknown_k;
    if (ustore_py_class_from_object(residency_object, "residency", ustore_py_enum_residency_k, &residency) != 0)
        return NULL;
    PyObject* const executor_object = positional_arguments_count ? PyTuple_GetItem(arguments, 0) : Py_None;
    if (executor_object == Py_None) return arena_made(type, NULL, (ustore_residency_t)residency);
    if (!PyObject_TypeCheck(executor_object, ExecutorType)) {
        PyErr_Format(PyExc_TypeError, "Expected an Executor or None, got %S", Py_TYPE(executor_object));
        return NULL;
    }
    return arena_made(type, (Executor*)executor_object, (ustore_residency_t)residency);
}

PyTypeObject* ArenaType;

static ustore_status_t arena_follow_unfollowed(Arena* arena);

int ustore_py_arena_from_object(ustore_py_context_t const* context, PyObject* object, PyObject** arena) {
    if (!object || object == Py_None) {
        // Only a caller holding the arena asked for device memory, so a fresh one is read in place
        *arena = arena_made(ArenaType, context->executor, ustore_residency_ram_k);
        return *arena ? 0 : -1;
    }
    if (!PyObject_TypeCheck(object, ArenaType)) {
        PyErr_Format(PyExc_TypeError, "The arena must be an Arena or None, got %S", Py_TYPE(object));
        return -1;
    }
    // Dropped exports holding outputs wait for their consumers' kernels, which may still read them
    ustore_status_t const followed = arena_follow_unfollowed((Arena*)object);
    if (followed != ustore_status_success_k)
        return ustore_py_raise(followed, "the arena's stream could not wait for a dropped export's consumer");
    *arena = Py_NewRef(object);
    return 0;
}

int ustore_py_readable_arena_from_object(ustore_py_context_t const* context, PyObject* object, PyObject** arena) {
    if (ustore_py_arena_from_object(context, object, arena) != 0) return -1;
    if (arena_readable(*arena) == 0) return 0;
    Py_CLEAR(*arena);
    return -1;
}

/** Follows every export on the @c unfollowed stack of @p arena and releases the outputs it holds,
 *  answering the first failed follow's status with that export and the rest pushed back. */
static ustore_status_t arena_follow_unfollowed(Arena* arena) {
    dlpack_export_t* exported = atomic_exchange(&arena->unfollowed, NULL);
    while (exported) {
        ustore_status_t const followed = arena_follow(arena, exported->consumer_stream);
        if (followed != ustore_status_success_k) {
            dlpack_export_t* last = exported;
            while (last->next) last = last->next;
            arena_push_unfollowed(arena, exported, last);
            return followed;
        }
        dlpack_export_t* const next = exported->next;
        ustore_arena_release_outputs(arena->handle);
        free(exported);
        exported = next;
    }
    return ustore_status_success_k;
}

/** Reports a failed @p status of an arena being freed, which has no caller to raise it to. */
static void arena_report_freed(ustore_status_t status, char const* message) {
    if (status == ustore_status_success_k) return;
    PyObject* const pending = PyErr_GetRaisedException();
    ustore_py_raise(status, "%s", message);
    PyErr_WriteUnraisable(NULL);
    PyErr_SetRaisedException(pending);
}

static void Arena_dealloc(Arena* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    ustore_status_t followed = arena_follow_unfollowed(self);
    if (followed != ustore_status_success_k) {
        // A busy executor follows no stream, so it finishes its calls first
        ustore_outcome_t outcome = {0};
        ustore_executor_drain_t drain = {.executor = self->executor ? self->executor->handle : NULL,
                                         .outcome = &outcome,
                                         .mood = ustore_mood_parked_k};
        Py_BEGIN_ALLOW_THREADS;
        if (drain.executor) ustore_executor_drain(&drain);
        Py_END_ALLOW_THREADS;
        followed = arena_follow_unfollowed(self);
    }
    ustore_outcome_t outcome = {.status = ustore_status_contended_k};
    ustore_arena_close_t close = {.arena = self->handle, .outcome = &outcome};
    Py_BEGIN_ALLOW_THREADS;
    if (followed == ustore_status_success_k) ustore_arena_close(&close);
    // A consumer may still read held outputs, whose free needs the executor: both stay
    if (outcome.status != ustore_status_contended_k) ustore_arena_free(self->handle);
    Py_END_ALLOW_THREADS;
    if (outcome.status == ustore_status_contended_k)
        arena_report_freed(followed == ustore_status_success_k ? outcome.status : followed,
                           "the arena stays allocated, as its outputs are still in use");
    else {
        arena_report_freed(outcome.status, "the arena's memory could not be freed and stays allocated");
        Py_CLEAR(self->executor);
    }
    ((freefunc)PyType_GetSlot(type, Py_tp_free))(self);
    Py_DECREF(type);
}

static PyObject* Arena_residency(Arena* self, void* Py_UNUSED(closure)) {
    return ustore_py_enum_to_object(ustore_py_enum_residency_k, ustore_arena_residency(self->handle));
}

static PyGetSetDef Arena_getset[] = {
    {"residency", (getter)Arena_residency, NULL, "The memory the arena was made in.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static char const doc_Arena_close[] =                                                              //
    "close() answers None.\n"                                                                      //
    "\n"                                                                                           //
    "Refuses every later call naming the arena, waits out the calls writing it, and frees its\n"   //
    "memory; closing twice is safe, and leaving a `with` block closes it. Calls\n"                 //
    "`ustore_arena_close`.\n"                                                                      //
    "\n"                                                                                           //
    "Raises:\n"                                                                                    //
    "  ContendedError: A memoryview, DLPack capsule or Arrow array of a result is alive, so\n"     //
    "    the arena stays open.\n"                                                                  //
    "  Error: Its stream could not wait for a dropped export's consumer, for the reason raised,\n" //
    "    as UninitializedError once its executor closed; the arena stays open.\n"                  //
    "  DeviceError: The driver refused to free some memory; the arena is closed all the same.";

static PyObject* Arena_close(PyObject* self, PyObject* Py_UNUSED(ignored)) {
    Arena* const arena = (Arena*)self;
    // Dropped exports holding outputs wait for their consumers' kernels, which may still read them
    ustore_status_t const followed = arena_follow_unfollowed(arena);
    if (followed != ustore_status_success_k) {
        ustore_py_raise(followed, "the arena's stream could not wait for a dropped export's consumer");
        return NULL;
    }
    // The close waits for calls whose callbacks may need the GIL
    ustore_outcome_t outcome = {0};
    ustore_arena_close_t close = {.arena = arena->handle, .outcome = &outcome};
    Py_BEGIN_ALLOW_THREADS;
    ustore_arena_close(&close);
    Py_END_ALLOW_THREADS;
    if (ustore_py_raise_on_outcome(&outcome) != 0) return NULL;
    Py_RETURN_NONE;
}

static PyObject* Arena_enter(PyObject* self, PyObject* Py_UNUSED(ignored)) { return Py_NewRef(self); }

static PyObject* Arena_exit(PyObject* self, PyObject* const* Py_UNUSED(arguments),
                            Py_ssize_t Py_UNUSED(positional_arguments_count),
                            PyObject* Py_UNUSED(keyword_names_tuple)) {
    return Arena_close(self, NULL);
}

static PyMethodDef Arena_methods[] = {
    {"close", (PyCFunction)(void (*)(void))Arena_close, METH_NOARGS, doc_Arena_close},
    {"__enter__", (PyCFunction)(void (*)(void))Arena_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction)(void (*)(void))Arena_exit, ustore_py_method_flags_k, NULL},
    {NULL, NULL, 0, NULL},
};

static PyType_Slot Arena_slots[] = {
    {Py_tp_doc, (void*)doc_Arena}, {Py_tp_new, (void*)Arena_tp_new}, {Py_tp_dealloc, (void*)Arena_dealloc},
    {Py_tp_getset, Arena_getset},  {Py_tp_methods, Arena_methods},   {0, NULL},
};

PyType_Spec Arena_spec = {
    .name = "ustore.Arena",
    .basicsize = sizeof(Arena),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE,
    .slots = Arena_slots,
};

#pragma endregion Arenas

#pragma region Deferred Calls

/** The @c Deferred whose trailing storage holds @p call. */
static Deferred* deferred_of(void* call) { return (Deferred*)(void*)((char*)call - offsetof(Deferred, call)); }

void* ustore_py_call_open(ustore_py_context_t const* context, ustore_py_verb_t const* verb, void* stack) {
    if (context->completion == ustore_completion_blocking_k) {
        memset(stack, 0, verb->call_bytes);
        return stack;
    }
    Deferred* const deferred = PyObject_GC_NewVar(Deferred, DeferredType, (Py_ssize_t)verb->call_bytes);
    if (!deferred) return NULL;
    deferred->verb = verb;
    deferred->origin = Py_NewRef(context->origin);
    atomic_init(&deferred->answering, 0);
    atomic_init(&deferred->answer, NULL);
    atomic_init(&deferred->raised, NULL);
    memset(deferred->call, 0, verb->call_bytes);
    PyObject_GC_Track(deferred);
    return deferred->call;
}

/** Answers @p call once it is final: its outcome's failure, else its answer. */
static PyObject* call_answer(ustore_py_verb_t const* verb, void* call) {
    ustore_py_call_t* const header = (ustore_py_call_t*)call;
    if (ustore_py_raise_on_outcome(&header->outcome) != 0) return NULL;
    if (!header->arena) return verb->answer(call);
    // An answer may copy out of the arena, so it holds the outputs it reads, never after a rewind
    if (ustore_py_arena_hold_outputs(header->arena, header->generation) != 0) return NULL;
    PyObject* const answer = verb->answer(call);
    ustore_arena_release_outputs(ustore_py_arena_handle(header->arena));
    return answer;
}

/** Lets go of what @p call gathered, keeping whatever exception is set. */
static void call_release(ustore_py_verb_t const* verb, void* call) {
    PyObject* const raised = PyErr_GetRaisedException();
    verb->release(call);
    PyErr_SetRaisedException(raised);
}

PyObject* ustore_py_call_run(ustore_py_context_t const* context, ustore_py_verb_t const* verb, void* call,
                             void* arguments) {
    // The call's rewind makes the next generation; a racing call only makes the result read stale
    ustore_py_call_t* const kept = (ustore_py_call_t*)call;
    if (kept->arena) kept->generation = ustore_arena_generation(ustore_py_arena_handle(kept->arena)) + 1;
    Py_BEGIN_ALLOW_THREADS;
    verb->submit(arguments);
    Py_END_ALLOW_THREADS;
    if (context->completion == ustore_completion_deferred_k) return (PyObject*)deferred_of(call);
    PyObject* const answer = call_answer(verb, call);
    call_release(verb, call);
    return answer;
}

PyObject* ustore_py_call_discard(ustore_py_context_t const* context, ustore_py_verb_t const* verb, void* call) {
    call_release(verb, call);
    if (context->completion == ustore_completion_blocking_k) return NULL;
    Deferred* const deferred = deferred_of(call);
    atomic_store(&deferred->answering, 1);
    PyObject* const raised = PyErr_GetRaisedException();
    Py_DECREF(deferred);
    PyErr_SetRaisedException(raised);
    return NULL;
}

void ustore_py_call_release(ustore_py_call_t* call) {
    if (call->arena) Py_DECREF(call->arena);
    call->arena = NULL;
    Py_CLEAR(call->progress);
    Py_CLEAR(call->result);
    Py_CLEAR(call->predicate.handler);
}

PyObject* ustore_py_call_answer_none(void* Py_UNUSED(call)) { Py_RETURN_NONE; }

static char const doc_Deferred[] =                                                                         //
    "A call a deferred view submitted, which answers once it finishes.\n"                                  //
    "\n"                                                                                                   //
    "Built by the verbs of a DeferredOn, never by name. `await` suspends the coroutine until the call\n"   //
    "is final, re-polling `status` once per turn of the running loop and parking no thread, and\n"         //
    "`wait()` blocks the thread instead. Either answers what the blocking verb would have answered, or\n"  //
    "raises what it would have raised, as many times as it is asked. The object holds the outcome, the\n"  //
    "keys and buffers the call views, its output slots and its arena until the call finishes, so\n"        //
    "dropping it waits for that; meanwhile C refuses another call naming the arena with ContendedError.\n" //
    "\n"                                                                                                   //
    "Example:\n"                                                                                           //
    "  >>> async def read(database, executor, keys):\n"                                                    //
    "  ...     arena = ustore.Arena(executor, residency=ustore.Residency.RAM)\n"                           //
    "  ...     return await database.deferred(executor).read(keys, arena)  # or: `.wait()`";

/** The outcome of the call @p deferred holds. */
static ustore_outcome_t* deferred_outcome(Deferred* deferred) {
    return &((ustore_py_call_t*)(void*)deferred->call)->outcome;
}

/** The status of the call @p deferred holds, as the library finishes it elsewhere. */
static ustore_status_t deferred_status(Deferred* deferred) { return ustore_outcome_status(deferred_outcome(deferred)); }

/** Blocks with the thread state detached until the call @p deferred holds is final. */
static void deferred_block(Deferred* deferred) {
    if (deferred_status(deferred) != ustore_status_deferred_k) return;
    ustore_outcome_t* const outcome = deferred_outcome(deferred);
    Py_BEGIN_ALLOW_THREADS;
    ustore_outcome_wait(outcome);
    Py_END_ALLOW_THREADS;
}

/** Finishes a final @p self exactly once: the one thread taking the call answers it, lets go
 *  of its inputs and its arena, then publishes. */
static void deferred_finish(Deferred* self) {
    if (atomic_exchange(&self->answering, 1)) return;
    PyObject* const answer = call_answer(self->verb, self->call);
    PyObject* const raised = answer ? NULL : PyErr_GetRaisedException();
    call_release(self->verb, self->call);
    if (answer) atomic_store_explicit(&self->answer, answer, memory_order_release);
    else atomic_store_explicit(&self->raised, raised, memory_order_release);
}

/** Answers what a final @p self finished with, finishing it first when nobody has; a thread
 *  asking while another still answers is refused as contended rather than made to wait. */
static PyObject* deferred_answer(Deferred* self) {
    deferred_finish(self);
    PyObject* const raised = atomic_load_explicit(&self->raised, memory_order_acquire);
    if (raised) {
        PyErr_SetRaisedException(Py_NewRef(raised));
        return NULL;
    }
    PyObject* const answer = atomic_load_explicit(&self->answer, memory_order_acquire);
    if (answer) return Py_NewRef(answer);
    ustore_py_raise(ustore_status_contended_k, "Another thread is answering this call");
    return NULL;
}

static char const doc_Deferred_status[] =                                                        //
    "The status of the call: `Status.DEFERRED` until it finishes, then the final one, such as\n" //
    "`Status.SUCCESS`. Calls `ustore_outcome_status`.";

static PyObject* Deferred_get_status(Deferred* self, void* Py_UNUSED(closure)) {
    ustore_status_t const status = deferred_status(self);
    return ustore_py_enum_to_object(ustore_py_enum_status_k, (int)status);
}

static char const doc_Deferred_wait[] =                                                      //
    "wait() answers what the call answers, once it finishes.\n"                              //
    "\n"                                                                                     //
    "Blocks the calling thread, letting other threads run, until the call finishes, and\n"   //
    "raises what the blocking verb would have raised, ContendedError included; `await` is\n" //
    "the native form. Calls `ustore_outcome_wait`.";

static PyObject* Deferred_wait(Deferred* self, PyObject* Py_UNUSED(ignored)) {
    deferred_block(self);
    return deferred_answer(self);
}

/** Answers the iterator of the <tt>ustore._settled</tt> coroutine, which re-polls the status once per
 *  turn of the running loop and never parks a thread, then answers the wait. */
static PyObject* Deferred_await(Deferred* self) {
    PyObject* const package = PyImport_ImportModule("ustore");
    PyObject* const settled = package ? PyObject_GetAttrString(package, "_settled") : NULL;
    Py_XDECREF(package);
    PyObject* const coroutine = settled ? PyObject_CallFunctionObjArgs(settled, self, NULL) : NULL;
    Py_XDECREF(settled);
    PyObject* const awaiting = coroutine ? PyObject_CallMethod(coroutine, "__await__", NULL) : NULL;
    Py_XDECREF(coroutine);
    return awaiting;
}

static void Deferred_dealloc(Deferred* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    PyObject_GC_UnTrack(self);
    // The library writes into the call this object holds, and reads the inputs it views, until
    // the call finishes
    if (!atomic_load(&self->answering)) {
        deferred_block(self);
        call_release(self->verb, self->call);
    }
    Py_XDECREF(atomic_load(&self->answer));
    Py_XDECREF(atomic_load(&self->raised));
    Py_XDECREF(self->origin);
    ((freefunc)PyType_GetSlot(type, Py_tp_free))(self);
    Py_DECREF(type);
}

/** Visits what @p self holds; an unfinished call's arena and callables stay unvisited, so every
 *  cycle through them waits for a later collection rather than being cleared while the library
 *  still uses them. */
static int Deferred_traverse(Deferred* self, visitproc visit, void* arg) {
    PyObject* const answer = atomic_load_explicit(&self->answer, memory_order_relaxed);
    PyObject* const raised = atomic_load_explicit(&self->raised, memory_order_relaxed);
    Py_VISIT(Py_TYPE((PyObject*)self));
    Py_VISIT(self->origin);
    Py_VISIT(answer);
    Py_VISIT(raised);
    if (atomic_load(&self->answering) || deferred_status(self) == ustore_status_deferred_k) return 0;
    ustore_py_call_t const* const header = (ustore_py_call_t const*)(void const*)self->call;
    Py_VISIT(header->arena);
    Py_VISIT(header->progress);
    Py_VISIT(header->result);
    Py_VISIT(header->predicate.handler);
    return 0;
}

/** Breaks a garbage cycle through a final @p self; an unfinished one is left whole, as its
 *  traversal hid the cycle. */
static int Deferred_clear(Deferred* self) {
    if (deferred_status(self) == ustore_status_deferred_k) return 0;
    if (!atomic_exchange(&self->answering, 1)) call_release(self->verb, self->call);
    Py_XDECREF(atomic_exchange(&self->answer, NULL));
    Py_XDECREF(atomic_exchange(&self->raised, NULL));
    Py_CLEAR(self->origin);
    return 0;
}

static PyObject* Deferred_repr(Deferred* self) {
    return PyUnicode_FromFormat("Deferred(status=%s)", ustore_status_name(deferred_status(self)));
}

static PyMethodDef Deferred_methods[] = {
    {"wait", (PyCFunction)(void (*)(void))Deferred_wait, METH_NOARGS, doc_Deferred_wait},
    {"__class_getitem__", Py_GenericAlias, METH_O | METH_CLASS, "Names what `wait()` answers, as `Deferred[Values]`."},
    {NULL, NULL, 0, NULL},
};

static PyGetSetDef Deferred_getset[] = {
    {"status", (getter)Deferred_get_status, NULL, doc_Deferred_status, NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot Deferred_slots[] = {
    {Py_tp_doc, (void*)doc_Deferred},
    {Py_tp_dealloc, (void*)Deferred_dealloc},
    {Py_tp_traverse, (void*)Deferred_traverse},
    {Py_tp_clear, (void*)Deferred_clear},
    {Py_tp_repr, (void*)Deferred_repr},
    {Py_am_await, (void*)Deferred_await},
    {Py_tp_methods, Deferred_methods},
    {Py_tp_getset, Deferred_getset},
    {0, NULL},
};

PyType_Spec Deferred_spec = {
    .name = "ustore.Deferred",
    .basicsize = sizeof(Deferred),
    .itemsize = 1,
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Deferred_slots,
};

PyTypeObject* DeferredType;

#pragma endregion Deferred Calls

#pragma region Reports

static char const doc_Capabilities[] = "What an engine supports, as `Database.capabilities` reports it.";

PyObject* ustore_py_capabilities_to_object(ustore_capabilities_t flags) {
    Capabilities* const capabilities = (Capabilities*)ustore_py_report_new(CapabilitiesType);
    if (capabilities) capabilities->flags = flags;
    return (PyObject*)capabilities;
}

static PyObject* Capabilities_get_flag(Capabilities* self, void* closure) {
    return PyBool_FromLong((self->flags & (ustore_capabilities_t)(uintptr_t)closure) != 0);
}

static PyObject* Capabilities_richcompare(PyObject* self, PyObject* other, int operation) {
    if (!PyObject_TypeCheck(other, CapabilitiesType) || (operation != Py_EQ && operation != Py_NE))
        Py_RETURN_NOTIMPLEMENTED;
    int const same = ((Capabilities*)self)->flags == ((Capabilities*)other)->flags;
    return PyBool_FromLong(operation == Py_EQ ? same : !same);
}

static PyGetSetDef Capabilities_getset[] = {
    {"transactions", (getter)Capabilities_get_flag, NULL, "Whether the engine groups operations into transactions.",
     (void*)(uintptr_t)ustore_capabilities_transactions_k},
    {"snapshots", (getter)Capabilities_get_flag, NULL, "Whether the engine pins point-in-time states.",
     (void*)(uintptr_t)ustore_capabilities_snapshots_k},
    {"saves_snapshots", (getter)Capabilities_get_flag, NULL,
     "Whether the engine writes a snapshot out as a database of its own.",
     (void*)(uintptr_t)ustore_capabilities_saves_snapshots_k},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyType_Slot Capabilities_slots[] = {
    {Py_tp_doc, (void*)doc_Capabilities},
    {Py_tp_repr, (void*)report_repr},
    {Py_tp_richcompare, (void*)Capabilities_richcompare},
    {Py_tp_getset, Capabilities_getset},
    {0, NULL},
};

PyType_Spec Capabilities_spec = {
    .name = "ustore.Capabilities",
    .basicsize = sizeof(Capabilities),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Capabilities_slots,
};

PyTypeObject* CapabilitiesType;

static char const doc_Measurement[] =
    "The bounds on what a key range holds, as `measure()` estimates them without walking it.";

void ustore_py_measurement_settle(Measurement* measurement) {
    for (size_t index = 0; index != ustore_py_table_size_(measurement->slots); ++index)
        measurement->bounds[index] = measurement->slots[index] ? measurement->slots[index][0] : 0;
}

static PyMemberDef Measurement_members[] = {
    {"min_cardinality", Py_T_ULONGLONG, offsetof(Measurement, bounds[0]), Py_READONLY,
     "The fewest entries the range may hold."},
    {"max_cardinality", Py_T_ULONGLONG, offsetof(Measurement, bounds[1]), Py_READONLY,
     "The most entries the range may hold."},
    {"min_value_bytes", Py_T_ULONGLONG, offsetof(Measurement, bounds[2]), Py_READONLY,
     "The fewest bytes the values in the range may take."},
    {"max_value_bytes", Py_T_ULONGLONG, offsetof(Measurement, bounds[3]), Py_READONLY,
     "The most bytes the values in the range may take."},
    {"min_space_usage", Py_T_ULONGLONG, offsetof(Measurement, bounds[4]), Py_READONLY,
     "The fewest bytes the range may take on disk."},
    {"max_space_usage", Py_T_ULONGLONG, offsetof(Measurement, bounds[5]), Py_READONLY,
     "The most bytes the range may take on disk."},
    {NULL, 0, 0, 0, NULL},
};

static PyType_Slot Measurement_slots[] = {
    {Py_tp_doc, (void*)doc_Measurement},
    {Py_tp_repr, (void*)report_repr},
    {Py_tp_members, Measurement_members},
    {0, NULL},
};

PyType_Spec Measurement_spec = {
    .name = "ustore.Measurement",
    .basicsize = sizeof(Measurement),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Measurement_slots,
};

PyTypeObject* MeasurementType;

static char const doc_Changes[] = "The changes one pull of a ChangesCursor answers, oldest first.";

static void Changes_dealloc(Changes* self) {
    PyTypeObject* const type = Py_TYPE((PyObject*)self);
    Py_XDECREF(self->keys_object);
    Py_XDECREF(self->values_object);
    Py_XDECREF(self->stamps_object);
    Py_XDECREF(self->kinds_object);
    ((freefunc)PyType_GetSlot(type, Py_tp_free))(self);
    Py_DECREF(type);
}

static PyMemberDef Changes_members[] = {
    {"keys", Py_T_OBJECT_EX, offsetof(Changes, keys_object), Py_READONLY,
     "The Page of the key of every change, oldest change first."},
    {"values", Py_T_OBJECT_EX, offsetof(Changes, values_object), Py_READONLY,
     "The Values of the bytes every change holds when the pull asked for them, or None."},
    {"stamps", Py_T_OBJECT_EX, offsetof(Changes, stamps_object), Py_READONLY,
     "The stamp every change was committed at."},
    {"kinds", Py_T_OBJECT_EX, offsetof(Changes, kinds_object), Py_READONLY, "What every change did, as a ChangeKind."},
    {NULL, 0, 0, 0, NULL},
};

static PyType_Slot Changes_slots[] = {
    {Py_tp_doc, (void*)doc_Changes},
    {Py_tp_dealloc, (void*)Changes_dealloc},
    {Py_tp_repr, (void*)report_repr},
    {Py_tp_members, Changes_members},
    {0, NULL},
};

PyType_Spec Changes_spec = {
    .name = "ustore.Changes",
    .basicsize = sizeof(Changes),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Changes_slots,
};

PyTypeObject* ChangesType;

static char const doc_Description[] =                                                      //
    "What an open database reports about itself, as `describe()` answers it, every size\n" //
    "the engine's estimate.";

static PyObject* Description_get_capabilities(Description* self, void* Py_UNUSED(closure)) {
    return ustore_py_capabilities_to_object(self->description.capabilities);
}

static PyObject* Description_get_engine(Description* self, void* Py_UNUSED(closure)) {
    return ustore_py_enum_to_object(ustore_py_enum_engine_k, (int)self->description.engine);
}

static PyObject* Description_get_isolation(Description* self, void* Py_UNUSED(closure)) {
    return ustore_py_enum_to_object(ustore_py_enum_isolation_k, (int)self->description.isolation);
}

static PyObject* Description_get_cpu_class(Description* self, void* Py_UNUSED(closure)) {
    return ustore_py_class_to_object(ustore_py_enum_cpu_class_k, (int)self->description.cpu_class);
}

static PyGetSetDef Description_getset[] = {
    {"capabilities", (getter)Description_get_capabilities, NULL, "What the engine supports, as a Capabilities.", NULL},
    {"engine", (getter)Description_get_engine, NULL, "The engine serving the database, an Engine.", NULL},
    {"isolation", (getter)Description_get_isolation, NULL,
     "How transactions see each other: what the RAM engine was opened with, and SNAPSHOT elsewhere.", NULL},
    {"cpu_class", (getter)Description_get_cpu_class, NULL,
     "The CPUClass the engine's calls run as, picked at open; None for RocksDB and LevelDB.", NULL},
    {NULL, NULL, NULL, NULL, NULL},
};

static PyMemberDef Description_members[] = {
    {"keys", Py_T_ULONGLONG, offsetof(Description, description.keys), Py_READONLY,
     "Keys across every collection, as the engine estimates them."},
    {"memory_bytes", Py_T_ULONGLONG, offsetof(Description, description.memory_bytes), Py_READONLY,
     "Bytes of memory the engine holds for the data, or zero where it keeps no estimate."},
    {"disk_bytes", Py_T_ULONGLONG, offsetof(Description, description.disk_bytes), Py_READONLY,
     "Bytes the files of the database take on disk."},
    {"unpinned_staging_bytes", Py_T_ULONGLONG, offsetof(Description, description.unpinned_staging_bytes), Py_READONLY,
     "Bytes of the NVMe engine's io_uring arena the locked-memory cap refused to pin, so each request pins its own."},
    {"requests_across_registered_slots", Py_T_ULONGLONG,
     offsetof(Description, description.requests_across_registered_slots), Py_READONLY,
     "Requests the NVMe engine sent unpinned while its arena was pinned, as each crossed a gibibyte of it."},
    {"commit_conflicts_limit", Py_T_ULONGLONG, offsetof(Description, description.commit_conflicts_limit), Py_READONLY,
     "Conflicts a commit of the database's own absorbs before it fails, as its open named or derived them; zero off " //
     "the RAM and NVMe engines."},
    {NULL, 0, 0, 0, NULL},
};

static PyType_Slot Description_slots[] = {
    {Py_tp_doc, (void*)doc_Description},
    {Py_tp_repr, (void*)report_repr},
    {Py_tp_members, Description_members},
    {Py_tp_getset, Description_getset},
    {0, NULL},
};

PyType_Spec Description_spec = {
    .name = "ustore.Description",
    .basicsize = sizeof(Description),
    .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_IMMUTABLETYPE | Py_TPFLAGS_DISALLOW_INSTANTIATION,
    .slots = Description_slots,
};

PyTypeObject* DescriptionType;

#pragma endregion Reports
