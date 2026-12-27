"""Databases, snapshots, transactions, their receivers, collections, change feeds and ingests.

A `Database` owns its engine and is shared by every executor. The receiver picks where a verb runs
and how it completes: verbs on a database, transaction or snapshot run on the calling thread,
`handle.on(executor)` blocks on an executor, and `handle.deferred(executor)` submits there and
answers a `Deferred` at once. Each verb is one call all three route, written once in the verb
traits of this module and of the modality modules.

Reads see what their receiver sees: the head of a database, a transaction, or a snapshot. Writes
join the receiver's transaction, or land at the head when it has none, as a snapshot's receiver
has none.

File: mojo/ustore/db.mojo
Author: Ash Vardanian
Date: November 8, 2026
"""

from std.ffi import c_int, c_size_t
from std.memory import stack_allocation
from std.sys.info import size_of
from std.utils import StaticTuple

from ustore.blobs import BlobsDeferredVerbs, BlobsVerbs
from ustore.docs import DocsDeferredVerbs, DocsVerbs
from ustore.graph import GraphDeferredVerbs, GraphVerbs
from ustore.library import Library
from ustore.pages import PagesDeferredVerbs, PagesVerbs
from ustore.strings import StringsDeferredVerbs, StringsVerbs
from ustore.types import (
    Address,
    Deferrable,
    Arena,
    Arguments,
    BytesView,
    BytesViewArguments,
    Completion,
    CPUClass,
    Deferred,
    Error,
    Executor,
    NULL_ADDRESS,
    Outcome,
    PhaseProgress,
    Progress,
    Status,
    StringsView,
    StringsViewArguments,
    Tape,
    Unwritten,
    Verb,
    _address_of,
    _anchor,
    _viewed,
    _bit,
    _block,
    _caller_slot,
    _created,
    _cross,
    _Crossing,
    _entry,
    _in_arena,
    _readable,
    _slot,
)

# region Identifiers


@fieldwise_init
struct UUID(Equatable, ImplicitlyCopyable, Writable):
    """Sixteen bytes naming one thing everywhere, ordered as their bytes, `ustore_uuid_t`."""

    var bytes: StaticTuple[UInt8, 16]
    """The bytes, an integer spelled big-endian."""

    def __init__(out self):
        """The nil UUID."""
        self.bytes = StaticTuple[UInt8, 16](fill=0)

    def __init__(out self, value: UInt64):
        """The UUID spelling an integer as its 128-bit big-endian bytes, so such UUIDs order as integers."""
        self.bytes = StaticTuple[UInt8, 16](fill=0)
        for position in range(8):
            self.bytes[15 - position] = UInt8((value >> UInt64(8 * position)) & 0xFF)

    def __eq__(self, other: Self) -> Bool:
        """Whether every byte matches."""
        for position in range(16):
            if self.bytes[position] != other.bytes[position]:
                return False
        return True

    def __ne__(self, other: Self) -> Bool:
        """Whether any byte differs."""
        return not self == other

    def write_to(self, mut writer: Some[Writer]):
        """Writes the canonical hyphenated lowercase hex spelling."""
        comptime digits = "0123456789abcdef"
        for position in range(16):
            if case 4 | 6 | 8 | 10 = position:
                writer.write("-")
            var byte = Int(self.bytes[position])
            writer.write(digits[byte=byte >> 4], digits[byte=byte & 15])


@fieldwise_init
struct Key(Equatable, ImplicitlyCopyable, Writable):
    """The identifier of a value within one collection, `ustore_key_t`."""

    var uuid: UUID
    """The sixteen bytes."""

    def __init__(out self):
        """The nil key."""
        self.uuid = UUID()

    def __init__(out self, value: UInt64):
        """The key spelling an integer, so such keys order as integers."""
        self.uuid = UUID(value)

    def __eq__(self, other: Self) -> Bool:
        """Whether every byte matches."""
        return self.uuid == other.uuid

    def __ne__(self, other: Self) -> Bool:
        """Whether any byte differs."""
        return self.uuid != other.uuid

    def write_to(self, mut writer: Some[Writer]):
        """Writes the UUID spelling."""
        writer.write(self.uuid)


@fieldwise_init
struct CollectionID(Defaultable, Deferrable, Equatable, ImplicitlyCopyable, Writable):
    """The identifier of a collection, a UUIDv7 its create mints once, `ustore_collection_id_t`."""

    comptime Written = CollectionID
    var uuid: UUID
    """The sixteen bytes; nil names no collection."""

    def __init__(out self):
        """The nil identifier, which names no collection."""
        self.uuid = UUID()

    def __init__(out self, arena: Address, generation: Int, written: CollectionID, count: Int):
        """Adopts the identifier a create wrote."""
        self.uuid = written.uuid

    def __eq__(self, other: Self) -> Bool:
        """Whether every byte matches."""
        return self.uuid == other.uuid

    def __ne__(self, other: Self) -> Bool:
        """Whether any byte differs."""
        return self.uuid != other.uuid

    def write_to(self, mut writer: Some[Writer]):
        """Writes the UUID spelling."""
        writer.write(self.uuid)


@fieldwise_init
struct Stamp(Defaultable, Deferrable, Equatable, ImplicitlyCopyable):
    """A position in the order commits apply in, `ustore_stamp_t`: where a commit landed, or the newest
    commit a transaction or a snapshot reads."""

    comptime Written = Stamp
    var value: UInt64
    """The position, growing with every commit."""

    def __init__(out self):
        """Stamp zero, which a failed call leaves."""
        self.value = 0

    def __init__(out self, arena: Address, generation: Int, written: Stamp, count: Int):
        """Adopts the stamp a call wrote."""
        self.value = written.value


# endregion Identifiers

# region Views


@fieldwise_init
struct StridedArguments(Defaultable, ImplicitlyCopyable, TrivialRegisterPassable):
    """`ustore_keys_view_t`, `ustore_collections_view_t` and every typed strided view, which share it."""

    var data: Address
    var stride: c_size_t

    def __init__(out self):
        """A zeroed view, which stands for the input's default."""
        self = Self(NULL_ADDRESS, 0)


@fieldwise_init
struct StridedView[T: Copyable, origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable, Sized):
    """A viewed strided run of fixed-width elements, one per task, where a zero stride repeats the first.

    Parameters:
        T: The element, laid out as the ABI declares it.
        origin: The viewed elements, which the view keeps alive for as long as it is used.
    """

    var data: Optional[Pointer[Self.T, Self.origin]]
    """The first element; absent for a zeroed view."""
    var stride: Int
    """Bytes between consecutive elements; zero repeats the first."""
    var count: Int
    """Elements the view holds: one for a repeated element, zero for a zeroed view."""

    def __init__(out self):
        """A zeroed view, which stands for the input's default."""
        self = Self(None, 0, 0)

    def __len__(self) -> Int:
        """The elements the view holds."""
        return self.count

    def tasks(self) -> Int:
        """The tasks the view can serve: its elements, minus one for a repeated element, which fits any batch."""
        return -1 if self.stride == 0 and self.data else self.count

    @staticmethod
    def of[items_origin: ImmOrigin, //](items: Span[Self.T, items_origin]) -> StridedView[Self.T, items_origin]:
        """Views elements packed one after another."""
        return StridedView[Self.T, items_origin](
            _viewed[Self.T, items_origin](Int(items.unsafe_ptr())), size_of[Self.T](), len(items)
        )

    @staticmethod
    def repeating[item_origin: ImmOrigin, //](ref[item_origin] item: Self.T) -> StridedView[Self.T, item_origin]:
        """Views one element, repeated for every task."""
        return StridedView[Self.T, item_origin](Pointer(to=item), 0, 1)

    def arguments(self) -> StridedArguments:
        """The C layout, erased only inside a verb so the view lives through the call."""
        return StridedArguments(_address_of(self.data), c_size_t(self.stride))


comptime KeysView[origin: ImmOrigin = ImmUntrackedOrigin] = StridedView[Key, origin]
"""A strided run of keys, `ustore_keys_view_t`."""

comptime CollectionsView[origin: ImmOrigin = ImmUntrackedOrigin] = StridedView[CollectionID, origin]
"""A strided run of collections, `ustore_collections_view_t`."""

comptime LengthsView[origin: ImmOrigin = ImmUntrackedOrigin] = StridedView[UInt64, origin]
"""A strided run of lengths or positions, `ustore_lengths_view_t`."""


def _tasks(a: Int, b: Int = 0, c: Int = 0, d: Int = 0, e: Int = 0, f: Int = 0) -> Int:
    """The tasks of a call from its views' `tasks()`: the shortest packed view sets them, so the library
    never reads past one, and a repeated element alone makes one task."""
    var shortest = Int.max
    var repeated = False
    for tasks in [a, b, c, d, e, f]:
        if tasks > 0:
            shortest = min(shortest, tasks)
        repeated = repeated or tasks < 0
    if shortest != Int.max:
        return shortest
    return 1 if repeated else 0


# endregion Views

# region Enumerations


@fieldwise_init
struct Durability(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """How durable the writes a call publishes are once it finishes, `ustore_durability_t`."""

    var code: c_int
    """The raw `ustore_durability_t` value the ABI exchanges."""
    comptime BUFFERED = Self(0)
    """Visible, and on disk as the engine's buffers fill."""
    comptime FLUSHED = Self(1)
    """On disk."""


@fieldwise_init
struct Watch(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Whether a transaction records the keys a call touches for conflicts, `ustore_watch_t`."""

    var code: c_int
    """The raw `ustore_watch_t` value the ABI exchanges."""
    comptime KEYS = Self(0)
    """Records the keys, so a concurrent change to any of them fails the commit."""
    comptime NONE = Self(1)
    """Records nothing."""


@fieldwise_init
struct ScanMode(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """In what order a scan hands its keys over, `ustore_scan_mode_t`."""

    var code: c_int
    """The raw `ustore_scan_mode_t` value the ABI exchanges."""
    comptime ORDERED = Self(0)
    """In order, each once, and only while present."""
    comptime UNORDERED = Self(1)
    """Possibly out of order, deleted or repeated, with no merge across partitions."""


@fieldwise_init
struct ScanDirection(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Which way a scan, a cursor or a measure walks from its start key, `ustore_scan_direction_t`."""

    var code: c_int
    """The raw `ustore_scan_direction_t` value the ABI exchanges."""
    comptime ASCENDING = Self(0)
    """Up from the start, smallest key first."""
    comptime DESCENDING = Self(1)
    """Down from the start, largest key first."""


@fieldwise_init
struct DropMode(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """What dropping a collection removes, `ustore_drop_mode_t`."""

    var code: c_int
    """The raw `ustore_drop_mode_t` value the ABI exchanges."""
    comptime COLLECTION = Self(0)
    """The collection with its name and every pair."""
    comptime PAIRS = Self(1)
    """Every key and value, keeping the collection."""
    comptime VALUES = Self(2)
    """Every value, keeping the keys."""


@fieldwise_init
struct Isolation(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """How the transactions of the in-memory engine see each other's writes, `ustore_isolation_t`."""

    var code: c_int
    """The raw `ustore_isolation_t` value the ABI exchanges."""
    comptime STRICT_SERIALIZABLE = Self(0)
    """Every transaction appears to run alone at one moment."""
    comptime SNAPSHOT = Self(1)
    """Every transaction reads the state its start saw and conflicts only over what it writes."""


@fieldwise_init
struct Engine(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """The engine serving a database, `ustore_engine_t`."""

    var code: c_int
    """The raw `ustore_engine_t` value the ABI exchanges."""
    comptime RAM = Self(0)
    """The in-memory engine."""
    comptime ROCKSDB = Self(1)
    """The RocksDB engine."""
    comptime LEVELDB = Self(2)
    """The LevelDB engine."""
    comptime NVME = Self(3)
    """The NVMe engine."""


@fieldwise_init
struct Modality(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """What a collection holds, `ustore_modality_t`; zero names none."""

    var code: c_int
    """The raw `ustore_modality_t` value the ABI exchanges."""
    comptime NONE = Self(0)
    """No modality, as a name no collection holds finds."""
    comptime BLOBS = Self(1)
    """Binary values."""
    comptime DOCS = Self(2)
    """JSON documents."""
    comptime GRAPH = Self(3)
    """Vertices and their edges."""
    comptime STRINGS = Self(4)
    """Keys found by strings."""
    comptime PAGES = Self(5)
    """Ordered documents of elements."""


@fieldwise_init
struct ChangeKind(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """What one committed change did to its key, `ustore_change_kind_t`."""

    var code: c_int
    """The raw `ustore_change_kind_t` value the ABI exchanges."""
    comptime WRITE = Self(0)
    """Wrote the whole value."""
    comptime REMOVAL = Self(1)
    """Removed the key."""
    comptime CHANGE = Self(2)
    """Changed part of the value."""


@fieldwise_init
struct IngestOrder(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """In what order an ingest's rows arrive, `ustore_ingest_order_t`."""

    var code: c_int
    """The raw `ustore_ingest_order_t` value the ABI exchanges."""
    comptime SORTED = Self(0)
    """Keys strictly ascend across every append."""
    comptime UNSORTED = Self(1)
    """Keys arrive in any order and may repeat, the last row of a key winning."""


@fieldwise_init
struct Admission(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Whether a predicate keeps a listed key or passes over it, `ustore_admission_t`."""

    var code: c_int
    """The raw `ustore_admission_t` value the ABI exchanges."""
    comptime REJECT = Self(0)
    """Pass over the key."""
    comptime ADMIT = Self(1)
    """Keep the key."""


@fieldwise_init
struct PredicateCost(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """How costly one predicate call is, which decides where in a scan it is asked, `ustore_predicate_cost_t`."""

    var code: c_int
    """The raw `ustore_predicate_cost_t` value the ABI exchanges."""
    comptime CHEAP = Self(0)
    """Asked once per page of listed keys, before patterns or filters read any value."""
    comptime EXPENSIVE = Self(1)
    """Asked once per page about the keys patterns and filters kept."""


# endregion Enumerations

# region Predicates


def _each_predicate[
    T: AnyType, judge: def(Key, Pointer[T, ImmUntrackedOrigin]) thin -> Bool
](
    keys: Pointer[Key, MutAnyOrigin],
    admissions: Pointer[Admission, MutAnyOrigin],
    count: c_size_t,
    state: Pointer[T, ImmUntrackedOrigin],
) abi("C"):
    """The C callback of one per-key handler, asking it about every key of the page in turn; it reads `state` only,
    since the executor's threads may call it concurrently."""
    for position in range(Int(count)):
        admissions[unsafe_offset=position] = Admission.ADMIT if judge(
            keys[unsafe_offset=position], state
        ) else Admission.REJECT


def _batch_predicate[
    T: AnyType,
    judge: def(Span[Key, MutAnyOrigin], Span[Admission, MutAnyOrigin], Pointer[T, ImmUntrackedOrigin]) thin -> None,
](
    keys: Pointer[Key, MutAnyOrigin],
    admissions: Pointer[Admission, MutAnyOrigin],
    count: c_size_t,
    state: Pointer[T, ImmUntrackedOrigin],
) abi("C"):
    """The C callback of one batch handler, instantiated per handler since a capturing closure cannot cross; it
    reads `state` only, since the executor's threads may call it concurrently."""
    judge(
        Span[Key, MutAnyOrigin](unsafe_ptr=keys, length=Int(count)),
        Span[Admission, MutAnyOrigin](unsafe_ptr=admissions, length=Int(count)),
        state,
    )


@fieldwise_init
struct Predicate[origin: ImmOrigin = ImmUntrackedOrigin](Defaultable, ImplicitlyCopyable):
    """The caller's verdict on the keys a scan lists, `ustore_predicate_t`, always asked on the host, as a
    scan on a device executor lists its pages there too.

    It fills each admission with `Admission.REJECT` first, and may be called concurrently from the executor's
    threads, so a handler reads its state and never writes it.

    Parameters:
        origin: The handler's state, which Mojo frees after the scan, or the cursor, holding the predicate.
    """

    var callback: Address
    """The handler's C entry point; `NULL_ADDRESS` admits every key."""
    var state: Address
    """Forwarded into every call."""
    var cost: PredicateCost
    """Where in a scan the handler is asked."""

    def __init__(out self):
        """No handler: every key is admitted."""
        self = Self(NULL_ADDRESS, NULL_ADDRESS, PredicateCost.CHEAP)

    @staticmethod
    def each[
        T: AnyType, state_origin: Origin, //, judge: def(Key, Pointer[T, ImmUntrackedOrigin]) thin -> Bool
    ](state: Pointer[T, state_origin]) -> Predicate[ImmOrigin(state_origin)]:
        """Asks the cheap `judge` about every listed key, one at a time, before patterns or filters read any value.

        Parameters:
            T: What `state` points at, inferred from it.
            state_origin: The state's origin, inferred with it.
            judge: Whether one key is admitted, called with the key and `state`, which it only reads.

        Args:
            state: Forwarded into every call.
        """
        var callback = _each_predicate[T, judge]
        return Predicate[ImmOrigin(state_origin)](
            Pointer(to=callback).unsafe_bitcast[Int]()[], Int(state), PredicateCost.CHEAP
        )

    @staticmethod
    def batch[
        T: AnyType,
        state_origin: Origin,
        //,
        judge: def(Span[Key, MutAnyOrigin], Span[Admission, MutAnyOrigin], Pointer[T, ImmUntrackedOrigin]) thin -> None,
    ](state: Pointer[T, state_origin], cost: PredicateCost = PredicateCost.EXPENSIVE) -> Predicate[
        ImmOrigin(state_origin)
    ]:
        """Asks `judge` about every page of listed keys, which writes one admission per key; an expensive
        one is asked about the keys patterns and filters kept, unless told it is cheap.

        Parameters:
            T: What `state` points at, inferred from it.
            state_origin: The state's origin, inferred with it.
            judge: Called with the page's keys, their admissions to write, and `state`, which it only reads.

        Args:
            state: Forwarded into every call.
            cost: Where in a scan the handler is asked.
        """
        var callback = _batch_predicate[T, judge]
        return Predicate[ImmOrigin(state_origin)](Pointer(to=callback).unsafe_bitcast[Int]()[], Int(state), cost)

    def arguments(self) -> Predicate[ImmUntrackedOrigin]:
        """The predicate with its view erased, as the C layout names it."""
        return {self.callback, self.state, self.cost}


# endregion Predicates

# region Scopes


@fieldwise_init
struct Scope(ImplicitlyCopyable):
    """What a receiver hands every call it routes: the engine, the database, the executor, and what reads
    see and writes join. Binding-only."""

    var library: Library
    """The loaded engine."""
    var database: Address
    """The `ustore_database_t`."""
    var executor: Address
    """The `ustore_executor_t` calls run on; null runs them on the calling thread."""
    var view: Address
    """The `ustore_view_t` reads see; null is the head."""
    var transaction: Address
    """The `ustore_transaction_t` writes join; null writes at the head."""
    var snapshot: Address
    """The `ustore_snapshot_t` listings read and saves write out; null is the head."""
    var watch: Watch
    """Whether the transaction records the keys writes touch."""


trait Receiver:
    """A handle, or one bound to an executor, whose verbs all route through one scope. Binding-only."""

    comptime _viewed: type_of(ImmUntrackedOrigin._mlir_origin)
    """The origin of `viewed` as the compiler holds it, since a trait cannot declare an `ImmOrigin`."""
    comptime viewed = ImmOrigin[_mlir_origin=Self._viewed]()
    """What the receiver views, which everything it makes names beside the receiver: Mojo keeps alive
    what an origin names, but not what the types of those values name."""

    def _scope(self) -> Scope:
        """What the receiver addresses and the executor its calls run on."""
        ...


# endregion Scopes

# region Database Arguments


@fieldwise_init
struct DataDirectory[origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable):
    """A directory the data files may occupy, with the bytes they may take there, `ustore_data_directory_t`.

    Parameters:
        origin: The viewed path, kept alive for as long as the entry is used.
    """

    var path: BytesView[Self.origin]
    """The directory, which must exist; on NVMe also a raw device from a base."""
    var max_bytes: c_size_t
    """Bytes the files may take there; zero is unlimited on RocksDB and the whole medium on NVMe."""


@fieldwise_init
struct DatabaseNvmeOptions(Defaultable, ImplicitlyCopyable):
    """The sizes an NVMe database opens with, where every zero keeps the engine's default. Binding-only."""

    var memory_limit: c_size_t
    """Bytes of host memory the engine may pin and cache."""
    var transaction_max_bytes: c_size_t
    """Bytes a transaction may buffer before it must commit."""
    var transaction_max_deltas: c_size_t
    """Deltas a transaction may buffer before it must commit."""
    var collection_concurrency_limit: c_size_t
    """Operations that may run on one collection at once."""
    var collection_cache_limit: c_size_t
    """Bytes of values each collection may cache."""
    var collection_memory_runs_max_bytes: c_size_t
    """Bytes of memory runs a collection holds before level 0 flushes."""
    var collection_memory_runs_max_deltas: c_size_t
    """Deltas of memory runs a collection holds before level 0 flushes."""
    var collection_level_enlarge_factor: c_size_t
    """How many times larger each level is than the one above it."""
    var collection_value_size: c_size_t
    """Bytes of every value of a collection whose values share one size, or zero."""
    var collection_value_max_size: c_size_t
    """Bytes of the largest value of a collection whose values vary in size."""
    var cpu_class_ceiling: CPUClass
    """The newest class the database may confine its waits, atomics and string kernels to, narrowed to what the CPU runs, so a class it lacks is never refused; `UNKNOWN` sets none."""
    var commit_conflicts_limit: c_size_t
    """Conflicts a commit of the database's own absorbs before it answers `WRITE_CONFLICT`; zero derives 12 per logical core."""

    def __init__(out self):
        """Every engine default."""
        self = Self(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, CPUClass.UNKNOWN, 0)


@fieldwise_init
struct DatabaseInitRamArguments(ImplicitlyCopyable):
    """`ustore_database_init_ram_t`."""

    var database: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var isolation: Isolation
    var cpu_class_ceiling: CPUClass
    var memory_limit: c_size_t
    var commit_conflicts_limit: c_size_t


@fieldwise_init
struct DatabaseOpenRamArguments(ImplicitlyCopyable):
    """`ustore_database_open_ram_t`."""

    var database: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var directory: BytesViewArguments
    var isolation: Isolation
    var cpu_class_ceiling: CPUClass
    var memory_limit: c_size_t
    var commit_conflicts_limit: c_size_t


@fieldwise_init
struct DatabaseOpenRocksdbArguments(ImplicitlyCopyable):
    """`ustore_database_open_rocksdb_t`, and `ustore_database_view_rocksdb_t` with the same layout."""

    var database: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var directory: BytesViewArguments
    var data_directories: Address
    var data_directories_count: c_size_t
    var cpu_class_ceiling: CPUClass
    var memory_limit: c_size_t
    var background_threads: c_size_t


@fieldwise_init
struct DatabaseOpenLeveldbArguments(ImplicitlyCopyable):
    """`ustore_database_open_leveldb_t`."""

    var database: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var directory: BytesViewArguments
    var cpu_class_ceiling: CPUClass
    var memory_limit: c_size_t
    var background_threads: c_size_t


@fieldwise_init
struct DatabaseOpenNvmeArguments(ImplicitlyCopyable):
    """`ustore_database_open_nvme_t`."""

    var database: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var directory: BytesViewArguments
    var data_directories: Address
    var data_directories_count: c_size_t
    var compactions: Address
    var memory_limit: c_size_t
    var transaction_max_bytes: c_size_t
    var transaction_max_deltas: c_size_t
    var collection_concurrency_limit: c_size_t
    var collection_cache_limit: c_size_t
    var collection_memory_runs_max_bytes: c_size_t
    var collection_memory_runs_max_deltas: c_size_t
    var collection_level_enlarge_factor: c_size_t
    var collection_value_size: c_size_t
    var collection_value_max_size: c_size_t
    var cpu_class_ceiling: CPUClass
    var commit_conflicts_limit: c_size_t


@fieldwise_init
struct DatabaseViewNvmeArguments(ImplicitlyCopyable):
    """`ustore_database_view_nvme_t`."""

    var database: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var directory: BytesViewArguments
    var data_directories: Address
    var data_directories_count: c_size_t
    var memory_limit: c_size_t
    var collection_concurrency_limit: c_size_t
    var collection_cache_limit: c_size_t
    var cpu_class_ceiling: CPUClass


@fieldwise_init
struct Capabilities(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Capabilities an engine reports, `ustore_capabilities_t`, as flags."""

    var code: c_int
    """The raw flags."""
    comptime TRANSACTIONS = Self(1)
    """The engine supports transactions."""
    comptime SNAPSHOTS = Self(4)
    """The engine supports snapshots."""
    comptime SAVES_SNAPSHOTS = Self(8)
    """The engine writes a snapshot out as a database of its own, through `Snapshot.save`."""

    def contains(self, other: Self) -> Bool:
        """Whether every flag `other` names is set."""
        return self.code & other.code == other.code


@fieldwise_init
struct DatabaseDescription(Defaultable, Deferrable, ImplicitlyCopyable):
    """What an open database reports about itself in one call, `ustore_database_description_t`."""

    comptime Written = DatabaseDescription
    var capabilities: Capabilities
    """The capabilities of the engine."""
    var engine: Engine
    """The engine serving the database."""
    var isolation: Isolation
    """How transactions see each other."""
    var cpu_class: CPUClass
    """The CPU class the engine's calls run as, picked at open under the ceiling; `UNKNOWN` for RocksDB and LevelDB."""
    var keys: c_size_t
    """Keys across every collection, the engine's estimate."""
    var memory_bytes: c_size_t
    """Bytes of memory the engine holds for the data."""
    var disk_bytes: c_size_t
    """Bytes the files of the database take on disk."""
    var unpinned_staging_bytes: c_size_t
    """Bytes of the NVMe engine's io_uring arena the locked-memory cap refused to pin, so each request pins its own."""
    var requests_across_registered_slots: c_size_t
    """Requests the NVMe engine sent unpinned while its arena was pinned, as each crossed a gibibyte of it."""
    var commit_conflicts_limit: c_size_t
    """Conflicts a commit of the database's own absorbs before it fails, as its open named or derived them; zero off RAM and NVMe."""

    def __init__(out self):
        """Zeroes every field, which is what a failed report leaves."""
        self = Self(Capabilities(0), Engine.RAM, Isolation.STRICT_SERIALIZABLE, CPUClass.UNKNOWN, 0, 0, 0, 0, 0, 0)

    def __init__(out self, arena: Address, generation: Int, written: DatabaseDescription, count: Int):
        """Adopts the description a call wrote."""
        self = written


@fieldwise_init
struct DatabaseDescribeArguments(Arguments):
    """`ustore_database_describe_t`."""

    comptime Written = DatabaseDescription
    comptime symbol: StaticString = "ustore_database_describe"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var description: Optional[Pointer[DatabaseDescription, MutUntrackedOrigin]]

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[DatabaseDescription, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, written)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().database_describe


@fieldwise_init
struct DatabaseClearArguments(Arguments):
    """`ustore_database_clear_t`."""

    comptime Written = Unwritten
    comptime symbol: StaticString = "ustore_database_clear"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var mode: DropMode

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Unwritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, self.mode)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().database_clear


@fieldwise_init
struct DatabaseCompactArguments(Arguments):
    """`ustore_database_compact_t`."""

    comptime Written = Unwritten
    comptime symbol: StaticString = "ustore_database_compact"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var progress: Progress[MutUntrackedOrigin]
    var plan: Optional[Pointer[Address, MutUntrackedOrigin]]
    var phase: Optional[Pointer[PhaseProgress, MutUntrackedOrigin]]

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Unwritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, self.progress, self.plan, self.phase)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().database_compact

    @staticmethod
    def of[
        plan_database: ImmOrigin, plan_origin: MutOrigin, phase_origin: MutOrigin, //
    ](
        completion: Completion,
        progress: Progress[MutUntrackedOrigin],
        plan: Optional[Pointer[DatabaseCompactPlan[plan_database], plan_origin]],
        phase: Optional[Pointer[PhaseProgress, phase_origin]],
    ) -> Self:
        """The arguments with the plan's handle slot and the phase slot the caller owns, either one absent."""
        var plan_slot: Optional[Pointer[Address, MutUntrackedOrigin]] = None
        if case .some(pointer) = plan:
            plan_slot = Pointer(to=pointer[].address).unsafe_origin_cast[MutUntrackedOrigin]()
        return Self(NULL_ADDRESS, NULL_ADDRESS, None, completion, progress, plan_slot, _caller_slot(phase))


struct DatabaseCompactPlan[origin: ImmOrigin](Movable):
    """One compaction in flight, `ustore_database_compact_plan_t`. Binding-only.

    Owned by the caller and passed to `compact`, it opens on the first call, stays live past a cancel,
    continues from the unit it stopped at on every later call, on any host executor, and is freed when it
    goes out of scope, which opens its database to another compaction.

    Parameters:
        origin: The database the plan compacts, which Mojo then frees after the plan.
    """

    var library: Library
    """The loaded engine."""
    var address: Address
    """The opaque handle, `NULL_ADDRESS` until a compaction opens it."""
    var opened_on: Address
    """The database that made it, whose calls alone take it, as the library trusts its caller with that."""

    def __init__(out self, ref[Self.origin] database: Database):
        """A plan no compaction opened yet, for `database`, which Mojo then frees after it."""
        self.library = database.library
        self.address = NULL_ADDRESS
        self.opened_on = database.address

    def __deinit__(deinit self):
        """Frees the plan, keeping what it compacted. Calls `ustore_database_compact_plan_free`."""
        self.library.symbols().database_compact_plan_free(self.address)
        _ = self.library^

    def _on(self, scope: Scope) raises Error:
        """Refuses a receiver of another database."""
        if self.opened_on != scope.database:
            raise Error(Status.INVALID_ARGUMENT, "the plan belongs to another database")


@fieldwise_init
struct DatabaseFlushArguments(Arguments):
    """`ustore_database_flush_t`."""

    comptime Written = Unwritten
    comptime symbol: StaticString = "ustore_database_flush"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Unwritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().database_flush


# endregion Database Arguments

# region Snapshot Arguments


@fieldwise_init
struct SnapshotInitArguments(ImplicitlyCopyable):
    """`ustore_snapshot_init_t`."""

    var snapshot: Optional[Pointer[Address, MutUntrackedOrigin]]
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var read_stamp: Optional[Pointer[Stamp, MutUntrackedOrigin]]


@fieldwise_init
struct SnapshotSaveArguments(Arguments):
    """`ustore_snapshot_save_t`."""

    comptime Written = Unwritten
    comptime symbol: StaticString = "ustore_snapshot_save"
    var snapshot: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var path: BytesViewArguments
    var progress: Progress[MutUntrackedOrigin]

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Unwritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.snapshot, scope.executor, outcome, completion, self.path, self.progress)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().snapshot_save


# endregion Snapshot Arguments

# region Collection Arguments


@fieldwise_init
struct CollectionListWritten(Defaultable, ImplicitlyCopyable):
    """The outputs `ustore_collection_list` writes, at one stable address."""

    var collections: Address
    var modalities: Address
    var names: StringsViewArguments
    var written: c_size_t

    def __init__(out self):
        """Nothing written, which is what a failed call leaves."""
        self = Self(NULL_ADDRESS, NULL_ADDRESS, StringsViewArguments(), 0)


@fieldwise_init
struct CollectionListArguments(Arguments):
    """`ustore_collection_list_t`."""

    comptime Written = CollectionListWritten
    comptime symbol: StaticString = "ustore_collection_list"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var snapshot: Address
    var collections: Optional[Pointer[Address, MutUntrackedOrigin]]
    var modalities: Optional[Pointer[Address, MutUntrackedOrigin]]
    var names: Optional[Pointer[StringsViewArguments, MutUntrackedOrigin]]
    var written: Optional[Pointer[c_size_t, MutUntrackedOrigin]]
    var arena: Address

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[CollectionListWritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(
            scope.database,
            scope.executor,
            outcome,
            completion,
            scope.snapshot,
            Pointer(to=written[].collections),
            Pointer(to=written[].modalities),
            Pointer(to=written[].names),
            Pointer(to=written[].written),
            arena,
        )

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().collection_list


@fieldwise_init
struct CollectionList[origin: ImmOrigin](Deferrable, Sized):
    """The collections of a database, read in place from the arena a listing views.

    Parameters:
        origin: The arena the listing lives in, which this result views.
    """

    comptime Written = CollectionListWritten
    var arena: Pointer[Arena[ImmUntrackedOrigin], Self.origin]
    """The arena holding the listing."""
    var generation: Int
    """The arena's call the listing came from."""
    var written: CollectionListWritten
    """The views the engine wrote."""

    def __init__(out self, arena: Address, generation: Int, written: CollectionListWritten, count: Int):
        self.arena = Pointer[Arena[ImmUntrackedOrigin], Self.origin](unsafe_from_address=arena)
        self.generation = generation
        self.written = written

    def __len__(self) -> Int:
        """The collections listed."""
        return Int(self.written.written)

    def collections(self) raises Error -> Span[CollectionID, Self.origin]:
        """The identifiers of the collections."""
        _readable(self.arena, self.generation, "CollectionList.collections")
        return _in_arena[CollectionID, Self.origin](self.written.collections, len(self))

    def modalities(self) raises Error -> Span[Modality, Self.origin]:
        """What every collection holds."""
        _readable(self.arena, self.generation, "CollectionList.modalities")
        return _in_arena[Modality, Self.origin](self.written.modalities, len(self))

    def names(self) -> Tape[Self.origin]:
        """The names, in the order of the identifiers, empty for a collection without one."""
        return Tape[Self.origin](self.arena, self.generation, self.written.names, len(self))


@fieldwise_init
struct CollectionCreateArguments(Arguments):
    """`ustore_collection_create_t`."""

    comptime Written = CollectionID
    comptime symbol: StaticString = "ustore_collection_create"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var name: BytesViewArguments
    var modality: Modality
    var collection: Optional[Pointer[CollectionID, MutUntrackedOrigin]]

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[CollectionID, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, self.name, self.modality, written)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().collection_create


@fieldwise_init
struct CollectionFindWritten(Defaultable, ImplicitlyCopyable):
    """The outputs `ustore_collection_find` writes, at one stable address."""

    var presences: Address
    var collections: Address
    var modalities: Address

    def __init__(out self):
        """Nothing written, which is what a failed call leaves."""
        self = Self(NULL_ADDRESS, NULL_ADDRESS, NULL_ADDRESS)


@fieldwise_init
struct CollectionFindArguments(Arguments):
    """`ustore_collection_find_t`."""

    comptime Written = CollectionFindWritten
    comptime symbol: StaticString = "ustore_collection_find"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var snapshot: Address
    var count: c_size_t
    var names: StringsViewArguments
    var presences: Optional[Pointer[Address, MutUntrackedOrigin]]
    var collections: Optional[Pointer[Address, MutUntrackedOrigin]]
    var modalities: Optional[Pointer[Address, MutUntrackedOrigin]]
    var arena: Address

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[CollectionFindWritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(
            scope.database,
            scope.executor,
            outcome,
            completion,
            scope.snapshot,
            self.count,
            self.names,
            Pointer(to=written[].presences),
            Pointer(to=written[].collections),
            Pointer(to=written[].modalities),
            arena,
        )

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().collection_find


@fieldwise_init
struct CollectionsFound[origin: ImmOrigin](Deferrable, Sized):
    """The collections a batch of names address, read in place from the arena a find views.

    Parameters:
        origin: The arena the answers live in, which this result views.
    """

    comptime Written = CollectionFindWritten
    var arena: Pointer[Arena[ImmUntrackedOrigin], Self.origin]
    """The arena holding the answers."""
    var generation: Int
    """The arena's call the answers came from."""
    var written: CollectionFindWritten
    """The views the engine wrote."""
    var count: Int
    """Names the call resolved."""

    def __init__(out self, arena: Address, generation: Int, written: CollectionFindWritten, count: Int):
        self.arena = Pointer[Arena[ImmUntrackedOrigin], Self.origin](unsafe_from_address=arena)
        self.generation = generation
        self.written = written
        self.count = count

    def __len__(self) -> Int:
        """The names resolved."""
        return self.count

    def present(self, index: Int) raises Error -> Bool:
        """Whether a collection holds name `index`."""
        _readable(self.arena, self.generation, "CollectionsFound.present")
        return _bit(self.written.presences, index)

    def collection(self, index: Int) raises Error -> CollectionID:
        """The identifier name `index` addresses, nil where none does."""
        return _entry[CollectionID](
            self.arena, self.generation, self.written.collections, self.count, index, "CollectionsFound.collection"
        )

    def collections(self) raises Error -> Span[CollectionID, Self.origin]:
        """The identifier every name addresses, nil where none does."""
        _readable(self.arena, self.generation, "CollectionsFound.collections")
        return _in_arena[CollectionID, Self.origin](self.written.collections, self.count)

    def modality(self, index: Int) raises Error -> Modality:
        """What the collection of name `index` holds, `NONE` where no collection is."""
        return _entry[Modality](
            self.arena, self.generation, self.written.modalities, self.count, index, "CollectionsFound.modality"
        )

    def modalities(self) raises Error -> Span[Modality, Self.origin]:
        """What every addressed collection holds, `NONE` where no collection is."""
        _readable(self.arena, self.generation, "CollectionsFound.modalities")
        return _in_arena[Modality, Self.origin](self.written.modalities, self.count)


@fieldwise_init
struct CollectionDropArguments(Arguments):
    """`ustore_collection_drop_t`."""

    comptime Written = Unwritten
    comptime symbol: StaticString = "ustore_collection_drop"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var collection: CollectionID
    var mode: DropMode

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Unwritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, self.collection, self.mode)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().collection_drop


# endregion Collection Arguments

# region Transaction Arguments


@fieldwise_init
struct Reset(Defaultable, Deferrable, ImplicitlyCopyable):
    """The handle a transaction reset reads and keeps, at one stable address; its result holds nothing."""

    comptime Written = Reset
    var transaction: Address
    """The transaction to reset, kept whatever the outcome."""

    def __init__(out self):
        """No handle."""
        self.transaction = NULL_ADDRESS

    def __init__(out self, arena: Address, generation: Int, written: Reset, count: Int):
        """Adopts the handle the reset kept."""
        self.transaction = written.transaction


@fieldwise_init
struct TransactionInitArguments(Arguments):
    """`ustore_transaction_init_t`, which begins a transaction or resets one in place."""

    comptime Written = Reset
    comptime symbol: StaticString = "ustore_transaction_init"
    var transaction: Optional[Pointer[Address, MutUntrackedOrigin]]
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Reset, MutUntrackedOrigin],
        arena: Address,
    ):
        written[].transaction = scope.transaction
        self = Self(Pointer(to=written[].transaction), scope.database, scope.executor, outcome, completion)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().transaction_init


@fieldwise_init
struct TransactionStageArguments(Arguments):
    """`ustore_transaction_stage_t`."""

    comptime Written = Stamp
    comptime symbol: StaticString = "ustore_transaction_stage"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var transaction: Address
    var read_stamp: Optional[Pointer[Stamp, MutUntrackedOrigin]]

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Stamp, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, scope.transaction, written)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().transaction_stage


@fieldwise_init
struct TransactionCommitArguments(Arguments):
    """`ustore_transaction_commit_t`."""

    comptime Written = Stamp
    comptime symbol: StaticString = "ustore_transaction_commit"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var transaction: Address
    var commit_stamp: Optional[Pointer[Stamp, MutUntrackedOrigin]]
    var durability: Durability

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Stamp, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, scope.transaction, written, self.durability)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().transaction_commit


@fieldwise_init
struct TransactionRollbackArguments(Arguments):
    """`ustore_transaction_rollback_t`."""

    comptime Written = Unwritten
    comptime symbol: StaticString = "ustore_transaction_rollback"
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var transaction: Address

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Unwritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(scope.database, scope.executor, outcome, completion, scope.transaction)

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().transaction_rollback


# endregion Transaction Arguments

# region Change Arguments


@fieldwise_init
struct ChangesCursorInitArguments(ImplicitlyCopyable):
    """`ustore_changes_cursor_init_t`."""

    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var collection: CollectionID
    var since_stamp: UInt64
    var cursor: Optional[Pointer[Address, MutUntrackedOrigin]]


@fieldwise_init
struct ChangesWritten(Defaultable, ImplicitlyCopyable):
    """The outputs `ustore_changes_cursor_next` writes, at one stable address."""

    var count: c_size_t
    var keys: Address
    var stamps: Address
    var kinds: Address
    var values: StringsViewArguments

    def __init__(out self):
        """Nothing written, which is what a failed call leaves."""
        self = Self(0, NULL_ADDRESS, NULL_ADDRESS, NULL_ADDRESS, StringsViewArguments())


@fieldwise_init
struct ChangesCursorNextArguments(Arguments):
    """`ustore_changes_cursor_next_t`."""

    comptime Written = ChangesWritten
    comptime symbol: StaticString = "ustore_changes_cursor_next"
    var cursor: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var wanted: c_size_t
    var count: Optional[Pointer[c_size_t, MutUntrackedOrigin]]
    var keys: Optional[Pointer[Address, MutUntrackedOrigin]]
    var stamps: Optional[Pointer[Address, MutUntrackedOrigin]]
    var kinds: Optional[Pointer[Address, MutUntrackedOrigin]]
    var values: Optional[Pointer[StringsViewArguments, MutUntrackedOrigin]]
    var arena: Address
    var with_values: Bool

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[ChangesWritten, MutUntrackedOrigin],
        arena: Address,
    ):
        self = Self(
            self.cursor,
            scope.executor,
            outcome,
            completion,
            self.wanted,
            Pointer(to=written[].count),
            Pointer(to=written[].keys),
            Pointer(to=written[].stamps),
            Pointer(to=written[].kinds),
            _slot(self.with_values, Pointer(to=written[].values)),
            arena,
            self.with_values,
        )

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        return library.symbols().changes_cursor_next


@fieldwise_init
struct Changes[origin: ImmOrigin](Deferrable, Sized):
    """The changes one pull of a feed yielded, oldest first, read in place from the arena it views.

    Parameters:
        origin: The arena the changes live in, which this result views.
    """

    comptime Written = ChangesWritten
    var arena: Pointer[Arena[ImmUntrackedOrigin], Self.origin]
    """The arena holding the changes."""
    var generation: Int
    """The arena's call the changes came from."""
    var written: ChangesWritten
    """The views the engine wrote."""

    def __init__(out self, arena: Address, generation: Int, written: ChangesWritten, count: Int):
        self.arena = Pointer[Arena[ImmUntrackedOrigin], Self.origin](unsafe_from_address=arena)
        self.generation = generation
        self.written = written

    def __len__(self) -> Int:
        """The changes yielded, zero at the newest commit."""
        return Int(self.written.count)

    def keys(self) raises Error -> Span[Key, Self.origin]:
        """The key of every change."""
        _readable(self.arena, self.generation, "Changes.keys")
        return _in_arena[Key, Self.origin](self.written.keys, len(self))

    def stamps(self) raises Error -> Span[Stamp, Self.origin]:
        """The stamp every change was committed at."""
        _readable(self.arena, self.generation, "Changes.stamps")
        return _in_arena[Stamp, Self.origin](self.written.stamps, len(self))

    def kinds(self) raises Error -> Span[ChangeKind, Self.origin]:
        """What every change did."""
        _readable(self.arena, self.generation, "Changes.kinds")
        return _in_arena[ChangeKind, Self.origin](self.written.kinds, len(self))

    def values(self) -> Tape[Self.origin]:
        """The bytes every change holds, empty for a removal or when the pull skipped them."""
        return Tape[Self.origin](self.arena, self.generation, self.written.values, len(self))


struct ChangesCursor[origin: ImmOrigin](Movable):
    """A feed of the changes committed to one collection after a stamp, oldest first, freed when it goes out
    of scope. It pins its stamp until then, and goes before its database.

    Parameters:
        origin: The receiver it was opened through and the handles that one views, so Mojo frees the
            cursor first.
    """

    var library: Library
    """The loaded engine."""
    var address: Address
    """The `ustore_changes_cursor_t`."""

    def __init__(out self, *, library: Library, address: Address):
        """Adopts a feed the engine just opened."""
        self.library = library
        self.address = address

    def __deinit__(deinit self):
        """Frees the feed, releasing its stamp. Calls `ustore_changes_cursor_free`."""
        self.library.symbols().changes_cursor_free(self.address)
        _ = self.library^

    def next(
        self, executor: Executor, mut arena: Arena, wanted: Int, values: Bool = True
    ) raises Error -> Changes[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))]:
        """Pulls up to `wanted` next changes, with their values when asked. Calls `ustore_changes_cursor_next`.

        Args:
            executor: The executor the pull runs on.
            arena: The arena to rewind and refill, which the result views.
            wanted: Most changes the pull yields.
            values: Whether the bytes every change holds come too.

        Raises:
            `Error` if the collection was dropped meanwhile.
        """
        return _block(
            Scope(self.library, NULL_ADDRESS, executor.address, NULL_ADDRESS, NULL_ADDRESS, NULL_ADDRESS, Watch.KEYS),
            _Crossing[
                ChangesCursorNextArguments,
                Changes[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
                ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
                ImmUntrackedOrigin,
            ](
                ChangesCursorNextArguments(
                    self.address,
                    NULL_ADDRESS,
                    None,
                    Completion.BLOCKING,
                    c_size_t(wanted),
                    None,
                    None,
                    None,
                    None,
                    None,
                    NULL_ADDRESS,
                    values,
                ),
                arena._pointer(),
                0,
            ),
        )


# endregion Change Arguments

# region Ingests


@fieldwise_init
struct IngestInitArguments(ImplicitlyCopyable):
    """`ustore_ingest_init_t`."""

    var ingest: Optional[Pointer[Address, MutUntrackedOrigin]]
    var database: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var collection: CollectionID
    var order: IngestOrder


@fieldwise_init
struct IngestAppendArguments(ImplicitlyCopyable):
    """`ustore_ingest_append_t`."""

    var ingest: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var count: c_size_t
    var keys: StridedArguments
    var values: StringsViewArguments
    var sources: StridedArguments
    var targets: StridedArguments
    var edges: StridedArguments


@fieldwise_init
struct IngestFinishArguments(ImplicitlyCopyable):
    """`ustore_ingest_finish_t`."""

    var ingest: Address
    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var completion: Completion
    var durability: Durability
    var commit_stamp: Optional[Pointer[Stamp, MutUntrackedOrigin]]


struct Ingest[origin: ImmOrigin](Movable):
    """An ingest under way into one collection, landing every row appended as one commit of its own, freed
    when it goes out of scope, before its database. Its calls run on the calling thread, one at a time.

    Parameters:
        origin: The database it belongs to, which Mojo then frees after it.
    """

    var library: Library
    """The loaded engine."""
    var address: Address
    """The `ustore_ingest_t`."""

    def __init__(out self, *, library: Library, address: Address):
        """Adopts an ingest the engine just opened."""
        self.library = library
        self.address = address

    def __deinit__(deinit self):
        """Frees the ingest, dropping every row of an unfinished one. Calls `ustore_ingest_free`."""
        self.library.symbols().ingest_free(self.address)
        _ = self.library^

    def append[
        keys_origin: ImmOrigin,
        values_origin: ImmOrigin,
        sources_origin: ImmOrigin,
        targets_origin: ImmOrigin,
        edges_origin: ImmOrigin,
        //,
    ](
        self,
        keys: KeysView[keys_origin] = KeysView(),
        values: StringsView[values_origin] = StringsView(),
        sources: KeysView[sources_origin] = KeysView(),
        targets: KeysView[targets_origin] = KeysView(),
        edges: KeysView[edges_origin] = KeysView(),
    ) raises Error:
        """Hands the ingest one batch of rows, copied before the call returns. Calls `ustore_ingest_append`.

        Blobs, documents and pages take `keys` and `values`, strings take their strings as `values` and
        the keys they map onto as `keys`, and edges take `sources`, `targets` and optionally `edges`.

        Raises:
            `Error` if a view the modality needs is missing, a key breaks a sorted order, or a `finish` was
            refused over a staged key.
        """
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        var count = _tasks(keys.tasks(), values.tasks(), sources.tasks(), targets.tasks(), edges.tasks())
        _cross(
            IngestAppendArguments(
                self.address,
                NULL_ADDRESS,
                outcome,
                Completion.BLOCKING,
                c_size_t(count),
                keys.arguments(),
                values.arguments(),
                sources.arguments(),
                targets.arguments(),
                edges.arguments(),
            ),
            self.library.symbols().ingest_append,
        )
        self.library._check(outcome.unsafe_origin_cast[MutAnyOrigin]()[], "ustore_ingest_append")

    def finish(self, durability: Durability = Durability.BUFFERED) raises Error -> Stamp:
        """Lands every row appended as one commit, answering its stamp. Calls `ustore_ingest_finish`.

        Raises:
            `Error` if the collection was dropped meanwhile, or with `WRITE_CONFLICT` while a staged transaction
            of the RAM or NVMe engine holds a key of the ingest, which keeps every row for another `finish`.
        """
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        var stamp = stack_allocation[1, Stamp]().unsafe_origin_cast[MutUntrackedOrigin]()
        stamp[] = Stamp()
        _cross(
            IngestFinishArguments(self.address, NULL_ADDRESS, outcome, Completion.BLOCKING, durability, stamp),
            self.library.symbols().ingest_finish,
        )
        self.library._check(outcome.unsafe_origin_cast[MutAnyOrigin]()[], "ustore_ingest_finish")
        return stamp.unsafe_origin_cast[MutAnyOrigin]()[]


# endregion Ingests

# region Handles


struct Database(BlobsVerbs, DatabaseVerbs, DocsVerbs, GraphVerbs, Movable, PagesVerbs, StringsVerbs):
    """An open database, closed when it goes out of scope; only `flush` and flushed commits make data durable,
    since closing does no I/O.

    Verbs called on the database run on the calling thread and address its head; `db.on(executor)`
    runs the same verbs blocking on an executor, and `db.deferred(executor)` submits them there. Every
    transaction, snapshot and cursor of it is freed first, as the database stays allocated otherwise.
    """

    comptime _viewed = ImmUntrackedOrigin._mlir_origin
    var library: Library
    """The loaded engine, held so its symbol table outlives every call made through the handle."""
    var address: Address
    """The opaque `ustore_database_t`."""

    def __init__(out self, *, library: Library, address: Address):
        """Adopts a handle the engine just opened."""
        self.library = library
        self.address = address

    @staticmethod
    def init_ram(
        executor: Executor,
        isolation: Isolation = Isolation.STRICT_SERIALIZABLE,
        cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN,
        commit_conflicts_limit: Int = 0,
    ) raises Error -> Self:
        """Starts an empty database of the in-memory engine, which persists nowhere. Calls `ustore_database_init_ram`.

        Args:
            executor: The executor the open runs on; it also supplies its engine.
            isolation: How transactions see each other.
            cpu_class_ceiling: The newest class the database may confine its kernels to, narrowed to what the CPU runs, so a class it lacks is never refused; `UNKNOWN` sets none.
            commit_conflicts_limit: Conflicts a commit of the database's own absorbs before it answers `WRITE_CONFLICT`; zero derives 12 per logical core.

        Raises:
            `Error` with `INVALID_ARGUMENT` if no class takes the ceiling, or `UNSUPPORTED` if the build compiled
            no class under it on this CPU.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            DatabaseInitRamArguments(
                created,
                executor.address,
                outcome,
                Completion.BLOCKING,
                isolation,
                cpu_class_ceiling,
                c_size_t(0),
                c_size_t(commit_conflicts_limit),
            ),
            executor.library.symbols().database_init_ram,
        )
        return Self(
            library=executor.library, address=_created(executor.library, outcome, created, "ustore_database_init_ram")
        )

    @staticmethod
    def open_ram[
        directory_origin: ImmOrigin, //
    ](
        executor: Executor,
        directory: StringSpan[directory_origin],
        isolation: Isolation = Isolation.STRICT_SERIALIZABLE,
        cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN,
        commit_conflicts_limit: Int = 0,
    ) raises Error -> Self:
        """Serves a directory through the in-memory engine, loading its image and rewriting it on flushed
        commits and on `flush`, never on close, its own commits absorbing `commit_conflicts_limit` conflicts, or
        12 per logical core for zero. Calls `ustore_database_open_ram`.

        Raises:
            `Error` with `NOT_FOUND` if the directory does not exist, or `MALFORMED` for a corrupt image.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            DatabaseOpenRamArguments(
                created,
                executor.address,
                outcome,
                Completion.BLOCKING,
                BytesView.of(directory).arguments(),
                isolation,
                cpu_class_ceiling,
                c_size_t(0),
                c_size_t(commit_conflicts_limit),
            ),
            executor.library.symbols().database_open_ram,
        )
        return Self(
            library=executor.library, address=_created(executor.library, outcome, created, "ustore_database_open_ram")
        )

    @staticmethod
    def open_rocksdb[
        directory_origin: ImmOrigin, paths_origin: ImmOrigin, directories_origin: ImmOrigin, //
    ](
        executor: Executor,
        directory: StringSpan[directory_origin],
        data_directories: Span[DataDirectory[paths_origin], directories_origin] = Span[
            DataDirectory[paths_origin], directories_origin
        ](),
        cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN,
    ) raises Error -> Self:
        """Serves a directory through the RocksDB engine, creating the database when it holds none.
        Calls `ustore_database_open_rocksdb`.

        Raises:
            `Error` with `UNSUPPORTED` in a build without the engine.
        """
        return Self._rocksdb(
            executor,
            BytesView.of(directory).arguments(),
            Int(data_directories.unsafe_ptr()),
            len(data_directories),
            cpu_class_ceiling,
            False,
        )

    @staticmethod
    def view_rocksdb[
        directory_origin: ImmOrigin, paths_origin: ImmOrigin, directories_origin: ImmOrigin, //
    ](
        executor: Executor,
        directory: StringSpan[directory_origin],
        data_directories: Span[DataDirectory[paths_origin], directories_origin] = Span[
            DataDirectory[paths_origin], directories_origin
        ](),
        cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN,
    ) raises Error -> Self:
        """Serves a directory through the RocksDB engine, read-only. Calls `ustore_database_view_rocksdb`.

        Raises:
            `Error` with `UNSUPPORTED` in a build without the engine.
        """
        return Self._rocksdb(
            executor,
            BytesView.of(directory).arguments(),
            Int(data_directories.unsafe_ptr()),
            len(data_directories),
            cpu_class_ceiling,
            True,
        )

    @staticmethod
    def _rocksdb(
        executor: Executor,
        directory: BytesViewArguments,
        directories: Address,
        count: Int,
        cpu_class_ceiling: CPUClass,
        read_only: Bool,
    ) raises Error -> Self:
        """The open and the read-only view share one layout, differing only in the verb."""
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        var arguments = DatabaseOpenRocksdbArguments(
            created,
            executor.address,
            outcome,
            Completion.BLOCKING,
            directory,
            directories if count else NULL_ADDRESS,
            c_size_t(count),
            cpu_class_ceiling,
            c_size_t(0),
            c_size_t(0),
        )
        if read_only:
            _cross(arguments, executor.library.symbols().database_view_rocksdb)
            return Self(
                library=executor.library,
                address=_created(executor.library, outcome, created, "ustore_database_view_rocksdb"),
            )
        _cross(arguments, executor.library.symbols().database_open_rocksdb)
        return Self(
            library=executor.library,
            address=_created(executor.library, outcome, created, "ustore_database_open_rocksdb"),
        )

    @staticmethod
    def open_leveldb[
        directory_origin: ImmOrigin, //
    ](
        executor: Executor, directory: StringSpan[directory_origin], cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN
    ) raises Error -> Self:
        """Serves a directory through the LevelDB engine, creating the database when it holds none.
        Calls `ustore_database_open_leveldb`.

        Raises:
            `Error` with `UNSUPPORTED` in a build without the engine.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            DatabaseOpenLeveldbArguments(
                created,
                executor.address,
                outcome,
                Completion.BLOCKING,
                BytesView.of(directory).arguments(),
                cpu_class_ceiling,
                c_size_t(0),
                c_size_t(0),
            ),
            executor.library.symbols().database_open_leveldb,
        )
        return Self(
            library=executor.library,
            address=_created(executor.library, outcome, created, "ustore_database_open_leveldb"),
        )

    @staticmethod
    def open_nvme[
        directory_origin: ImmOrigin, paths_origin: ImmOrigin, directories_origin: ImmOrigin, //
    ](
        executor: Executor,
        directory: StringSpan[directory_origin],
        options: DatabaseNvmeOptions = DatabaseNvmeOptions(),
        data_directories: Span[DataDirectory[paths_origin], directories_origin] = Span[
            DataDirectory[paths_origin], directories_origin
        ](),
        compactions: Address = NULL_ADDRESS,
    ) raises Error -> Self:
        """Serves the database a manifest names through the NVMe engine, creating it when the manifest is
        absent. Calls `ustore_database_open_nvme`.

        Args:
            executor: The executor the open runs on, whose transport the database reads once.
            directory: The manifest, or the raw address of the database's first slot.
            options: The sizes the database opens with.
            data_directories: Further directories every run may land on.
            compactions: The address of a VRAM executor every merge runs on, read once; null merges on host threads.

        Raises:
            `Error` with `UNSUPPORTED` in a build without the engine.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        var count = len(data_directories)
        _cross(
            DatabaseOpenNvmeArguments(
                created,
                executor.address,
                outcome,
                Completion.BLOCKING,
                BytesView.of(directory).arguments(),
                Int(data_directories.unsafe_ptr()) if count else NULL_ADDRESS,
                c_size_t(count),
                compactions,
                options.memory_limit,
                options.transaction_max_bytes,
                options.transaction_max_deltas,
                options.collection_concurrency_limit,
                options.collection_cache_limit,
                options.collection_memory_runs_max_bytes,
                options.collection_memory_runs_max_deltas,
                options.collection_level_enlarge_factor,
                options.collection_value_size,
                options.collection_value_max_size,
                options.cpu_class_ceiling,
                options.commit_conflicts_limit,
            ),
            executor.library.symbols().database_open_nvme,
        )
        return Self(
            library=executor.library, address=_created(executor.library, outcome, created, "ustore_database_open_nvme")
        )

    @staticmethod
    def view_nvme[
        directory_origin: ImmOrigin, paths_origin: ImmOrigin, directories_origin: ImmOrigin, //
    ](
        executor: Executor,
        directory: StringSpan[directory_origin],
        options: DatabaseNvmeOptions = DatabaseNvmeOptions(),
        data_directories: Span[DataDirectory[paths_origin], directories_origin] = Span[
            DataDirectory[paths_origin], directories_origin
        ](),
    ) raises Error -> Self:
        """Serves the database a manifest names through the NVMe engine, read-only, refusing every call that would
        change it with `READ_ONLY`. Calls `ustore_database_view_nvme`.

        Args:
            executor: The executor the open runs on, whose transport the database reads once.
            directory: The manifest of an existing database.
            options: The sizes the view opens with, of which it reads the memory and collection limits and the class
                ceiling.
            data_directories: Further directories, as the database was opened with.

        Raises:
            `Error` with `UNSUPPORTED` in a build without the engine, or `NOT_FOUND` for a missing manifest.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        var count = len(data_directories)
        _cross(
            DatabaseViewNvmeArguments(
                created,
                executor.address,
                outcome,
                Completion.BLOCKING,
                BytesView.of(directory).arguments(),
                Int(data_directories.unsafe_ptr()) if count else NULL_ADDRESS,
                c_size_t(count),
                options.memory_limit,
                options.collection_concurrency_limit,
                options.collection_cache_limit,
                options.cpu_class_ceiling,
            ),
            executor.library.symbols().database_view_nvme,
        )
        return Self(
            library=executor.library, address=_created(executor.library, outcome, created, "ustore_database_view_nvme")
        )

    def __deinit__(deinit self):
        """Closes the database once nothing holds it open, and never flushes: commits made with
        `Durability.BUFFERED` and not yet flushed are not on disk, so call `flush` first. Calls
        `ustore_database_free`.

        The loader reference is surrendered only after the call, so Mojo cannot `dlclose` the engine
        between the load of the entry point and the branch to it.
        """
        self.library.symbols().database_free(self.address)
        _ = self.library^

    def _scope(self) -> Scope:
        """The head, on the calling thread."""
        return Scope(self.library, self.address, NULL_ADDRESS, NULL_ADDRESS, NULL_ADDRESS, NULL_ADDRESS, Watch.KEYS)

    def on(ref self, ref executor: Executor) -> On[ImmOrigin(origin_of(self, executor))]:
        """The same verbs, blocking on `executor`. Binding-only."""
        var scope = self._scope()
        scope.executor = executor.address
        return On[ImmOrigin(origin_of(self, executor))](scope)

    def deferred(ref self, ref executor: Executor) -> DeferredOn[ImmOrigin(origin_of(self, executor))]:
        """The same verbs, each submitted to `executor` and answering a `Deferred` at once. Binding-only."""
        var scope = self._scope()
        scope.executor = executor.address
        return DeferredOn[ImmOrigin(origin_of(self, executor))](scope)

    def snapshot(ref self) raises Error -> Snapshot[ImmOrigin(origin_of(self))]:
        """Pins a point-in-time state of the database until the snapshot is freed. Calls `ustore_snapshot_init`.

        Raises:
            `Error` with `UNSUPPORTED` on an engine without snapshots.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        var stamp = stack_allocation[1, Stamp]().unsafe_origin_cast[MutUntrackedOrigin]()
        stamp[] = Stamp()
        _cross(
            SnapshotInitArguments(created, self.address, NULL_ADDRESS, outcome, Completion.BLOCKING, stamp),
            self.library.symbols().snapshot_init,
        )
        var address = _created(self.library, outcome, created, "ustore_snapshot_init")
        return Snapshot[ImmOrigin(origin_of(self))](
            library=self.library,
            database=self.address,
            address=address,
            read_stamp=stamp.unsafe_origin_cast[MutAnyOrigin]()[],
        )

    def transaction(ref self) raises Error -> Transaction[ImmOrigin(origin_of(self))]:
        """Begins a transaction. Calls `ustore_transaction_init`.

        Raises:
            `Error` with `UNSUPPORTED` on an engine without transactions.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            TransactionInitArguments(created, self.address, NULL_ADDRESS, outcome, Completion.BLOCKING),
            self.library.symbols().transaction_init,
        )
        return Transaction[ImmOrigin(origin_of(self))](
            library=self.library,
            database=self.address,
            address=_created(self.library, outcome, created, "ustore_transaction_init"),
        )

    def ingest(
        ref self, collection: CollectionID, order: IngestOrder = IngestOrder.SORTED
    ) raises Error -> Ingest[ImmOrigin(origin_of(self))]:
        """Opens an ingest into one collection. Calls `ustore_ingest_init`.

        Raises:
            `Error` with `UNSUPPORTED` where the engine ingests nothing into that collection's modality.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            IngestInitArguments(created, self.address, NULL_ADDRESS, outcome, Completion.BLOCKING, collection, order),
            self.library.symbols().ingest_init,
        )
        return Ingest[ImmOrigin(origin_of(self))](
            library=self.library, address=_created(self.library, outcome, created, "ustore_ingest_init")
        )


struct Transaction[origin: ImmOrigin](
    BlobsVerbs, DatabaseVerbs, DocsVerbs, GraphVerbs, Movable, PagesVerbs, StringsVerbs
):
    """An optimistic transaction grouping operations across collections and modalities, freed when it goes
    out of scope, before its database. It serves one call at a time.

    Verbs called on it run on the calling thread, read through it and write into it, recording the keys
    they touch; `txn.unwatched()` records nothing, and `txn.on(executor)` and `txn.deferred(executor)`
    route the same verbs to an executor.

    Parameters:
        origin: The database it belongs to, which Mojo then frees after it.
    """

    comptime _viewed = Self.origin._mlir_origin
    var library: Library
    """The loaded engine."""
    var database: Address
    """The `ustore_database_t` it belongs to."""
    var address: Address
    """The opaque `ustore_transaction_t`."""

    def __init__(out self, *, library: Library, database: Address, address: Address):
        """Adopts a transaction the engine just began."""
        self.library = library
        self.database = database
        self.address = address

    def __deinit__(deinit self):
        """Resets and frees the transaction. Calls `ustore_transaction_free`."""
        self.library.symbols().transaction_free(self.address)
        _ = self.library^

    def _watching(self, watch: Watch, executor: Address) -> Scope:
        """The transaction's view, recording its keys or not, on `executor`. Calls `ustore_transaction_view`."""
        var view = self.library.symbols().transaction_view(self.address, watch.code)
        return Scope(self.library, self.database, executor, view, self.address, NULL_ADDRESS, watch)

    def _scope(self) -> Scope:
        """The transaction, recording its keys, on the calling thread."""
        return self._watching(Watch.KEYS, NULL_ADDRESS)

    def unwatched(ref self) -> On[ImmOrigin(origin_of(self, _anchor[Self.origin]()))]:
        """The same verbs on the calling thread, recording nothing for conflicts. Binding-only."""
        return On[ImmOrigin(origin_of(self, _anchor[Self.origin]()))](self._watching(Watch.NONE, NULL_ADDRESS))

    def on(
        ref self, ref executor: Executor, watch: Watch = Watch.KEYS
    ) -> On[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))]:
        """The same verbs, blocking on `executor`. Binding-only."""
        return On[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))](self._watching(watch, executor.address))

    def deferred(
        ref self, ref executor: Executor, watch: Watch = Watch.KEYS
    ) -> DeferredOn[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))]:
        """The same verbs, each submitted to `executor` and answering a `Deferred` at once. Binding-only."""
        return DeferredOn[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))](
            self._watching(watch, executor.address)
        )


struct Snapshot[origin: ImmOrigin](BlobsVerbs, DatabaseVerbs, DocsVerbs, GraphVerbs, Movable, PagesVerbs, StringsVerbs):
    """A point-in-time state of the whole database, released when it goes out of scope, before its
    database. It pins the versions its reads need.

    Verbs called on it read at its state on the calling thread; writes, holding no transaction, land
    at the head. `snap.on(executor)` and `snap.deferred(executor)` route the same verbs to an executor.

    Parameters:
        origin: The database it belongs to, which Mojo then frees after it.
    """

    comptime _viewed = Self.origin._mlir_origin
    var library: Library
    """The loaded engine."""
    var database: Address
    """The `ustore_database_t` it belongs to."""
    var address: Address
    """The opaque `ustore_snapshot_t`."""
    var read_stamp: Stamp
    """The stamp the snapshot reads at."""

    def __init__(out self, *, library: Library, database: Address, address: Address, read_stamp: Stamp):
        """Adopts a snapshot the engine just pinned."""
        self.library = library
        self.database = database
        self.address = address
        self.read_stamp = read_stamp

    def __deinit__(deinit self):
        """Releases the snapshot. Calls `ustore_snapshot_free`."""
        self.library.symbols().snapshot_free(self.address)
        _ = self.library^

    def _on(self, executor: Address) -> Scope:
        """The snapshot's view on `executor`. Calls `ustore_snapshot_view`."""
        var view = self.library.symbols().snapshot_view(self.address)
        return Scope(self.library, self.database, executor, view, NULL_ADDRESS, self.address, Watch.KEYS)

    def _scope(self) -> Scope:
        """The snapshot, on the calling thread."""
        return self._on(NULL_ADDRESS)

    def on(ref self, ref executor: Executor) -> On[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))]:
        """The same verbs, blocking on `executor`. Binding-only."""
        return On[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))](self._on(executor.address))

    def deferred(
        ref self, ref executor: Executor
    ) -> DeferredOn[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))]:
        """The same verbs, each submitted to `executor` and answering a `Deferred` at once. Binding-only."""
        return DeferredOn[ImmOrigin(origin_of(self, executor, _anchor[Self.origin]()))](self._on(executor.address))


@fieldwise_init
struct On[origin: ImmOrigin](
    BlobsVerbs, DatabaseVerbs, DocsVerbs, GraphVerbs, ImplicitlyCopyable, PagesVerbs, StringsVerbs
):
    """A database, transaction or snapshot bound to the executor its verbs block on. Binding-only.

    Parameters:
        origin: The handle and the executor, which this receiver views.
    """

    comptime _viewed = Self.origin._mlir_origin
    var scope: Scope
    """What every verb addresses."""

    def _scope(self) -> Scope:
        """The bound handle and executor."""
        return self.scope


@fieldwise_init
struct DeferredOn[origin: ImmOrigin](
    BlobsDeferredVerbs,
    DatabaseDeferredVerbs,
    DocsDeferredVerbs,
    GraphDeferredVerbs,
    ImplicitlyCopyable,
    PagesDeferredVerbs,
    StringsDeferredVerbs,
):
    """A database, transaction or snapshot bound to the executor its verbs are submitted to: every verb
    answers a `Deferred` at once, viewing its arena and inputs until final. Binding-only.

    The verbs and their arguments are those of the blocking receivers.

    Parameters:
        origin: The handle and the executor, which this receiver views.
    """

    comptime _viewed = Self.origin._mlir_origin
    var scope: Scope
    """What every verb addresses."""

    def _scope(self) -> Scope:
        """The bound handle and executor."""
        return self.scope


# endregion Handles

# region Verbs


trait DatabaseVerbs(Receiver):
    """The verbs of the database itself and of its transactions and snapshots, written once over the
    receiver's scope."""

    def describe(self) raises Error -> DatabaseDescription:
        """Reports the engine, what it supports and how much it holds. Calls `ustore_database_describe`."""
        return _block(
            self._scope(),
            _Crossing[DatabaseDescribeArguments, DatabaseDescription, MutUntrackedOrigin, ImmUntrackedOrigin](
                DatabaseDescribeArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, None), None, 0
            ),
        )

    def clear(self, mode: DropMode = DropMode.PAIRS) raises Error:
        """Empties every collection at once at the head. Calls `ustore_database_clear`.

        Raises:
            `Error` with `READ_ONLY` on a database opened read-only.
        """
        _ = _block(
            self._scope(),
            _Crossing[DatabaseClearArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                DatabaseClearArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, mode), None, 0
            ),
        )

    def compact[
        plan_database: ImmOrigin, plan_origin: MutOrigin, phase_origin: MutOrigin, progress_origin: MutOrigin, //
    ](
        self,
        progress: Progress[progress_origin] = Progress(),
        plan: Optional[Pointer[DatabaseCompactPlan[plan_database], plan_origin]] = Optional[
            Pointer[DatabaseCompactPlan[ImmUntrackedOrigin], MutUntrackedOrigin]
        ](),
        phase: Optional[Pointer[PhaseProgress, phase_origin]] = Optional[Pointer[PhaseProgress, MutUntrackedOrigin]](),
    ) raises Error:
        """Reclaims the space overwritten and removed data still takes, phase by phase and one unit at a
        time. Calls `ustore_database_compact`.

        Parameters:
            plan_origin: The caller's plan origin, inferred where one is passed.
            phase_origin: The caller's phase slot origin, inferred where one is passed.

        Args:
            progress: Hears each unit; a cancel stops between units, keeping what it compacted.
            plan: The plan this call opens or continues; absent runs the compaction to its end.
            phase: Receives where this call stopped, `Phase.DONE` once the compaction ended.

        Raises:
            `Error` with `CANCELLED` once `progress` stops it, leaving the caller's plan live,
            `CONTENDED` while another live plan compacts the database, or `INVALID_ARGUMENT` for a plan
            of another database.
        """
        var scope = self._scope()
        if case .some(pointer) = plan:
            pointer[]._on(scope)
        _ = _block(
            scope,
            _Crossing[
                DatabaseCompactArguments,
                Unwritten,
                MutUntrackedOrigin,
                ImmOrigin(origin_of(_anchor[progress_origin]())),
            ](DatabaseCompactArguments.of(Completion.BLOCKING, progress.arguments(), plan, phase), None, 0),
        )

    def flush(self) raises Error:
        """Makes every commit that returned before this call durable. Calls `ustore_database_flush`."""
        _ = _block(
            self._scope(),
            _Crossing[DatabaseFlushArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                DatabaseFlushArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING), None, 0
            ),
        )

    def save[
        path_origin: ImmOrigin, progress_origin: MutOrigin, //
    ](self, path: StringSpan[path_origin], progress: Progress[progress_origin] = Progress()) raises Error:
        """Writes the receiver's snapshot out as a new database of the same engine. Calls `ustore_snapshot_save`.

        Raises:
            `Error` with `UNINITIALIZED` on a receiver of no snapshot.
        """
        _ = _block(
            self._scope(),
            _Crossing[
                SnapshotSaveArguments,
                Unwritten,
                MutUntrackedOrigin,
                ImmOrigin(origin_of(_anchor[path_origin](), _anchor[progress_origin]())),
            ](
                SnapshotSaveArguments(
                    NULL_ADDRESS,
                    NULL_ADDRESS,
                    None,
                    Completion.BLOCKING,
                    BytesView.of(path).arguments(),
                    progress.arguments(),
                ),
                None,
                0,
            ),
        )

    def collection_list(
        self, mut arena: Arena
    ) raises Error -> CollectionList[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))]:
        """Lists the collections of the head, or of the receiver's snapshot. Calls `ustore_collection_list`."""
        return _block(
            self._scope(),
            _Crossing[
                CollectionListArguments,
                CollectionList[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
                ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
                ImmUntrackedOrigin,
            ](
                CollectionListArguments(
                    NULL_ADDRESS,
                    NULL_ADDRESS,
                    None,
                    Completion.BLOCKING,
                    NULL_ADDRESS,
                    None,
                    None,
                    None,
                    None,
                    NULL_ADDRESS,
                ),
                arena._pointer(),
                0,
            ),
        )

    def collection_create[
        name_origin: ImmOrigin, //
    ](self, name: StringSpan[name_origin], modality: Modality) raises Error -> CollectionID:
        """Creates an empty collection, unnamed for an empty `name`. Calls `ustore_collection_create`.

        Raises:
            `Error` with `ALREADY_EXISTS` when another collection holds the name.
        """
        var view = BytesView.of(name).arguments() if name.byte_length() else BytesViewArguments.empty()
        return _block(
            self._scope(),
            _Crossing[CollectionCreateArguments, CollectionID, MutUntrackedOrigin, name_origin](
                CollectionCreateArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, view, modality, None),
                None,
                0,
            ),
        )

    def collection_find[
        names_origin: ImmOrigin, //
    ](self, names: StringsView[names_origin], mut arena: Arena) raises Error -> CollectionsFound[
        ImmOrigin(origin_of(arena, _anchor[arena.origin]()))
    ]:
        """Reads the collections a batch of names address. Calls `ustore_collection_find`."""
        return _block(
            self._scope(),
            _Crossing[
                CollectionFindArguments,
                CollectionsFound[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
                ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
                names_origin,
            ](
                CollectionFindArguments(
                    NULL_ADDRESS,
                    NULL_ADDRESS,
                    None,
                    Completion.BLOCKING,
                    NULL_ADDRESS,
                    c_size_t(len(names)),
                    names.arguments(),
                    None,
                    None,
                    None,
                    NULL_ADDRESS,
                ),
                arena._pointer(),
                len(names),
            ),
        )

    def collection_drop(self, collection: CollectionID, mode: DropMode = DropMode.COLLECTION) raises Error:
        """Removes or clears a collection. Calls `ustore_collection_drop`.

        Raises:
            `Error` with `NOT_FOUND` when no collection holds the identifier.
        """
        _ = _block(
            self._scope(),
            _Crossing[CollectionDropArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                CollectionDropArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, collection, mode),
                None,
                0,
            ),
        )

    def reset(self) raises Error:
        """Resets the receiver's transaction onto a fresh snapshot, dropping its reads and writes.
        Calls `ustore_transaction_init`."""
        _ = _block(
            self._scope(),
            _Crossing[TransactionInitArguments, Reset, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionInitArguments(None, NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING), None, 0
            ),
        )

    def stage(self) raises Error -> Stamp:
        """Stages the receiver's transaction, the first phase of a two-phase commit, answering its read stamp.
        Calls `ustore_transaction_stage`.

        Raises:
            `Error` with a conflict status when another commit got there first, or on NVMe with
            `CAPACITY_EXHAUSTED` once other staged transactions hold every record of a collection it wrote.
        """
        return _block(
            self._scope(),
            _Crossing[TransactionStageArguments, Stamp, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionStageArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, NULL_ADDRESS, None),
                None,
                0,
            ),
        )

    def commit(self, durability: Durability = Durability.BUFFERED) raises Error -> Stamp:
        """Commits the receiver's transaction, answering its commit stamp. Calls `ustore_transaction_commit`.

        Raises:
            `Error` with a conflict status when another commit got there first, or with `CONTENDED` for a
            flushed commit on NVMe while an ingest is open, which changes nothing.
        """
        return _block(
            self._scope(),
            _Crossing[TransactionCommitArguments, Stamp, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionCommitArguments(
                    NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, NULL_ADDRESS, None, durability
                ),
                None,
                0,
            ),
        )

    def rollback(self) raises Error:
        """Withdraws a stage, keeping the reads and writes. Calls `ustore_transaction_rollback`."""
        _ = _block(
            self._scope(),
            _Crossing[TransactionRollbackArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionRollbackArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.BLOCKING, NULL_ADDRESS),
                None,
                0,
            ),
        )

    def changes_cursor(
        ref self, collection: CollectionID, since: Stamp
    ) raises Error -> ChangesCursor[ImmOrigin(origin_of(self, _anchor[Self.viewed]()))]:
        """Opens a feed of one collection's changes committed after `since`, reading nothing yet.
        Calls `ustore_changes_cursor_init`.

        Raises:
            `Error` with `WRITE_CONFLICT` once the versions after `since` are gone.
        """
        var scope = self._scope()
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            ChangesCursorInitArguments(
                scope.database, scope.executor, outcome, Completion.BLOCKING, collection, since.value, created
            ),
            scope.library.symbols().changes_cursor_init,
        )
        return ChangesCursor[ImmOrigin(origin_of(self, _anchor[Self.viewed]()))](
            library=scope.library, address=_created(scope.library, outcome, created, "ustore_changes_cursor_init")
        )


trait DatabaseDeferredVerbs(Receiver):
    """The database verbs every deferred receiver offers, each answering a `Deferred` at once."""

    def describe(
        ref self,
    ) -> Deferred[
        _Crossing[DatabaseDescribeArguments, DatabaseDescription, MutUntrackedOrigin, ImmUntrackedOrigin],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.describe`. Calls `ustore_database_describe`."""
        return {
            self._scope(),
            _Crossing[DatabaseDescribeArguments, DatabaseDescription, MutUntrackedOrigin, ImmUntrackedOrigin](
                DatabaseDescribeArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, None), None, 0
            ),
        }

    def clear(
        ref self, mode: DropMode = DropMode.PAIRS
    ) -> Deferred[_Crossing[DatabaseClearArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin], Self.viewed]:
        """Submits `DatabaseVerbs.clear`. Calls `ustore_database_clear`."""
        return {
            self._scope(),
            _Crossing[DatabaseClearArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                DatabaseClearArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, mode), None, 0
            ),
        }

    def compact[
        plan_database: ImmOrigin, plan_origin: MutOrigin, phase_origin: MutOrigin, progress_origin: MutOrigin, //
    ](
        ref self,
        progress: Progress[progress_origin] = Progress(),
        plan: Optional[Pointer[DatabaseCompactPlan[plan_database], plan_origin]] = Optional[
            Pointer[DatabaseCompactPlan[ImmUntrackedOrigin], MutUntrackedOrigin]
        ](),
        phase: Optional[Pointer[PhaseProgress, phase_origin]] = Optional[Pointer[PhaseProgress, MutUntrackedOrigin]](),
    ) raises Error -> Deferred[
        _Crossing[
            DatabaseCompactArguments,
            Unwritten,
            MutUntrackedOrigin,
            ImmOrigin(origin_of(_anchor[plan_origin](), _anchor[phase_origin](), _anchor[progress_origin]())),
        ],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.compact`; the plan and phase slots stay owned by the caller until final.
        Calls `ustore_database_compact`.

        Raises:
            `Error` with `INVALID_ARGUMENT` for a plan of another database, before submitting.
        """
        var scope = self._scope()
        if case .some(pointer) = plan:
            pointer[]._on(scope)
        return {
            scope,
            _Crossing[
                DatabaseCompactArguments,
                Unwritten,
                MutUntrackedOrigin,
                ImmOrigin(origin_of(_anchor[plan_origin](), _anchor[phase_origin](), _anchor[progress_origin]())),
            ](DatabaseCompactArguments.of(Completion.DEFERRED, progress.arguments(), plan, phase), None, 0),
        }

    def flush(
        ref self,
    ) -> Deferred[_Crossing[DatabaseFlushArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin], Self.viewed]:
        """Submits `DatabaseVerbs.flush`. Calls `ustore_database_flush`."""
        return {
            self._scope(),
            _Crossing[DatabaseFlushArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                DatabaseFlushArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED), None, 0
            ),
        }

    def save[
        path_origin: ImmOrigin, progress_origin: MutOrigin, //
    ](ref self, path: StringSpan[path_origin], progress: Progress[progress_origin] = Progress()) -> Deferred[
        _Crossing[
            SnapshotSaveArguments,
            Unwritten,
            MutUntrackedOrigin,
            ImmOrigin(origin_of(_anchor[path_origin](), _anchor[progress_origin]())),
        ],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.save`. Calls `ustore_snapshot_save`."""
        return {
            self._scope(),
            _Crossing[
                SnapshotSaveArguments,
                Unwritten,
                MutUntrackedOrigin,
                ImmOrigin(origin_of(_anchor[path_origin](), _anchor[progress_origin]())),
            ](
                SnapshotSaveArguments(
                    NULL_ADDRESS,
                    NULL_ADDRESS,
                    None,
                    Completion.DEFERRED,
                    BytesView.of(path).arguments(),
                    progress.arguments(),
                ),
                None,
                0,
            ),
        }

    def collection_list(
        ref self, mut arena: Arena
    ) -> Deferred[
        _Crossing[
            CollectionListArguments,
            CollectionList[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
            ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
            ImmUntrackedOrigin,
        ],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.collection_list`. Calls `ustore_collection_list`."""
        return {
            self._scope(),
            _Crossing[
                CollectionListArguments,
                CollectionList[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
                ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
                ImmUntrackedOrigin,
            ](
                CollectionListArguments(
                    NULL_ADDRESS,
                    NULL_ADDRESS,
                    None,
                    Completion.DEFERRED,
                    NULL_ADDRESS,
                    None,
                    None,
                    None,
                    None,
                    NULL_ADDRESS,
                ),
                arena._pointer(),
                0,
            ),
        }

    def collection_create[
        name_origin: ImmOrigin, //
    ](ref self, name: StringSpan[name_origin], modality: Modality) -> Deferred[
        _Crossing[CollectionCreateArguments, CollectionID, MutUntrackedOrigin, name_origin],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.collection_create`. Calls `ustore_collection_create`."""
        var view = BytesView.of(name).arguments() if name.byte_length() else BytesViewArguments.empty()
        return {
            self._scope(),
            _Crossing[CollectionCreateArguments, CollectionID, MutUntrackedOrigin, name_origin](
                CollectionCreateArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, view, modality, None),
                None,
                0,
            ),
        }

    def collection_find[
        names_origin: ImmOrigin, //
    ](ref self, names: StringsView[names_origin], mut arena: Arena) -> Deferred[
        _Crossing[
            CollectionFindArguments,
            CollectionsFound[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
            ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
            names_origin,
        ],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.collection_find`. Calls `ustore_collection_find`."""
        return {
            self._scope(),
            _Crossing[
                CollectionFindArguments,
                CollectionsFound[ImmOrigin(origin_of(arena, _anchor[arena.origin]()))],
                ImmOrigin(origin_of(arena, _anchor[arena.origin]())),
                names_origin,
            ](
                CollectionFindArguments(
                    NULL_ADDRESS,
                    NULL_ADDRESS,
                    None,
                    Completion.DEFERRED,
                    NULL_ADDRESS,
                    c_size_t(len(names)),
                    names.arguments(),
                    None,
                    None,
                    None,
                    NULL_ADDRESS,
                ),
                arena._pointer(),
                len(names),
            ),
        }

    def collection_drop(
        ref self, collection: CollectionID, mode: DropMode = DropMode.COLLECTION
    ) -> Deferred[_Crossing[CollectionDropArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin], Self.viewed,]:
        """Submits `DatabaseVerbs.collection_drop`. Calls `ustore_collection_drop`."""
        return {
            self._scope(),
            _Crossing[CollectionDropArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                CollectionDropArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, collection, mode),
                None,
                0,
            ),
        }

    def reset(
        ref self,
    ) -> Deferred[_Crossing[TransactionInitArguments, Reset, MutUntrackedOrigin, ImmUntrackedOrigin], Self.viewed]:
        """Submits `DatabaseVerbs.reset`. Calls `ustore_transaction_init`."""
        return {
            self._scope(),
            _Crossing[TransactionInitArguments, Reset, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionInitArguments(None, NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED), None, 0
            ),
        }

    def stage(
        ref self,
    ) -> Deferred[_Crossing[TransactionStageArguments, Stamp, MutUntrackedOrigin, ImmUntrackedOrigin], Self.viewed]:
        """Submits `DatabaseVerbs.stage`. Calls `ustore_transaction_stage`."""
        return {
            self._scope(),
            _Crossing[TransactionStageArguments, Stamp, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionStageArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, NULL_ADDRESS, None),
                None,
                0,
            ),
        }

    def commit(
        ref self, durability: Durability = Durability.BUFFERED
    ) -> Deferred[_Crossing[TransactionCommitArguments, Stamp, MutUntrackedOrigin, ImmUntrackedOrigin], Self.viewed,]:
        """Submits `DatabaseVerbs.commit`. Calls `ustore_transaction_commit`."""
        return {
            self._scope(),
            _Crossing[TransactionCommitArguments, Stamp, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionCommitArguments(
                    NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, NULL_ADDRESS, None, durability
                ),
                None,
                0,
            ),
        }

    def rollback(
        ref self,
    ) -> Deferred[
        _Crossing[TransactionRollbackArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin],
        Self.viewed,
    ]:
        """Submits `DatabaseVerbs.rollback`. Calls `ustore_transaction_rollback`."""
        return {
            self._scope(),
            _Crossing[TransactionRollbackArguments, Unwritten, MutUntrackedOrigin, ImmUntrackedOrigin](
                TransactionRollbackArguments(NULL_ADDRESS, NULL_ADDRESS, None, Completion.DEFERRED, NULL_ADDRESS),
                None,
                0,
            ),
        }


# endregion Verbs
