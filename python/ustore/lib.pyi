"""Type stubs for the `ustore.lib` extension.

Stub files are never executed, so PEP 688's `Buffer` is read by any checker regardless of the
interpreter running the tests. The package floor is 3.12.

File: python/ustore/lib.pyi
Author: Ash Vardanian
Date: September 16, 2026
"""

from collections.abc import Buffer, Callable, Generator, Iterator, Sequence
from enum import IntEnum
from os import PathLike
from types import GenericAlias, TracebackType
from typing import Any, Protocol, Self, final, overload, type_check_only
from uuid import UUID

from ustore.graph_view import DiGraph
from ustore.table_view import Table

@type_check_only
class _ArrowArray(Protocol):
    """Anything exporting an Arrow array through the C data interface, such as a `pyarrow.Array` or `Values`."""

    def __arrow_c_array__(self, requested_schema: object | None = None) -> tuple[object, object]: ...

@type_check_only
class _ArrowStream(Protocol):
    """Anything exporting an Arrow stream through the C stream interface, such as a `pyarrow.Table`."""

    def __arrow_c_stream__(self, requested_schema: object | None = None) -> object: ...

@type_check_only
class _DLPack(Protocol):
    """Anything exporting a DLPack tensor, such as a NumPy array, a PyTorch tensor or `Keys`."""

    def __dlpack__(self, *, stream: object | None = None) -> object: ...
    def __dlpack_device__(self) -> tuple[int, int]: ...

type ArrowSource = _ArrowStream | _ArrowArray
"""An Arrow stream whose batches a call takes over, or one array, read as a stream of one batch."""
type CollectionLike = UUID | str
type KeyLike = UUID | int | str | bytes
type KeysLike = Sequence[KeyLike] | Buffer | _DLPack
"""Keys as a sequence, or packed as (keys, 16) bytes or 64-bit integers in a buffer or a DLPack tensor, which may live
on a CUDA or ROCm device when it holds the bytes."""
type ValueLike = Buffer
type TapeLike = _ArrowArray | tuple[Buffer, Buffer]
"""An Arrow `binary`, `large_binary`, `string` or `large_string` array, or a `(data, offsets)` pair of buffers whose
offsets are unsigned 32-bit or 64-bit integers, one more than the values, which a write passes without a copy."""
type JSONValue = dict[str, JSONValue] | list[JSONValue] | tuple[JSONValue, ...] | str | int | float | bool | None
type DocumentLike = str | Buffer | dict[str, JSONValue] | list[JSONValue] | int | float | bool
type TextsLike = Sequence[str | Buffer] | str | Buffer | TapeLike
"""One `str` or bytes-like text per task, a tape of them, or one for every task, as markup and names reach pages."""
type LengthsLike = Sequence[int] | int
type PathLikeOrStr = str | bytes | PathLike[str]
type DataDirectory = PathLikeOrStr | tuple[PathLikeOrStr, int]
type Progress = Callable[[int, int], bool | None]
"""Called with the units a call finished and the units it finishes in all, from whichever thread runs it but never two
at once; None or a truthy answer continues, any other falsy one cancels, and a raise cancels and re-raises."""
type Predicate = Callable[[UUID], bool] | Batch
"""Called with each key a scan or a pull listed, from the threads running it and maybe several at once, keeping it when
truthy, or a `Batch` asked once per page; a raise reports through `sys.unraisablehook` and rejects the rest of the page."""

edge_id_default: UUID

# region: Statuses and Modes

class Status(IntEnum):
    """What went wrong, valued as `ustore_status_t`: `Error.status` and `Deferred.status`."""

    SUCCESS = 0
    DEFERRED = 1
    OUT_OF_MEMORY = 2
    READ_ONLY = 6
    IO = 7
    DEVICE = 8
    MALFORMED = 9
    INTERNAL = 10
    OVERFLOW = 11
    UNINITIALIZED = 12
    CONFIG_MISMATCH = 13
    CONTENDED = 14
    CANCELLED = 15
    UNSUPPORTED = 16
    INVALID_ARGUMENT = 17
    NOT_FOUND = 18
    ALREADY_EXISTS = 19
    WRITE_CONFLICT = 20
    READ_CONFLICT = 21
    PHANTOM_CONFLICT = 22
    CAPACITY_EXHAUSTED = 23

class Watch(IntEnum):
    """Whether a transaction records the keys a call touches, valued as `ustore_watch_t`."""

    KEYS = 0
    NONE = 1

class Durability(IntEnum):
    """How durable the writes a call publishes are once it finishes, valued as `ustore_durability_t`."""

    BUFFERED = 0
    FLUSHED = 1

class DropMode(IntEnum):
    """What dropping a collection removes, valued as `ustore_drop_mode_t`."""

    COLLECTION = 0
    PAIRS = 1
    VALUES = 2

class ScanMode(IntEnum):
    """In what order a scan hands its keys over, valued as `ustore_scan_mode_t`."""

    ORDERED = 0
    UNORDERED = 1

class ScanDirection(IntEnum):
    """Which way a scan, a cursor or a measurement walks its range from the start key."""

    ASCENDING = 0
    DESCENDING = 1

class Modality(IntEnum):
    """What a collection holds, valued as `ustore_modality_t`."""

    BLOBS = 1
    DOCS = 2
    GRAPH = 3
    STRINGS = 4
    PAGES = 5

class Isolation(IntEnum):
    """How the transactions of the in-memory engine see each other's writes, valued as `ustore_isolation_t`."""

    STRICT_SERIALIZABLE = 0
    SNAPSHOT = 1

class PatternKind(IntEnum):
    """What the patterns of a scan or a cursor are matched as, valued as `ustore_pattern_kind_t`."""

    REGEX = 0
    SUBSTRINGS = 1

class CaseSensitivity(IntEnum):
    """Whether patterns compare bytes as they are or after Unicode case folding, valued as
    `ustore_case_sensitivity_t`."""

    CASED = 0
    UNCASED = 1

class Engine(IntEnum):
    """The engine serving a database, as `describe()` reports it, valued as `ustore_engine_t`."""

    RAM = 0
    ROCKSDB = 1
    LEVELDB = 2
    NVME = 3

class Role(IntEnum):
    """The role a vertex plays in an edge, valued as `ustore_vertex_role_t`."""

    UNKNOWN = 0
    SOURCE = 1
    TARGET = 2
    ANY = 3

class FieldType(IntEnum):
    """How a document or a field is spelled, or what a gather converts it into, valued as `ustore_docs_field_type_t`."""

    JSON = 0
    NULL = 10
    BOOL = 11
    UUID = 12
    I8 = 20
    I16 = 21
    I32 = 22
    I64 = 23
    U8 = 30
    U16 = 31
    U32 = 32
    U64 = 33
    F16 = 40
    F32 = 41
    F64 = 42
    BINARY = 50
    STRING = 51

class Modification(IntEnum):
    """What a document write applies, valued as `ustore_docs_modification_t`."""

    UPSERT = 0
    UPDATE = 1
    INSERT = 2
    PATCH = 3
    MERGE = 4

class PageEncoding(IntEnum):
    """How a page or a fragment is spelled on import or rendered on read, valued as `ustore_page_encoding_t`."""

    HTML = 0
    XML = 1
    MARKDOWN = 2
    TEXT = 3
    JSON = 4

class ChangeKind(IntEnum):
    """What one committed change did to its key."""

    WRITE = 0
    REMOVAL = 1
    CHANGE = 2

class IngestOrder(IntEnum):
    """Whether an ingest's keys strictly ascend across its stream, or arrive in any order with the last repeat winning,
    valued as `ustore_ingest_order_t`."""

    SORTED = 0
    UNSORTED = 1

# endregion: Statuses and Modes

# region: Failures

class Error(RuntimeError):
    """Every failure the engine reports, one subclass per status shared with the C ABI, printing as
    `STATUS_NAME: message`."""

    def __init__(self, status: Status, message: str, /) -> None: ...
    @property
    def status(self) -> Status:
        """The status, such as `Status.WRITE_CONFLICT` or `Status.OUT_OF_MEMORY`."""

    @property
    def message(self) -> str:
        """The detail of the failure."""

class OutOfMemoryError(Error, MemoryError):
    """An allocation could not be satisfied."""

class InvalidArgumentError(Error, ValueError):
    """An argument is null, contradicts another one, or holds a choice the call does not accept, like a collection
    of another modality."""

class UninitializedError(Error):
    """The call needs a handle that was never opened or is closed."""

class ConfigMismatchError(Error, ValueError):
    """The handles or arguments are each well-formed but cannot be joined, like devices of two vendors."""

class UnsupportedError(Error, NotImplementedError):
    """The engine or this build does not implement what the call asks for."""

class InputOutputError(Error, OSError):
    """A file or directory could not be opened, read, written, or closed."""

class MalformedError(Error, ValueError):
    """Stored or supplied data could not be decoded, like a corrupted file or an invalid document."""

class NotFoundError(Error, KeyError):
    """A collection, a directory, or a document a modification needs does not exist."""

class AlreadyExistsError(Error, ValueError):
    """A collection name or a document the call creates is already taken, or a raw medium's first slot is not free."""

class ConflictError(Error):
    """A concurrent writer touched what this transaction wrote, read or scanned: the one base a retry loop catches."""

class WriteConflictError(ConflictError):
    """A concurrent writer changed a key this transaction wrote; retry the transaction."""

class ReadConflictError(ConflictError):
    """A concurrent writer changed a key this transaction read; retry the transaction."""

class PhantomConflictError(ConflictError):
    """A concurrent writer inserted into a range this transaction scanned; retry the transaction."""

class CapacityExhaustedError(Error, OverflowError):
    """A hard design ceiling was reached."""

class CapacityOverflowError(Error, OverflowError):
    """A count or size outgrew the integer holding it, like the views holding one arena's outputs."""

class DeviceError(Error):
    """A device could not be selected or claimed, or the executor, database and arena of a call live apart."""

class InternalError(Error):
    """The engine failed in a way no other status names, which points at a defect."""

class ContendedError(Error, BufferError):
    """The call was refused rather than waited for: an executor, an arena or a transaction serving another call, or an
    arena exporting a buffer; retry it once that one finishes or the buffer is released."""

class CancelledError(Error):
    """A progress callback stopped the call, which unwound and published nothing."""

class ReadOnlyError(Error):
    """The call would change a database opened read-only, as `Database.view_rocksdb` opens one."""

# endregion: Failures

# region: Result Tapes

@final
class Values:
    """The values one batch read or cursor pull wrote into an `Arena`, viewing it until it rewinds, and a tape a write
    takes back."""

    lengths: tuple[int | None, ...]
    """The length of every value, derived from the offsets, with None where the key was absent."""

    def __len__(self) -> int: ...
    def __getitem__(self, task: int) -> memoryview | None: ...
    def __buffer__(self, flags: int) -> memoryview: ...
    def __arrow_c_array__(self, requested_schema: object | None = None) -> tuple[object, object]:
        """The schema and array PyCapsules of the batch as Arrow `binary`, or `large_binary` once its bytes outgrow
        32-bit offsets: the presence bits, offsets and bytes the read wrote, exported in place."""

    def __dlpack__(
        self,
        *,
        stream: object | None = None,
        max_version: tuple[int, int] | None = None,
        dl_device: tuple[int, int] | None = None,
        copy: bool | None = None,
    ) -> object:
        """A DLPack capsule over the memory the buffer protocol exports, pinning the arena until its consumer deletes
        it, so `numpy.from_dlpack` reads it in place; `BufferError` for an arena in the memory of an NVIDIA or AMD
        device, which holds the length too and which `__arrow_c_device_array__` hands out."""

    def __dlpack_device__(self) -> tuple[int, int]:
        """The DLPack device of the arena: (1, 0) for host pages, page-locked ones and Apple's shared memory, and
        (2, ordinal) or (10, ordinal) for the memory of an NVIDIA or AMD device."""

    def __arrow_c_device_array__(
        self, requested_schema: object | None = None, **kwargs: object
    ) -> tuple[object, object]:
        """The schema and device array PyCapsules of what `__arrow_c_array__` exports, tagged with the arena's
        device, the CPU for page-locked host pages too, and no sync event."""

    @property
    def __cuda_array_interface__(self) -> dict[str, Any]:
        """The CUDA Array Interface of outputs in NVIDIA device memory; AttributeError for any other."""

@final
class Keys:
    """The keys one batch scan or sample wrote into an `Arena`, viewing it until it rewinds."""

    counts: tuple[int, ...]
    scores: tuple[float, ...] | None

    def __len__(self) -> int: ...
    def __getitem__(self, task: int) -> tuple[UUID, ...]: ...
    def __buffer__(self, flags: int) -> memoryview: ...
    def __arrow_c_array__(self, requested_schema: object | None = None) -> tuple[object, object]:
        """The schema and array PyCapsules of every row as Arrow `fixed_size_binary`, exported in place."""

    def __dlpack__(
        self,
        *,
        stream: object | None = None,
        max_version: tuple[int, int] | None = None,
        dl_device: tuple[int, int] | None = None,
        copy: bool | None = None,
    ) -> object:
        """A DLPack capsule over the memory the buffer protocol exports, pinning the arena until its consumer deletes
        it, so `numpy.from_dlpack` reads it in place."""

    def __dlpack_device__(self) -> tuple[int, int]:
        """The DLPack device of the arena: (1, 0) for host pages, page-locked ones and Apple's shared memory, and
        (2, ordinal) or (10, ordinal) for the memory of an NVIDIA or AMD device."""

    def __arrow_c_device_array__(
        self, requested_schema: object | None = None, **kwargs: object
    ) -> tuple[object, object]:
        """The schema and device array PyCapsules of what `__arrow_c_array__` exports, tagged with the arena's
        device, the CPU for page-locked host pages too, and no sync event."""

    @property
    def __cuda_array_interface__(self) -> dict[str, Any]:
        """The CUDA Array Interface of outputs in NVIDIA device memory; AttributeError for any other."""

@final
class Page:
    """The keys one pull of a `Cursor` wrote into an `Arena`, viewing it until it rewinds; empty, so falsy, once the
    walk ends."""

    values: Values | None
    """The values of the keys, every one present, when the pull asked for them, and None otherwise."""

    def __len__(self) -> int: ...
    def __getitem__(self, key: int) -> UUID: ...
    def __iter__(self) -> Iterator[UUID]: ...
    def __buffer__(self, flags: int) -> memoryview:
        """The keys as an array of shape (keys, 16) bytes, pinning the arena until released."""

    def __arrow_c_array__(self, requested_schema: object | None = None) -> tuple[object, object]:
        """The schema and array PyCapsules of every row as Arrow `fixed_size_binary`, exported in place."""

    def __dlpack__(
        self,
        *,
        stream: object | None = None,
        max_version: tuple[int, int] | None = None,
        dl_device: tuple[int, int] | None = None,
        copy: bool | None = None,
    ) -> object:
        """A DLPack capsule over the memory the buffer protocol exports, pinning the arena until its consumer deletes
        it, so `numpy.from_dlpack` reads it in place."""

    def __dlpack_device__(self) -> tuple[int, int]:
        """The DLPack device of the arena: (1, 0) for host pages, page-locked ones and Apple's shared memory, and
        (2, ordinal) or (10, ordinal) for the memory of an NVIDIA or AMD device."""

    def __arrow_c_device_array__(
        self, requested_schema: object | None = None, **kwargs: object
    ) -> tuple[object, object]:
        """The schema and device array PyCapsules of what `__arrow_c_array__` exports, tagged with the arena's
        device, the CPU for page-locked host pages too, and no sync event."""

    @property
    def __cuda_array_interface__(self) -> dict[str, Any]:
        """The CUDA Array Interface of outputs in NVIDIA device memory; AttributeError for any other."""

@final
class Cursor:
    """A walk over the keys of one collection, which every pull resumes past the last key the one before it handed
    out, so a key written behind the walk never comes and one written ahead of it does. A page shorter than `wanted`
    exhausts the walk for good, whatever is written since."""

    def next(
        self, wanted: int, /, arena: Arena | None = None, *, values: bool = False, progress: Progress | None = None
    ) -> Page | list[tuple[Page, Columns]]:
        """The next page of up to `wanted` keys in `arena`, with their values when asked, pulled on the calling thread,
        or for a walk over documents its batches of up to `wanted` rows in all, each its keys and the columns the
        cursor gathers. Calls `ustore_blobs_cursor_next`."""

    def on(self, executor: Executor, /) -> On[Cursor]:
        """The cursor's pulls blocking on `executor`, since the cursor keeps no executor of its own."""

    def close(self) -> None:
        """Frees the walk with the holds it kept on its database and the transaction or snapshot it reads through."""

    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...

@final
class ChangesCursor:
    """A feed of the changes committed to one collection after a stamp, oldest first, which pins that stamp and
    resumes every pull past the last change the pull before it handed out."""

    def next(self, wanted: int, /, arena: Arena | None = None, *, values: bool = False) -> Changes:
        """The next up to `wanted` changes in `arena`, with the bytes every one holds when asked; an empty pull
        reached the newest commit."""

    def close(self) -> None:
        """Frees the feed, releasing the stamp it pinned and the hold it kept on its database."""

    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...

@final
class Columns:
    """The typed columns one gather wrote into an `Arena`, viewing it until it rewinds."""

    types: tuple[FieldType, ...]
    rows: int

    def __len__(self) -> int: ...
    def __getitem__(self, field: int) -> memoryview | tuple[str | bytes | None, ...]: ...
    def __arrow_c_array__(self, requested_schema: object | None = None) -> tuple[object, object]:
        """A struct array with one child per field, named by it, valid until the arena's next call."""

    def __arrow_c_device_array__(
        self, requested_schema: object | None = None, **kwargs: object
    ) -> tuple[object, object]:
        """The struct array of `__arrow_c_array__` as an Arrow device array on the arena's device."""

    def __arrow_c_stream__(self, requested_schema: object | None = None) -> object:
        """A stream of the one batch of rows `__arrow_c_array__` exports, so `pyarrow.table` reads it in place."""

    def validities(self, field: int, /) -> memoryview:
        """The bitmap of documents whose value was found and converted."""

    def conversions(self, field: int, /) -> memoryview:
        """The bitmap of values whose conversion changed their meaning."""

    def collisions(self, field: int, /) -> memoryview:
        """The bitmap of values of a type no conversion reaches."""

@final
class Neighborhoods:
    """The edges one batch read found around its vertices, viewing its `Arena` until it rewinds."""

    degrees: tuple[int | None, ...]

    def __len__(self) -> int: ...
    def __getitem__(self, vertex: int) -> tuple[tuple[UUID, UUID, UUID], ...] | None: ...
    def __buffer__(self, flags: int) -> memoryview: ...
    def __arrow_c_array__(self, requested_schema: object | None = None) -> tuple[object, object]:
        """The schema and array PyCapsules of every row as Arrow `fixed_size_binary`, exported in place."""

    def __dlpack__(
        self,
        *,
        stream: object | None = None,
        max_version: tuple[int, int] | None = None,
        dl_device: tuple[int, int] | None = None,
        copy: bool | None = None,
    ) -> object:
        """A DLPack capsule over the memory the buffer protocol exports, pinning the arena until its consumer deletes
        it, so `numpy.from_dlpack` reads it in place."""

    def __dlpack_device__(self) -> tuple[int, int]:
        """The DLPack device of the arena: (1, 0) for host pages, page-locked ones and Apple's shared memory, and
        (2, ordinal) or (10, ordinal) for the memory of an NVIDIA or AMD device."""

    def __arrow_c_device_array__(
        self, requested_schema: object | None = None, **kwargs: object
    ) -> tuple[object, object]:
        """The schema and device array PyCapsules of what `__arrow_c_array__` exports, tagged with the arena's
        device, the CPU for page-locked host pages too, and no sync event."""

    @property
    def __cuda_array_interface__(self) -> dict[str, Any]:
        """The CUDA Array Interface of outputs in NVIDIA device memory; AttributeError for any other."""

# endregion: Result Tapes

# region: Collections

@final
class Collection:
    """A collection a receiver addresses by name, resolved on every call; a missing name raises `NotFoundError`.

    The mapping views and `sample` copy what they read out of a one-off arena each. Through a deferred view,
    `blobs[key]`, `docs[key]`, `docs_json[key]`, `scan`, `sample_keys` and the reads of `graph` that take one call
    answer a `Deferred` of what they answer here.
    """

    name: str
    id: UUID
    modality: Modality
    blobs: BlobsView
    docs: DocsView
    docs_json: DocsJSONView
    graph: DiGraph
    table: Table

    def sample(self, wanted: int, /) -> dict[UUID, bytes | None]:
        """Up to `wanted` keys drawn at random onto copies of their values, through one-off arenas."""

    def sample_keys(self, wanted: int, /, arena: Arena | None = None) -> Keys:
        """Up to `wanted` keys drawn at random."""

    def scan(self, start: KeyLike, wanted: int, /, arena: Arena | None = None) -> Keys:
        """Up to `wanted` keys from `start` upwards."""

    def __arrow_c_stream__(self, requested_schema: object | None = None) -> object:
        """The whole collection as one Arrow stream through the receiver's view, keys as `arrow.uuid` and values as
        binary, so `pyarrow.table(db['posters'])` reads it in place."""

@final
class BlobsView:
    """The binary values of a collection: one key reads a copy as bytes, a batch a list of them, through one-off
    arenas."""

    @overload
    def __getitem__(self, key: KeyLike) -> bytes: ...
    @overload
    def __getitem__(self, key: KeysLike) -> list[bytes | None]: ...
    def __setitem__(self, key: KeyLike | KeysLike, value: Sequence[ValueLike] | ValueLike | TapeLike) -> None: ...
    def __delitem__(self, key: KeyLike | KeysLike) -> None: ...
    def __contains__(self, key: KeyLike) -> bool: ...

@final
class DocsView:
    """The JSON documents of a collection as Python objects, serialized and parsed in C."""

    @overload
    def __getitem__(self, key: KeyLike) -> JSONValue: ...
    @overload
    def __getitem__(self, key: KeysLike) -> list[JSONValue]: ...
    def __setitem__(self, key: KeyLike | KeysLike, document: JSONValue | Sequence[JSONValue]) -> None: ...
    def __delitem__(self, key: KeyLike | KeysLike) -> None: ...
    def __contains__(self, key: KeyLike) -> bool: ...

@final
class DocsJSONView:
    """The JSON documents of a collection as their text: one key reads a copy as bytes, a batch a list of them."""

    @overload
    def __getitem__(self, key: KeyLike) -> bytes: ...
    @overload
    def __getitem__(self, key: KeysLike) -> list[bytes | None]: ...
    def __setitem__(self, key: KeyLike | KeysLike, text: Sequence[DocumentLike] | DocumentLike) -> None: ...
    def __delitem__(self, key: KeyLike | KeysLike) -> None: ...
    def __contains__(self, key: KeyLike) -> bool: ...

# endregion: Collections

class PredicateCost(IntEnum):
    """Where a scan asks its predicate: before patterns and filters read values, or last, valued as
    `ustore_predicate_cost_t`."""

    CHEAP = 0
    EXPENSIVE = 1

@final
class Batch:
    """A `predicate=` answering a page of keys in one call, for handlers that pay per call, such as a lookup in an
    external database.

    `handler(keys, admissions)` reads a `(count, 16)` memoryview of key bytes and writes 1 into a `(count,)`
    memoryview of admissions for every key it keeps; both are valid only for the call. An expensive batch is asked
    about the keys patterns and filters kept, a cheap one before they read any value.
    """

    def __init__(
        self,
        handler: Callable[[memoryview, memoryview], object],
        /,
        *,
        cost: PredicateCost = PredicateCost.EXPENSIVE,
    ) -> None: ...
    @property
    def handler(self) -> Callable[[memoryview, memoryview], object]: ...
    @property
    def cost(self) -> PredicateCost: ...

# region: Classes

class CPUClass(IntEnum):
    """The CPU generation a database confines its waits, atomics and string kernels to, valued as
    `ustore_cpu_class_t`."""

    SERIAL = 1
    MONOVERSIONED = 2
    INTEL_HASWELL = 3
    INTEL_SIERRA = 4
    INTEL_SKYLAKE = 5
    INTEL_ICELAKE = 6
    AWS_G2 = 12
    APPLE_M2 = 13
    AWS_G5 = 15
    ALIBABA_C930 = 17
    IBM_POWER10 = 18

class NVMEClass(IntEnum):
    """The I/O engine an NVMe executor moves bytes between its files and memory through, valued as
    `ustore_nvme_class_t`."""

    POSIX = 1
    LINUX_AIO = 2
    LINUX_URING = 3
    LINUX_SPDK = 5

class GDS(IntEnum):
    """How an executor of `Executor.for_vram` moves bytes between the drives and its device, valued as
    `ustore_gds_t`."""

    AUTOMATIC = 0
    DIRECT = 1
    COMPATIBILITY = 2

class GPUVendor(IntEnum):
    """The vendor whose runtime drives a GPU, valued as `ustore_gpu_vendor_t`."""

    NVIDIA = 1
    AMD = 2
    APPLE = 3

class GPUClass(IntEnum):
    """The generation of a GPU, valued as `ustore_gpu_class_t`."""

    NVIDIA_AMPERE = 1
    NVIDIA_ADA = 2
    NVIDIA_HOPPER = 3
    NVIDIA_BLACKWELL = 4
    NVIDIA_BLACKWELLRTX = 5
    NVIDIA_RUBIN = 6
    AMD_CDNA3 = 7
    AMD_CDNA4 = 8
    AMD_CDNA5 = 9
    APPLE_METAL7 = 10
    APPLE_METAL9 = 11
    APPLE_METAL10 = 12

@final
class GPUDevice:
    """One GPU this process can drive, as `gpu_devices` lists it."""

    @property
    def vendor(self) -> GPUVendor | None:
        """The vendor whose runtime drives the device, or None where no runtime reports one."""

    @property
    def vendor_ordinal(self) -> int:
        """The device's ordinal in its vendor's runtime, as `nvidia-smi` or `rocm-smi` list it."""

    @property
    def gpu_class(self) -> GPUClass | None:
        """The class of the device, or None where this build compiled no class for it."""

    @property
    def compute_units(self) -> int:
        """Streaming multiprocessors or compute units."""

    @property
    def memory_bytes(self) -> int:
        """Device memory in bytes."""

    @property
    def name(self) -> str:
        """The vendor's own name for the device."""

gpu_devices: tuple[GPUDevice, ...]
"""Every GPU this process can drive, NVIDIA devices first, then AMD, then Apple, listed on every read; empty on a
machine without GPUs or their runtimes. Calls `ustore_gpu_devices`."""

def device_from_name(name: str, /) -> int:
    """The position in `gpu_devices` of the GPU its vendor's runtime calls `cuda:N`, `rocm:N` or `metal:N`.

    No GPU is opened. Any other spelling raises `InvalidArgumentError`, and a GPU this process cannot drive
    `DeviceError`. Calls `ustore_device_from_name`.
    """
    ...

# endregion: Classes

# region: Executors and Arenas

class Mood(IntEnum):
    """What an executor's threads do once it next goes idle, valued as `ustore_mood_t`."""

    PARKED = 0
    SPINNING = 1

@final
class Executor:
    """The threads that run calls, shared by any number of databases."""

    @classmethod
    def for_ram(
        cls,
        threads: int = 0,
        *,
        memory_domains: Sequence[int] | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        scratch_limit: int = 0,
    ) -> Executor:
        """Host threads for the RAM, RocksDB and LevelDB engines near `memory_domains`, every NUMA node for None, where
        zero threads take all but one in eight of the cores those nodes hold, each carving its calls' scratch from at most
        `scratch_limit` bytes, 16 GiB for zero, and confining its waits and atomics to the newest class under
        `cpu_class_ceiling`. Calls `ustore_executor_for_ram`."""

    @classmethod
    def for_nvme(
        cls,
        threads: int = 0,
        *,
        paths: Sequence[PathLikeOrStr] | None = None,
        memory_domains: Sequence[int] | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        nvme_class: NVMEClass | None = None,
        scratch_limit: int = 0,
        queue_depth: int = 0,
        request_buffer_bytes: int = 0,
        request_buffers_count: int = 0,
        stream_buffer_bytes: int = 0,
        stream_buffers_count: int = 0,
    ) -> Executor:
        """Threads each driving an I/O ring for the NVMe engine, telling every database `Database.open_nvme` opens on
        it how to move bytes, where every zero size keeps the engine's default. The threads and their staging live on
        the first of `memory_domains`, or with none named on the NUMA node the data directories `paths` share, and zero
        threads take the fewest hardware queues of their disks, capped by the cores, each carving its calls' scratch
        from at most `scratch_limit` bytes, 16 GiB for zero. No `nvme_class` tries io_uring, then Linux AIO, then
        blocking calls. Calls `ustore_executor_for_nvme`."""

    @classmethod
    def for_vram(
        cls,
        *,
        devices: Sequence[GPUDevice | str | int] | None = None,
        gpu_class_ceiling: GPUClass | None = None,
        scratch_limit: int = 0,
        gds: GDS = GDS.AUTOMATIC,
    ) -> Executor:
        """One stream the executor creates on each of `devices`, all of one vendor, and destroys with it, all fed by
        one host thread. A device is one `gpu_devices` lists, its position there, or its vendor's name for it, "cuda:0",
        "rocm:0" or "metal:0", where None takes every listed device of the first vendor with a known class.
        Every call computes on the first device, where its arenas in VRAM live, but a filtered scan, which deals its
        pages across every device, and `Database.open_nvme` takes it as its `compactions`. A device the process cannot
        drive is refused with `DeviceError`, another spelling with `InvalidArgumentError`, and devices of several
        vendors with `ConfigMismatchError`; zero `scratch_limit` lets each
        device's scratch grow as calls ask, and a `gpu_class_ceiling` some device loads nothing under raises
        `UnsupportedError`. Calls `ustore_executor_for_vram`."""

    @property
    def residency(self) -> Residency:
        """Where its calls compute, closed or not: `Residency.VRAM` when it drives GPUs, else `Residency.RAM`. Calls
        `ustore_executor_residency`."""

    def drain(self, mood: Mood = Mood.PARKED) -> None:
        """Waits until no call holds the executor, then parks its threads or keeps them spinning."""

    def close(self) -> None:
        """Waits for the call holding the executor, then releases its threads and devices at once; later verbs raise
        `UninitializedError`, and closing twice is safe, as is leaving a `with` block. Arenas made with it keep their
        results readable. Never close it from a callback of the call it holds: on any thread but the one serving that
        call, the close waits forever.

        Raises:
          ContendedError: The callback runs on the thread serving that call, so the executor stays open.
          DeviceError: A device could not finish its work; the executor is closed all the same, and the memory that
            device may still write stays allocated.
        """
    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...
    def __repr__(self) -> str: ...

class Residency(IntEnum):
    """The memory an arena keeps its outputs in, valued as `ustore_residency_t`."""

    RAM = 1
    VRAM = 2

@final
class Arena:
    """The memory every output whose length scales with a call lands in, rewound by the next call handed it.

    Every verb whose outputs scale with the call takes one by position or as `arena=`, or makes a fresh one its
    result owns when given none, and answers results viewing it. The next call naming it rewinds it: an earlier result
    read after that raises `ValueError`, and while a memoryview, DLPack capsule, Arrow array or CUDA Array Interface
    read of a result lives, that call and `close` raise `ContendedError`, also a `BufferError`. A call naming it while
    another still fills it raises `ContendedError` too, so each deferred call in flight needs one of its own.
    """

    @overload
    def __init__(self, executor: None = None, /, *, residency: Residency | None = None) -> None:
        """Makes an arena in host pages for calls on the calling thread, which `Residency.RAM` names too."""
    @overload
    def __init__(self, executor: Executor, /, *, residency: Residency) -> None:
        """Makes an arena in `residency` for calls on `executor`, holding it, so its threads are freed only once the
        arena and every result over it are gone. Python cannot read an arena in the memory of an NVIDIA or AMD device,
        so indexing its results and host Arrow arrays raise `DeviceError`, as does a verb that copies its answer out,
        and their buffers `BufferError`, while `__arrow_c_device_array__`, `__dlpack__` and `__cuda_array_interface__`
        hand out the device's memory, but only the first does for `Values`, whose length is there too. `Residency.RAM`
        lands a VRAM executor's outputs in page-locked host memory instead, and `Residency.VRAM` without a VRAM
        executor raises `DeviceError`."""

    @property
    def residency(self) -> Residency:
        """The memory the arena was made in."""
    def close(self) -> None:
        """Refuses every later call naming the arena, waits out the calls writing it, and frees its memory; closing
        twice is safe.

        Raises:
          ContendedError: A memoryview, DLPack capsule or Arrow array of a result is alive, so the arena stays open.
          Error: Its stream could not wait for a dropped export's consumer, for the reason raised, as
            `UninitializedError` once its executor closed; the arena stays open.
          DeviceError: The driver refused to free some memory; the arena is closed all the same.
        """
    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...

# endregion: Executors and Arenas

# region: Handles

@final
class Deferred[T]:
    """A call a deferred view submitted, which answers once it finishes, holding its arena until then."""

    def __class_getitem__(cls, item: Any, /) -> GenericAlias:
        """Names what `wait()` answers, as `Deferred[Values]`."""

    @property
    def status(self) -> Status:
        """The status of the call, `Status.DEFERRED` until it finishes, polled through `ustore_outcome_status`."""

    def wait(self) -> T:
        """Blocks the thread until the call finishes, answering or raising what the blocking verb would."""

    def __await__(self) -> Generator[Any, None, T]:
        """Polls `status`, re-polling once per turn of the running loop through `loop.call_soon` while it is
        deferred, parking no thread, then answers `wait()`."""
    def __repr__(self) -> str: ...

class Phase(IntEnum):
    """The kind of work a plan is doing, named through `ustore_phase_name`."""

    NONE = 0
    FLUSH = 1
    MERGE = 2
    RECLAIM = 3
    DONE = 4

@final
class CompactPlan:
    """A compaction in flight, which `compact(plan=...)` opens or continues on the database of the first such call;
    dropping it frees it and lets the database take another."""

    def __init__(self) -> None: ...
    @property
    def phase(self) -> Phase:
        """Where the last call naming the plan stopped, `Phase.DONE` once it ended."""

    @property
    def ordinal(self) -> int:
        """That phase's position among the ones the plan runs."""

    @property
    def completed(self) -> int:
        """Units of that phase done: collections, column families, passes or bytes."""

    @property
    def total(self) -> int:
        """Units of that phase in all."""

@final
class Capabilities:
    """What an engine supports, as `Database.capabilities` reports it; equal when the flags are."""

    @property
    def transactions(self) -> bool:
        """Whether the engine groups operations into transactions."""

    @property
    def snapshots(self) -> bool:
        """Whether the engine pins point-in-time states."""

    @property
    def saves_snapshots(self) -> bool:
        """Whether the engine writes a snapshot out as a database of its own."""

@final
class Changes:
    """The changes one pull of a ChangesCursor answers, oldest first."""

    @property
    def keys(self) -> Page:
        """The Page of the key of every change, oldest change first."""

    @property
    def values(self) -> Values | None:
        """The Values of the bytes every change holds when the pull asked for them, or None."""

    @property
    def stamps(self) -> tuple[int, ...]:
        """The stamp every change was committed at."""

    @property
    def kinds(self) -> tuple[ChangeKind, ...]:
        """What every change did."""

@final
class Measurement:
    """The bounds on what a key range holds, as `measure()` estimates them without walking it."""

    @property
    def min_cardinality(self) -> int:
        """The fewest entries the range may hold."""

    @property
    def max_cardinality(self) -> int:
        """The most entries the range may hold."""

    @property
    def min_value_bytes(self) -> int:
        """The fewest bytes the values in the range may take."""

    @property
    def max_value_bytes(self) -> int:
        """The most bytes the values in the range may take."""

    @property
    def min_space_usage(self) -> int:
        """The fewest bytes the range may take on disk."""

    @property
    def max_space_usage(self) -> int:
        """The most bytes the range may take on disk."""

@final
class Description:
    """What an open database reports about itself, as `describe()` answers it, every size the engine's estimate."""

    @property
    def capabilities(self) -> Capabilities:
        """What the engine supports."""

    @property
    def engine(self) -> Engine:
        """The engine serving the database."""

    @property
    def isolation(self) -> Isolation:
        """How transactions see each other: what the RAM engine was opened with, and `SNAPSHOT` elsewhere."""

    @property
    def cpu_class(self) -> CPUClass | None:
        """The class the engine's calls run as, picked at open under the `cpu_class_ceiling`; None for RocksDB and
        LevelDB."""

    @property
    def keys(self) -> int:
        """Keys across every collection."""

    @property
    def memory_bytes(self) -> int:
        """Bytes of memory the engine holds for the data, or zero where it keeps no estimate."""

    @property
    def disk_bytes(self) -> int:
        """Bytes the files of the database take on disk."""

    @property
    def unpinned_staging_bytes(self) -> int:
        """Bytes of the NVMe engine's io_uring arena the locked-memory cap refused to pin, so each request
        pins its own."""

    @property
    def requests_across_registered_slots(self) -> int:
        """Requests the NVMe engine sent unpinned while its arena was pinned, as each crossed a gibibyte of it."""

    @property
    def commit_conflicts_limit(self) -> int:
        """Conflicts a commit of the database's own absorbs before it fails, as its open named or derived them; zero
        off the RAM and NVMe engines."""

@type_check_only
class _Reads:
    """The read verbs every blocking receiver answers, and the views it derives."""

    def __getitem__(self, name: str) -> Collection:
        """The collection `name` addresses."""

    def read(
        self,
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        offset: int = 0,
        limit: int | None = None,
    ) -> Values:
        """Reads a batch of binary values in one call, which no sequence of single reads
        matches for throughput. Nothing is copied: the tape sits in the arena, and indexing
        the answer gives a memoryview over the stored bytes, or None for an absent key.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to read, as a sequence, a contiguous
            buffer of 16-byte keys, which is read in place, or one of 64-bit integers.
          arena (Arena, optional): Where the tape lands, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          offset (int, optional): Byte of every value the read starts at, where an offset
            past the end reads empty.
          limit (int, optional): Most bytes of every value to read from the offset, or None
            for the rest of it.
        Returns:
          Values: One entry per key, in the order they were asked for.
        Raises:
          ContendedError: The arena serves another call.
          Error: Whatever the engine reported.
        """
    def get(self, key: KeyLike, /, *, collection: CollectionLike) -> bytes | None:
        """Copies one value out of a one-off arena, which `read` with an arena of yours avoids."""

    def contains(self, key: KeyLike, /, *, collection: CollectionLike) -> bool:
        """Reads one presence into a one-off arena."""

    def cursor(
        self,
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        predicate: Predicate | None = None,
    ) -> Cursor:
        """A walk over the keys of one collection from `start`, reading nothing until its first pull, whose every pull
        runs on the calling thread unless `Cursor.on` names an executor. Calls `ustore_blobs_cursor_init`."""

    def docs_cursor(
        self,
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
        fields: Sequence[str] | None = None,
        outputs_types: FieldType | Sequence[FieldType] | None = None,
    ) -> Cursor:
        """A walk over documents, keeping those `filter` matches, whose every pull answers a list of `(Page, Columns)`
        batches gathering `fields`, the empty one being the whole document. Calls `ustore_docs_cursor_init`."""

    def pages_cursor(
        self,
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
        outputs_encoding: PageEncoding = PageEncoding.XML,
    ) -> Cursor:
        """A walk over pages, keeping those holding a node of the XPath `filter`, whose pulls render whole pages into
        `outputs_encoding` when asked. Calls `ustore_pages_cursor_init`."""

    def graph_vertices_cursor(
        self,
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        predicate: Predicate | None = None,
    ) -> Cursor:
        """A walk over the vertices of one graph collection. Calls `ustore_graph_vertices_cursor_init`."""

    def scan(
        self,
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        weights: Sequence[float] | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Lists up to `wanted` keys from `start` towards `end`. Values are not exported, so a
        read follows the scan, or a `cursor()` walks a collection with its values instead.

        Args:
          start (KeyLike | None): The first key the scan may return, or None for the first
            key in its direction.
          wanted (int): Most keys the scan returns.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          end (KeyLike, optional): The key the scan stops before, or None for no bound.
          direction (ScanDirection, optional): `ScanDirection.DESCENDING` walks down from
            `start`, largest key first.
          mode (ScanMode, optional): `ScanMode.UNORDERED` lets keys come out of order,
            removed or repeated, to speed up the read after the scan; no engine uses it yet.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of keys, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """
    def scan_batch(
        self,
        starts: KeysLike,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        ends: KeysLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        weights: Sequence[float] | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """One scan per start, reporting the scans finished to `progress`."""
    def sample(self, wanted: int, /, arena: Arena | None = None, *, collection: CollectionLike) -> Keys:
        """Draws keys uniformly at random from one collection, which is how a workload picks
        entries it has no list of.

        Args:
          wanted (int): Most keys to draw.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          Keys: One run of keys, in no particular order.
        """
    def sample_batch(
        self, count: int, wanted: int, /, arena: Arena | None = None, *, collection: CollectionLike
    ) -> Keys:
        """`count` samples of up to `wanted` keys each, all drawn from the one collection named."""
    def measure(
        self,
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Estimates what a key range holds without walking it, so the answers are bounds
        rather than counts.

        Args:
          start (KeyLike | None): First key of the range, or None for the first key in the
            direction.
          end (KeyLike | None): The key the range stops before, or None for no bound.
          arena (Arena, optional): Where the bounds land before they are copied out, rewound by this
            call.
          collection (UUID | str): The collection, by identifier or by name.
          direction (ScanDirection, optional): `ScanDirection.DESCENDING` ranges down from
            `start`.
        Returns:
          Measurement: The lower and upper bounds on the entries, the bytes of their values,
          and the space they take on disk.
        """
    def docs_read(
        self,
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        field: str | None = None,
        outputs_type: FieldType = FieldType.JSON,
    ) -> Values:
        """Reads whole documents, or one field of each, as JSON text or as printed strings. Whole
        documents read as JSON pass straight through from the engine, so nothing is parsed.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to read.
          arena (Arena, optional): Where the tape lands, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          field (str, optional): A top-level key or a JSON Pointer to read inside every
            document; None reads whole documents.
          outputs_type (FieldType, optional): `FieldType.JSON` for JSON text, or
            `FieldType.STRING` to print scalars as text.
        Returns:
          Values: One entry per key, None where the document or the field is absent.
        """
    def docs_gist(
        self, keys: KeysLike, /, arena: Arena | None = None, *, collection: CollectionLike
    ) -> tuple[str, ...]:
        """Lists every distinct path to a leaf across the requested documents, in the order they
        were first met, which is how a table learns the columns its documents hold.

        Args:
          keys (Sequence[KeyLike] | buffer): The documents to inspect.
          arena (Arena, optional): Where the paths land before they are copied out, rewound by this
            call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          tuple[str, ...]: One JSON Pointer per leaf, such as '/user/name'.
        """
    def docs_gather(
        self,
        keys: KeysLike,
        fields: Sequence[str],
        outputs_types: FieldType | Sequence[FieldType],
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Columns:
        """Reads every field of every document into typed columns, converting each value on a
        best-effort basis and recording what was found, converted, or could not be.

        Args:
          keys (Sequence[KeyLike] | buffer): The documents, the rows of every column.
          fields (Sequence[str]): Top-level keys or JSON Pointers, the columns of the result.
          outputs_types (FieldType | Sequence[FieldType]): One type per field, or one for
            every field: a fixed-width scalar from `FieldType.BOOL` to `FieldType.U8`,
            `FieldType.UUID`, `FieldType.STRING` or `FieldType.BINARY`. A `FieldType.F16`
            column exports as a half-precision view NumPy reads as float16, and a
            `FieldType.UUID` column as sixteen bytes per document.
          arena (Arena, optional): Where the columns land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          Columns: One column per field, each holding one entry per document.
        """
    def docs_scan(
        self,
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Lists up to `wanted` document keys from `start` towards `end`, as `scan` lists the
        keys of blobs. Documents are not exported, so a `docs_read` follows the scan.

        Args:
          start (KeyLike | None): The first key the scan may return, or None for the first
            key in its direction.
          wanted (int): Most keys the scan returns.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The docs collection, by identifier or by name.
          end (KeyLike, optional): The key the scan stops before, or None for no bound.
          direction (ScanDirection, optional): Which way the scan walks, as `scan` takes it.
          mode (ScanMode, optional): In what order the keys come, as `scan` takes it.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of keys, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """
    def docs_sample(self, wanted: int, /, arena: Arena | None = None, *, collection: CollectionLike) -> Keys:
        """Up to `wanted` document keys drawn at random, which a `docs_read` or a `docs_gather` follows."""
    def docs_measure(
        self,
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Bounds on what a range of document keys holds, as `measure` reads them for blobs."""
    def strings_read(
        self, strings: TextsLike, /, arena: Arena | None = None, *, collection: CollectionLike
    ) -> tuple[UUID | None, ...]:
        """the key of every string, or None for a string the strings collection does not hold."""
    def strings_scan(
        self,
        prefix: str | bytes | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        start: str | bytes | None = None,
        end: str | bytes | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> tuple[str, ...]:
        """up to `wanted` strings starting with `prefix`, in the order of their bytes."""
    def strings_sample(
        self, wanted: int, /, arena: Arena | None = None, *, collection: CollectionLike
    ) -> tuple[str, ...]:
        """up to `wanted` strings drawn at random."""
    def strings_measure(
        self,
        start: str | bytes | None,
        end: str | bytes | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """bounds on what a range of strings holds."""
    def pages_read(
        self,
        keys: KeyLike | KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        elements: KeyLike | KeysLike | None = None,
        outputs_encoding: PageEncoding = PageEncoding.XML,
    ) -> Values:
        """Renders whole pages, or the subtrees of `elements`, one per task, None where a page or an element is
        absent."""
    def pages_scan(
        self,
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Up to `wanted` page keys from `start`, keeping those holding a node of the XPath `filter`."""
    def pages_sample(self, wanted: int, /, arena: Arena | None = None, *, collection: CollectionLike) -> Keys:
        """Up to `wanted` page keys drawn at random, which a `pages_read` follows."""
    def pages_measure(
        self,
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Bounds on what a range of page keys holds, as `measure` reads them for blobs."""
    def graph_read_edges(
        self, vertices: KeysLike, /, arena: Arena | None = None, *, role: Role = Role.ANY, collection: CollectionLike
    ) -> Neighborhoods:
        """Reads every edge a batch of vertices takes part in. The edges of one vertex come sorted
        by neighbour; with both roles the outgoing ones precede the incoming ones.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices whose edges are read.
          arena (Arena, optional): Where the degrees and the edges land, rewound by this call.
          role (Role, optional): `Role.SOURCE` for the edges a vertex leaves by, `Role.TARGET`
            for those it is entered by, or `Role.ANY` for both, which is how an undirected
            graph asks.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          Neighborhoods: One run of (source, target, edge) triples per vertex, None where it is
          absent.
        """
    def graph_degrees(
        self, vertices: KeysLike, /, arena: Arena | None = None, *, role: Role = Role.ANY, collection: CollectionLike
    ) -> tuple[int | None, ...]:
        """Counts the edges of a batch of vertices without exporting them.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices whose edges are counted.
          arena (Arena, optional): Where the degrees land before they are copied out, rewound by this
            call.
          role (Role, optional): The role of every vertex, as `graph_read_edges` takes it.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          tuple[int | None, ...]: The degree of every vertex, None where it is absent.
        """
    def graph_contains(self, vertex: KeyLike, /, *, collection: CollectionLike) -> bool:
        """Whether the vertex is present, read as its degree through a one-off arena."""
    def graph_scan_vertices(
        self,
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Lists up to `wanted` vertices from `start` towards `end`, those without edges included.
        Edges are not exported, so a `graph_read_edges` follows the scan.

        Args:
          start (KeyLike | None): The first vertex the scan may return, or None for the first
            vertex in its direction.
          wanted (int): Most vertices the scan returns.
          arena (Arena, optional): Where the vertices land, rewound by this call.
          collection (UUID | str): The graph collection, by identifier or by name.
          end (KeyLike, optional): The vertex the scan stops before, or None for no bound.
          direction (ScanDirection, optional): Which way the scan walks, as `scan` takes it.
          mode (ScanMode, optional): In what order the vertices come, as `scan` takes it.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of vertices, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """
    def graph_sample_vertices(self, wanted: int, /, arena: Arena | None = None, *, collection: CollectionLike) -> Keys:
        """Up to `wanted` vertices drawn at random, those without edges included."""
    def graph_measure_vertices(
        self,
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Bounds on what a range of vertices holds, as `measure` reads them for blobs."""

@type_check_only
class _Receivers:
    """The views a database, a transaction, a snapshot or a view derives."""

    def on(self, executor: Executor, /) -> On[Self]:
        """A view whose calls block on `executor`, each returning with its final status stored and every
        output readable."""

    def deferred(self, executor: Executor, /) -> DeferredOn[Self]:
        """A view whose calls `executor` runs while each verb answers a `Deferred` at once."""

@type_check_only
class _Writes(_Reads):
    """The write verbs every blocking receiver but a snapshot answers."""

    def write(
        self,
        keys: KeysLike,
        values: Sequence[ValueLike] | ValueLike | TapeLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Upserts a batch of binary values in one call. Every value is viewed for the
        length of the call rather than copied, so a memory-mapped buffer reaches the engine
        untouched.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to write.
          values (Sequence[bytes-like] | bytes-like | tape): One value per key, a tape of
            them, or a single bytes-like object broadcast to every key. A tape is an Arrow
            `binary`, `large_binary`, `string` or `large_string` array, such as `Values`, or
            a `(data, offsets)` tuple of buffers with unsigned 32-bit or 64-bit offsets, and
            passes without a copy. None is refused, since `remove` removes keys.
          collection (UUID | str): The collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: A value is None or exports no buffer.
          Error: Whatever the engine reported.
        """
    def set(
        self,
        key: KeyLike,
        value: ValueLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Upserts one binary value.

        Args:
          key (KeyLike): The key to write.
          value (bytes-like): The bytes to store, viewed rather than copied.
          collection (UUID | str): The collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: The value is None or exports no buffer.
        """
    def remove(
        self,
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes keys with their values, or every key of a range up to its key in `ends`."""
    def docs_write(
        self,
        keys: KeysLike | None,
        documents: Sequence[DocumentLike] | DocumentLike | TapeLike,
        /,
        *,
        collection: CollectionLike,
        field: str | None = None,
        modification: Modification = Modification.UPSERT,
        type: FieldType = FieldType.JSON,
        id_field: str | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Writes a batch of JSON documents, or one field inside each of them. Every document is
        viewed for the length of the call rather than copied.

        Args:
          keys (Sequence[KeyLike] | buffer | None): The keys to write; None reads every key from
            `id_field` of its document.
          documents (Sequence[str | bytes-like | object] | str | bytes-like | dict | tape): One
            document per key, a tape of them, or one document broadcast to every key. Text,
            bytes and a tape, as `write` takes one, are JSON already, while a dict, a list or a
            number inside a sequence is serialized. None is refused: `remove` removes whole
            documents, and a merge with a JSON null removes a field. Under a fixed-width `type`,
            a contiguous buffer of one scalar per key is a column, which reaches the store
            without being printed as JSON and parsed back.
          collection (UUID | str): The collection, by identifier or by name.
          field (str, optional): A top-level key or a JSON Pointer such as '/user/name' to
            write inside every document; None writes whole documents.
          modification (Modification, optional): An upsert, update or insert, an RFC 6902
            `Modification.PATCH` or an RFC 7386 `Modification.MERGE`.
          type (FieldType, optional): How every document is spelled: `FieldType.JSON`,
            `FieldType.STRING` for a plain string, `FieldType.NULL`, or the raw bytes of
            `FieldType.BOOL`, `FieldType.F64`, `FieldType.F32`, `FieldType.I64` through
            `FieldType.U8`.
          id_field (str, optional): The field holding every key when `keys` is None.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: A document is None.
          MalformedError: A document does not parse, or its `id_field` holds no integer.
          NotFoundError: A field is written inside a document that does not exist.
          AlreadyExistsError: An insert names a document that already exists.
        """
    def docs_remove(
        self,
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes whole documents, or every document of a range up to its key in `ends`."""
    def strings_write(
        self,
        strings: TextsLike,
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Upserts strings and the keys they map onto, one key per string."""
    def strings_remove(
        self, strings: TextsLike, /, *, collection: CollectionLike, durability: Durability = Durability.BUFFERED
    ) -> None:
        """Removes strings with their keys."""
    def pages_import(
        self,
        keys: KeyLike | KeysLike,
        markup: TextsLike,
        /,
        *,
        collection: CollectionLike,
        encoding: PageEncoding = PageEncoding.XML,
        durability: Durability = Durability.BUFFERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
    ) -> None:
        """Replaces whole pages with parsed markup, minting a key for every element."""
    def import_arrow(
        self, source: ArrowSource, /, *, collection: CollectionLike, durability: Durability | None = None
    ) -> int:
        """Writes every batch of an Arrow stream through the writes of the collection's modality, answering the rows
        written."""
    def pages_insert(
        self,
        keys: KeyLike | KeysLike,
        fragments: TextsLike,
        /,
        *,
        collection: CollectionLike,
        elements: KeyLike | KeysLike | None = None,
        parents: KeyLike | KeysLike | None = None,
        anchors: KeyLike | KeysLike | None = None,
        encoding: PageEncoding = PageEncoding.XML,
        durability: Durability = Durability.BUFFERED,
    ) -> tuple[UUID, ...]:
        """Parses fragments into elements under `parents` after `anchors`, the root and the front where None, answering
        the key every element ended up with, given in `elements` or minted."""
    def pages_remove(
        self,
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike | None = None,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes elements with their subtrees, where the page key or no elements removes the whole page, and every
        page of a range up to its key in `ends`."""
    def pages_move(
        self,
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        parents: KeyLike | KeysLike | None = None,
        anchors: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Moves elements with their subtrees under `parents` after `anchors`, keeping their keys."""
    def pages_splice(
        self,
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        starts: LengthsLike,
        lengths: LengthsLike,
        texts: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Replaces `lengths` bytes of the text of every element from `starts` on with `texts`."""
    def pages_set_attributes(
        self,
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        fields: TextsLike,
        values: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Sets one attribute of an element per task, adding the ones it lacks."""
    def pages_remove_attributes(
        self,
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        fields: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes one attribute of an element per task."""
    def graph_write_edges(
        self,
        sources: KeysLike,
        targets: KeysLike,
        /,
        *,
        edges: KeysLike | None = None,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Inserts a batch of edges, creating the vertices they connect. An edge already present
        is kept, so writing the same batch twice changes nothing.

        Args:
          sources (Sequence[KeyLike] | buffer): The vertex every edge leaves.
          targets (Sequence[KeyLike] | buffer): The vertex every edge enters.
          edges (Sequence[KeyLike] | buffer, optional): The identifier of every edge, which tells
            apart several edges between one pair; None gives every edge `edge_id_default`.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """
    def graph_remove_edges(
        self,
        sources: KeysLike,
        targets: KeysLike,
        /,
        *,
        edges: KeysLike | None = None,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes a batch of edges and keeps the vertices they connected, even once isolated.

        Args:
          sources (Sequence[KeyLike] | buffer): The vertex every edge leaves.
          targets (Sequence[KeyLike] | buffer): The vertex every edge enters.
          edges (Sequence[KeyLike] | buffer, optional): The identifier of every edge; None removes
            the edges that were given `edge_id_default`.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """
    def graph_write_vertices(
        self, vertices: KeysLike, /, *, collection: CollectionLike, durability: Durability = Durability.BUFFERED
    ) -> None:
        """Inserts a batch of vertices without edges, keeping those already present.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices to insert.
          collection (UUID | str): The graph collection, by identifier or name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """
    def graph_remove_vertices(
        self,
        vertices: KeysLike,
        /,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
        ends: KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes a batch of vertices together with every edge they take part in. With `ends`,
        every vertex starts a range removed up to its end, as `remove` takes them.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices to remove, or the first vertex of
            every range.
          ends (Sequence[KeyLike] | buffer, optional): The vertex every range stops before, one
            per vertex.
          role (Role, optional): The role every vertex plays, which only a joining graph between
            two collections needs; `Role.ANY` otherwise.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

@final
class Database(_Writes, _Receivers):
    """An embedded database, opened through one class method per engine."""

    capabilities: Capabilities

    def ingest_arrow(
        self,
        source: ArrowSource,
        /,
        *,
        collection: CollectionLike,
        order: IngestOrder = IngestOrder.SORTED,
        durability: Durability | None = None,
    ) -> int:
        """Lands every batch of an Arrow stream as one commit of its own at the head, answering the rows landed.
        Raises `WriteConflictError` with nothing landed while a staged transaction of the RAM or NVMe engine holds a
        key of the stream, which a later call is given again."""

    @classmethod
    def init_ram(
        cls,
        *,
        isolation: Isolation = Isolation.STRICT_SERIALIZABLE,
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        commit_conflicts_limit: int = 0,
    ) -> Database:
        """An empty in-memory database, which persists nowhere, made on the calling thread, with the options of
        `open_ram`. Calls `ustore_database_init_ram`."""

    @classmethod
    def open_ram(
        cls,
        directory: PathLikeOrStr,
        *,
        isolation: Isolation = Isolation.STRICT_SERIALIZABLE,
        executor: Executor | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        commit_conflicts_limit: int = 0,
    ) -> Database:
        """An in-memory database, persisted in `directory` as one image, opened blocking on `executor`, confined to
        the newest class the CPU runs at or under `cpu_class_ceiling` and holding at most `memory_limit` bytes of keys
        and values, past which a write raises `CapacityExhaustedError`; zero takes 16 GiB. A commit of its own absorbs
        `commit_conflicts_limit` conflicts before it raises `WriteConflictError`, 12 per logical core for zero."""

    @classmethod
    def open_rocksdb(
        cls,
        directory: PathLikeOrStr,
        *,
        data_directories: Sequence[DataDirectory] = (),
        executor: Executor | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        background_threads: int = 0,
    ) -> Database:
        """A database on RocksDB, whose table files may spread over data directories, opened blocking on `executor`,
        caching and buffering in `memory_limit` bytes, 1 GiB for zero, and flushing and compacting on a pool of its own
        of `background_threads`, 2 for zero."""

    @classmethod
    def view_rocksdb(
        cls,
        directory: PathLikeOrStr,
        *,
        data_directories: Sequence[DataDirectory] = (),
        executor: Executor | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        background_threads: int = 0,
    ) -> Database:
        """A read-only database on RocksDB, refusing every change with `ReadOnlyError` while snapshots and their saves
        still serve, opened blocking on `executor` with the budgets `open_rocksdb` takes."""

    @classmethod
    def open_leveldb(
        cls,
        directory: PathLikeOrStr,
        *,
        executor: Executor | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        background_threads: int = 0,
    ) -> Database:
        """A database on LevelDB, opened blocking on `executor`, caching and buffering in `memory_limit` bytes, 1 GiB
        for zero, and compacting on one thread, so more `background_threads` raise `UnsupportedError`."""

    @classmethod
    def open_nvme(
        cls,
        manifest: PathLikeOrStr,
        *,
        executor: Executor | None = None,
        data_directories: Sequence[DataDirectory] = (),
        compactions: Executor | None = None,
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        transaction_max_bytes: int = 0,
        transaction_max_deltas: int = 0,
        collection_concurrency_limit: int = 0,
        collection_cache_limit: int = 0,
        collection_memory_runs_max_bytes: int = 0,
        collection_memory_runs_max_deltas: int = 0,
        collection_level_enlarge_factor: int = 0,
        collection_value_size: int = 0,
        collection_value_max_size: int = 0,
        commit_conflicts_limit: int = 0,
    ) -> Database:
        """A database on the NVMe engine, named by its `manifest`, `<database>.ustore.json` in an existing directory or
        the raw address of its first slot, where every zero size keeps the engine's default, opened blocking on
        `executor`, which tells it how to move bytes when `Executor.for_nvme` made it, merging on the device of
        `compactions` when `Executor.for_vram` made it, and confined to the newest class the CPU runs at or under
        `cpu_class_ceiling`."""

    @classmethod
    def view_nvme(
        cls,
        manifest: PathLikeOrStr,
        *,
        executor: Executor | None = None,
        data_directories: Sequence[DataDirectory] = (),
        cpu_class_ceiling: CPUClass | None = None,
        memory_limit: int = 0,
        collection_concurrency_limit: int = 0,
        collection_cache_limit: int = 0,
    ) -> Database:
        """A read-only database on the NVMe engine, named by the `manifest` of an existing database, which writes
        nothing to its data directories and refuses every change with `ReadOnlyError`, opened blocking on
        `executor`."""
    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...
    def close(self) -> None:
        """Closes the database: later calls on it, and on transactions, snapshots, cursors
        and plans made from it, raise `UninitializedError`, while deferred calls already
        running finish; then its memory, files and any RocksDB or LevelDB lock are released at
        once, so the directory can be reopened right away. It never flushes: commits made with
        `Durability.BUFFERED` and not yet flushed are not on disk, so call `flush` first.

        Raises:
          InputOutputError: A file or a lock failed as it closed; the database is closed all the same, and everything
            flushed is on disk.
          DeviceError: The GPU of its compactions could not finish its work; the database is closed all the same.
        """

    def clear(self, mode: DropMode, /) -> None:
        """Empties every collection at once: its pairs, every collection with its name, or its values."""

    def compact(self, *, progress: Progress | None = None, plan: CompactPlan | None = None) -> None:
        """Reclaims the space overwritten and removed data takes in phases, one unit at a time, reporting bytes where
        the engine measures them and units elsewhere; with a `plan`, a stop leaves it live to continue."""

    def flush(self) -> None:
        """Makes every commit that returned before the call durable, as if each had asked for `Durability.FLUSHED`."""

    def describe(self) -> Description:
        """The engine, its capabilities and isolation, and the keys, memory and disk it holds."""

    def collection_create(self, name: str, /, *, modality: Modality) -> UUID:
        """Creates an empty collection holding `modality` and records the name for it, which may not start with `_`."""

    def collection_find(self, name: str, /, arena: Arena | None = None) -> UUID:
        """The collection ID the name addresses."""

    def collection_contains(self, name: str, /) -> bool:
        """Whether a collection holds the name, read into a one-off arena."""

    def collection_list(self, arena: Arena | None = None) -> tuple[UUID, ...]:
        """The IDs of every collection, never a system one."""

    def collection_names(
        self, arena: Arena | None = None, *, after: str | None = None, limit: int = 1024
    ) -> tuple[str, ...]:
        """One page of the names recorded for collections, in the order of their text."""

    def collection_drop(self, collection: UUID | str, /, mode: DropMode = DropMode.COLLECTION) -> None:
        """Removes a collection, or empties its pairs or its values."""

    def snapshot(self) -> Snapshot:
        """Pins a point-in-time state of the whole database, which the snapshot's read verbs see."""

    def changes_cursor(self, since: int = 0, /, *, collection: CollectionLike) -> ChangesCursor:
        """A feed of the changes committed to `collection` after the commit stamp `since`, oldest first."""

    def transaction(self, watch: Watch = Watch.KEYS) -> Transaction:
        """Begins a transaction over this database, recording the keys its verbs touch unless `Watch.NONE`."""

@final
class Snapshot(_Reads, _Receivers):
    """A point-in-time state of the whole database, whose read verbs see what it pinned."""

    database: Database
    read_stamp: int
    """The stamp the snapshot reads at: it sees every commit whose commit stamp is at or below it, and none above."""

    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...
    def save(self, path: PathLikeOrStr, /, *, progress: Progress | None = None) -> None:
        """Writes the snapshot out as a new database of the same engine, holding exactly the collections it records,
        reporting the bytes of keys and values saved; a cancelled save removes what it wrote."""

    def collection_find(self, name: str, /, arena: Arena | None = None) -> UUID:
        """The collection ID the name addresses at this snapshot."""

    def collection_list(self, arena: Arena | None = None) -> tuple[UUID, ...]:
        """The IDs of every collection at this snapshot, never a system one."""

    def close(self) -> None:
        """Closes the snapshot: later calls on it, and on cursors made from it, raise
        `UninitializedError`; freed, unpinning the versions only it kept, once the last
        reference goes. When its database closed before it and waited for this snapshot alone,
        it raises what `Database.close` does."""

@final
class Transaction(_Writes, _Receivers):
    """An optimistic transaction grouping operations across collections and modalities, one call at a time."""

    database: Database

    def __enter__(self) -> Self: ...
    def __exit__(
        self, kind: type[BaseException] | None, value: BaseException | None, traceback: TracebackType | None, /
    ) -> None: ...
    def watched(self) -> On[Transaction]:
        """A view whose calls record the keys they touch for conflicts."""

    def unwatched(self) -> On[Transaction]:
        """A view whose calls record nothing, so they never fail the commit."""

    def commit(self, durability: Durability = Durability.BUFFERED) -> int:
        """Applies every staged change, or none of them, answering the commit stamp: the commit's position in commit
        order, which every snapshot whose read stamp is at or above it sees."""

    def stage(self) -> int:
        """Runs the first phase of a two-phase commit, answering the read stamp: the stamp the transaction reads at
        and its commit validates against, no greater than the commit stamp that follows. On NVMe it raises
        `CapacityExhaustedError` once other staged transactions hold every record of a collection it wrote."""

    def rollback(self) -> None:
        """Withdraws a stage, keeping the reads and writes, so the transaction can stage or commit again."""

    def reset(self) -> None:
        """Drops every read and write and starts a new generation on the same handle."""

    def close(self) -> None:
        """Closes the transaction without committing: later calls on it, and on cursors made
        from it, raise `UninitializedError`; freed, dropping whatever is still staged, once
        the last reference goes. When its database closed before it and waited for this
        transaction alone, it raises what `Database.close` does."""

@final
class On[TargetT]:
    """What a database, transaction, snapshot or cursor addresses, with the executor its calls block on."""

    @property
    def database(self: On[Database] | On[Transaction] | On[Snapshot]) -> Database:
        """The database the view's calls run against; a view of a cursor raises TypeError."""

    executor: Executor | None
    """The executor the view's calls run on, where an arena for them belongs, or None for the calling thread."""

    def on(self, executor: Executor, /) -> On[TargetT]:
        """A view of the same target whose calls block on `executor`."""

    def deferred(self, executor: Executor, /) -> DeferredOn[TargetT]:
        """A view of the same target whose calls `executor` runs while each verb answers a `Deferred` at once."""

    def watched(self: On[Transaction]) -> On[Transaction]:
        """A view of the same transaction whose calls record the keys they touch for conflicts."""

    def unwatched(self: On[Transaction]) -> On[Transaction]:
        """A view of the same transaction whose calls record nothing."""

    def next(
        self: On[Cursor],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        values: bool = False,
        progress: Progress | None = None,
    ) -> Page | list[tuple[Page, Columns]]:
        """What `Cursor.next` answers, pulled on the executor; a view of anything but a cursor raises TypeError."""

    def __getitem__(self: On[Database] | On[Transaction] | On[Snapshot], name: str) -> Collection:
        """The collection `name` addresses."""

    def read(
        self: On[Database] | On[Transaction] | On[Snapshot],
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        offset: int = 0,
        limit: int | None = None,
    ) -> Values:
        """Reads a batch of binary values in one call, which no sequence of single reads
        matches for throughput. Nothing is copied: the tape sits in the arena, and indexing
        the answer gives a memoryview over the stored bytes, or None for an absent key.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to read, as a sequence, a contiguous
            buffer of 16-byte keys, which is read in place, or one of 64-bit integers.
          arena (Arena, optional): Where the tape lands, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          offset (int, optional): Byte of every value the read starts at, where an offset
            past the end reads empty.
          limit (int, optional): Most bytes of every value to read from the offset, or None
            for the rest of it.
        Returns:
          Values: One entry per key, in the order they were asked for.
        Raises:
          ContendedError: The arena serves another call.
          Error: Whatever the engine reported.
        """
    def get(
        self: On[Database] | On[Transaction] | On[Snapshot], key: KeyLike, /, *, collection: CollectionLike
    ) -> bytes | None:
        """Copies one value out of a one-off arena, which `read` with an arena of yours avoids."""

    def contains(
        self: On[Database] | On[Transaction] | On[Snapshot], key: KeyLike, /, *, collection: CollectionLike
    ) -> bool:
        """Reads one presence into a one-off arena."""

    def cursor(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        predicate: Predicate | None = None,
    ) -> On[Cursor]:
        """A walk over the keys of one collection from `start`, reading nothing until its first pull, whose every pull
        runs on the calling thread unless `Cursor.on` names an executor. Calls `ustore_blobs_cursor_init`."""

    def docs_cursor(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
        fields: Sequence[str] | None = None,
        outputs_types: FieldType | Sequence[FieldType] | None = None,
    ) -> On[Cursor]:
        """A walk over documents, keeping those `filter` matches, whose every pull answers a list of `(Page, Columns)`
        batches gathering `fields`, the empty one being the whole document. Calls `ustore_docs_cursor_init`."""

    def pages_cursor(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
        outputs_encoding: PageEncoding = PageEncoding.XML,
    ) -> On[Cursor]:
        """A walk over pages, keeping those holding a node of the XPath `filter`, whose pulls render whole pages into
        `outputs_encoding` when asked. Calls `ustore_pages_cursor_init`."""

    def graph_vertices_cursor(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None = None,
        /,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        predicate: Predicate | None = None,
    ) -> On[Cursor]:
        """A walk over the vertices of one graph collection. Calls `ustore_graph_vertices_cursor_init`."""

    def scan(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        weights: Sequence[float] | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Lists up to `wanted` keys from `start` towards `end`. Values are not exported, so a
        read follows the scan, or a `cursor()` walks a collection with its values instead.

        Args:
          start (KeyLike | None): The first key the scan may return, or None for the first
            key in its direction.
          wanted (int): Most keys the scan returns.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          end (KeyLike, optional): The key the scan stops before, or None for no bound.
          direction (ScanDirection, optional): `ScanDirection.DESCENDING` walks down from
            `start`, largest key first.
          mode (ScanMode, optional): `ScanMode.UNORDERED` lets keys come out of order,
            removed or repeated, to speed up the read after the scan; no engine uses it yet.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of keys, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """
    def scan_batch(
        self: On[Database] | On[Transaction] | On[Snapshot],
        starts: KeysLike,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        ends: KeysLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        weights: Sequence[float] | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """One scan per start, reporting the scans finished to `progress`."""
    def sample(
        self: On[Database] | On[Transaction] | On[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Keys:
        """Draws keys uniformly at random from one collection, which is how a workload picks
        entries it has no list of.

        Args:
          wanted (int): Most keys to draw.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          Keys: One run of keys, in no particular order.
        """
    def sample_batch(
        self: On[Database] | On[Transaction] | On[Snapshot],
        count: int,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Keys:
        """`count` samples of up to `wanted` keys each, all drawn from the one collection named."""
    def measure(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Estimates what a key range holds without walking it, so the answers are bounds
        rather than counts.

        Args:
          start (KeyLike | None): First key of the range, or None for the first key in the
            direction.
          end (KeyLike | None): The key the range stops before, or None for no bound.
          arena (Arena, optional): Where the bounds land before they are copied out, rewound by this
            call.
          collection (UUID | str): The collection, by identifier or by name.
          direction (ScanDirection, optional): `ScanDirection.DESCENDING` ranges down from
            `start`.
        Returns:
          Measurement: The lower and upper bounds on the entries, the bytes of their values,
          and the space they take on disk.
        """
    def docs_read(
        self: On[Database] | On[Transaction] | On[Snapshot],
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        field: str | None = None,
        outputs_type: FieldType = FieldType.JSON,
    ) -> Values:
        """Reads whole documents, or one field of each, as JSON text or as printed strings. Whole
        documents read as JSON pass straight through from the engine, so nothing is parsed.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to read.
          arena (Arena, optional): Where the tape lands, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          field (str, optional): A top-level key or a JSON Pointer to read inside every
            document; None reads whole documents.
          outputs_type (FieldType, optional): `FieldType.JSON` for JSON text, or
            `FieldType.STRING` to print scalars as text.
        Returns:
          Values: One entry per key, None where the document or the field is absent.
        """
    def docs_gist(
        self: On[Database] | On[Transaction] | On[Snapshot],
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> tuple[str, ...]:
        """Lists every distinct path to a leaf across the requested documents, in the order they
        were first met, which is how a table learns the columns its documents hold.

        Args:
          keys (Sequence[KeyLike] | buffer): The documents to inspect.
          arena (Arena, optional): Where the paths land before they are copied out, rewound by this
            call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          tuple[str, ...]: One JSON Pointer per leaf, such as '/user/name'.
        """
    def docs_gather(
        self: On[Database] | On[Transaction] | On[Snapshot],
        keys: KeysLike,
        fields: Sequence[str],
        outputs_types: FieldType | Sequence[FieldType],
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Columns:
        """Reads every field of every document into typed columns, converting each value on a
        best-effort basis and recording what was found, converted, or could not be.

        Args:
          keys (Sequence[KeyLike] | buffer): The documents, the rows of every column.
          fields (Sequence[str]): Top-level keys or JSON Pointers, the columns of the result.
          outputs_types (FieldType | Sequence[FieldType]): One type per field, or one for
            every field: a fixed-width scalar from `FieldType.BOOL` to `FieldType.U8`,
            `FieldType.UUID`, `FieldType.STRING` or `FieldType.BINARY`. A `FieldType.F16`
            column exports as a half-precision view NumPy reads as float16, and a
            `FieldType.UUID` column as sixteen bytes per document.
          arena (Arena, optional): Where the columns land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          Columns: One column per field, each holding one entry per document.
        """
    def docs_scan(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Lists up to `wanted` document keys from `start` towards `end`, as `scan` lists the
        keys of blobs. Documents are not exported, so a `docs_read` follows the scan.

        Args:
          start (KeyLike | None): The first key the scan may return, or None for the first
            key in its direction.
          wanted (int): Most keys the scan returns.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The docs collection, by identifier or by name.
          end (KeyLike, optional): The key the scan stops before, or None for no bound.
          direction (ScanDirection, optional): Which way the scan walks, as `scan` takes it.
          mode (ScanMode, optional): In what order the keys come, as `scan` takes it.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of keys, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """
    def docs_sample(
        self: On[Database] | On[Transaction] | On[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Keys:
        """Up to `wanted` document keys drawn at random, which a `docs_read` or a `docs_gather` follows."""
    def docs_measure(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Bounds on what a range of document keys holds, as `measure` reads them for blobs."""
    def strings_read(
        self: On[Database] | On[Transaction] | On[Snapshot],
        strings: TextsLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> tuple[UUID | None, ...]:
        """the key of every string, or None for a string the strings collection does not hold."""
    def strings_scan(
        self: On[Database] | On[Transaction] | On[Snapshot],
        prefix: str | bytes | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        start: str | bytes | None = None,
        end: str | bytes | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> tuple[str, ...]:
        """up to `wanted` strings starting with `prefix`, in the order of their bytes."""
    def strings_sample(
        self: On[Database] | On[Transaction] | On[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> tuple[str, ...]:
        """up to `wanted` strings drawn at random."""
    def strings_measure(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: str | bytes | None,
        end: str | bytes | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """bounds on what a range of strings holds."""
    def pages_read(
        self: On[Database] | On[Transaction] | On[Snapshot],
        keys: KeyLike | KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        elements: KeyLike | KeysLike | None = None,
        outputs_encoding: PageEncoding = PageEncoding.XML,
    ) -> Values:
        """Renders whole pages, or the subtrees of `elements`, one per task, None where a page or an element is
        absent."""
    def pages_scan(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Up to `wanted` page keys from `start`, keeping those holding a node of the XPath `filter`."""
    def pages_sample(
        self: On[Database] | On[Transaction] | On[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Keys:
        """Up to `wanted` page keys drawn at random, which a `pages_read` follows."""
    def pages_measure(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Bounds on what a range of page keys holds, as `measure` reads them for blobs."""
    def graph_read_edges(
        self: On[Database] | On[Transaction] | On[Snapshot],
        vertices: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
    ) -> Neighborhoods:
        """Reads every edge a batch of vertices takes part in. The edges of one vertex come sorted
        by neighbour; with both roles the outgoing ones precede the incoming ones.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices whose edges are read.
          arena (Arena, optional): Where the degrees and the edges land, rewound by this call.
          role (Role, optional): `Role.SOURCE` for the edges a vertex leaves by, `Role.TARGET`
            for those it is entered by, or `Role.ANY` for both, which is how an undirected
            graph asks.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          Neighborhoods: One run of (source, target, edge) triples per vertex, None where it is
          absent.
        """
    def graph_degrees(
        self: On[Database] | On[Transaction] | On[Snapshot],
        vertices: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
    ) -> tuple[int | None, ...]:
        """Counts the edges of a batch of vertices without exporting them.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices whose edges are counted.
          arena (Arena, optional): Where the degrees land before they are copied out, rewound by this
            call.
          role (Role, optional): The role of every vertex, as `graph_read_edges` takes it.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          tuple[int | None, ...]: The degree of every vertex, None where it is absent.
        """
    def graph_contains(
        self: On[Database] | On[Transaction] | On[Snapshot], vertex: KeyLike, /, *, collection: CollectionLike
    ) -> bool:
        """Whether the vertex is present, read as its degree through a one-off arena."""
    def graph_scan_vertices(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        predicate: Predicate | None = None,
    ) -> Keys:
        """Lists up to `wanted` vertices from `start` towards `end`, those without edges included.
        Edges are not exported, so a `graph_read_edges` follows the scan.

        Args:
          start (KeyLike | None): The first vertex the scan may return, or None for the first
            vertex in its direction.
          wanted (int): Most vertices the scan returns.
          arena (Arena, optional): Where the vertices land, rewound by this call.
          collection (UUID | str): The graph collection, by identifier or by name.
          end (KeyLike, optional): The vertex the scan stops before, or None for no bound.
          direction (ScanDirection, optional): Which way the scan walks, as `scan` takes it.
          mode (ScanMode, optional): In what order the vertices come, as `scan` takes it.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of vertices, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """
    def graph_sample_vertices(
        self: On[Database] | On[Transaction] | On[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Keys:
        """Up to `wanted` vertices drawn at random, those without edges included."""
    def graph_measure_vertices(
        self: On[Database] | On[Transaction] | On[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Measurement:
        """Bounds on what a range of vertices holds, as `measure` reads them for blobs."""

    def write(
        self: On[Database] | On[Transaction],
        keys: KeysLike,
        values: Sequence[ValueLike] | ValueLike | TapeLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Upserts a batch of binary values in one call. Every value is viewed for the
        length of the call rather than copied, so a memory-mapped buffer reaches the engine
        untouched.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to write.
          values (Sequence[bytes-like] | bytes-like | tape): One value per key, a tape of
            them, or a single bytes-like object broadcast to every key. A tape is an Arrow
            `binary`, `large_binary`, `string` or `large_string` array, such as `Values`, or
            a `(data, offsets)` tuple of buffers with unsigned 32-bit or 64-bit offsets, and
            passes without a copy. None is refused, since `remove` removes keys.
          collection (UUID | str): The collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: A value is None or exports no buffer.
          Error: Whatever the engine reported.
        """
    def set(
        self: On[Database] | On[Transaction],
        key: KeyLike,
        value: ValueLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Upserts one binary value.

        Args:
          key (KeyLike): The key to write.
          value (bytes-like): The bytes to store, viewed rather than copied.
          collection (UUID | str): The collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: The value is None or exports no buffer.
        """
    def remove(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes keys with their values, or every key of a range up to its key in `ends`."""
    def docs_write(
        self: On[Database] | On[Transaction],
        keys: KeysLike | None,
        documents: Sequence[DocumentLike] | DocumentLike | TapeLike,
        /,
        *,
        collection: CollectionLike,
        field: str | None = None,
        modification: Modification = Modification.UPSERT,
        type: FieldType = FieldType.JSON,
        id_field: str | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Writes a batch of JSON documents, or one field inside each of them. Every document is
        viewed for the length of the call rather than copied.

        Args:
          keys (Sequence[KeyLike] | buffer | None): The keys to write; None reads every key from
            `id_field` of its document.
          documents (Sequence[str | bytes-like | object] | str | bytes-like | dict | tape): One
            document per key, a tape of them, or one document broadcast to every key. Text,
            bytes and a tape, as `write` takes one, are JSON already, while a dict, a list or a
            number inside a sequence is serialized. None is refused: `remove` removes whole
            documents, and a merge with a JSON null removes a field. Under a fixed-width `type`,
            a contiguous buffer of one scalar per key is a column, which reaches the store
            without being printed as JSON and parsed back.
          collection (UUID | str): The collection, by identifier or by name.
          field (str, optional): A top-level key or a JSON Pointer such as '/user/name' to
            write inside every document; None writes whole documents.
          modification (Modification, optional): An upsert, update or insert, an RFC 6902
            `Modification.PATCH` or an RFC 7386 `Modification.MERGE`.
          type (FieldType, optional): How every document is spelled: `FieldType.JSON`,
            `FieldType.STRING` for a plain string, `FieldType.NULL`, or the raw bytes of
            `FieldType.BOOL`, `FieldType.F64`, `FieldType.F32`, `FieldType.I64` through
            `FieldType.U8`.
          id_field (str, optional): The field holding every key when `keys` is None.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: A document is None.
          MalformedError: A document does not parse, or its `id_field` holds no integer.
          NotFoundError: A field is written inside a document that does not exist.
          AlreadyExistsError: An insert names a document that already exists.
        """
    def docs_remove(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes whole documents, or every document of a range up to its key in `ends`."""
    def strings_write(
        self: On[Database] | On[Transaction],
        strings: TextsLike,
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Upserts strings and the keys they map onto, one key per string."""
    def strings_remove(
        self: On[Database] | On[Transaction],
        strings: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes strings with their keys."""
    def pages_import(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        markup: TextsLike,
        /,
        *,
        collection: CollectionLike,
        encoding: PageEncoding = PageEncoding.XML,
        durability: Durability = Durability.BUFFERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
    ) -> None:
        """Replaces whole pages with parsed markup, minting a key for every element."""
    def import_arrow(
        self: On[Database] | On[Transaction],
        source: ArrowSource,
        /,
        *,
        collection: CollectionLike,
        durability: Durability | None = None,
    ) -> int:
        """Writes every batch of an Arrow stream through the writes of the collection's modality, answering the rows
        written."""
    def pages_insert(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        fragments: TextsLike,
        /,
        *,
        collection: CollectionLike,
        elements: KeyLike | KeysLike | None = None,
        parents: KeyLike | KeysLike | None = None,
        anchors: KeyLike | KeysLike | None = None,
        encoding: PageEncoding = PageEncoding.XML,
        durability: Durability = Durability.BUFFERED,
    ) -> tuple[UUID, ...]:
        """Parses fragments into elements under `parents` after `anchors`, the root and the front where None, answering
        the key every element ended up with, given in `elements` or minted."""
    def pages_remove(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike | None = None,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes elements with their subtrees, where the page key or no elements removes the whole page, and every
        page of a range up to its key in `ends`."""
    def pages_move(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        parents: KeyLike | KeysLike | None = None,
        anchors: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Moves elements with their subtrees under `parents` after `anchors`, keeping their keys."""
    def pages_splice(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        starts: LengthsLike,
        lengths: LengthsLike,
        texts: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Replaces `lengths` bytes of the text of every element from `starts` on with `texts`."""
    def pages_set_attributes(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        fields: TextsLike,
        values: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Sets one attribute of an element per task, adding the ones it lacks."""
    def pages_remove_attributes(
        self: On[Database] | On[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        fields: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes one attribute of an element per task."""
    def graph_write_edges(
        self: On[Database] | On[Transaction],
        sources: KeysLike,
        targets: KeysLike,
        /,
        *,
        edges: KeysLike | None = None,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Inserts a batch of edges, creating the vertices they connect. An edge already present
        is kept, so writing the same batch twice changes nothing.

        Args:
          sources (Sequence[KeyLike] | buffer): The vertex every edge leaves.
          targets (Sequence[KeyLike] | buffer): The vertex every edge enters.
          edges (Sequence[KeyLike] | buffer, optional): The identifier of every edge, which tells
            apart several edges between one pair; None gives every edge `edge_id_default`.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """
    def graph_remove_edges(
        self: On[Database] | On[Transaction],
        sources: KeysLike,
        targets: KeysLike,
        /,
        *,
        edges: KeysLike | None = None,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes a batch of edges and keeps the vertices they connected, even once isolated.

        Args:
          sources (Sequence[KeyLike] | buffer): The vertex every edge leaves.
          targets (Sequence[KeyLike] | buffer): The vertex every edge enters.
          edges (Sequence[KeyLike] | buffer, optional): The identifier of every edge; None removes
            the edges that were given `edge_id_default`.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """
    def graph_write_vertices(
        self: On[Database] | On[Transaction],
        vertices: KeysLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Inserts a batch of vertices without edges, keeping those already present.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices to insert.
          collection (UUID | str): The graph collection, by identifier or name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """
    def graph_remove_vertices(
        self: On[Database] | On[Transaction],
        vertices: KeysLike,
        /,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
        ends: KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> None:
        """Removes a batch of vertices together with every edge they take part in. With `ends`,
        every vertex starts a range removed up to its end, as `remove` takes them.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices to remove, or the first vertex of
            every range.
          ends (Sequence[KeyLike] | buffer, optional): The vertex every range stops before, one
            per vertex.
          role (Role, optional): The role every vertex plays, which only a joining graph between
            two collections needs; `Role.ANY` otherwise.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def ingest_arrow(
        self: On[Database],
        source: ArrowSource,
        /,
        *,
        collection: CollectionLike,
        order: IngestOrder = IngestOrder.SORTED,
        durability: Durability | None = None,
    ) -> int:
        """Lands every batch of an Arrow stream as one commit of its own at the head, answering the rows landed."""

    def commit(self: On[Transaction], durability: Durability = Durability.BUFFERED) -> int:
        """Commits the transaction on the executor, answering the commit stamp."""

    def stage(self: On[Transaction]) -> int:
        """Stages the transaction on the executor, answering the read stamp."""

    def save(self: On[Snapshot], path: PathLikeOrStr, /, *, progress: Progress | None = None) -> None:
        """Saves the snapshot on the executor."""

    def clear(self: On[Database], mode: DropMode, /) -> None:
        """Clears the database on the executor."""

    def compact(self: On[Database], *, progress: Progress | None = None, plan: CompactPlan | None = None) -> None:
        """Compacts the database on the executor."""

    def flush(self: On[Database]) -> None:
        """Flushes the database on the executor."""

    def describe(self: On[Database]) -> Description:
        """Describes the database on the executor."""

    def collection_find(
        self: On[Database] | On[Transaction] | On[Snapshot], name: str, /, arena: Arena | None = None
    ) -> UUID:
        """The collection ID the name addresses, at the snapshot of a snapshot and at the head otherwise."""

    def collection_list(
        self: On[Database] | On[Transaction] | On[Snapshot], arena: Arena | None = None
    ) -> tuple[UUID, ...]:
        """The IDs of every collection, at the snapshot of a snapshot and at the head otherwise."""

@final
class DeferredOn[TargetT]:
    """What a database, transaction or snapshot addresses, with the executor its calls go to, each verb answering a
    `Deferred` at once. Every pull of a cursor blocks, so it opens none."""

    @property
    def database(self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot]) -> Database:
        """The database the view's calls run against; a view of a cursor raises TypeError."""

    executor: Executor | None
    """The executor the view's calls go to, where an arena for them belongs."""

    def __getitem__(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot], name: str
    ) -> Collection:
        """The collection `name` addresses, whose `blobs[key]` and `docs[key]` answer a `Deferred`."""

    def on(self, executor: Executor, /) -> On[TargetT]:
        """on(executor) answers an On whose calls block on the executor.

        A blocking call returns with its final status stored and every output readable. An
        executor runs one call at a time, and a call that finds another one holding it, from any
        thread, finishes `Status.CONTENDED` without running.

        Args:
          executor (Executor): The threads that run the calls.
        """

    def deferred(self, executor: Executor, /) -> DeferredOn[TargetT]:
        """deferred(executor) answers a DeferredOn whose calls the executor runs meanwhile.

        Every verb of it submits its call and answers a Deferred at once.

        Args:
          executor (Executor): The threads that run the calls.
        """

    def watched(self: DeferredOn[Transaction]) -> DeferredOn[Transaction]:
        """watched() answers a view of the transaction whose calls record the keys they touch for conflicts."""

    def unwatched(self: DeferredOn[Transaction]) -> DeferredOn[Transaction]:
        """unwatched() answers a view of the transaction whose calls record nothing, so they never fail its commit."""

    def read(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        offset: int = 0,
        limit: int | None = None,
    ) -> Deferred[Values]:
        """read(keys, arena, *, collection, offset=0, limit=None) answers a Values tape.

        Reads a batch of binary values in one call, which no sequence of single reads
        matches for throughput. Nothing is copied: the tape sits in the arena, and indexing
        the answer gives a memoryview over the stored bytes, or None for an absent key.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to read, as a sequence, a contiguous
            buffer of 16-byte keys, which is read in place, or one of 64-bit integers.
          arena (Arena, optional): Where the tape lands, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          offset (int, optional): Byte of every value the read starts at, where an offset
            past the end reads empty.
          limit (int, optional): Most bytes of every value to read from the offset, or None
            for the rest of it.
        Returns:
          Values: One entry per key, in the order they were asked for.
        Raises:
          ContendedError: The arena serves another call.
          Error: Whatever the engine reported.
        """

    def get(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        key: KeyLike,
        /,
        *,
        collection: CollectionLike,
    ) -> Deferred[bytes | None]:
        """The `Deferred` of a copy of one value, owning the one-off arena it reads into."""

    def contains(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        key: KeyLike,
        /,
        *,
        collection: CollectionLike,
    ) -> Deferred[bool]:
        """The `Deferred` of one presence, owning the one-off arena it reads into."""

    def scan(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        weights: Sequence[float] | None = None,
        predicate: Predicate | None = None,
    ) -> Deferred[Keys]:
        """scan(start, wanted, arena, *, collection, end=None, direction=ScanDirection.ASCENDING,
        mode=ScanMode.ORDERED, progress=None) answers a Keys tape.

        Lists up to `wanted` keys from `start` towards `end`. Values are not exported, so a
        read follows the scan, or a `cursor()` walks a collection with its values instead.

        Args:
          start (KeyLike | None): The first key the scan may return, or None for the first
            key in its direction.
          wanted (int): Most keys the scan returns.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          end (KeyLike, optional): The key the scan stops before, or None for no bound.
          direction (ScanDirection, optional): `ScanDirection.DESCENDING` walks down from
            `start`, largest key first.
          mode (ScanMode, optional): `ScanMode.UNORDERED` lets keys come out of order,
            removed or repeated, to speed up the read after the scan; no engine uses it yet.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of keys, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """

    def scan_batch(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        starts: KeysLike,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        ends: KeysLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        patterns: Sequence[str | bytes] | None = None,
        pattern_kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
        weights: Sequence[float] | None = None,
        predicate: Predicate | None = None,
    ) -> Deferred[Keys]:
        """The `Deferred` of one scan per start, whose `progress` runs on the executor's threads."""
    def sample(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[Keys]:
        """sample(wanted, arena, *, collection) answers a Keys tape.

        Draws keys uniformly at random from one collection, which is how a workload picks
        entries it has no list of.

        Args:
          wanted (int): Most keys to draw.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          Keys: One run of keys, in no particular order.
        """

    def sample_batch(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        count: int,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[Keys]:
        """sample_batch(count, wanted, arena, *, collection) answers a Keys tape.

        Draws `count` independent samples in one call, all from the one collection named,
        which is how a workload builds several random batches without paying for a call each.

        Args:
          count (int): Samples to draw.
          wanted (int): Most keys every sample draws.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The one collection every sample draws from, by
            identifier or by name.
        Returns:
          Keys: One run of keys per sample, in no particular order.
        """

    def measure(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Deferred[Measurement]:
        """measure(start, end, arena, *, collection, direction=ScanDirection.ASCENDING)
        answers a Measurement.

        Estimates what a key range holds without walking it, so the answers are bounds
        rather than counts.

        Args:
          start (KeyLike | None): First key of the range, or None for the first key in the
            direction.
          end (KeyLike | None): The key the range stops before, or None for no bound.
          arena (Arena, optional): Where the bounds land before they are copied out, rewound by this
            call.
          collection (UUID | str): The collection, by identifier or by name.
          direction (ScanDirection, optional): `ScanDirection.DESCENDING` ranges down from
            `start`.
        Returns:
          Measurement: The lower and upper bounds on the entries, the bytes of their values,
          and the space they take on disk.
        """

    def docs_read(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        field: str | None = None,
        outputs_type: FieldType = FieldType.JSON,
    ) -> Deferred[Values]:
        """docs_read(keys, arena, *, collection, field=None, outputs_type=FieldType.JSON)
        answers a Values tape.

        Reads whole documents, or one field of each, as JSON text or as printed strings. Whole
        documents read as JSON pass straight through from the engine, so nothing is parsed.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to read.
          arena (Arena, optional): Where the tape lands, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
          field (str, optional): A top-level key or a JSON Pointer to read inside every
            document; None reads whole documents.
          outputs_type (FieldType, optional): `FieldType.JSON` for JSON text, or
            `FieldType.STRING` to print scalars as text.
        Returns:
          Values: One entry per key, None where the document or the field is absent.
        """

    def docs_gist(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        keys: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[tuple[str, ...]]:
        """docs_gist(keys, arena, *, collection) answers a tuple of JSON Pointers.

        Lists every distinct path to a leaf across the requested documents, in the order they
        were first met, which is how a table learns the columns its documents hold.

        Args:
          keys (Sequence[KeyLike] | buffer): The documents to inspect.
          arena (Arena, optional): Where the paths land before they are copied out, rewound by this
            call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          tuple[str, ...]: One JSON Pointer per leaf, such as '/user/name'.
        """

    def docs_gather(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        keys: KeysLike,
        fields: Sequence[str],
        outputs_types: FieldType | Sequence[FieldType],
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[Columns]:
        """docs_gather(keys, fields, outputs_types, arena, *, collection) answers Columns.

        Reads every field of every document into typed columns, converting each value on a
        best-effort basis and recording what was found, converted, or could not be.

        Args:
          keys (Sequence[KeyLike] | buffer): The documents, the rows of every column.
          fields (Sequence[str]): Top-level keys or JSON Pointers, the columns of the result.
          outputs_types (FieldType | Sequence[FieldType]): One type per field, or one for
            every field: a fixed-width scalar from `FieldType.BOOL` to `FieldType.U8`,
            `FieldType.UUID`, `FieldType.STRING` or `FieldType.BINARY`. A `FieldType.F16`
            column exports as a half-precision view NumPy reads as float16, and a
            `FieldType.UUID` column as sixteen bytes per document.
          arena (Arena, optional): Where the columns land, rewound by this call.
          collection (UUID | str): The collection, by identifier or by name.
        Returns:
          Columns: One column per field, each holding one entry per document.
        """

    def docs_scan(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
    ) -> Deferred[Keys]:
        """docs_scan(start, wanted, arena, *, collection, end=None,
        direction=ScanDirection.ASCENDING, mode=ScanMode.ORDERED, progress=None)
        answers a Keys tape.

        Lists up to `wanted` document keys from `start` towards `end`, as `scan` lists the
        keys of blobs. Documents are not exported, so a `docs_read` follows the scan.

        Args:
          start (KeyLike | None): The first key the scan may return, or None for the first
            key in its direction.
          wanted (int): Most keys the scan returns.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The docs collection, by identifier or by name.
          end (KeyLike, optional): The key the scan stops before, or None for no bound.
          direction (ScanDirection, optional): Which way the scan walks, as `scan` takes it.
          mode (ScanMode, optional): In what order the keys come, as `scan` takes it.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of keys, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """

    def docs_sample(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[Keys]:
        """docs_sample(wanted, arena, *, collection) answers a Keys tape.

        Draws document keys uniformly at random from one collection, as `sample` draws the keys
        of blobs. Documents are not exported, so a `docs_read` or a `docs_gather` follows.

        Args:
          wanted (int): Most keys to draw.
          arena (Arena, optional): Where the keys land, rewound by this call.
          collection (UUID | str): The docs collection, by identifier or by name.
        Returns:
          Keys: One run of keys, in no particular order.
        """

    def docs_measure(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Deferred[Measurement]:
        """The `Deferred` of bounds on what a range of document keys holds."""
    def strings_read(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        strings: TextsLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[tuple[UUID | None, ...]]:
        """The `Deferred` of the key of every string, or None for a string the strings collection does not hold."""
    def strings_scan(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        prefix: str | bytes | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        start: str | bytes | None = None,
        end: str | bytes | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Deferred[tuple[str, ...]]:
        """The `Deferred` of up to `wanted` strings starting with `prefix`, in the order of their bytes."""
    def strings_sample(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[tuple[str, ...]]:
        """The `Deferred` of up to `wanted` strings drawn at random."""
    def strings_measure(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: str | bytes | None,
        end: str | bytes | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Deferred[Measurement]:
        """The `Deferred` of bounds on what a range of strings holds."""

    def pages_read(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        keys: KeyLike | KeysLike,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        elements: KeyLike | KeysLike | None = None,
        outputs_encoding: PageEncoding = PageEncoding.XML,
    ) -> Deferred[Values]:
        """Renders whole pages, or the subtrees of `elements`, one per task, None where a page or an element is
        absent."""

    def pages_scan(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        filter: str | bytes | None = None,
        predicate: Predicate | None = None,
    ) -> Deferred[Keys]:
        """Up to `wanted` page keys from `start`, keeping those holding a node of the XPath `filter`."""

    def pages_sample(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[Keys]:
        """The `Deferred` of up to `wanted` page keys drawn at random."""

    def pages_measure(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Deferred[Measurement]:
        """The `Deferred` of bounds on what a range of page keys holds."""

    def graph_read_edges(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        vertices: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
    ) -> Deferred[Neighborhoods]:
        """graph_read_edges(vertices, arena, *, role=Role.ANY, collection) answers Neighborhoods.

        Reads every edge a batch of vertices takes part in. The edges of one vertex come sorted
        by neighbour; with both roles the outgoing ones precede the incoming ones.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices whose edges are read.
          arena (Arena, optional): Where the degrees and the edges land, rewound by this call.
          role (Role, optional): `Role.SOURCE` for the edges a vertex leaves by, `Role.TARGET`
            for those it is entered by, or `Role.ANY` for both, which is how an undirected
            graph asks.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          Neighborhoods: One run of (source, target, edge) triples per vertex, None where it is
          absent.
        """

    def graph_degrees(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        vertices: KeysLike,
        /,
        arena: Arena | None = None,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
    ) -> Deferred[tuple[int | None, ...]]:
        """graph_degrees(vertices, arena, *, role=Role.ANY, collection) answers a tuple.

        Counts the edges of a batch of vertices without exporting them.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices whose edges are counted.
          arena (Arena, optional): Where the degrees land before they are copied out, rewound by this
            call.
          role (Role, optional): The role of every vertex, as `graph_read_edges` takes it.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          tuple[int | None, ...]: The degree of every vertex, None where it is absent.
        """

    def graph_contains(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        vertex: KeyLike,
        /,
        *,
        collection: CollectionLike,
    ) -> Deferred[bool]:
        """graph_contains(vertex, *, collection) answers a bool.

        Whether a vertex is present, read as its degree through a one-off arena, which a
        loop avoids with `graph_degrees` and an arena of its own.

        Args:
          vertex (KeyLike): The vertex to look for.
          collection (UUID | str): The graph collection, by identifier or by name.
        Returns:
          bool: Whether the vertex is present.
        """

    def graph_scan_vertices(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        end: KeyLike | None = None,
        direction: ScanDirection = ScanDirection.ASCENDING,
        mode: ScanMode = ScanMode.ORDERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
        predicate: Predicate | None = None,
    ) -> Deferred[Keys]:
        """graph_scan_vertices(start, wanted, arena, *, collection, end=None,
        direction=ScanDirection.ASCENDING, mode=ScanMode.ORDERED, progress=None)
        answers a Keys tape.

        Lists up to `wanted` vertices from `start` towards `end`, those without edges included.
        Edges are not exported, so a `graph_read_edges` follows the scan.

        Args:
          start (KeyLike | None): The first vertex the scan may return, or None for the first
            vertex in its direction.
          wanted (int): Most vertices the scan returns.
          arena (Arena, optional): Where the vertices land, rewound by this call.
          collection (UUID | str): The graph collection, by identifier or by name.
          end (KeyLike, optional): The vertex the scan stops before, or None for no bound.
          direction (ScanDirection, optional): Which way the scan walks, as `scan` takes it.
          mode (ScanMode, optional): In what order the vertices come, as `scan` takes it.
          progress (Callable[[int, int], bool | None], optional): Called with the scans
            finished and the scans in all; a falsy answer other than None cancels the call.
        Returns:
          Keys: One run of vertices, in the order of the direction.
        Raises:
          CancelledError: The progress callable stopped the scan.
        """

    def graph_sample_vertices(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        wanted: int,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
    ) -> Deferred[Keys]:
        """The `Deferred` of up to `wanted` vertices drawn at random."""

    def graph_measure_vertices(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        start: KeyLike | None,
        end: KeyLike | None,
        /,
        arena: Arena | None = None,
        *,
        collection: CollectionLike,
        direction: ScanDirection = ScanDirection.ASCENDING,
    ) -> Deferred[Measurement]:
        """The `Deferred` of bounds on what a range of vertices holds."""

    def collection_find(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot],
        name: str,
        /,
        arena: Arena | None = None,
    ) -> Deferred[UUID]:
        """collection_find(name, arena) answers the identifier the name addresses.

        Reads the name at the snapshot of a snapshot, and at the head otherwise, since a
        transaction never creates or drops collections.

        Args:
          name (str): The name to resolve.
          arena (Arena, optional): Where the lookup lands before it is copied out, rewound by this
            call.
        Returns:
          UUID: The identifier addressing the collection.
        Raises:
          NotFoundError: No collection holds the name.
        """

    def collection_list(
        self: DeferredOn[Database] | DeferredOn[Transaction] | DeferredOn[Snapshot], arena: Arena | None = None
    ) -> Deferred[tuple[UUID, ...]]:
        """collection_list(arena) answers the identifiers of every collection.

        Lists the collections at the snapshot of a snapshot, and at the head otherwise.
        System collections are never listed, and collection_names answers the names.

        Args:
          arena (Arena, optional): Where the listing lands before it is copied out, rewound by this
            call.
        Returns:
          tuple[UUID, ...]: One identifier per collection.
        """

    def save(self: DeferredOn[Snapshot], path: PathLikeOrStr, /, *, progress: Progress | None = None) -> Deferred[None]:
        """save(path, *, progress=None) answers None.

        Writes the snapshot out as a new database of the same engine, holding exactly the
        collections and names the snapshot records, which that engine's open then serves.
        RocksDB and LevelDB create the directory, the RAM engine writes its image into the
        directory the path names, and NVMe takes the path as the new database's manifest.
        Calls `ustore_snapshot_save`.

        Args:
          path (str | bytes | PathLike): The directory the saved database lands in, or its
            manifest on NVMe.
          progress (Callable[[int, int], bool | None], optional): Called with the bytes of the
            keys and values saved and the bytes in all. A falsy answer other than None stops
            the save, which removes what it wrote.
        Raises:
          CancelledError: The progress callable stopped the save.
          UnsupportedError: The engine saves no snapshots.
        """

    def clear(self: DeferredOn[Database], mode: DropMode, /) -> Deferred[None]:
        """clear(mode) answers None.

        Empties every collection at once at the head, as `collection_drop` empties one. Calls
        `ustore_database_clear`.

        Args:
          mode (DropMode): `DropMode.PAIRS` removes every key and value and keeps the
            collections, `DropMode.COLLECTION` drops every collection with its name, and
            `DropMode.VALUES` empties every value and keeps the keys.
        Raises:
          ContendedError: The RAM, RocksDB and NVMe engines drop no collection while a
            snapshot is open, since the snapshot belongs to its holder.
          ReadOnlyError: The database was opened read-only.
        """

    def compact(
        self: DeferredOn[Database], *, progress: Progress | None = None, plan: CompactPlan | None = None
    ) -> Deferred[None]:
        """compact(*, progress=None, plan=None) answers None.

        Reclaims the space overwritten and removed data still takes, in phases: flush, merge one
        unit at a time, then reclaim, each engine running the ones it has. With a `plan`, a stop
        leaves it live and the next call naming it continues from the unit it stopped at, until
        the plan is dropped. Calls `ustore_database_compact`.

        Args:
          progress (Callable[[int, int], bool | None], optional): Called with the units
            compacted and the units in all, bytes where the engine measures them, as RocksDB
            does, and units elsewhere. A falsy answer other than None, or a raise, which goes
            to `sys.unraisablehook`, stops between units, keeping what was compacted.
          plan (CompactPlan, optional): The compaction to open or continue, whose phase this
            call writes; None runs it to its end.
        Raises:
          CancelledError: The progress callable stopped the compaction; a plan stays live.
          ContendedError: Another compaction or live plan holds the database.
          InvalidArgumentError: The plan belongs to another database.
          ReadOnlyError: The database was opened read-only.
        """

    def flush(self: DeferredOn[Database]) -> Deferred[None]:
        """flush() answers None.

        Makes every commit that returned before this call durable, as if each had asked for
        `Durability.FLUSHED`. LevelDB syncs only its current log, so a commit in a log it
        already rotated stays unsynced until its compaction lands. Calls `ustore_database_flush`.

        Raises:
          ReadOnlyError: The database was opened read-only.
        """

    def describe(self: DeferredOn[Database]) -> Deferred[Description]:
        """describe() answers a Description.

        Reports the engine serving the database, what it supports, its isolation, and the
        keys, memory and disk it holds, every size the engine's estimate and zero where it
        keeps none. Calls `ustore_database_describe`.

        Returns:
          Description: The `capabilities`, `engine`, `isolation`, `keys`, `memory_bytes`,
          `disk_bytes`, `unpinned_staging_bytes`, `requests_across_registered_slots` and
          `commit_conflicts_limit` of the database.
        """

    def write(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeysLike,
        values: Sequence[ValueLike] | ValueLike | TapeLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """write(keys, values, *, collection, durability=Durability.BUFFERED) answers None.

        Upserts a batch of binary values in one call. Every value is viewed for the
        length of the call rather than copied, so a memory-mapped buffer reaches the engine
        untouched.

        Args:
          keys (Sequence[KeyLike] | buffer): The keys to write.
          values (Sequence[bytes-like] | bytes-like | tape): One value per key, a tape of
            them, or a single bytes-like object broadcast to every key. A tape is an Arrow
            `binary`, `large_binary`, `string` or `large_string` array, such as `Values`, or
            a `(data, offsets)` tuple of buffers with unsigned 32-bit or 64-bit offsets, and
            passes without a copy. None is refused, since `remove` removes keys.
          collection (UUID | str): The collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: A value is None or exports no buffer.
          Error: Whatever the engine reported.
        """

    def set(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        key: KeyLike,
        value: ValueLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """set(key, value, *, collection, durability=Durability.BUFFERED) answers None.

        Upserts one binary value.

        Args:
          key (KeyLike): The key to write.
          value (bytes-like): The bytes to store, viewed rather than copied.
          collection (UUID | str): The collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: The value is None or exports no buffer.
        """

    def remove(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """remove(keys, *, collection, ends=None, durability=Durability.BUFFERED) answers None.

        Removes a batch of keys with their values, or one key given on its own, while
        `docs_remove` removes documents. With `ends`, every key starts a range reaching up to
        its end, and every key of the range goes, all in one atomic call.

        Args:
          keys (KeyLike | Sequence[KeyLike] | buffer): The keys to remove, or the first key
            of every range.
          collection (UUID | str): The collection, by identifier or by name.
          ends (KeyLike | Sequence[KeyLike] | buffer, optional): The key every range stops
            before, one per key.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def docs_write(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeysLike | None,
        documents: Sequence[DocumentLike] | DocumentLike | TapeLike,
        /,
        *,
        collection: CollectionLike,
        field: str | None = None,
        modification: Modification = Modification.UPSERT,
        type: FieldType = FieldType.JSON,
        id_field: str | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """docs_write(keys, documents, *, collection, field=None, modification=Modification.UPSERT,
                   type=FieldType.JSON, id_field=None, durability=Durability.BUFFERED) answers None.

        Writes a batch of JSON documents, or one field inside each of them. Every document is
        viewed for the length of the call rather than copied.

        Args:
          keys (Sequence[KeyLike] | buffer | None): The keys to write; None reads every key from
            `id_field` of its document.
          documents (Sequence[str | bytes-like | object] | str | bytes-like | dict | tape): One
            document per key, a tape of them, or one document broadcast to every key. Text,
            bytes and a tape, as `write` takes one, are JSON already, while a dict, a list or a
            number inside a sequence is serialized. None is refused: `remove` removes whole
            documents, and a merge with a JSON null removes a field. Under a fixed-width `type`,
            a contiguous buffer of one scalar per key is a column, which reaches the store
            without being printed as JSON and parsed back.
          collection (UUID | str): The collection, by identifier or by name.
          field (str, optional): A top-level key or a JSON Pointer such as '/user/name' to
            write inside every document; None writes whole documents.
          modification (Modification, optional): An upsert, update or insert, an RFC 6902
            `Modification.PATCH` or an RFC 7386 `Modification.MERGE`.
          type (FieldType, optional): How every document is spelled: `FieldType.JSON`,
            `FieldType.STRING` for a plain string, `FieldType.NULL`, or the raw bytes of
            `FieldType.BOOL`, `FieldType.F64`, `FieldType.F32`, `FieldType.I64` through
            `FieldType.U8`.
          id_field (str, optional): The field holding every key when `keys` is None.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Raises:
          TypeError: A document is None.
          MalformedError: A document does not parse, or its `id_field` holds no integer.
          NotFoundError: A field is written inside a document that does not exist.
          AlreadyExistsError: An insert names a document that already exists.
        """

    def docs_remove(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """docs_remove(keys, *, collection, ends=None, durability=Durability.BUFFERED)
        answers None.

        Removes a batch of whole documents, or one given on its own; a patch or a merge removes
        fields inside them instead. With `ends`, every key starts a range of documents removed
        up to its end, as `remove` takes them.

        Args:
          keys (KeyLike | Sequence[KeyLike] | buffer): The keys of the documents to remove, or
            the first key of every range.
          collection (UUID | str): The docs collection, by identifier or by name.
          ends (KeyLike | Sequence[KeyLike] | buffer, optional): The key every range stops
            before, one per key.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def strings_write(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        strings: TextsLike,
        keys: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Upserts strings and the keys they map onto, one key per string."""
    def strings_remove(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        strings: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Removes strings with their keys."""
    def pages_import(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        markup: TextsLike,
        /,
        *,
        collection: CollectionLike,
        encoding: PageEncoding = PageEncoding.XML,
        durability: Durability = Durability.BUFFERED,
        progress: Progress | None = None,
        progress_steps: int = 0,
    ) -> Deferred[None]:
        """Replaces whole pages with parsed markup, minting a key for every element."""
    def import_arrow(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        source: ArrowSource,
        /,
        *,
        collection: CollectionLike,
        durability: Durability | None = None,
    ) -> Deferred[int]:
        """Writes every batch of an Arrow stream through the writes of the collection's modality. Not deferred: the
        stream is pulled between the writes, so all of them ran on the executor by the time this answers, and the
        `Deferred` is final."""
    def ingest_arrow(
        self: DeferredOn[Database],
        source: ArrowSource,
        /,
        *,
        collection: CollectionLike,
        order: IngestOrder = IngestOrder.SORTED,
        durability: Durability | None = None,
    ) -> Deferred[int]:
        """Lands every batch of an Arrow stream as one commit of its own at the head, refused through a transaction.
        Not deferred: as with `import_arrow`, the rows landed by the time this answers."""
    def pages_insert(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        fragments: TextsLike,
        /,
        *,
        collection: CollectionLike,
        elements: KeyLike | KeysLike | None = None,
        parents: KeyLike | KeysLike | None = None,
        anchors: KeyLike | KeysLike | None = None,
        encoding: PageEncoding = PageEncoding.XML,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[tuple[UUID, ...]]:
        """Parses fragments into elements under `parents` after `anchors`, the root and the front where None, answering
        the key every element ended up with, given in `elements` or minted."""
    def pages_remove(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike | None = None,
        /,
        *,
        collection: CollectionLike,
        ends: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Removes elements with their subtrees, where the page key or no elements removes the whole page, and every
        page of a range up to its key in `ends`."""
    def pages_move(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        /,
        *,
        collection: CollectionLike,
        parents: KeyLike | KeysLike | None = None,
        anchors: KeyLike | KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Moves elements with their subtrees under `parents` after `anchors`, keeping their keys."""
    def pages_splice(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        starts: LengthsLike,
        lengths: LengthsLike,
        texts: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Replaces `lengths` bytes of the text of every element from `starts` on with `texts`."""
    def pages_set_attributes(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        fields: TextsLike,
        values: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Sets one attribute of an element per task, adding the ones it lacks."""
    def pages_remove_attributes(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        keys: KeyLike | KeysLike,
        elements: KeyLike | KeysLike,
        fields: TextsLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """Removes one attribute of an element per task."""

    def graph_write_edges(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        sources: KeysLike,
        targets: KeysLike,
        /,
        *,
        edges: KeysLike | None = None,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """graph_write_edges(sources, targets, *, edges=None, collection,
                          durability=Durability.BUFFERED) answers None.

        Inserts a batch of edges, creating the vertices they connect. An edge already present
        is kept, so writing the same batch twice changes nothing.

        Args:
          sources (Sequence[KeyLike] | buffer): The vertex every edge leaves.
          targets (Sequence[KeyLike] | buffer): The vertex every edge enters.
          edges (Sequence[KeyLike] | buffer, optional): The identifier of every edge, which tells
            apart several edges between one pair; None gives every edge `edge_id_default`.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def graph_remove_edges(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        sources: KeysLike,
        targets: KeysLike,
        /,
        *,
        edges: KeysLike | None = None,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """graph_remove_edges(sources, targets, *, edges=None, collection,
                           durability=Durability.BUFFERED) answers None.

        Removes a batch of edges and keeps the vertices they connected, even once isolated.

        Args:
          sources (Sequence[KeyLike] | buffer): The vertex every edge leaves.
          targets (Sequence[KeyLike] | buffer): The vertex every edge enters.
          edges (Sequence[KeyLike] | buffer, optional): The identifier of every edge; None removes
            the edges that were given `edge_id_default`.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def graph_write_vertices(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        vertices: KeysLike,
        /,
        *,
        collection: CollectionLike,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """graph_write_vertices(vertices, *, collection, durability=Durability.BUFFERED)
        answers None.

        Inserts a batch of vertices without edges, keeping those already present.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices to insert.
          collection (UUID | str): The graph collection, by identifier or name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def graph_remove_vertices(
        self: DeferredOn[Database] | DeferredOn[Transaction],
        vertices: KeysLike,
        /,
        *,
        role: Role = Role.ANY,
        collection: CollectionLike,
        ends: KeysLike | None = None,
        durability: Durability = Durability.BUFFERED,
    ) -> Deferred[None]:
        """graph_remove_vertices(vertices, *, role=Role.ANY, collection, ends=None,
                              durability=Durability.BUFFERED) answers None.

        Removes a batch of vertices together with every edge they take part in. With `ends`,
        every vertex starts a range removed up to its end, as `remove` takes them.

        Args:
          vertices (Sequence[KeyLike] | buffer): The vertices to remove, or the first vertex of
            every range.
          ends (Sequence[KeyLike] | buffer, optional): The vertex every range stops before, one
            per vertex.
          role (Role, optional): The role every vertex plays, which only a joining graph between
            two collections needs; `Role.ANY` otherwise.
          collection (UUID | str): The graph collection, by identifier or by name.
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        """

    def commit(self: DeferredOn[Transaction], durability: Durability = Durability.BUFFERED) -> Deferred[int]:
        """commit(durability=Durability.BUFFERED) answers the commit stamp.

        Applies every staged change, or none of them. The contents are kept whatever the
        outcome, so a rejected transaction can be inspected or replayed.

        Args:
          durability (Durability, optional): `Durability.FLUSHED` reaches the drive before
            returning.
        Returns:
          int: The commit stamp, this commit's position in commit order, which every snapshot
          whose read stamp is at or above it sees.
        Raises:
          ConflictError: A concurrent writer touched what this transaction watched.
        """

    def stage(self: DeferredOn[Transaction]) -> Deferred[int]:
        """stage() answers the read stamp.

        Runs the first phase of a two-phase commit, after which a commit publishes the
        work. Staging reserves no position in commit order.

        Returns:
          int: The read stamp, the stamp the transaction reads at and its commit validates
          against, which is no greater than the commit stamp the commit then answers.
        """

# endregion: Handles

__version__: str

version: str
"""The version of the library this module runs against, like "1.0.0". Calls `ustore_version_name`."""
engines_compiled: tuple[str, ...]
"""The engines this build holds: some of "ram", "rocksdb", "leveldb" and "nvme", in that order."""
modalities_compiled: tuple[str, ...]
"""The modalities this build serves: "blobs", then some of "docs", "graph", "strings" and "pages", in that order.
Creating a collection of any other answers `Status.UNSUPPORTED`. Calls `ustore_modalities_compiled`."""
capabilities_compiled: str
"""The hardware capabilities this build was compiled with, comma separated. Calls `ustore_capabilities_compiled`."""
capabilities_available: str
"""The hardware capabilities this machine offers, comma separated, read anew each time. Calls
`ustore_capabilities_available`."""
