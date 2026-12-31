/**
 *  @file python/lib.c
 *  @author Ash Vardanian
 *  @date September 15, 2026
 *  @brief The module-init glue of `ustore.lib`: the type table, the failures and `PyInit_lib`.
 *
 *  Every modality contributes rows to one table here and its verbs to one file beside this one, so
 *  a modality joining the library touches two lines of glue and nothing else.
 */
#include "lib.h"

static char const doc_module[] =                                                                //
    "GPU-Accelerated Multi-Modal Transactional Database Engine Built around Kernel Bypass.\n"   //
    "\n"                                                                                        //
    "One handle per view of the data: a `Database` addresses the head, a `Transaction`\n"       //
    "groups changes across collections, and a `Snapshot` fixes a point in time. Every verb\n"   //
    "is a batch, and a single operation is a batch of one. Each runs on the calling thread,\n"  //
    "while `on(executor)` answers an `On` blocking on an `Executor`'s threads and\n"            //
    "`deferred(executor)` a `DeferredOn` whose verbs answer a `Deferred` at once; the\n"        //
    "`open_*` constructors take an `executor` keyword and block on it.\n"                       //
    "Statuses and modes are `enum.IntEnum` classes valued as the C enumerators, such as\n"      //
    "`Status`, `Durability` and `Watch`, which the `ustore` package builds on import.\n"        //
    "\n"                                                                                        //
    "Every verb whose outputs scale with the call takes an `Arena`, by position or as\n"        //
    "`arena=` and answers results viewing it, so a `memoryview` over one reads the engine's\n"  //
    "own bytes and copies nothing until the next call naming the arena rewinds it. Shorthand\n" //
    "such as `get`, `contains` and `db[name].blobs[key]` copies out of a one-off arena.\n"      //
    "\n"                                                                                        //
    "`version` is the version of the library this module runs against, while\n"                 //
    "`engines_compiled` and `modalities_compiled` name what this build holds, and\n"            //
    "`gpu_devices` lists the GPUs the process can drive anew on every read.\n"                  //
    "\n"                                                                                        //
    "A key, `KeyLike` in the docs of every verb, is a `uuid.UUID`, its text, sixteen raw\n"     //
    "bytes, or an integer in [0, 2**128) read as `uuid.UUID(int=n)`, so integer keys order\n"   //
    "as integers do. Keys and collection IDs always come back as `uuid.UUID`.";

/**
 *  @brief Every type the module creates, and the name it is reachable under.
 *
 *  A nameless row is created without being added, since only a result hands that type out.
 */
static struct {

    /** The attribute the type answers to on the module, or NULL to leave it unnamed. */
    char const* name;

    /** Where the created type lives for the rest of the process. */
    PyTypeObject** type;

    /** The spec to create it from. */
    PyType_Spec* spec;
} const module_types[] = {
    {"Database", &DatabaseType, &Database_spec},
    {"Transaction", &TransactionType, &Transaction_spec},
    {"Snapshot", &SnapshotType, &Snapshot_spec},
    {"Executor", &ExecutorType, &Executor_spec},
    {"Arena", &ArenaType, &Arena_spec},
    {"On", &OnType, &On_spec},
    {"DeferredOn", &DeferredOnType, &DeferredOn_spec},
    {"Deferred", &DeferredType, &Deferred_spec},
    {"Batch", &BatchType, &Batch_spec},
    {"Values", &ValuesType, &Values_spec},
    {"Keys", &KeysType, &Keys_spec},
    {"Columns", &ColumnsType, &Columns_spec},
    {"Neighborhoods", &NeighborhoodsType, &Neighborhoods_spec},
    {"Collection", &CollectionType, &Collection_spec},
    {"BlobsView", &BlobsViewType, &BlobsView_spec},
    {"DocsView", &DocsViewType, &DocsView_spec},
    {"DocsJSONView", &DocsJSONViewType, &DocsJSONView_spec},
    {"Cursor", &CursorType, &Cursor_spec},
    {"Page", &PageType, &Page_spec},
    {"ChangesCursor", &ChangesCursorType, &ChangesCursor_spec},
    {"CompactPlan", &CompactPlanType, &CompactPlan_spec},
    {"Capabilities", &CapabilitiesType, &Capabilities_spec},
    {"Measurement", &MeasurementType, &Measurement_spec},
    {"Changes", &ChangesType, &Changes_spec},
    {"Description", &DescriptionType, &Description_spec},
    {"GPUDevice", &GPUDeviceType, &GPUDevice_spec},
    {NULL, &SpanType, &Span_spec},
};

/** The list @p read writes, as a new @c str, in a buffer grown until it fits. */
static PyObject* names_to_unicode(ustore_size_t (*read)(char*, ustore_size_t)) {
    for (size_t capacity = 64;; capacity *= 2) {
        char* const names = (char*)PyMem_Malloc(capacity);
        if (!names) return PyErr_NoMemory();
        int const fits = read(names, capacity) + 1 < capacity;
        PyObject* const listed = fits ? PyUnicode_FromString(names) : NULL;
        PyMem_Free(names);
        if (fits) return listed;
    }
}

/** Answers every read of <tt>ustore.gpu_devices</tt> and <tt>ustore.capabilities_available</tt>,
 *  which the module holds no values of. */
static PyObject* module_getattr(PyObject* Py_UNUSED(module), PyObject* name) {
    if (PyUnicode_Check(name) && PyUnicode_CompareWithASCIIString(name, "gpu_devices") == 0)
        return ustore_py_gpu_devices();
    if (PyUnicode_Check(name) && PyUnicode_CompareWithASCIIString(name, "capabilities_available") == 0)
        return names_to_unicode(ustore_capabilities_available);
    return PyErr_Format(PyExc_AttributeError, "module 'ustore' has no attribute %R", name);
}

static PyMethodDef module_methods[] = {
    {"__getattr__", module_getattr, METH_O, NULL},
    {"device_from_name", ustore_py_device_from_name, METH_O, ustore_py_doc_device_from_name},
    {NULL, NULL, 0, NULL},
};

/** The module, named as the extension is built so @c lib.__name__ agrees with
 *  where it was found. */
static PyModuleDef module_definition = {
    PyModuleDef_HEAD_INIT, .m_name = "ustore.lib", .m_doc = doc_module, .m_size = -1, .m_methods = module_methods,
};

/** The engines this build holds, in the order <tt>ustore.engines_compiled</tt> names them. */
static char const* const engines_compiled[] = {
    "ram",
#if USTORE_WITH_ROCKSDB
    "rocksdb",
#endif
#if USTORE_WITH_LEVELDB
    "leveldb",
#endif
#if USTORE_WITH_NVME
    "nvme",
#endif
};

static PyObject* engines_compiled_to_tuple(void) {
    size_t const engines_count = ustore_py_table_size_(engines_compiled);
    PyObject* const engines = PyTuple_New((Py_ssize_t)engines_count);
    if (!engines) return NULL;
    for (size_t index = 0; index != engines_count; ++index) {
        PyObject* const name = PyUnicode_FromString(engines_compiled[index]);
        if (!name) {
            Py_DECREF(engines);
            return NULL;
        }
        PyTuple_SetItem(engines, (Py_ssize_t)index, name);
    }
    return engines;
}

static PyObject* modalities_compiled_to_tuple(void) {
    uint64_t const compiled = ustore_modalities_compiled();
    Py_ssize_t count = 0;
    for (int modality = ustore_modality_blobs_k; modality <= ustore_modality_pages_k; ++modality)
        count += (Py_ssize_t)((compiled >> modality) & 1);
    PyObject* const modalities = PyTuple_New(count);
    if (!modalities) return NULL;
    Py_ssize_t index = 0;
    for (int modality = ustore_modality_blobs_k; modality <= ustore_modality_pages_k; ++modality) {
        if (!((compiled >> modality) & 1)) continue;
        PyObject* const name = PyUnicode_FromString(ustore_modality_name((ustore_modality_t)modality));
        if (!name) {
            Py_DECREF(modalities);
            return NULL;
        }
        PyTuple_SetItem(modalities, index++, name);
    }
    return modalities;
}

/** Adds @p value to @p module as @p name, taking the reference; 0, or -1 with an exception set. */
static int module_add(PyObject* module, char const* name, PyObject* value) {
    int const added = PyModule_AddObjectRef(module, name, value);
    Py_XDECREF(value);
    return added;
}

PyMODINIT_FUNC PyInit_lib(void) {
    if (ustore_py_uuid_import() != 0) return NULL;

    PyObject* const module = PyModule_Create(&module_definition);
    if (!module) return NULL;

#ifdef Py_GIL_DISABLED
    // Database handles are shareable across threads by contract, receivers never change, every
    // verb detaches the thread state around its call, a progress callable attaches its own, C
    // refuses what contends, and one atomic exchange picks the thread answering a deferred call,
    // so nothing here needs that lock.
    PyUnstable_Module_SetGIL(module, Py_MOD_GIL_NOT_USED);
#endif

    for (size_t type_index = 0; type_index != ustore_py_table_size_(module_types); ++type_index) {
        PyObject* const type = PyType_FromModuleAndSpec(module, module_types[type_index].spec, NULL);
        if (!type) goto failed;
        *module_types[type_index].type = (PyTypeObject*)type;
        char const* const name = module_types[type_index].name;
        if (name && PyModule_AddObjectRef(module, name, type) < 0) goto failed;
    }

    if (ustore_py_register_errors(module) < 0 || ustore_py_register_enums(module) < 0) goto failed;
    if (PyModule_AddStringConstant(module, "__version__", USTORE_VERSION) < 0) goto failed;
    if (PyModule_AddStringConstant(module, "version", ustore_version_name()) < 0) goto failed;
    if (module_add(module, "capabilities_compiled", names_to_unicode(ustore_capabilities_compiled)) < 0 ||
        module_add(module, "engines_compiled", engines_compiled_to_tuple()) < 0 ||
        module_add(module, "modalities_compiled", modalities_compiled_to_tuple()) < 0 ||
        module_add(module, "edge_id_default", ustore_py_uuid_to_object(&ustore_edge_id_default_k.uuid)) < 0)
        goto failed;

    return module;

failed:
    Py_DECREF(module);
    return NULL;
}
