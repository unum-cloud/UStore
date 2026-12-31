"""The vocabulary every verb shares: statuses, views, executors, arenas, callbacks, and the one error type.

`Error` is the only error type the binding raises: Mojo allows at most one per function, so a second
would force every caller raising `Error` to catch and convert. A refusal is a failure, not an
absence, so a call the engine declines raises.

`MutAnyOrigin` rather than `MutUntrackedOrigin` is load-bearing on anything C writes through: with
a narrower origin the compiler folds a read of the slot back to whatever the caller last stored
there, and every out-parameter reads back as zero.

A struct whose address crosses to C is materialized into a `stack_allocation` slot rather than held
in a local whose address is taken. An `alloca` is not a value Mojo owns, so nothing destroys it and
nothing folds its store away, where a local's last tracked use is the address-taking itself. A
deferred call's slots outlive the verb that submitted them, so they live inside its `Deferred`,
which is built in the caller's place and never moves.

File: mojo/ustore/types.mojo
Author: Ash Vardanian
Date: November 8, 2026
"""

from std.os import abort
from std.ffi import c_char, c_int, c_size_t
from std.builtin._coroutine import AnyCoroutine, _suspend_async
from std.memory import ArcPointer, stack_allocation
from std.reflection import reflect
from std.runtime._asyncrt import _async_execute
from std.utils import StaticTuple

from ustore.db import Scope
from ustore.library import Library

# region Signatures

comptime Address = Int
"""An opaque C handle or untyped pointer crossing as its numeric value, which is how a null one is
expressed. The integer is pointer-width and shares the pointer's argument class on both x86-64 and
AArch64, so it lands in the same register a pointer would."""

comptime NULL_ADDRESS = 0
"""The null pointer, as `Address` spells it."""

comptime CString = Pointer[c_char, ImmUntrackedOrigin]
"""A static null-terminated C string the engine owns, as the name tables and messages hand them out."""

comptime Verb[Arguments: AnyType] = def(Pointer[Arguments, MutAnyOrigin]) thin abi("C") -> None
"""Every struct verb: one argument structure named after it, its outputs written through its pointers."""

comptime Release = def(Address) thin abi("C") -> None
"""The positional `_free` family; `NULL` is safe."""

comptime ArenaGeneration = def(Address) thin abi("C") -> UInt64
"""`ustore_arena_generation`: the calls that rewound an arena, each advancing it once."""
comptime ResidencyOf = def(Address) thin abi("C") -> c_int
"""`ustore_arena_residency` and `ustore_executor_residency`: where an arena's outputs live or an executor computes."""
comptime ArenaDevice = def(Address, Pointer[Int32, MutAnyOrigin], Pointer[Int64, MutAnyOrigin]) thin abi("C") -> None
"""`ustore_arena_device`: the Arrow device type and id an export of an arena's outputs names."""

comptime OutcomeStatus = def(Pointer[Outcome, MutAnyOrigin]) thin abi("C") -> c_int
"""`ustore_outcome_wait` and `ustore_outcome_status`: an outcome's status, the first once it is final."""

comptime NameOf = def(c_int) thin abi("C") -> CString
"""The `_name` family: an enumerator's static spelling."""

comptime FromName = def(BytesViewArguments, Pointer[c_int, MutAnyOrigin]) thin abi("C") -> c_int
"""The `_from_name` family: reads a spelling back into its enumerator, or refuses it with a status."""

comptime ViewOf = def(Address) thin abi("C") -> Address
"""`ustore_snapshot_view`: the view a handle names, allocating nothing."""

comptime WatchedViewOf = def(Address, c_int) thin abi("C") -> Address
"""`ustore_transaction_view`: the view a transaction names, recording its keys or not."""

comptime GPUDevices = Verb[GPUDevicesArguments]
"""`ustore_gpu_devices`."""
comptime ExecutorForRAM = Verb[ExecutorForRAMArguments]
"""`ustore_executor_for_ram`."""
comptime ExecutorForNVME = Verb[ExecutorForNVMEArguments]
"""`ustore_executor_for_nvme`."""
comptime ExecutorForVRAM = Verb[ExecutorForVRAMArguments]
"""`ustore_executor_for_vram`."""
comptime ExecutorDrain = Verb[ExecutorDrainArguments]
"""`ustore_executor_drain`."""
comptime ArenaInit = Verb[ArenaInitArguments]
"""`ustore_arena_init`."""
comptime ArenaHoldOutputs = Verb[ArenaHoldOutputsArguments]
"""`ustore_arena_hold_outputs`: `contended` while a call or a close holds the arena."""


@fieldwise_init
struct BytesViewArguments(ImplicitlyCopyable, TrivialRegisterPassable):
    """`ustore_bytes_view_t`, laid out as the ABI declares it; register-passable, since the name tables
    take it by value."""

    var data: Address
    var length: c_size_t

    @staticmethod
    def empty() -> Self:
        """A zeroed view, which stands for the input's default."""
        return Self(NULL_ADDRESS, 0)


@fieldwise_init
struct StringsViewArguments(Defaultable, ImplicitlyCopyable):
    """`ustore_strings_view_t`, laid out as the ABI declares it, its union read as the two tape members."""

    var layout: c_int
    """`0` for 32-bit offsets, `1` for 64-bit offsets."""
    var data: Address
    var offsets: Address

    def __init__(out self):
        """A zeroed view, a u32 tape with null offsets, which stands for the input's default and is what a
        failed call leaves."""
        self = Self(c_int(0), NULL_ADDRESS, NULL_ADDRESS)


@fieldwise_init
struct PatternsArguments(Defaultable, ImplicitlyCopyable):
    """`ustore_patterns_t`, laid out as the ABI declares it."""

    var patterns: StringsViewArguments
    var count: c_size_t
    var kind: PatternKind
    var sensitivity: CaseSensitivity
    var weights: Address

    def __init__(out self):
        """Matches everything."""
        self = Self(StringsViewArguments(), 0, PatternKind.REGEX, CaseSensitivity.CASED, NULL_ADDRESS)


@fieldwise_init
struct RAMOptionsArguments(ImplicitlyCopyable):
    """`ustore_ram_options_t`, laid out as the ABI declares it."""

    var memory_domains: Optional[Pointer[Int32, ImmUntrackedOrigin]]
    var memory_domains_count: c_size_t


@fieldwise_init
struct GPUDevicesArguments(ImplicitlyCopyable):
    """`ustore_gpu_devices_t`, laid out as the ABI declares it."""

    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var devices: Optional[Pointer[GPUDevice, MutUntrackedOrigin]]
    var devices_capacity: c_size_t
    var devices_count: Optional[Pointer[c_size_t, MutUntrackedOrigin]]


@fieldwise_init
struct ExecutorForRAMArguments(ImplicitlyCopyable):
    """`ustore_executor_for_ram_t`, laid out as the ABI declares it."""

    var executor: Optional[Pointer[Address, MutUntrackedOrigin]]
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var ram: RAMOptionsArguments
    var cpu_class_ceiling: CPUClass
    var threads: c_size_t
    var scratch_limit: c_size_t


@fieldwise_init
struct ExecutorForNVMEArguments(ImplicitlyCopyable):
    """`ustore_executor_for_nvme_t`, laid out as the ABI declares it."""

    var executor: Optional[Pointer[Address, MutUntrackedOrigin]]
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var nvme: NVMEOptions
    var ram: RAMOptionsArguments
    var cpu_class_ceiling: CPUClass
    var threads: c_size_t
    var nvme_class: NVMEClass
    var scratch_limit: c_size_t


@fieldwise_init
struct VRAMOptionsArguments(ImplicitlyCopyable):
    """`ustore_vram_options_t`, laid out as the ABI declares it."""

    var devices: Optional[Pointer[Int32, ImmUntrackedOrigin]]
    var devices_count: c_size_t


@fieldwise_init
struct ExecutorForVRAMArguments(ImplicitlyCopyable):
    """`ustore_executor_for_vram_t`, laid out as the ABI declares it."""

    var executor: Optional[Pointer[Address, MutUntrackedOrigin]]
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var vram: VRAMOptionsArguments
    var gpu_class_ceiling: GPUClass
    var streams: Address
    var scratch_limit: c_size_t
    var gds: GDS


@fieldwise_init
struct ExecutorDrainArguments(ImplicitlyCopyable):
    """`ustore_executor_drain_t`, laid out as the ABI declares it."""

    var executor: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]
    var mood: Mood


@fieldwise_init
struct ArenaInitArguments(ImplicitlyCopyable):
    """`ustore_arena_init_t`, laid out as the ABI declares it."""

    var arena: Optional[Pointer[Address, MutUntrackedOrigin]]
    var executor: Address
    var residency: Residency
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]


@fieldwise_init
struct ArenaHoldOutputsArguments(ImplicitlyCopyable):
    """`ustore_arena_hold_outputs_t`, laid out as the ABI declares it."""

    var arena: Address
    var outcome: Optional[Pointer[Outcome, MutUntrackedOrigin]]


# endregion Signatures

# region Pointers


def _anchor[origin: Origin]() -> ref[origin] NoneType:
    """A reference of the given origin, read only inside `origin_of` to union parameter origins."""
    return Pointer[NoneType, origin](unsafe_from_address=NULL_ADDRESS)[]


def _viewed[T: AnyType, origin: Origin](address: Address) -> Optional[Pointer[T, origin]]:
    """A viewed pointer of the given origin, absent where the address is null, as an empty run's may be."""
    if address == NULL_ADDRESS:
        return None
    return Pointer[T, origin](unsafe_from_address=address)


def _address_of[T: AnyType, origin: Origin, //](pointer: Optional[Pointer[T, origin]]) -> Address:
    """The numeric value of a pointer that may be absent, as the C layout spells it."""
    if case .some(present) = pointer:
        return Int(present)
    return NULL_ADDRESS


# endregion Pointers

# region Errors


@fieldwise_init
struct Status(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Why a call into the engine failed, the `ustore_status_t` vocabulary verbatim.

    An `Error` never holds `SUCCESS` or `DEFERRED`: only a `Deferred` reports the latter, and only
    until its call is final. `Library.status_name` spells each one as the engine does.
    """

    var code: Int32
    """The raw `ustore_status_t` value, kept even when this build does not name it."""
    comptime SUCCESS = Self(0)
    """The call succeeded."""
    comptime DEFERRED = Self(1)
    """The call was submitted deferred and is not final yet; the one non-final status."""
    comptime OUT_OF_MEMORY = Self(2)
    """An allocation could not be satisfied."""
    comptime READ_ONLY = Self(6)
    """The call would change a database opened read-only."""
    comptime IO = Self(7)
    """A file or directory could not be opened, read, written, or closed."""
    comptime DEVICE = Self(8)
    """A device could not be used, or the executor, database and arena live in different places."""
    comptime MALFORMED = Self(9)
    """Stored or supplied data could not be decoded."""
    comptime INTERNAL = Self(10)
    """The engine failed in a way no other status names, which points at a defect."""
    comptime OVERFLOW = Self(11)
    """A count passed what its word holds, like the views holding one arena's outputs."""
    comptime UNINITIALIZED = Self(12)
    """The call needs a database or transaction that was never opened."""
    comptime CONFIG_MISMATCH = Self(13)
    """The handles or arguments are each well-formed but cannot be joined."""
    comptime CONTENDED = Self(14)
    """The call was refused rather than waited for, like a call on an executor serving another one."""
    comptime CANCELLED = Self(15)
    """A progress handler stopped the call, which unwound and published nothing."""
    comptime UNSUPPORTED = Self(16)
    """The engine or build does not implement what the call asks for."""
    comptime INVALID_ARGUMENT = Self(17)
    """An argument is null, contradicts another one, or holds a choice the call does not accept."""
    comptime NOT_FOUND = Self(18)
    """A collection, a directory, or a document a modification needs does not exist."""
    comptime ALREADY_EXISTS = Self(19)
    """A collection name or a document the call creates is already taken."""
    comptime WRITE_CONFLICT = Self(20)
    """A concurrent writer changed a key this transaction wrote; retry the transaction."""
    comptime READ_CONFLICT = Self(21)
    """A concurrent writer changed a key this transaction read; retry the transaction."""
    comptime PHANTOM_CONFLICT = Self(22)
    """A concurrent writer inserted into a range this transaction scanned; retry the transaction."""
    comptime CAPACITY_EXHAUSTED = Self(23)
    """A hard design ceiling was reached."""
    comptime LIBRARY_MISSING = Self(-1)
    """Nothing to `dlopen`, the binding's own."""
    comptime SYMBOL_MISSING = Self(-2)
    """The library loaded but does not export a symbol the binding needs, the binding's own."""
    comptime VERSION_MISMATCH = Self(-3)
    """The library loaded but reports a different major version than the binding's, the binding's own."""

    @staticmethod
    def of(code: c_int) -> Self:
        """Lifts a raw `ustore_status_t`, keeping an unnamed one rather than guessing."""
        return Self(Int32(code))


@fieldwise_init
struct Outcome(ImplicitlyCopyable):
    """The `ustore_outcome_t` every verb reports through, laid out as the ABI declares it."""

    var status: c_int
    """The `ustore_status_t` the call reported."""
    var message: Optional[CString]
    """The engine's own static message, absent when the call succeeded."""

    def __init__(out self):
        """Zeroes the slot, so a call that writes nothing still reads as a success."""
        self.status = c_int(0)
        self.message = None


@fieldwise_init
struct Error(Copyable, ImplicitlyCopyable, Writable):
    """What went wrong inside the engine, and which entry point it was about."""

    var status: Status
    """Which class of failure the engine reported."""
    var detail: StaticString
    """The entry point it was about, for a reader rather than for a branch."""
    var message: Optional[CString]
    """The engine's own static message, which outlives the call and needs no freeing."""
    var name: Optional[CString]
    """The engine's spelling of `status`, absent where no engine named it."""
    var library: Optional[Library]
    """The engine `message` and `name` live in, kept mapped for as long as the error is; Mojo would
    otherwise unload it at the last handle's last use, while the error is still being read."""

    def __init__(out self, status: Status, detail: StaticString):
        """A failure the binding caught before any engine could name it.

        Args:
            status: Which class of failure it is.
            detail: The entry point or binding type it was about.
        """
        self.status = status
        self.detail = detail
        self.message = None
        self.name = None
        self.library = None

    def write_to(self, mut writer: Some[Writer]):
        """Writes the status name, the entry point, and the engine's own message together.

        Args:
            writer: The sink the message is appended to.
        """
        writer.write("UStore: ")
        if case .some(name) = self.name:
            writer.write(text_at(name))
        else:
            match self.status:
                case == Status.LIBRARY_MISSING:
                    writer.write("library-missing")
                case == Status.SYMBOL_MISSING:
                    writer.write("symbol-missing")
                case == Status.VERSION_MISMATCH:
                    writer.write("version-mismatch")
                case == Status.DEVICE:
                    writer.write("device")
                case == Status.CONTENDED:
                    writer.write("contended")
                case == Status.UNSUPPORTED:
                    writer.write("unsupported")
                case == Status.INVALID_ARGUMENT:
                    writer.write("invalid-argument")
                case _:
                    writer.write("status ", self.status.code)
        writer.write(" [", self.detail, "]")
        if case .some(message) = self.message:
            var text = text_at(message)
            if not self.name or text != text_at(self.name.value()):
                writer.write(": ", text)


def text_at(text: CString) -> String:
    """Copies a null-terminated C string the engine owns, stopping at its terminator."""
    return String(unsafe_from_utf8_ptr=text.unsafe_bitcast[UInt8]())


# endregion Errors

# region Inputs


@fieldwise_init
struct BytesView[origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable):
    """A viewed run of bytes and its length, never null-terminated: every path, name and filter.

    Parameters:
        origin: The viewed storage, which the view keeps alive for as long as it is used.
    """

    var data: Optional[Pointer[UInt8, Self.origin]]
    """The first byte; absent for a zeroed view."""
    var length: Int
    """How many bytes the run covers, since nothing terminates it."""

    def __init__(out self):
        """A zeroed view, which stands for the input's default."""
        self.data = None
        self.length = 0

    @staticmethod
    def of[text_origin: ImmOrigin, //](text: StringSpan[text_origin]) -> BytesView[text_origin]:
        """Views a string's bytes, with no terminator manufactured."""
        if text.byte_length() == 0:
            return BytesView[text_origin]()
        return BytesView[text_origin](text.unsafe_ptr(), text.byte_length())

    @staticmethod
    def of[bytes_origin: ImmOrigin, //](bytes: Span[UInt8, bytes_origin]) -> BytesView[bytes_origin]:
        """Views a run of raw bytes."""
        if len(bytes) == 0:
            return BytesView[bytes_origin]()
        return BytesView[bytes_origin](bytes.unsafe_ptr(), len(bytes))

    def arguments(self) -> BytesViewArguments:
        """The C layout, erased only inside a verb so the view lives through the call."""
        return BytesViewArguments(_address_of(self.data), c_size_t(self.length))


@fieldwise_init
struct StringsView[origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable, Sized):
    """A viewed ragged batch of byte strings laid out as Apache Arrow lays one out: the bytes end to
    end, and one more offset than strings around them.

    Parameters:
        origin: The viewed bytes and offsets, which the view keeps alive for as long as it is used.
    """

    var data: Optional[Pointer[UInt8, Self.origin]]
    """The first byte, which every offset counts from; absent for a zeroed view."""
    var offsets: Address
    """The strings' boundaries, one more of them than strings, as `layout` sizes them."""
    var layout: c_int
    """`0` for 32-bit offsets, `1` for 64-bit offsets."""
    var count: Int
    """Strings in the batch, or zero for a zeroed view."""

    def __init__(out self):
        """A zeroed view, which stands for the input's default."""
        self.data = None
        self.offsets = NULL_ADDRESS
        self.layout = c_int(0)
        self.count = 0

    def __len__(self) -> Int:
        """The strings in the batch."""
        return self.count

    def tasks(self) -> Int:
        """The tasks the batch can serve: one per string, and no limit for a zeroed view, which stands for the
        input's default."""
        return self.count if self.offsets != NULL_ADDRESS else Int.max

    @staticmethod
    def of[
        bytes_origin: ImmOrigin, offsets_origin: ImmOrigin, //
    ](bytes: Span[UInt8, bytes_origin], offsets: Span[UInt32, offsets_origin]) -> StringsView[
        ImmOrigin(origin_of(_anchor[bytes_origin](), _anchor[offsets_origin]()))
    ]:
        """Views an Apache Arrow `Binary` tape: string `i` spans `offsets[i]` up to `offsets[i + 1]`."""
        comptime combined_origin = ImmOrigin(origin_of(_anchor[bytes_origin](), _anchor[offsets_origin]()))
        var data: Optional[Pointer[UInt8, combined_origin]] = None
        if len(bytes):
            data = bytes.unsafe_ptr().unsafe_origin_cast[combined_origin]()
        return StringsView[combined_origin](
            data,
            Int(offsets.unsafe_ptr()),
            c_int(0),
            max(len(offsets) - 1, 0),
        )

    @staticmethod
    def of[
        bytes_origin: ImmOrigin, offsets_origin: ImmOrigin, //
    ](bytes: Span[UInt8, bytes_origin], offsets: Span[UInt64, offsets_origin]) -> StringsView[
        ImmOrigin(origin_of(_anchor[bytes_origin](), _anchor[offsets_origin]()))
    ]:
        """Views an Apache Arrow `LargeBinary` tape, the same with 64-bit offsets."""
        comptime combined_origin = ImmOrigin(origin_of(_anchor[bytes_origin](), _anchor[offsets_origin]()))
        var data: Optional[Pointer[UInt8, combined_origin]] = None
        if len(bytes):
            data = bytes.unsafe_ptr().unsafe_origin_cast[combined_origin]()
        return StringsView[combined_origin](
            data,
            Int(offsets.unsafe_ptr()),
            c_int(1),
            max(len(offsets) - 1, 0),
        )

    def arguments(self) -> StringsViewArguments:
        """The C layout, erased only inside a verb so the view lives through the call."""
        return StringsViewArguments(self.layout, _address_of(self.data), self.offsets)


@fieldwise_init
struct PatternKind(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """What the strings of `Patterns` are matched as, `ustore_pattern_kind_t`."""

    var code: c_int
    """The raw `ustore_pattern_kind_t` value the ABI exchanges."""
    comptime REGEX = Self(0)
    """Regular expressions, of which a listed value matches at least one somewhere."""
    comptime SUBSTRINGS = Self(1)
    """Literal substrings, of which a listed value holds at least one."""


@fieldwise_init
struct CaseSensitivity(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Whether patterns compare bytes as they are or after Unicode case folding, `ustore_case_sensitivity_t`."""

    var code: c_int
    """The raw `ustore_case_sensitivity_t` value the ABI exchanges."""
    comptime CASED = Self(0)
    """Bytes as they are."""
    comptime UNCASED = Self(1)
    """Full Unicode case folding of both the patterns and the values."""


@fieldwise_init
struct Patterns[origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable):
    """Patterns a scan keeps the values or strings matching, compiled once per call or per cursor.

    Parameters:
        origin: The viewed patterns and weights, kept alive for as long as these are used.
    """

    var patterns: StringsView[Self.origin]
    """The patterns; an empty batch matches everything."""
    var kind: PatternKind
    """What the patterns are matched as."""
    var sensitivity: CaseSensitivity
    """Whether matching folds case."""
    var weights: Optional[Pointer[Float32, Self.origin]]
    """One weight per substring pattern, which turns on scores; absent scores nothing."""

    def __init__(out self):
        """Matches everything."""
        self.patterns = StringsView[Self.origin]()
        self.kind = PatternKind.REGEX
        self.sensitivity = CaseSensitivity.CASED
        self.weights = None

    def __init__(
        out self,
        patterns: StringsView[Self.origin],
        kind: PatternKind = PatternKind.REGEX,
        sensitivity: CaseSensitivity = CaseSensitivity.CASED,
    ):
        """Matches `patterns` as `kind`, scoring nothing."""
        self.patterns = patterns
        self.kind = kind
        self.sensitivity = sensitivity
        self.weights = None

    def arguments(self) -> PatternsArguments:
        """The C layout, erased only inside a verb so the view lives through the call."""
        return PatternsArguments(
            self.patterns.arguments(),
            c_size_t(self.patterns.count),
            self.kind,
            self.sensitivity,
            _address_of(self.weights),
        )


# endregion Inputs

# region Outputs


def _in_arena[T: Copyable, origin: Origin](address: Address, length: Int) -> Span[T, origin]:
    """`length` values a call wrote into an arena; a failed or empty call left `address` null."""
    if length <= 0 or address == NULL_ADDRESS:
        return Span[T, origin]()
    return Span[T, origin](unsafe_ptr=Pointer[T, origin](unsafe_from_address=address), length=length)


def _bit(bits: Address, index: Int) -> Bool:
    """One bit of an Arrow bitmap the engine wrote, least significant first; a null bitmap sets none."""
    if bits == NULL_ADDRESS:
        return False
    var byte = Pointer[UInt8, ImmUntrackedOrigin](unsafe_from_address=bits)[unsafe_offset=index // 8]
    return (byte >> UInt8(index % 8)) & 1 == 1


def _offset(view: StringsViewArguments, index: Int) -> Int:
    """One offset of a tape the engine wrote, in whichever width its layout names."""
    if view.layout == c_int(0):
        return Int(Pointer[UInt32, ImmUntrackedOrigin](unsafe_from_address=view.offsets)[unsafe_offset=index])
    return Int(Pointer[UInt64, ImmUntrackedOrigin](unsafe_from_address=view.offsets)[unsafe_offset=index])


@fieldwise_init
struct Tape[origin: ImmOrigin](ImplicitlyCopyable, Sized):
    """A ragged run of byte strings a call wrote into the arena it views, read in place.

    Parameters:
        origin: The arena the strings live in, which this result views.
    """

    var arena: Pointer[Arena, Self.origin]
    """The arena holding the strings."""
    var generation: Int
    """The arena's call these strings came from, so a read after a later call is refused."""
    var view: StringsViewArguments
    """The bytes and offsets, as the engine wrote them."""
    var count: Int
    """Strings in the tape."""

    def __len__(self) -> Int:
        """The strings in the tape."""
        return self.count

    def __getitem__(self, index: Int) raises Error -> Span[UInt8, Self.origin]:
        """One string's bytes, viewed from the arena.

        Raises:
            `Error` with `CONTENDED` once a later call rewound the arena, or `DEVICE` over device memory.
        """
        _readable(self.arena, self.generation, "Tape")
        if self.view.offsets == NULL_ADDRESS:
            return Span[UInt8, Self.origin]()
        var first = _offset(self.view, index)
        return _in_arena[UInt8, Self.origin](self.view.data + first, _offset(self.view, index + 1) - first)


# endregion Outputs

# region Progress and Classes


@fieldwise_init
struct Continuation(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Whether the call a progress handler is watching continues or unwinds, `ustore_continuation_t`."""

    var code: c_int
    """The raw `ustore_continuation_t` value the ABI exchanges."""
    comptime CONTINUE = Self(0)
    """Continue to the next unit of work."""
    comptime CANCEL = Self(1)
    """Stop, publish nothing, and finish the call with `CANCELLED`."""


def _progress[
    T: AnyType, handler: def(Int, Int, Pointer[T, MutAnyOrigin]) thin -> Continuation
](finished: c_size_t, total: c_size_t, state: Pointer[T, MutAnyOrigin]) abi("C") -> c_int:
    """The C callback of one handler, instantiated per handler since a capturing closure cannot cross."""
    return handler(Int(finished), Int(total), state).code


@fieldwise_init
struct Progress[origin: MutOrigin = MutUntrackedOrigin](Defaultable, ImplicitlyCopyable):
    """How a long call reports its advance, `ustore_progress_t`. The handler never runs concurrently with itself, nor after its call is final.

    Parameters:
        origin: The handler's state, which Mojo frees after the call.
    """

    var callback: Address
    """The handler's C entry point; `NULL_ADDRESS` skips every report."""
    var state: Address
    """Forwarded into every report."""
    var steps: c_size_t
    """Reports the call makes at most, the last at completion; zero derives to ten."""

    def __init__(out self):
        """No handler: the call reports nothing."""
        self = Self(NULL_ADDRESS, NULL_ADDRESS, 0)

    @staticmethod
    def of[
        T: AnyType, state_origin: MutOrigin, //, handler: def(Int, Int, Pointer[T, MutAnyOrigin]) thin -> Continuation
    ](state: Pointer[T, state_origin], steps: Int = 0) -> Progress[state_origin]:
        """Reports to `handler` with `state`, which returns `Continuation.CANCEL` to stop the call.

        Parameters:
            T: What `state` points at, inferred from it.
            state_origin: The state's origin, inferred with it.
            handler: Called with the units finished, the units in total, and `state`.

        Args:
            state: Forwarded into every report.
            steps: Reports the call makes at most, the last at completion; zero derives to ten.
        """
        var callback = _progress[T, handler]
        return Progress[state_origin](Pointer(to=callback).unsafe_bitcast[Int]()[], Int(state), c_size_t(steps))

    def arguments(self) -> Progress[MutUntrackedOrigin]:
        """The same report with its view erased, as the C layout names it."""
        return {self.callback, self.state, self.steps}


@fieldwise_init
struct Phase(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """The kind of work a plan is doing, `ustore_phase_t`, shared by every long operation.
    `Library.phase_name` spells each one as the engine does."""

    var code: c_int
    """The raw `ustore_phase_t` value the ABI exchanges."""
    comptime NONE = Self(0)
    """No plan, or one that has not started."""
    comptime FLUSH = Self(1)
    """Writing what memory holds to storage."""
    comptime MERGE = Self(2)
    """Merging or vacuuming the stored versions one unit at a time."""
    comptime RECLAIM = Self(3)
    """Freeing what no reader reaches and rewriting the image that names the rest."""
    comptime DONE = Self(4)
    """The plan ran to its end, and nothing is pending."""


@fieldwise_init
struct PhaseProgress(Defaultable, ImplicitlyCopyable):
    """Where a plan stands, `ustore_phase_progress_t`: its phase, that phase's position, and its own count."""

    var phase: Phase
    """The kind of work in hand."""
    var ordinal: c_size_t
    """This phase's position among the ones the plan runs, from zero."""
    var completed: c_size_t
    """Units of this phase done, as the engine counts them."""
    var total: c_size_t
    """Units of this phase in all."""

    def __init__(out self):
        """No plan started, which is what an unwritten slot reads as."""
        self = Self(Phase.NONE, 0, 0, 0)


@fieldwise_init
struct CPUClass(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """The CPU generation a database or an executor confines itself to, `ustore_cpu_class_t`."""

    var code: c_int
    """The raw `ustore_cpu_class_t` value the ABI exchanges."""
    comptime UNKNOWN = Self(0)
    """Picks the newest class this machine runs."""
    comptime SERIAL = Self(1)
    """The portable floor every CPU runs."""
    comptime MONOVERSIONED = Self(2)
    """The one class of a monoversioned build."""
    comptime INTEL_HASWELL = Self(3)
    """Intel and AMD x86 cores from Haswell on."""
    comptime INTEL_SIERRA = Self(4)
    """Intel x86 efficiency cores from Sierra Forest on."""
    comptime INTEL_SKYLAKE = Self(5)
    """Intel x86 server cores from Skylake on."""
    comptime INTEL_ICELAKE = Self(6)
    """Intel x86 server cores from Ice Lake on."""
    comptime AWS_G2 = Self(12)
    """Arm cores from AWS Graviton 2 on."""
    comptime APPLE_M2 = Self(13)
    """Arm cores from Apple M2 on."""
    comptime AWS_G5 = Self(15)
    """Arm server cores from AWS Graviton 5 on."""
    comptime ALIBABA_C930 = Self(17)
    """RISC-V cores with RVV, Zawrs and Zacas, from Alibaba's C930 on."""
    comptime IBM_POWER10 = Self(18)
    """Power cores with VSX, ISA 3.0 store atomics and `pause_short` waits, from IBM's POWER10 on."""


@fieldwise_init
struct NVMEClass(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """The I/O engine an NVMe executor moves bytes between its files and memory through, `ustore_nvme_class_t`."""

    var code: c_int
    """The raw `ustore_nvme_class_t` value the ABI exchanges."""
    comptime UNKNOWN = Self(0)
    """Linux io_uring where the kernel offers it, Linux AIO where it offers only that, and blocking calls elsewhere."""
    comptime POSIX = Self(1)
    """Positioned reads and writes that block the polling thread."""
    comptime LINUX_AIO = Self(2)
    """Linux AIO on unbuffered files."""
    comptime LINUX_URING = Self(3)
    """Linux io_uring on unbuffered files."""
    comptime LINUX_SPDK = Self(5)
    """SPDK's user-space driver on NVMe devices the process owns."""


@fieldwise_init
struct GDS(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """How a VRAM executor moves bytes between the drives and its device, `ustore_gds_t`."""

    var code: c_int
    """The raw `ustore_gds_t` value the ABI exchanges."""
    comptime AUTOMATIC = Self(0)
    """Direct transfers where the driver is loaded, and the compatibility mode elsewhere."""
    comptime DIRECT = Self(1)
    """Direct transfers, refused with `DEVICE` where the driver is absent."""
    comptime COMPATIBILITY = Self(2)
    """The compatibility mode, which bounces through host pages it manages."""


@fieldwise_init
struct GPUVendor(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """The GPU vendors one binary drives at once, `ustore_gpu_vendor_t`."""

    var code: c_int
    """The raw `ustore_gpu_vendor_t` value the ABI exchanges."""
    comptime UNKNOWN = Self(0)
    """No vendor."""
    comptime NVIDIA = Self(1)
    """NVIDIA, through the CUDA driver."""
    comptime AMD = Self(2)
    """AMD, through the HIP runtime."""
    comptime APPLE = Self(3)
    """Apple, through Metal."""


@fieldwise_init
struct GPUClass(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """The GPU generations UStore tells apart, `ustore_gpu_class_t`."""

    var code: c_int
    """The raw `ustore_gpu_class_t` value the ABI exchanges."""
    comptime UNKNOWN = Self(0)
    """No class."""
    comptime NVIDIA_AMPERE = Self(1)
    """Ampere-class NVIDIA and every NVIDIA GPU without a class of its own."""
    comptime NVIDIA_ADA = Self(2)
    """Ada-class NVIDIA."""
    comptime NVIDIA_HOPPER = Self(3)
    """Hopper-class NVIDIA."""
    comptime NVIDIA_BLACKWELL = Self(4)
    """Blackwell-class NVIDIA datacenter parts."""
    comptime NVIDIA_BLACKWELLRTX = Self(5)
    """Consumer Blackwell NVIDIA."""
    comptime NVIDIA_RUBIN = Self(6)
    """Rubin-class NVIDIA."""
    comptime AMD_CDNA3 = Self(7)
    """CDNA3 AMD, gfx942."""
    comptime AMD_CDNA4 = Self(8)
    """CDNA4 AMD, gfx950."""
    comptime AMD_CDNA5 = Self(9)
    """CDNA5 AMD, gfx1250."""
    comptime APPLE_METAL7 = Self(10)
    """Apple7-family GPUs and every Apple GPU without a class of its own."""
    comptime APPLE_METAL9 = Self(11)
    """Apple9-family GPUs."""
    comptime APPLE_METAL10 = Self(12)
    """Apple10-family GPUs."""


struct GPUDevice(Copyable, Defaultable, Movable):
    """One GPU, `ustore_gpu_device_t`, which a VRAM executor names by its position in what
    `Library.gpu_devices` fills."""

    var vendor: GPUVendor
    """The vendor whose runtime drives the device."""
    var vendor_ordinal: UInt32
    """The device's ordinal in its vendor's runtime."""
    var gpu_class: GPUClass
    """The newest class this build compiled code for that runs on the device, `UNKNOWN` where none does."""
    var compute_units: UInt32
    """Streaming multiprocessors or compute units."""
    var memory_bytes: UInt64
    """Device memory in bytes."""
    var _name: StaticTuple[UInt8, 64]
    """The vendor's own name for the device, NUL-terminated and truncated to fit."""

    def __init__(out self):
        """An empty entry for the listing to fill."""
        self.vendor = GPUVendor.UNKNOWN
        self.vendor_ordinal = 0
        self.gpu_class = GPUClass.UNKNOWN
        self.compute_units = 0
        self.memory_bytes = 0
        self._name = StaticTuple[UInt8, 64](fill=0)

    def name(self) -> String:
        """The vendor's own name for the device."""
        return text_at(Pointer(to=self._name).unsafe_bitcast[c_char]().unsafe_origin_cast[ImmUntrackedOrigin]())


# endregion Progress and Classes

# region Executors


@fieldwise_init
struct Mood(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """What an executor's threads or rings do once it goes idle, `ustore_mood_t`."""

    var code: c_int
    """The raw `ustore_mood_t` value the ABI exchanges."""
    comptime PARKED = Self(0)
    """Parked, so the next call pays a wake-up."""
    comptime SPINNING = Self(1)
    """Spinning, trading power for the next call's latency."""


@fieldwise_init
struct RAMOptions[origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable):
    """The host memory domains a RAM executor serves, one NUMA node each.

    Parameters:
        origin: The viewed node ID array, kept alive for as long as the options are used.
    """

    var memory_domains: Optional[Pointer[Int32, Self.origin]]
    """NUMA node IDs; absent derives every node the process may allocate on."""
    var memory_domains_count: Int
    """Entries in `memory_domains`; zero derives."""

    def __init__(out self):
        """Derives every memory domain the process may allocate on."""
        self.memory_domains = None
        self.memory_domains_count = 0

    @staticmethod
    def on[domains_origin: ImmOrigin, //](memory_domains: Span[Int32, domains_origin]) -> RAMOptions[domains_origin]:
        """Names the NUMA nodes explicitly, viewing the caller's array for the call."""
        if len(memory_domains) == 0:
            return RAMOptions[domains_origin]()
        return RAMOptions[domains_origin](memory_domains.unsafe_ptr(), len(memory_domains))

    def arguments(self) -> RAMOptionsArguments:
        """The C layout, erased only inside a verb so the view lives through the call."""
        var domains: Optional[Pointer[Int32, ImmUntrackedOrigin]] = None
        if case .some(named) = self.memory_domains:
            domains = named.unsafe_origin_cast[ImmUntrackedOrigin]()
        return RAMOptionsArguments(domains, c_size_t(self.memory_domains_count))


@fieldwise_init
struct NVMEOptions(Defaultable, ImplicitlyCopyable):
    """How the threads of an NVMe executor move bytes, `ustore_nvme_options_t`; every zero keeps the default."""

    var queue_depth: c_size_t
    """Submissions a channel holds at once."""
    var request_buffer_bytes: c_size_t
    """Bytes of each request buffer of a channel."""
    var request_buffers_count: c_size_t
    """Request buffers of each channel."""
    var stream_buffer_bytes: c_size_t
    """Bytes of each streaming buffer of a channel."""
    var stream_buffers_count: c_size_t
    """Streaming buffers of each channel."""
    var paths: Address
    """The `ustore_bytes_view_t` array naming the data directories of the databases it will open, read only during the
    call, whose shared NUMA node places the threads; `NULL_ADDRESS` derives nothing from the media."""
    var paths_count: c_size_t
    """Entries of `paths`."""

    def __init__(out self):
        """Every engine default."""
        self = Self(0, 0, 0, 0, 0, NULL_ADDRESS, 0)


@fieldwise_init
struct VRAMOptions[origin: ImmOrigin = ImmUntrackedOrigin](ImplicitlyCopyable):
    """The GPUs of one vendor a VRAM executor drives, one stream each.

    Parameters:
        origin: The viewed array of positions, kept alive for as long as the options are used.
    """

    var devices: Optional[Pointer[Int32, Self.origin]]
    """Positions in what `Library.gpu_devices` fills; absent takes every listed device of the first vendor with a known class."""
    var devices_count: Int
    """Entries in `devices`; zero derives."""

    def __init__(out self):
        """Takes every listed device of the first vendor with a known class."""
        self.devices = None
        self.devices_count = 0

    @staticmethod
    def on[devices_origin: ImmOrigin, //](devices: Span[Int32, devices_origin]) -> VRAMOptions[devices_origin]:
        """Names the devices explicitly, viewing the caller's array for the call."""
        if len(devices) == 0:
            return VRAMOptions[devices_origin]()
        return VRAMOptions[devices_origin](devices.unsafe_ptr(), len(devices))

    def arguments(self) -> VRAMOptionsArguments:
        """The C layout, erased only inside a verb so the view lives through the call."""
        var devices: Optional[Pointer[Int32, ImmUntrackedOrigin]] = None
        if case .some(named) = self.devices:
            devices = named.unsafe_origin_cast[ImmUntrackedOrigin]()
        return VRAMOptionsArguments(devices, c_size_t(self.devices_count))


def _holds_negative_count[Arguments: AnyType, //](arguments: Arguments) -> Bool:
    """Whether a `size_t` of the structure, or of one nested in it, was a negative `Int` before its conversion."""
    comptime Fields = reflect[Arguments].field_types()
    comptime for position in range(reflect[Arguments].field_count()):
        comptime Field = Fields[position]
        ref field = reflect[Arguments].field_ref[position](arguments)
        comptime if Field == c_size_t:
            if Int(rebind[c_size_t](field)) < 0:
                return True
        elif not conforms_to(Field, TrivialRegisterPassable):  # Handles, enums and views hold no caller's count
            if _holds_negative_count(field):
                return True
    return False


def _cross[Arguments: ImplicitlyCopyable & Deinitable, //](arguments: Arguments, verb: Verb[Arguments]):
    """Materializes one argument structure in a stack slot and hands its address to `verb`, or finishes the call
    as `INVALID_ARGUMENT` for a negative count, which C would read as a huge one."""
    if _holds_negative_count(arguments):
        ref outcome = reflect[Arguments].field_ref[reflect[Arguments].field_index["outcome"]()](arguments)
        var reason = StaticString("Counts and limits must not be negative\0").unsafe_ptr().unsafe_bitcast[c_char]()
        rebind[Optional[Pointer[Outcome, MutUntrackedOrigin]]](outcome).value()[] = Outcome(
            c_int(Status.INVALID_ARGUMENT.code), reason.unsafe_origin_cast[ImmUntrackedOrigin]()
        )
        return
    var slot = stack_allocation[1, Arguments]()
    slot[unsafe_offset=0] = arguments
    verb(slot.unsafe_origin_cast[MutAnyOrigin]())


def _created(
    library: Library,
    outcome: Pointer[Outcome, MutUntrackedOrigin],
    created: Pointer[Address, MutUntrackedOrigin],
    detail: StaticString,
) raises Error -> Address:
    """The handle a creating verb wrote, or its failure raised."""
    library._check(outcome.unsafe_origin_cast[MutAnyOrigin]()[], detail)
    return created.unsafe_origin_cast[MutAnyOrigin]()[]


struct _Spawned:
    """An executor's handle and the engine that frees it, kept together so neither outlives the other."""

    var library: Library
    """The loaded engine, held so its symbol table outlives every call made through the handle."""
    var address: Address
    """The opaque `ustore_executor_t` every verb hands back to the engine; `NULL_ADDRESS` runs inline."""

    def __init__(out self, library: Library, address: Address):
        """Adopts a spawned handle, or `NULL_ADDRESS`."""
        self.library = library
        self.address = address

    def __deinit__(deinit self):
        """Drains every call, then frees the executor. Calls `ustore_executor_free`.

        The loader reference is surrendered only after the call: reading the entry point is the
        last use of `library`, so without the trailing move Mojo would `dlclose` the engine between
        the load and the branch to it.
        """
        self.library.symbols().executor_free(self.address)
        _ = self.library^


struct Executor:
    """The threads or rings a verb runs on, freed once it, every arena made with it and every receiver naming it are gone.

    `Executor(library)` owns nothing: every verb handed it runs on the calling thread. An executor
    serves one call at a time, and a call on one serving another finishes `CONTENDED`.
    """

    var shared: ArcPointer[_Spawned]
    """The handle and its engine, refcounted so the last holder frees the executor."""

    def __init__(out self, library: Library):
        """The caller-thread executor, which every verb accepts.

        Args:
            library: The loaded engine, kept so the shared object stays mapped.
        """
        self = Self(library=library, address=NULL_ADDRESS)

    def __init__(out self, *, library: Library, address: Address):
        """Adopts a handle that is already spawned, which is how the factories hand one back."""
        self.shared = ArcPointer(_Spawned(library, address))

    def residency(self) -> Residency:
        """Where its calls compute: `VRAM` where it drives GPUs, else `RAM`. Calls `ustore_executor_residency`."""
        return Residency(self.shared[].library.symbols().executor_residency(self.shared[].address))

    @staticmethod
    def for_ram[
        ram_origin: ImmOrigin, //
    ](
        library: Library,
        ram: RAMOptions[ram_origin] = RAMOptions(),
        cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN,
        threads: Int = 0,
        scratch_limit: Int = 0,
    ) raises Error -> Self:
        """Creates an executor of host threads for the RAM, RocksDB and LevelDB engines.
        Calls `ustore_executor_for_ram`.

        Args:
            library: The loaded engine, kept so the shared object stays mapped.
            ram: The memory domains it serves; copied, not viewed.
            cpu_class_ceiling: The newest class its threads may confine their waits and atomics to, narrowed to what the CPU runs, so a class it lacks is never refused; `UNKNOWN` sets none.
            threads: Threads to spawn; zero takes all but one in eight of the cores those domains hold.
            scratch_limit: Ceiling on each thread's scratch, past which a call answers out of memory; zero takes 16 GiB.

        Raises:
            `Error` if the domains cannot be resolved or the OS refuses the threads.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            ExecutorForRAMArguments(
                created, outcome, ram.arguments(), cpu_class_ceiling, c_size_t(threads), c_size_t(scratch_limit)
            ),
            library.symbols().executor_for_ram,
        )
        return Self(library=library, address=_created(library, outcome, created, "ustore_executor_for_ram"))

    @staticmethod
    def for_nvme[
        ram_origin: ImmOrigin, //
    ](
        library: Library,
        nvme: NVMEOptions = NVMEOptions(),
        ram: RAMOptions[ram_origin] = RAMOptions(),
        cpu_class_ceiling: CPUClass = CPUClass.UNKNOWN,
        threads: Int = 0,
        nvme_class: NVMEClass = NVMEClass.UNKNOWN,
        scratch_limit: Int = 0,
    ) raises Error -> Self:
        """Creates an executor for the NVMe engine, whose every thread submits and polls its own I/O ring.
        Calls `ustore_executor_for_nvme`.

        Args:
            library: The loaded engine, kept so the shared object stays mapped.
            nvme: How the databases it opens move bytes, and where their media sit; copied at creation.
            ram: The memory domains its threads and their staging live on, the first placing the threads; none named takes the domain `nvme.paths` share.
            cpu_class_ceiling: The newest class its threads may confine their waits and atomics to, narrowed to what the CPU runs, so a class it lacks is never refused; `UNKNOWN` sets none.
            threads: Threads to spawn; zero takes the fewest hardware queues of the disks under `nvme.paths`.
            nvme_class: The I/O engine every thread submits through; `UNKNOWN` takes the best the machine offers.
            scratch_limit: Ceiling on each thread's scratch, past which a call answers out of memory; zero takes 16 GiB.

        Raises:
            `Error` if the NVMe class is unknown, a memory domain names no NUMA node, or the OS refuses the threads.
        """
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            ExecutorForNVMEArguments(
                created,
                outcome,
                nvme,
                ram.arguments(),
                cpu_class_ceiling,
                c_size_t(threads),
                nvme_class,
                c_size_t(scratch_limit),
            ),
            library.symbols().executor_for_nvme,
        )
        return Self(library=library, address=_created(library, outcome, created, "ustore_executor_for_nvme"))

    @staticmethod
    def for_vram[
        vram_origin: ImmOrigin, streams_origin: ImmOrigin, //
    ](
        library: Library,
        vram: VRAMOptions[vram_origin] = VRAMOptions(),
        gpu_class_ceiling: GPUClass = GPUClass.UNKNOWN,
        streams: Span[Address, streams_origin] = Span[Address, ImmUntrackedOrigin](),
        scratch_limit: Int = 0,
        gds: GDS = GDS.AUTOMATIC,
    ) raises Error -> Self:
        """Orders work on one stream on every device `vram` names, which the executor creates and destroys with
        itself or adopts, all fed by the calling thread. Every call computes on the first device, where its arenas
        in VRAM live, but a filtered scan, which deals its pages across every device. Calls `ustore_executor_for_vram`.

        Parameters:
            vram_origin: The options' viewed array of positions, inferred from the argument.
            streams_origin: The viewed streams, inferred from the argument.

        Args:
            library: The loaded engine, kept so the shared object stays mapped.
            vram: The devices it drives; copied, not viewed.
            gpu_class_ceiling: The newest class dispatch may pick, every device running the newest all of them load under it; `UNKNOWN` sets none.
            streams: The caller's streams to adopt, one per device in `vram` order, an `id<MTLCommandQueue>` on
                Apple. The stream stays yours: the executor waits for it when it closes, and you destroy it
                after. None has it open its own.
            scratch_limit: Ceiling on the device scratch a call takes on each device; zero lets it grow.
            gds: How reads and compactions move bytes between the drives and the devices.

        Raises:
            `Error` with `DEVICE` if no device holds a position, `CONFIG_MISMATCH` for devices of several vendors
            or a stream on another device, or `INVALID_ARGUMENT` for a stream refused as malformed
            and for any count of them but none or one per device.
        """
        if len(streams) != 0 and len(streams) != vram.devices_count:
            raise Error(Status.INVALID_ARGUMENT, "pass no streams or one per device")
        var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
        created[] = NULL_ADDRESS
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        _cross(
            ExecutorForVRAMArguments(
                created,
                outcome,
                vram.arguments(),
                gpu_class_ceiling,
                Int(streams.unsafe_ptr()) if len(streams) != 0 else NULL_ADDRESS,
                c_size_t(scratch_limit),
                gds,
            ),
            library.symbols().executor_for_vram,
        )
        return Self(library=library, address=_created(library, outcome, created, "ustore_executor_for_vram"))

    def drain(self, mood: Mood = Mood.PARKED) raises Error:
        """Waits until no call holds the executor, then parks its threads or keeps them spinning.
        Calls `ustore_executor_drain`.

        Raises:
            `Error` for a failure of the executor itself, never one of a drained call.
        """
        var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
        outcome[] = Outcome()
        ref spawned = self.shared[]
        _cross(ExecutorDrainArguments(spawned.address, outcome, mood), spawned.library.symbols().executor_drain)
        spawned.library._check(outcome.unsafe_origin_cast[MutAnyOrigin]()[], "ustore_executor_drain")


# endregion Executors

# region Arenas


@fieldwise_init
struct Residency(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Where an arena's outputs live, `ustore_residency_t`."""

    var code: c_int
    """The raw `ustore_residency_t` value the ABI exchanges."""
    comptime RAM = Self(1)
    """Host pages, which the calling thread reads in place."""
    comptime VRAM = Self(2)
    """One device's memory, which host code reads only on Apple."""


def _arena_init(library: Library, executor: Address, residency: Residency) raises Error -> Address:
    """Makes an arena at `residency` for `executor`, or host pages for a null one. Calls `ustore_arena_init`."""
    var created = stack_allocation[1, Address]().unsafe_origin_cast[MutUntrackedOrigin]()
    created[] = NULL_ADDRESS
    var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
    outcome[] = Outcome()
    _cross(ArenaInitArguments(created, executor, residency, outcome), library.symbols().arena_init)
    return _created(library, outcome, created, "ustore_arena_init")


struct Arena:
    """The memory every output whose length scales with a call lands in, freed when it goes out of scope.

    Made in one residency, decided once; nothing is allocated until a call writes into it.
    Every call handed it rewinds and refills it, which invalidates the previous call's outputs, so a
    steady loop allocates once. One arena serves one call at a time; a second concurrent use is
    refused by the engine as `CONTENDED`, which leaves the holder's results readable. An arena
    shares the executor that made it, so a variable given another executor frees the old one only with
    its last arena.

    A result refuses every read with `CONTENDED` once a later call rewinds its arena, and a
    result over memory the host may not read refuses every host read with `DEVICE`.
    """

    var _executor: ArcPointer[_Spawned]
    """The executor that made it, which its last holder frees after the arena."""
    var _address: Address
    """The `ustore_arena_t`, never null."""
    var _device_type: Int32
    """The Arrow device type its exports name, asked once at init, so a refused read is never made."""

    def __init__(out self, library: Library) raises Error:
        """Host pages for calls on the calling thread. Calls `ustore_arena_init`."""
        self = Self(Executor(library), Residency.RAM)

    def __init__(out self, executor: Executor, residency: Residency) raises Error:
        """Memory at `residency`, serving the calls of `executor`, held until the arena is freed. Calls
        `ustore_arena_init`.

        `Residency.RAM` is memory the host reads, page-locked for a VRAM executor, whose calls land their outputs there
        before they are final, and `Residency.VRAM` that executor's first device's, which any other raises `DEVICE` for.
        """
        ref spawned = executor.shared[]
        var address = _arena_init(spawned.library, spawned.address, residency)
        self._executor = executor.shared
        self._address = address
        var device_type = stack_allocation[1, Int32]().unsafe_origin_cast[MutAnyOrigin]()
        var device_id = stack_allocation[1, Int64]().unsafe_origin_cast[MutAnyOrigin]()
        spawned.library.symbols().arena_device(address, device_type, device_id)
        self._device_type = device_type[]

    def __deinit__(deinit self):
        """Frees the arena and every output in it, then lets go of its executor. Calls `ustore_arena_free`.

        Every Arrow export of its outputs is released first.
        """
        self._executor[].library.symbols().arena_free(self._address)
        _ = self._executor^

    def residency(self) -> Residency:
        """The memory the arena was made in. Calls `ustore_arena_residency`."""
        return Residency(self._executor[].library.symbols().arena_residency(self._address))


def _stamp[origin: ImmOrigin](arena: Pointer[Arena, origin]) -> Int:
    """The generation a call about to rewind the arena brings it to, so a result stamped with it
    reads current until a later call rewinds the arena."""
    return Int(arena[]._executor[].library.symbols().arena_generation(arena[]._address)) + 1


def _open_read[origin: ImmOrigin](arena: Pointer[Arena, origin], generation: Int, detail: StaticString) raises Error:
    """Holds the arena's outputs, so no call takes it until `_close_read`, after refusing a read of a
    result over memory the host may not read. An arena a later call rewound, like one a call holds,
    reads as `CONTENDED`. Calls `ustore_arena_hold_outputs`."""
    # `ARROW_DEVICE_CUDA` and `ARROW_DEVICE_ROCM`, the memory only its own device reads
    if arena[]._device_type == 2 or arena[]._device_type == 10:
        raise Error(Status.DEVICE, detail)
    var outcome = stack_allocation[1, Outcome]().unsafe_origin_cast[MutUntrackedOrigin]()
    outcome[] = Outcome()
    _cross(
        ArenaHoldOutputsArguments(arena[]._address, outcome),
        arena[]._executor[].library.symbols().arena_hold_outputs,
    )
    arena[]._executor[].library._check(outcome.unsafe_origin_cast[MutAnyOrigin]()[], detail)
    if Int(arena[]._executor[].library.symbols().arena_generation(arena[]._address)) != generation:
        arena[]._executor[].library.symbols().arena_release_outputs(arena[]._address)
        raise Error(Status.CONTENDED, detail)


def _close_read[origin: ImmOrigin](arena: Pointer[Arena, origin]):
    """Releases the outputs `_open_read` held. Calls `ustore_arena_release_outputs`."""
    arena[]._executor[].library.symbols().arena_release_outputs(arena[]._address)


def _readable[origin: ImmOrigin](arena: Pointer[Arena, origin], generation: Int, detail: StaticString) raises Error:
    """Refuses a read as `_open_read` does, for an accessor that copies nothing out of the arena."""
    _open_read(arena, generation, detail)
    _close_read(arena)


def _entry[
    T: ImplicitlyCopyable & Deinitable, origin: ImmOrigin
](
    arena: Pointer[Arena, origin],
    generation: Int,
    address: Address,
    count: Int,
    index: Int,
    detail: StaticString,
) raises Error -> T:
    """Entry `index` of the `count` a call wrote at `address`, copied while no other call takes the arena."""
    _open_read(arena, generation, detail)
    var entries = _in_arena[T, ImmUntrackedOrigin](address, count)
    var entry = entries[index]
    _close_read(arena)
    return entry


# endregion Arenas

# region Deferred Calls


@fieldwise_init
struct Completion(Equatable, ImplicitlyCopyable, TrivialRegisterPassable):
    """Whether a verb returns with its final status or once submitted, `ustore_completion_t`.

    The receiver picks it: a handle and `handle.on(executor)` pass `BLOCKING`, and
    `handle.deferred(executor)` passes `DEFERRED`, so no verb takes it as an argument.
    """

    var code: c_int
    """The raw `ustore_completion_t` value the ABI exchanges."""
    comptime BLOCKING = Self(0)
    """Return with the final status stored and every output readable."""
    comptime DEFERRED = Self(1)
    """Return once submitted; the status reads `DEFERRED` until final."""


def _caller_slot[
    T: AnyType, origin: MutOrigin, //
](slot: Optional[Pointer[T, origin]]) -> Optional[Pointer[T, MutUntrackedOrigin]]:
    """A caller's output slot with its view erased, as the C layout names it."""
    if case .some(pointer) = slot:
        return pointer.unsafe_origin_cast[MutUntrackedOrigin]()
    return None


def _slot[T: AnyType](wanted: Bool, slot: Pointer[T, MutUntrackedOrigin]) -> Optional[Pointer[T, MutUntrackedOrigin]]:
    """An optional output slot when wanted, so the library skips that output otherwise."""
    if wanted:
        return slot
    return None


struct Unwritten(Defaultable, Deferrable, ImplicitlyCopyable):
    """The outputs of a verb that writes nothing but its outcome, and its result."""

    comptime Written = Unwritten

    def __init__(out self):
        """Holds nothing."""
        pass

    def __init__(out self, arena: Address, generation: Int, written: Unwritten, count: Int):
        """Holds nothing."""
        pass


trait Deferrable(Deinitable, Movable):
    """What a verb's caller reads once the call is final, built from what the engine wrote."""

    comptime Written: ImplicitlyCopyable & Defaultable & Deinitable
    """The fixed-size outputs the engine writes through, such as views into the arena."""

    def __init__(out self, arena: Address, generation: Int, written: Self.Written, count: Int):
        """Adopts what the call wrote into `arena`, stamped `generation`, for `count` tasks."""
        ...


trait Arguments(Deinitable, ImplicitlyCopyable):
    """One verb's argument structure, laid out as the ABI declares it, with its inputs already set."""

    comptime Written: ImplicitlyCopyable & Defaultable & Deinitable
    """The fixed-size outputs the engine writes through."""
    comptime symbol: StaticString
    """The C entry point, named in every error."""

    def bind(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        written: Pointer[Self.Written, MutUntrackedOrigin],
        arena: Address,
    ):
        """Sets the handle, executor, outcome, completion, output slots and arena of the receiver's call."""
        ...

    @staticmethod
    def verb(library: Library) -> Verb[Self]:
        """The resolved entry point."""
        ...


@fieldwise_init
struct CallSlots[Outputs: ImplicitlyCopyable & Defaultable & Deinitable](ImplicitlyCopyable):
    """The outcome and the fixed-size outputs one call writes through, at one stable address."""

    var outcome: Outcome
    var outputs: Self.Outputs

    def __init__(out self):
        """Zeroes the outcome and defaults every output."""
        self.outcome = Outcome()
        self.outputs = Self.Outputs()


trait Call(Deinitable, Movable):
    """One verb crossing into the engine: what the caller keeps allocated until final, and how its outputs become a result.

    Each receiver routes the same `Call`: a handle and `handle.on(executor)` block on it, and
    `handle.deferred(executor)` wraps it in a `Deferred`, which is what keeps the verbs symmetric.
    """

    comptime Outputs: ImplicitlyCopyable & Defaultable & Deinitable
    """The fixed-size outputs the engine writes through."""
    comptime Result: Movable & Deinitable
    """What a successful call answers."""
    comptime symbol: StaticString
    """The C entry point, named in every error."""

    def submit(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        outputs: Pointer[Self.Outputs, MutUntrackedOrigin],
    ):
        """Crosses into the engine."""
        ...

    def stamp(self) -> Int:
        """Answers the generation the call brings its arena to, asked before `submit`, as a pool rewinds later."""
        ...

    def conclude(deinit self, outputs: Self.Outputs, generation: Int) -> Self.Result:
        """Adopts what the final call wrote, success or not, and builds the result around its arena."""
        ...


struct _Crossing[A: Arguments, R: Deferrable, origin: Origin, inputs: ImmOrigin](Call):
    """The crossing of one verb: its argument structure, the arena its outputs land in, and how many tasks
    it holds. `inputs` is the union of every viewed input, kept alive with the call."""

    comptime Outputs = Self.A.Written
    comptime Result = Self.R
    comptime symbol: StaticString = Self.A.symbol
    var arguments: Self.A
    var arena: Optional[Pointer[Arena, Self.origin]]
    var count: Int

    def __init__(out self, arguments: Self.A, arena: Optional[Pointer[Arena, Self.origin]], count: Int):
        """Wraps a verb's arguments with the arena it rewinds, if any."""
        self.arguments = arguments
        self.arena = arena
        self.count = count

    def submit(
        mut self,
        scope: Scope,
        completion: Completion,
        outcome: Pointer[Outcome, MutUntrackedOrigin],
        outputs: Pointer[Self.A.Written, MutUntrackedOrigin],
    ):
        var arena = NULL_ADDRESS
        if case .some(held_arena) = self.arena:
            arena = held_arena[]._address
        self.arguments.bind(scope, completion, outcome, outputs, arena)
        _cross(self.arguments, Self.A.verb(scope.library))

    def stamp(self) -> Int:
        if case .some(held_arena) = self.arena:
            return _stamp(held_arena)
        return 0

    def conclude(deinit self, outputs: Self.A.Written, generation: Int) -> Self.R:
        return Self.R(_address_of(self.arena), generation, rebind[Self.R.Written](outputs), self.count)


def _block[C: Call](scope: Scope, var call: C) raises Error -> C.Result:
    """Runs one call to its final status, its slots on the stack, and answers its result or raises."""
    var slots = stack_allocation[1, CallSlots[C.Outputs]]()
    slots[unsafe_offset=0] = CallSlots[C.Outputs]()
    var mutable_slots = slots.unsafe_origin_cast[MutAnyOrigin]()
    var generation = call.stamp()
    call.submit(
        scope,
        Completion.BLOCKING,
        Pointer(to=mutable_slots[unsafe_offset=0].outcome).unsafe_origin_cast[MutUntrackedOrigin](),
        Pointer(to=mutable_slots[unsafe_offset=0].outputs).unsafe_origin_cast[MutUntrackedOrigin](),
    )
    ref written = mutable_slots[unsafe_offset=0]
    var result = call^.conclude(written.outputs, generation)
    scope.library._check(written.outcome, C.symbol)
    return result^


def _requeue(handle: AnyCoroutine):
    """Returns the suspended coroutine to the runtime while the engine works."""
    _async_execute[NoneType](handle, -1)


union _DeferredState[C: Call]:
    case pending(Optional[Self.C])
    case completed(Self.C.Result)
    case failed(Error)


struct Deferred[C: Call, origin: ImmOrigin]:
    """A call submitted to an executor, which holds its outcome and outputs inline until it is final. Binding-only.

    It never moves: a receiver builds it in the caller's place and submits it there, so the engine
    writes into it directly. `status` reads `DEFERRED` until then, without blocking, and `wait`
    blocks until the call is final and answers its result or raises its failure, as many times as
    it is asked. `await` answers the same, yielding to the runtime while the call is pending. The
    result is the view a blocking call answers, viewing the same arena. Dropping an unfinished one
    waits, so nothing the engine still writes is ever freed under it. Its origin keeps the handle and
    the executor of its receiver alive for as long as this is, and the crossing's origins keep the
    arena, the executor that made it and every viewed input alive the same way.

    Parameters:
        C: The verb's crossing, which names the result.
        origin: The union of everything the call views.
    """

    var library: Library
    """The loaded engine, held so the wait can still reach `ustore_outcome_wait`."""
    var slots: CallSlots[Self.C.Outputs]
    """The outcome and outputs the engine writes."""
    var state: _DeferredState[Self.C]
    """The submitted call until final, then its cached result or failure."""
    var generation: Int
    """The stamp taken before submission, so a result waited on late still reads as stale."""

    def _slots(mut self) -> Pointer[CallSlots[Self.C.Outputs], MutAnyOrigin]:
        """The slots, through the origin the engine's writes need."""
        return Pointer(to=self.slots).unsafe_origin_cast[MutAnyOrigin]()

    def __init__(out self, scope: Scope, var call: Self.C):
        """Submits `call` deferred, on the receiver's executor."""
        self.library = scope.library
        self.slots = CallSlots[Self.C.Outputs]()
        self.state = .pending(call^)
        self.generation = 0
        var slots = self._slots()
        guard case .pending(ref pending) = self.state else:
            abort()
        self.generation = pending.value().stamp()
        pending.value().submit(
            scope,
            Completion.DEFERRED,
            Pointer(to=slots[].outcome).unsafe_origin_cast[MutUntrackedOrigin](),
            Pointer(to=slots[].outputs).unsafe_origin_cast[MutUntrackedOrigin](),
        )

    def __deinit__(deinit self):
        """Waits until the call is final, then frees what the call owned. Calls `ustore_outcome_wait`."""
        var slots = self._slots()
        if case .pending(ref pending) = self.state:
            _ = self.library.symbols().outcome_wait(Pointer(to=slots[].outcome))
            _ = pending.take().conclude(slots[].outputs, self.generation)
        _ = self.library^

    def _outcome(self) -> Pointer[Outcome, MutAnyOrigin]:
        """The status word and detail shared with the engine."""
        return Pointer(to=self.slots.outcome).unsafe_mut_cast[True]().unsafe_origin_cast[MutAnyOrigin]()

    def status(self) -> Status:
        """`DEFERRED` until the call is final, then its final status; never blocks. Calls `ustore_outcome_status`."""
        if case .pending(_) = self.state:
            return Status(self.library.symbols().outcome_status(self._outcome()))
        return Status(self.slots.outcome.status)

    def _finish(mut self) raises Error -> ref[self] Self.C.Result:
        """Concludes the call once a wait or a final status has published its outputs."""
        var slots = self._slots()
        if case .pending(ref pending) = self.state:
            ref written = slots[]
            var result = pending.take().conclude(written.outputs, self.generation)
            if written.outcome.status == c_int(0):
                self.state = .completed(result^)
            else:
                self.state = .failed(self.library._error(written.outcome, Self.C.symbol))
        match self.state:
            case .completed(ref answer):
                return Pointer(to=answer).unsafe_origin_cast[origin_of(self)]()[]
            case .failed(error):
                raise error
            case .pending(_):
                abort()

    def wait(mut self) raises Error -> ref[self] Self.C.Result:
        """Blocks until the call is final, then answers its result or raises its failure, every time it
        is asked. Calls `ustore_outcome_wait`.

        Returns:
            The result, owned by this `Deferred` and viewed for as long as it is.

        Raises:
            `Error` holding the call's failure, whether the engine or the binding refused it.
        """
        if case .pending(_) = self.state:
            _ = self.library.symbols().outcome_wait(self._outcome())
        return self._finish()

    @always_inline
    def __await__(mut self) raises Error -> ref[self] Self.C.Result:
        """Yields to the runtime until the call is final, then answers as `wait` does.
        Calls `ustore_outcome_status`.

        Returns:
            The result, owned by this `Deferred` and viewed for as long as it is.

        Raises:
            `Error` carrying the call's failure, whether the engine or the binding refused it.
        """
        while self.status() == Status.DEFERRED:
            _suspend_async(_requeue)
        return self._finish()


# endregion Deferred Calls
