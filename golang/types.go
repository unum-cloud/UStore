// Shared vocabulary of every UStore header: statuses, enums, strings, executors, arenas and calls.
//
// File: golang/types.go
// Author: Ash Vardanian
// Date: November 18, 2026

package ustore

import (
	"bytes"
	"errors"
	"fmt"
	"runtime"
	"runtime/cgo"
	"unsafe"
)

/*
#cgo CFLAGS: -I${SRCDIR}/../c
#cgo LDFLAGS: -lustore_static
#cgo linux LDFLAGS: -lstdc++ -lm -lpthread
#cgo darwin LDFLAGS: -lc++
#cgo freebsd LDFLAGS: -lc++ -lm -lpthread
#cgo windows LDFLAGS: -lstdc++ -lbcrypt

// A function is noescape when C keeps none of its Go pointers past the call, and nocallback when
// its argument structure carries no callback field: an executor runs only the callbacks of the call
// that names them.
#cgo noescape ustore_outcome_status
#cgo nocallback ustore_outcome_status
#cgo noescape ustore_outcome_wait
#cgo nocallback ustore_outcome_wait
#cgo noescape ustore_executor_for_ram
#cgo nocallback ustore_executor_for_ram
#cgo noescape ustore_executor_for_nvme
#cgo nocallback ustore_executor_for_nvme
#cgo noescape ustore_executor_for_vram
#cgo nocallback ustore_executor_for_vram
#cgo noescape ustore_executor_drain
#cgo nocallback ustore_executor_drain
#cgo noescape ustore_executor_close
#cgo nocallback ustore_executor_close
#cgo noescape ustore_gpu_devices
#cgo nocallback ustore_gpu_devices
#cgo noescape ustore_device_from_name
#cgo nocallback ustore_device_from_name
#cgo noescape ustore_arena_init
#cgo nocallback ustore_arena_init
#cgo noescape ustore_arena_close
#cgo nocallback ustore_arena_close
#cgo noescape ustore_go_hold_outputs
#cgo nocallback ustore_go_hold_outputs
#cgo noescape ustore_arena_release_outputs
#cgo nocallback ustore_arena_release_outputs
#cgo noescape ustore_arena_generation
#cgo nocallback ustore_arena_generation
#cgo noescape ustore_arena_residency
#cgo nocallback ustore_arena_residency
#cgo noescape ustore_executor_residency
#cgo nocallback ustore_executor_residency
#cgo noescape ustore_arena_device
#cgo nocallback ustore_arena_device
#cgo noescape ustore_status_from_name
#cgo nocallback ustore_status_from_name
#cgo noescape ustore_phase_from_name
#cgo nocallback ustore_phase_from_name
#cgo noescape ustore_pattern_kind_from_name
#cgo nocallback ustore_pattern_kind_from_name
#cgo noescape ustore_case_sensitivity_from_name
#cgo nocallback ustore_case_sensitivity_from_name
#cgo noescape ustore_mood_from_name
#cgo nocallback ustore_mood_from_name
#cgo noescape ustore_cpu_class_from_name
#cgo nocallback ustore_cpu_class_from_name
#cgo noescape ustore_nvme_class_from_name
#cgo nocallback ustore_nvme_class_from_name
#cgo noescape ustore_gds_from_name
#cgo nocallback ustore_gds_from_name
#cgo noescape ustore_residency_name
#cgo nocallback ustore_residency_name
#cgo noescape ustore_gpu_class_from_name
#cgo nocallback ustore_gpu_class_from_name

#include "shim.h"
*/
import "C"

// region: Errors

// Status names what went wrong, in a vocabulary shared by every engine and by this binding.
// Validation performed here before a call crosses reports the status the engine would have
// reported for the same fault.
//
// A Status is an error, so errors.Is matches any failure carrying it against a bare Status.
type Status int32

// The statuses a call ends in. Only [Deferred.Status] reports StatusDeferred, the one status that
// is not final.
const (
	// StatusSuccess means the call succeeded and carries no message.
	StatusSuccess Status = C.ustore_status_success_k
	// StatusDeferred means the call was submitted deferred and is not final yet.
	StatusDeferred Status = C.ustore_status_deferred_k
	// StatusOutOfMemory means an allocation could not be satisfied.
	StatusOutOfMemory Status = C.ustore_status_out_of_memory_k
	// StatusReadOnly means the call would change a database opened read-only.
	StatusReadOnly Status = C.ustore_status_read_only_k
	// StatusIO means a file or directory could not be opened, read, written, or closed.
	StatusIO Status = C.ustore_status_io_k
	// StatusDevice means a device could not be selected or its memory claimed, or the call's executor,
	// database and arena belong to different residencies or devices.
	StatusDevice Status = C.ustore_status_device_k
	// StatusMalformed means stored or supplied data could not be decoded.
	StatusMalformed Status = C.ustore_status_malformed_k
	// StatusInternal means the engine failed in a way no other status names.
	StatusInternal Status = C.ustore_status_internal_k
	// StatusOverflow means a count passed what its word holds, like the views holding one arena's
	// outputs.
	StatusOverflow Status = C.ustore_status_overflow_k
	// StatusUninitialized means the call needs a handle that was never opened or is closed.
	StatusUninitialized Status = C.ustore_status_uninitialized_k
	// StatusConfigMismatch means the handles or arguments are each well-formed but cannot be joined.
	StatusConfigMismatch Status = C.ustore_status_config_mismatch_k
	// StatusContended means the call was refused rather than waited for: another call holds its
	// executor, arena, cursor or transaction.
	StatusContended Status = C.ustore_status_contended_k
	// StatusCancelled means a progress handler stopped the call, which unwound and published nothing.
	StatusCancelled Status = C.ustore_status_cancelled_k
	// StatusUnsupported means the engine or build does not implement what the call asks for.
	StatusUnsupported Status = C.ustore_status_unsupported_k
	// StatusInvalidArgument means an argument is missing, contradicts another one, or carries a choice
	// the call does not accept.
	StatusInvalidArgument Status = C.ustore_status_invalid_argument_k
	// StatusNotFound means a collection, a directory, or a document a modification needs does not
	// exist.
	StatusNotFound Status = C.ustore_status_not_found_k
	// StatusAlreadyExists means a collection name or a document the call creates is already taken.
	StatusAlreadyExists Status = C.ustore_status_already_exists_k
	// StatusWriteConflict means a concurrent writer changed a key this transaction wrote.
	StatusWriteConflict Status = C.ustore_status_write_conflict_k
	// StatusReadConflict means a concurrent writer changed a key this transaction read.
	StatusReadConflict Status = C.ustore_status_read_conflict_k
	// StatusPhantomConflict means a concurrent writer inserted into a range this transaction scanned.
	StatusPhantomConflict Status = C.ustore_status_phantom_conflict_k
	// StatusCapacityExhausted means a hard design ceiling was reached.
	StatusCapacityExhausted Status = C.ustore_status_capacity_exhausted_k
)

// String renders the status as the library spells it, such as "not-found".
func (status Status) String() string {
	return C.GoString(C.ustore_status_name(C.ustore_status_t(status)))
}

// StatusFromName reads a status back from the spelling [Status.String] renders.
func StatusFromName(name string) (Status, error) {
	var status C.ustore_status_t
	err := named(C.ustore_status_from_name(view(name), &status))
	return Status(status), err
}

// Error implements the error interface, so a bare Status is an errors.Is target.
func (status Status) Error() string { return status.String() }

// Error is one failed call: a status every caller can branch on, and the detail the status
// cannot carry. Reach the status with errors.Is or errors.As.
type Error struct {
	Status  Status
	Message string
}

// Error implements the error interface.
func (failure *Error) Error() string {
	if failure.Message == "" || failure.Message == failure.Status.String() {
		return fmt.Sprintf("ustore: %s", failure.Status)
	}
	return fmt.Sprintf("ustore: %s: %s", failure.Status, failure.Message)
}

// Unwrap exposes the status, which is what errors.Is compares.
func (failure *Error) Unwrap() error { return failure.Status }

// fail builds the failure this binding reports for a fault it caught before the boundary.
func fail(status Status, message string) *Error {
	return &Error{Status: status, Message: message}
}

// check turns a final outcome into a Go error. Messages are static library storage and need no
// deallocation, so the copy is the only cost.
func check(outcome C.ustore_outcome_t) error {
	if outcome.status == C.ustore_status_success_k {
		return nil
	}
	return &Error{Status: Status(outcome.status), Message: C.GoString(outcome.message)}
}

// named turns the status a spelling lookup answers into a Go error.
func named(status C.ustore_status_t) error {
	if status == C.ustore_status_success_k {
		return nil
	}
	return fail(Status(status), "the spelling names no value of its enum")
}

// endregion: Errors

// region: Strings

// TapeView passes a ragged batch of byte strings as Apache Arrow lays one out: the bytes end to
// end, and one more offset than strings around them, string i spanning offsets[i] up to
// offsets[i+1].
//
// A TapeView views and never owns, and the binding pins both slices until each call it crosses is
// final. The zero TapeView is the empty batch, which a verb reads as its input's default.
type TapeView struct {
	data    []byte
	offsets []uint32
	wide    []uint64
}

// U32Tape views bytes end to end around len(offsets) - 1 strings, in Arrow's binary layout.
//
// Panics when the offsets overrun the bytes, which names a caller's arithmetic mistake rather than
// a condition the library could report.
func U32Tape(data []byte, offsets []uint32) TapeView {
	if len(offsets) == 0 || uint64(offsets[len(offsets)-1]) > uint64(len(data)) {
		panic("ustore: a tape needs one more offset than strings, the last within its bytes")
	}
	return TapeView{data: data, offsets: offsets}
}

// U64Tape views bytes end to end around len(offsets) - 1 strings, in Arrow's large binary layout.
//
// Panics when the offsets overrun the bytes.
func U64Tape(data []byte, offsets []uint64) TapeView {
	if len(offsets) == 0 || offsets[len(offsets)-1] > uint64(len(data)) {
		panic("ustore: a tape needs one more offset than strings, the last within its bytes")
	}
	return TapeView{data: data, wide: offsets}
}

// TapeOf packs strings end to end into a fresh TapeView, one entry apiece, with 32-bit offsets
// while the bytes fit in 4 GiB and 64-bit beyond.
func TapeOf[Text ~string | ~[]byte](texts ...Text) TapeView {
	total := 0
	for _, entry := range texts {
		total += len(entry)
	}
	data := make([]byte, 0, total)
	if uint64(total) <= 0xFFFFFFFF {
		offsets := make([]uint32, 1, len(texts)+1)
		for _, entry := range texts {
			data = append(data, entry...)
			offsets = append(offsets, uint32(len(data)))
		}
		return TapeView{data: data, offsets: offsets}
	}
	offsets := make([]uint64, 1, len(texts)+1)
	for _, entry := range texts {
		data = append(data, entry...)
		offsets = append(offsets, uint64(len(data)))
	}
	return TapeView{data: data, wide: offsets}
}

// Len reports how many strings the tape spans.
func (tape TapeView) Len() uint {
	if len(tape.wide) != 0 {
		return uint(len(tape.wide)) - 1
	}
	if len(tape.offsets) != 0 {
		return uint(len(tape.offsets)) - 1
	}
	return 0
}

// stringsTape is the tape member of a strings view's data union, which cgo hands over as bytes.
type stringsTape struct {
	data    unsafe.Pointer
	offsets unsafe.Pointer
}

// Strings is a ragged batch a call wrote into its arena as a tape, readable until the arena serves
// another call.
type Strings struct {
	raw   C.ustore_strings_view_t
	count uint
	arena arenaWrite
}

// Len reports how many strings the call wrote.
func (strings Strings) Len() uint { return strings.count }

// stamped names the write the strings read once handed out, which checks every later read.
func (strings Strings) stamped(write arenaWrite) Strings {
	strings.arena = write
	return strings
}

// span reports where string index starts and ends, in bytes.
func (strings Strings) span(index uint) (uint64, uint64) {
	tape := (*stringsTape)(unsafe.Pointer(&strings.raw.data))
	if strings.raw.layout == C.ustore_strings_layout_u64_tape_k {
		offsets := unsafe.Slice((*uint64)(tape.offsets), strings.count+1)
		return offsets[index], offsets[index+1]
	}
	offsets := unsafe.Slice((*uint32)(tape.offsets), strings.count+1)
	return uint64(offsets[index]), uint64(offsets[index+1])
}

// Get views string index in the arena; index must be below [Strings.Len].
func (strings Strings) Get(index uint) ([]byte, error) {
	if err := strings.arena.hold(); err != nil {
		return nil, err
	}
	defer strings.arena.release()
	return strings.at(index), nil
}

// at views string index of memory the caller holds.
func (strings Strings) at(index uint) []byte {
	begin, end := strings.span(index)
	if begin == end {
		return nil
	}
	tape := (*stringsTape)(unsafe.Pointer(&strings.raw.data))
	return unsafe.Slice((*byte)(unsafe.Add(tape.data, begin)), end-begin)
}

// sized gives a tape the count its call reported, or nothing when the call wrote no tape.
func (strings Strings) sized(count uint) Strings {
	if (*stringsTape)(unsafe.Pointer(&strings.raw.data)).offsets == nil {
		return Strings{}
	}
	strings.count = count
	return strings
}

// TapeView passes the strings back as an input, so a tape one call wrote is written again as it is,
// valid while the arena holds it.
func (strings Strings) TapeView() (TapeView, error) {
	if err := strings.arena.hold(); err != nil {
		return TapeView{}, err
	}
	defer strings.arena.release()
	return strings.tape(), nil
}

// tape views strings of memory the caller holds as an input.
func (strings Strings) tape() TapeView {
	if strings.count == 0 {
		return TapeView{}
	}
	tape := (*stringsTape)(unsafe.Pointer(&strings.raw.data))
	_, end := strings.span(strings.count - 1)
	data := unsafe.Slice((*byte)(tape.data), end)
	if strings.raw.layout == C.ustore_strings_layout_u64_tape_k {
		return TapeView{data: data, wide: unsafe.Slice((*uint64)(tape.offsets), strings.count+1)}
	}
	return TapeView{data: data, offsets: unsafe.Slice((*uint32)(tape.offsets), strings.count+1)}
}

// endregion: Strings

// region: Enums

// Phase is the kind of work a plan is doing, shared by every long operation.
type Phase int32

const (
	// PhaseNone means no plan, or one that has not started.
	PhaseNone Phase = C.ustore_phase_none_k
	// PhaseFlush writes what memory holds to storage.
	PhaseFlush Phase = C.ustore_phase_flush_k
	// PhaseMerge merges or vacuums the stored versions one unit at a time.
	PhaseMerge Phase = C.ustore_phase_merge_k
	// PhaseReclaim frees what no reader reaches any more.
	PhaseReclaim Phase = C.ustore_phase_reclaim_k
	// PhaseDone means the plan ran to its end, and nothing is pending.
	PhaseDone Phase = C.ustore_phase_done_k
)

// String renders the phase as the library spells it.
func (phase Phase) String() string { return C.GoString(C.ustore_phase_name(C.ustore_phase_t(phase))) }

// PhaseFromName reads a phase back from the spelling [Phase.String] renders.
func PhaseFromName(name string) (Phase, error) {
	var phase C.ustore_phase_t
	err := named(C.ustore_phase_from_name(view(name), &phase))
	return Phase(phase), err
}

// PhaseProgress is where a plan stands: its phase, that phase's position in the plan, and its own
// count, laid out as ustore_phase_progress_t.
type PhaseProgress struct {
	// Phase is the kind of work in hand.
	Phase Phase
	// Ordinal is this phase's position among the ones the plan runs, from zero.
	Ordinal uint64
	// Completed counts the units of this phase done.
	Completed uint64
	// Total counts the units of this phase in all.
	Total uint64
}

// The library writes the progress of a plan in place, so the two layouts must agree.
var _ = [1]struct{}{}[unsafe.Sizeof(PhaseProgress{})-unsafe.Sizeof(C.ustore_phase_progress_t{})]

// PatternKind is what the strings of [Patterns] are matched as.
type PatternKind int32

const (
	// PatternRegex matches regular expressions, of which a value matches at least one somewhere.
	PatternRegex PatternKind = C.ustore_pattern_kind_regex_k
	// PatternSubstrings matches literal substrings, found together through Aho-Corasick.
	PatternSubstrings PatternKind = C.ustore_pattern_kind_substrings_k
)

// String renders the pattern kind as the library spells it.
func (kind PatternKind) String() string {
	return C.GoString(C.ustore_pattern_kind_name(C.ustore_pattern_kind_t(kind)))
}

// PatternKindFromName reads a pattern kind back from the spelling [PatternKind.String] renders.
func PatternKindFromName(name string) (PatternKind, error) {
	var kind C.ustore_pattern_kind_t
	err := named(C.ustore_pattern_kind_from_name(view(name), &kind))
	return PatternKind(kind), err
}

// CaseSensitivity is whether patterns compare bytes as they are or after Unicode case folding.
type CaseSensitivity int32

const (
	// Cased compares bytes as they are.
	Cased CaseSensitivity = C.ustore_case_sensitivity_cased_k
	// Uncased folds the case of both the patterns and the values.
	Uncased CaseSensitivity = C.ustore_case_sensitivity_uncased_k
)

// String renders the case sensitivity as the library spells it.
func (sensitivity CaseSensitivity) String() string {
	return C.GoString(C.ustore_case_sensitivity_name(C.ustore_case_sensitivity_t(sensitivity)))
}

// CaseSensitivityFromName reads a case sensitivity back from the spelling [CaseSensitivity.String]
// renders.
func CaseSensitivityFromName(name string) (CaseSensitivity, error) {
	var sensitivity C.ustore_case_sensitivity_t
	err := named(C.ustore_case_sensitivity_from_name(view(name), &sensitivity))
	return CaseSensitivity(sensitivity), err
}

// Patterns keeps the values or strings a scan or a walk lists to the ones matching, shared by every
// task of the call; the zero value matches everything.
type Patterns struct {
	// Patterns are the expressions or substrings to match.
	Patterns TapeView
	// Kind is what the patterns are matched as.
	Kind PatternKind
	// Sensitivity is whether matching folds case.
	Sensitivity CaseSensitivity
	// Weights holds one weight per substring pattern, which turns on BM25 scores, or nothing.
	Weights []float32
}

// check refuses weights that do not pair one per pattern, which the library would read past.
func (patterns Patterns) check() error {
	if len(patterns.Weights) != 0 && uint(len(patterns.Weights)) != patterns.Patterns.Len() {
		return fail(StatusInvalidArgument, "pass no weights or one per pattern")
	}
	return nil
}

// endregion: Enums

// region: Callbacks

// ProgressCallback is called with the units a long call finished so far and the units it finishes
// if it runs to the end; false stops it, which then fails with [StatusCancelled] and publishes
// nothing. It never runs on two threads at once, and it must not panic.
type ProgressCallback func(finished, total uint64) bool

//export ustoreContinues
func ustoreContinues(finished, total C.ustore_size_t, state unsafe.Pointer) C.ustore_continuation_t {
	if (*cgo.Handle)(state).Value().(ProgressCallback)(uint64(finished), uint64(total)) {
		return C.ustore_continue_k
	}
	return C.ustore_cancel_k
}

// slots is what the library reads and writes for every verb: the outcome, and the handles its
// callbacks reach Go through, each passed to its C trampoline as an opaque handle in the frame
// rather than a Go pointer, since the closures hold Go pointers the cgo rules forbid handing to C.
type slots struct {
	outcome C.ustore_outcome_t
	// predicate is the handle of a filtering verb's admitter, or zero.
	predicate cgo.Handle
	// progress is the handle of a reporting verb's progress callback, or zero.
	progress cgo.Handle
}

// deleteHandles ends the handles its callbacks reached Go through, once the call is final.
func (slots *slots) deleteHandles() {
	for _, handle := range []*cgo.Handle{&slots.predicate, &slots.progress} {
		if *handle != 0 {
			handle.Delete()
			*handle = 0
		}
	}
}

// progress passes an optional handler and its report count as the struct a reporting verb takes.
func (call *call) progress(progress ProgressCallback, steps uint) C.ustore_progress_t {
	if progress == nil {
		return C.ustore_progress_t{}
	}
	call.slots.progress = cgo.NewHandle(progress)
	return C.ustore_progress_t{
		callback: C.ustore_go_continues(),
		state:    unsafe.Pointer(&call.slots.progress),
		steps:    C.ustore_size_t(steps),
	}
}

// endregion: Callbacks

// region: Classes

// CPUClass is the CPU generation a database or an executor confines itself to; the zero value sets
// no ceiling.
type CPUClass int32

const (
	// CPUClassUnknown picks the newest class this machine runs.
	CPUClassUnknown CPUClass = C.ustore_cpu_class_unknown_k
	// CPUClassSerial is the portable floor every CPU runs.
	CPUClassSerial CPUClass = C.ustore_cpu_class_serial_k
	// CPUClassMonoversioned is the one class of a monoversioned build.
	CPUClassMonoversioned CPUClass = C.ustore_cpu_class_monoversioned_k
	// CPUClassIntelHaswell is x86 from Intel Haswell on.
	CPUClassIntelHaswell CPUClass = C.ustore_cpu_class_intel_haswell_k
	// CPUClassIntelSierra is x86 efficiency cores from Intel Sierra Forest on.
	CPUClassIntelSierra CPUClass = C.ustore_cpu_class_intel_sierra_k
	// CPUClassIntelSkylake is x86 server cores from Intel Skylake on.
	CPUClassIntelSkylake CPUClass = C.ustore_cpu_class_intel_skylake_k
	// CPUClassIntelIcelake is x86 server cores from Intel Ice Lake on.
	CPUClassIntelIcelake CPUClass = C.ustore_cpu_class_intel_icelake_k
	// CPUClassAWSG2 is Arm from AWS Graviton 2 on.
	CPUClassAWSG2 CPUClass = C.ustore_cpu_class_aws_g2_k
	// CPUClassAppleM2 is Arm from Apple M2 on.
	CPUClassAppleM2 CPUClass = C.ustore_cpu_class_apple_m2_k
	// CPUClassAWSG5 is Arm server cores from AWS Graviton 5 on.
	CPUClassAWSG5 CPUClass = C.ustore_cpu_class_aws_g5_k
	// CPUClassAlibabaC930 is RISC-V with RVV, Zawrs and Zacas, from Alibaba's C930 on.
	CPUClassAlibabaC930 CPUClass = C.ustore_cpu_class_alibaba_c930_k
	// CPUClassIBMPower10 is Power from POWER10 on.
	CPUClassIBMPower10 CPUClass = C.ustore_cpu_class_ibm_power10_k
)

// String renders the class as the library spells it, such as "intel-haswell".
func (class CPUClass) String() string {
	return C.GoString(C.ustore_cpu_class_name(C.ustore_cpu_class_t(class)))
}

// CPUClassFromName reads a CPU class back from the spelling [CPUClass.String] renders.
func CPUClassFromName(name string) (CPUClass, error) {
	var class C.ustore_cpu_class_t
	err := named(C.ustore_cpu_class_from_name(view(name), &class))
	return CPUClass(class), err
}

// NVMEClass is an I/O engine an NVMe executor moves bytes between its files and memory through.
type NVMEClass int32

const (
	// NVMEClassUnknown takes io_uring where the kernel offers it, Linux AIO where it offers only
	// that, and blocking calls elsewhere.
	NVMEClassUnknown NVMEClass = C.ustore_nvme_class_unknown_k
	// NVMEClassPOSIX takes positioned reads and writes that block the polling thread.
	NVMEClassPOSIX NVMEClass = C.ustore_nvme_class_posix_k
	// NVMEClassLinuxAIO takes Linux AIO on unbuffered files.
	NVMEClassLinuxAIO NVMEClass = C.ustore_nvme_class_linux_aio_k
	// NVMEClassLinuxUring takes io_uring on unbuffered files.
	NVMEClassLinuxUring NVMEClass = C.ustore_nvme_class_linux_uring_k
	// NVMEClassLinuxSPDK takes SPDK's user-space driver on NVMe devices the process owns.
	NVMEClassLinuxSPDK NVMEClass = C.ustore_nvme_class_linux_spdk_k
)

// String renders the class as the library spells it.
func (class NVMEClass) String() string {
	return C.GoString(C.ustore_nvme_class_name(C.ustore_nvme_class_t(class)))
}

// NVMEClassFromName reads an NVMe class back from the spelling [NVMEClass.String] renders.
func NVMEClassFromName(name string) (NVMEClass, error) {
	var class C.ustore_nvme_class_t
	err := named(C.ustore_nvme_class_from_name(view(name), &class))
	return NVMEClass(class), err
}

// GDS is how a VRAM executor moves bytes through GPUDirect Storage, between the drives and its
// device.
type GDS int32

const (
	// GDSAutomatic transfers directly where the driver is loaded, and through cuFile's compatibility
	// mode elsewhere.
	GDSAutomatic GDS = C.ustore_gds_automatic_k
	// GDSDirect transfers directly, refused with [StatusDevice] where the driver is absent.
	GDSDirect GDS = C.ustore_gds_direct_k
	// GDSCompatibility bounces through host pages cuFile manages.
	GDSCompatibility GDS = C.ustore_gds_compatibility_k
)

// String renders the mode as the library spells it.
func (gds GDS) String() string { return C.GoString(C.ustore_gds_name(C.ustore_gds_t(gds))) }

// GDSFromName reads a GPUDirect Storage mode back from the spelling [GDS.String] renders.
func GDSFromName(name string) (GDS, error) {
	var gds C.ustore_gds_t
	err := named(C.ustore_gds_from_name(view(name), &gds))
	return GDS(gds), err
}

// GPUVendor is a GPU vendor one binary drives, each through a runtime opened on first use.
type GPUVendor int32

const (
	// GPUVendorUnknown names no vendor.
	GPUVendorUnknown GPUVendor = C.ustore_gpu_vendor_unknown_k
	// GPUVendorNVIDIA drives NVIDIA devices through the CUDA driver.
	GPUVendorNVIDIA GPUVendor = C.ustore_gpu_vendor_nvidia_k
	// GPUVendorAMD drives AMD devices through the HIP runtime.
	GPUVendorAMD GPUVendor = C.ustore_gpu_vendor_amd_k
	// GPUVendorApple drives Apple devices through Metal.
	GPUVendorApple GPUVendor = C.ustore_gpu_vendor_apple_k
)

// String renders the vendor as the library spells it.
func (vendor GPUVendor) String() string {
	return C.GoString(C.ustore_gpu_vendor_name(C.ustore_gpu_vendor_t(vendor)))
}

// GPUClass is a GPU generation UStore tells apart; a class implies its vendor, and the zero value
// sets no ceiling.
type GPUClass int32

const (
	// GPUClassUnknown is no class.
	GPUClassUnknown GPUClass = C.ustore_gpu_class_unknown_k
	// GPUClassNVIDIAAmpere is Ampere-class NVIDIA, and every later GPU that compiles its PTX.
	GPUClassNVIDIAAmpere GPUClass = C.ustore_gpu_class_nvidia_ampere_k
	// GPUClassNVIDIAAda is Ada-class NVIDIA.
	GPUClassNVIDIAAda GPUClass = C.ustore_gpu_class_nvidia_ada_k
	// GPUClassNVIDIAHopper is Hopper-class NVIDIA.
	GPUClassNVIDIAHopper GPUClass = C.ustore_gpu_class_nvidia_hopper_k
	// GPUClassNVIDIABlackwell is Blackwell-class NVIDIA.
	GPUClassNVIDIABlackwell GPUClass = C.ustore_gpu_class_nvidia_blackwell_k
	// GPUClassNVIDIABlackwellRTX is consumer Blackwell NVIDIA.
	GPUClassNVIDIABlackwellRTX GPUClass = C.ustore_gpu_class_nvidia_blackwellrtx_k
	// GPUClassNVIDIARubin is Rubin-class NVIDIA.
	GPUClassNVIDIARubin GPUClass = C.ustore_gpu_class_nvidia_rubin_k
	// GPUClassAMDCDNA3 is CDNA3 AMD, gfx942.
	GPUClassAMDCDNA3 GPUClass = C.ustore_gpu_class_amd_cdna3_k
	// GPUClassAMDCDNA4 is CDNA4 AMD, gfx950.
	GPUClassAMDCDNA4 GPUClass = C.ustore_gpu_class_amd_cdna4_k
	// GPUClassAMDCDNA5 is CDNA5 AMD, gfx1250.
	GPUClassAMDCDNA5 GPUClass = C.ustore_gpu_class_amd_cdna5_k
	// GPUClassAppleMetal7 is Apple7-family GPUs, and every Apple GPU without a class of its own.
	GPUClassAppleMetal7 GPUClass = C.ustore_gpu_class_apple_metal7_k
	// GPUClassAppleMetal9 is Apple9-family GPUs.
	GPUClassAppleMetal9 GPUClass = C.ustore_gpu_class_apple_metal9_k
	// GPUClassAppleMetal10 is Apple10-family GPUs.
	GPUClassAppleMetal10 GPUClass = C.ustore_gpu_class_apple_metal10_k
)

// String renders the class as the library spells it, such as "amd-cdna3".
func (class GPUClass) String() string {
	return C.GoString(C.ustore_gpu_class_name(C.ustore_gpu_class_t(class)))
}

// GPUClassFromName reads a GPU class back from the spelling [GPUClass.String] renders.
func GPUClassFromName(name string) (GPUClass, error) {
	var class C.ustore_gpu_class_t
	err := named(C.ustore_gpu_class_from_name(view(name), &class))
	return GPUClass(class), err
}

// GPUDevice is one GPU, which [ExecutorForVRAM] names by its position in what [GPUDevices] fills.
//
// Mirrors ustore_gpu_device_t field for field, so the library writes it in place.
type GPUDevice struct {
	// Vendor is the vendor whose runtime drives the device.
	Vendor GPUVendor
	// VendorOrdinal is the device's ordinal in its vendor's runtime.
	VendorOrdinal uint32
	// GPUClass is the newest class this build compiled code for that runs on the device, or
	// [GPUClassUnknown] where none does.
	GPUClass GPUClass
	// ComputeUnits counts streaming multiprocessors, compute units or GPU cores.
	ComputeUnits uint32
	// MemoryBytes is the device memory, or the working set Metal recommends for unified memory.
	MemoryBytes uint64
	name        [64]byte
}

// The library writes every device in place, so the struct matches its C twin byte for byte.
var _ = [1]struct{}{}[unsafe.Sizeof(GPUDevice{})-C.sizeof_ustore_gpu_device_t]

// Name reports the vendor's own name for the device.
func (device GPUDevice) Name() string {
	name, _, _ := bytes.Cut(device.name[:], []byte{0})
	return string(name)
}

// DeviceFromName reads a GPU's position in what [GPUDevices] lists from its vendor's name for it:
// "cuda:N", "rocm:N" or "metal:N", where N is its ordinal in that vendor's runtime. Any other
// spelling fails with StatusInvalidArgument, and a device this process cannot drive with
// StatusDevice.
func DeviceFromName(name string) (int32, error) {
	var device C.int32_t
	status := C.ustore_device_from_name(view(name), &device)
	if status != C.ustore_status_success_k {
		return -1, fail(Status(status), "the name spells no GPU this process drives")
	}
	return int32(device), nil
}

// GPUDevices fills devices with the GPUs this process can drive, NVIDIA devices first, then AMD,
// then Apple, and reports how many there are, which may exceed len(devices) and is zero on a
// machine without GPUs.
func GPUDevices(devices []GPUDevice) (uint, error) {
	var call callWithResult[C.ustore_size_t]
	arguments := open[C.ustore_gpu_devices_t](&call)
	*arguments = C.ustore_gpu_devices_t{
		outcome:          call.outcome(),
		devices:          (*C.ustore_gpu_device_t)(call.pinSlice(unsafe.Pointer(unsafe.SliceData(devices)), len(devices))),
		devices_capacity: C.ustore_size_t(len(devices)),
		devices_count:    call.result,
	}
	C.ustore_gpu_devices(arguments)
	count, err := block(&call, nil)
	return uint(count), err
}

// endregion: Classes

// region: Executors

// Mood is what an executor's threads do between a drain and its next call.
type Mood int32

const (
	// MoodParked sleeps in the kernel until the next call, freeing the cores.
	MoodParked Mood = C.ustore_mood_parked_k
	// MoodSpinning keeps polling, trading the cores for the lowest wake-up latency.
	MoodSpinning Mood = C.ustore_mood_spinning_k
)

// String renders the mood as the library spells it.
func (mood Mood) String() string { return C.GoString(C.ustore_mood_name(C.ustore_mood_t(mood))) }

// MoodFromName reads a mood back from the spelling [Mood.String] renders.
func MoodFromName(name string) (Mood, error) {
	var mood C.ustore_mood_t
	err := named(C.ustore_mood_from_name(view(name), &mood))
	return Mood(mood), err
}

// Executor owns the host threads, I/O rings or device stream calls run on, shared by any number of
// databases.
//
// A nil *Executor is the null executor: it owns nothing, and every call handed it runs on the
// calling goroutine. An executor serves one call at a time, while databases stay freely concurrent;
// a second call finding it held finishes [StatusContended], and nothing queues.
type Executor struct {
	handle C.ustore_executor_t
	life   *life[C.ustore_executor_t]
}

// ExecutorForRAMConfig is how [ExecutorForRAM] spawns its threads; nil derives every field.
type ExecutorForRAMConfig struct {
	// MemoryDomains are the NUMA nodes the threads spawn near; empty takes every domain the process
	// may allocate on.
	MemoryDomains []int32
	// CPUClassCeiling is the newest class the threads may run as, a class the CPU lacks narrowing the
	// pick rather than refusing it; zero sets no ceiling.
	CPUClassCeiling CPUClass
	// Threads is how many threads to spawn; zero takes seven eighths of the cores the domains carry.
	Threads uint
	// ScratchLimit caps each thread's scratch, which every call's staging carves from; zero takes
	// 16 GiB.
	ScratchLimit uint64
}

// executorOf wraps the handle an executor factory wrote, freed once nothing reaches it.
func executorOf(handle C.ustore_executor_t, err error) (*Executor, error) {
	if err != nil {
		return nil, err
	}
	freed := newLife(handle, func(handle C.ustore_executor_t) { C.ustore_executor_free(handle) })
	return &Executor{handle: handle, life: freed}, nil
}

// ram pins the memory domains of an executor, copied by the call.
func (call *call) ram(memoryDomains []int32) C.ustore_ram_options_t {
	return C.ustore_ram_options_t{
		memory_domains:       (*C.int32_t)(call.pinSlice(unsafe.Pointer(unsafe.SliceData(memoryDomains)), len(memoryDomains))),
		memory_domains_count: C.ustore_size_t(len(memoryDomains)),
	}
}

// ExecutorForRAM spawns host threads for the RAM, RocksDB and LevelDB engines, interleaved across
// the compute domains local to the config's MemoryDomains.
func ExecutorForRAM(config *ExecutorForRAMConfig) (*Executor, error) {
	options := configOf(config)
	var call callWithResult[C.ustore_executor_t]
	arguments := open[C.ustore_executor_for_ram_t](&call)
	*arguments = C.ustore_executor_for_ram_t{
		executor:          call.result,
		outcome:           call.outcome(),
		ram:               call.ram(options.MemoryDomains),
		cpu_class_ceiling: C.ustore_cpu_class_t(options.CPUClassCeiling),
		threads:           C.ustore_size_t(options.Threads),
		scratch_limit:     C.ustore_size_t(options.ScratchLimit),
	}
	C.ustore_executor_for_ram(arguments)
	return executorOf(block(&call, nil))
}

// NVMEOptions is the media an NVMe executor sits near and the channels its threads move bytes
// through, where every zero size or count keeps the engine's default.
type NVMEOptions struct {
	// QueueDepth counts the submissions a channel holds at once.
	QueueDepth uint64
	// RequestBufferBytes sizes each request buffer of a channel.
	RequestBufferBytes uint64
	// RequestBuffersCount counts the request buffers of each channel.
	RequestBuffersCount uint64
	// StreamBufferBytes sizes each streaming buffer of a channel.
	StreamBufferBytes uint64
	// StreamBuffersCount counts the streaming buffers of each channel.
	StreamBuffersCount uint64
	// Paths are the data directories, raw media or SPDK namespaces of the databases the executor
	// will open, read only during the call: the memory domain they share places the threads when no
	// memory domain is named, and their fewest hardware queues give the default thread count.
	Paths []string
}

// ExecutorForNVMEConfig is how [ExecutorForNVME] spawns its threads and moves their bytes; nil
// derives every field.
type ExecutorForNVMEConfig struct {
	// NVME is the channels the threads move bytes through, and the media their databases sit on.
	NVME NVMEOptions
	// MemoryDomains places the threads and their staging, the first domain placing the threads; empty
	// takes the domain the paths of NVME share.
	MemoryDomains []int32
	// CPUClassCeiling is the newest class the threads may run as, a class the CPU lacks narrowing the
	// pick rather than refusing it; zero sets no ceiling.
	CPUClassCeiling CPUClass
	// Threads is how many threads to spawn; zero takes the fewest hardware queues of the disks under
	// the paths of NVME, capped by the cores.
	Threads uint
	// NVMEClass is the engine every channel submits through; zero tries io_uring, then Linux AIO, then
	// blocking calls.
	NVMEClass NVMEClass
	// ScratchLimit caps each thread's scratch, which every call's staging carves from; zero takes
	// 16 GiB.
	ScratchLimit uint64
}

// ExecutorForNVME spawns threads for the NVMe engine, each submitting and polling its own I/O ring.
func ExecutorForNVME(config *ExecutorForNVMEConfig) (*Executor, error) {
	options := configOf(config)
	var call callWithResult[C.ustore_executor_t]
	arguments := open[C.ustore_executor_for_nvme_t](&call)
	*arguments = C.ustore_executor_for_nvme_t{
		executor: call.result,
		outcome:  call.outcome(),
		nvme: C.ustore_nvme_options_t{
			queue_depth:           C.ustore_size_t(options.NVME.QueueDepth),
			request_buffer_bytes:  C.ustore_size_t(options.NVME.RequestBufferBytes),
			request_buffers_count: C.ustore_size_t(options.NVME.RequestBuffersCount),
			stream_buffer_bytes:   C.ustore_size_t(options.NVME.StreamBufferBytes),
			stream_buffers_count:  C.ustore_size_t(options.NVME.StreamBuffersCount),
			paths:                 call.paths(options.NVME.Paths),
			paths_count:           C.ustore_size_t(len(options.NVME.Paths)),
		},
		ram:               call.ram(options.MemoryDomains),
		cpu_class_ceiling: C.ustore_cpu_class_t(options.CPUClassCeiling),
		threads:           C.ustore_size_t(options.Threads),
		nvme_class:        C.ustore_nvme_class_t(options.NVMEClass),
		scratch_limit:     C.ustore_size_t(options.ScratchLimit),
	}
	C.ustore_executor_for_nvme(arguments)
	return executorOf(block(&call, nil))
}

// ExecutorForVRAMConfig is which devices [ExecutorForVRAM] drives; nil derives every field.
type ExecutorForVRAMConfig struct {
	// Devices are positions in the listing of [GPUDevices], all of one vendor; empty takes every
	// listed device of the first vendor with a known class.
	Devices []int32
	// GPUClassCeiling is the newest class every device dispatches as, refused with [StatusUnsupported]
	// when some named device loads nothing under it; zero sets no ceiling.
	GPUClassCeiling GPUClass
	// Streams holds one stream per device in Devices order, a cudaStream_t, hipStream_t or
	// id<MTLCommandQueue> on that device, or is empty to open new ones. The stream stays yours: the
	// executor waits for it when it closes, and you destroy it after. A nil or default stream, a
	// device named twice beside streams, or streams beside empty Devices answer
	// [StatusInvalidArgument], and a stream on another device than its entry names answers
	// [StatusConfigMismatch].
	Streams []unsafe.Pointer
	// ScratchLimit is the scratch bytes each device may hold; zero lets scratch grow as calls ask.
	ScratchLimit uint64
	// GDS is how reads and compactions move bytes between the drives and the devices.
	GDS GDS
}

// vram pins the devices a VRAM executor drives for the call.
func (call *call) vram(devices []int32) C.ustore_vram_options_t {
	return C.ustore_vram_options_t{
		devices:       (*C.int32_t)(call.pinSlice(unsafe.Pointer(unsafe.SliceData(devices)), len(devices))),
		devices_count: C.ustore_size_t(len(devices)),
	}
}

// ExecutorForVRAM opens or adopts one non-blocking stream on every named device, all of them driven
// by the one goroutine that calls the verbs, so that a deferred call on it is final once it
// returns; the close destroys the streams it opened. Every call computes on the first device, where
// its arenas in VRAM live, but a filtered scan, which deals its pages across every device.
func ExecutorForVRAM(config *ExecutorForVRAMConfig) (*Executor, error) {
	options := configOf(config)
	// The library reads one stream per device from any non-nil pointer, so only this side sees a
	// short list.
	if len(options.Streams) != 0 && len(options.Streams) != len(options.Devices) {
		return nil, fail(StatusInvalidArgument, "pass no streams or one per device")
	}
	var call callWithResult[C.ustore_executor_t]
	arguments := open[C.ustore_executor_for_vram_t](&call)
	*arguments = C.ustore_executor_for_vram_t{
		executor:          call.result,
		outcome:           call.outcome(),
		vram:              call.vram(options.Devices),
		gpu_class_ceiling: C.ustore_gpu_class_t(options.GPUClassCeiling),
		streams:           (*unsafe.Pointer)(call.pinSlice(unsafe.Pointer(unsafe.SliceData(options.Streams)), len(options.Streams))),
		scratch_limit:     C.ustore_size_t(options.ScratchLimit),
		gds:               C.ustore_gds_t(options.GDS),
	}
	C.ustore_executor_for_vram(arguments)
	return executorOf(block(&call, nil))
}

// Residency reports where the executor's calls compute: [ResidencyVRAM] when it drives GPUs, else
// [ResidencyRAM], as for an NVMe executor or a nil one, and answers the same once it is closed.
func (executor *Executor) Residency() Residency {
	if executor == nil {
		return ResidencyRAM
	}
	defer runtime.KeepAlive(executor)
	return Residency(C.ustore_executor_residency(executor.handle))
}

// Drain waits until no call holds the executor, then adopts mood until its next call; it only waits
// and never runs a call itself. A failure is the executor's own, never one of a drained call.
func (executor *Executor) Drain(mood Mood) error {
	var call callWithResult[struct{}]
	handle, err := executor.lower(&call.kept)
	if err != nil {
		return err
	}
	arguments := open[C.ustore_executor_drain_t](&call)
	*arguments = C.ustore_executor_drain_t{
		executor: handle,
		outcome:  call.outcome(),
		mood:     C.ustore_mood_t(mood),
	}
	C.ustore_executor_drain(arguments)
	_, err = block(&call, nil)
	return err
}

// endregion: Executors

// region: Arenas

// Residency is where an arena's outputs live.
type Residency int32

const (
	// ResidencyRAM is host pages, which Go code reads in place.
	ResidencyRAM Residency = C.ustore_residency_ram_k
	// ResidencyVRAM is one device's memory, which Go code reads only on Apple.
	ResidencyVRAM Residency = C.ustore_residency_vram_k
)

// String renders the residency as the library spells it.
func (residency Residency) String() string {
	return C.GoString(C.ustore_residency_name(C.ustore_residency_t(residency)))
}

// Arena is memory the library writes every output whose length scales with a call into, reused so a
// steady loop allocates once.
//
// Every call given an arena rewinds and refills it, so the views of its previous call end there:
// their accessors fail with [StatusContended], or after a close with [StatusUninitialized], while a
// slice already handed out is plain memory the next call overwrites, so it is valid only until
// then. To keep one call's views past the next, give that call another arena. An arena serves one
// call at a time, and a second overlapping it fails with [StatusContended]. Deferred verbs view it
// as blocking ones do, since Close waits for every deferred call naming it.
type Arena struct {
	handle C.ustore_arena_t
	life   *arenaLife
	// refused is why Go code may not read the outputs, decided with the arena, or nil.
	refused error
}

// arenaLife owns an arena's handle and keeps the executor that made it reachable until the free.
type arenaLife struct {
	handle   C.ustore_arena_t
	executor *Executor
}

// free frees the arena from its finalizer, or leaves it to a later collection while a consumer
// holds its outputs, as the library's own free never refuses.
func (owned *arenaLife) free() {
	if errors.Is((&Arena{handle: owned.handle}).Close(), StatusContended) {
		runtime.SetFinalizer(owned, (*arenaLife).free)
		return
	}
	C.ustore_arena_free(owned.handle)
}

// NewArena makes an empty arena in residency, decided once; a nil executor makes host pages for
// calls on the calling goroutine. [ResidencyRAM] is memory Go code reads, page-locked for a GPU
// executor, whose calls land their outputs there before they are final, and [ResidencyVRAM] is the
// memory of that executor's first device, which any other fails with [StatusDevice]. Nothing is
// allocated until a call writes into it. An arena keeps the executor that made it alive until the
// arena itself is freed.
func NewArena(executor *Executor, residency Residency) (*Arena, error) {
	var call callWithResult[C.ustore_arena_t]
	handle, err := executor.lower(&call.kept)
	if err != nil {
		return nil, err
	}
	arguments := open[C.ustore_arena_init_t](&call)
	*arguments = C.ustore_arena_init_t{
		arena:     call.result,
		executor:  handle,
		residency: C.ustore_residency_t(residency),
		outcome:   call.outcome(),
	}
	C.ustore_arena_init(arguments)
	made, err := block(&call, nil)
	if err != nil {
		return nil, err
	}
	freed := &arenaLife{handle: made, executor: executor}
	runtime.SetFinalizer(freed, (*arenaLife).free)
	arena := &Arena{handle: made, life: freed}
	var deviceType C.int32_t
	var deviceID C.int64_t
	C.ustore_arena_device(made, &deviceType, &deviceID)
	if deviceType == C.ARROW_DEVICE_CUDA || deviceType == C.ARROW_DEVICE_ROCM {
		arena.refused = fail(StatusDevice, "the outputs are memory the host may not read")
	}
	return arena, nil
}

// Residency answers the memory the arena was made in, which a closed one still does, or zero for a
// nil one.
func (arena *Arena) Residency() Residency {
	if arena == nil {
		return 0
	}
	defer runtime.KeepAlive(arena)
	return Residency(C.ustore_arena_residency(arena.handle))
}

// host refuses an arena whose memory the host may not read before a verb writes into it, since
// every result wraps the arena's outputs as Go slices; a nil or closed one the verb refuses.
func (arena *Arena) host() error {
	if arena == nil || arena.refused == nil {
		return nil
	}
	defer runtime.KeepAlive(arena)
	switch Status(C.ustore_go_hold_outputs(arena.handle)) {
	case StatusSuccess:
		C.ustore_arena_release_outputs(arena.handle)
	case StatusUninitialized:
		return nil
	}
	return arena.refused
}

// arenaWrite is the arena a result reads, and the generation the call that wrote it brought the
// arena to.
type arenaWrite struct {
	arena      *Arena
	generation uint64
}

// stamp names the arena a call about to take it writes into, at the generation the call brings it
// to. The call pins the arena with its other pointers, since its frame holds the result.
func (call *call) stamp(arena *Arena, handle C.ustore_arena_t) arenaWrite {
	if arena != nil {
		call.pinner.Pin(arena)
	}
	return arenaWrite{arena: arena, generation: uint64(C.ustore_arena_generation(handle)) + 1}
}

// hold keeps every call off the arena until release, after refusing a closed arena and a result no
// call wrote, and with [StatusContended] a result a later call overwrote or a call holds the arena
// for.
func (write arenaWrite) hold() error {
	defer runtime.KeepAlive(write.arena)
	handle, err := write.arena.lower()
	if err != nil {
		return err
	}
	switch status := Status(C.ustore_go_hold_outputs(handle)); status {
	case StatusSuccess:
	case StatusContended:
		return fail(status, "a call holds the arena")
	default:
		return fail(status, "the arena is closed, or no call wrote the result")
	}
	if uint64(C.ustore_arena_generation(handle)) != write.generation {
		C.ustore_arena_release_outputs(handle)
		return fail(StatusContended, "a later call took the arena since this result was written")
	}
	return nil
}

// release ends what hold took.
func (write arenaWrite) release() {
	C.ustore_arena_release_outputs(write.arena.handle)
	runtime.KeepAlive(write.arena)
}

// outputs is the handle of the arena an Arrow export reads.
func (write arenaWrite) outputs() C.ustore_arena_t {
	handle, _ := write.arena.lower()
	return handle
}

// endregion: Arenas

// region: Frames

// frame is one call's slots, argument structure and result in a single pinned allocation, whose
// only Go pointers are those the arguments hold, every one of them pinned until the call settles.
type frame[Arguments, Result any] struct {
	slots
	arguments Arguments
	result    Result
}

// call is one verb crossing into the library: the pins that keep every Go pointer its argument
// structure carries in place until the call is final, and the slots it reports through. cgo lets C
// keep a Go pointer only while it is pinned, and pinning is also what keeps every pointee on the
// heap, which the noescape promises rely on.
type call struct {
	pinner runtime.Pinner
	slots  *slots
	// arguments is the frame's argument structure, cleared once the call is final, so a settled
	// frame holds no Go pointer and its outcome may still cross to C unpinned.
	arguments []byte
	kept      kept
}

// kept is what a call names and keeps reachable until it settles, so no finalizer frees a handle
// under it: the receiver's handle field, pointing into its object, and the executor.
type kept struct {
	handle   unsafe.Pointer
	executor *Executor
}

// callWithResult is a call and the slot its result lands in, which the library writes in place.
type callWithResult[Result any] struct {
	call
	result *Result
	// answer is the result once settled, kept outside the frame so a settled frame holds no Go
	// pointer.
	answer Result
}

// settle settles the call, then moves its result out of the frame, where a Go pointer would
// outlive the pin that covers it.
func (request *callWithResult[Result]) settle() error {
	err := request.call.settle()
	if request.result != nil {
		request.answer = *request.result
		var none Result
		*request.result = none
		request.result = nil
	}
	return err
}

// open pins a fresh frame and hands back its argument structure, which a verb fills and passes to
// C; verbs refuse before opening, so a refusal pins and allocates nothing. The arguments live in
// the frame because cgo moves to the heap whatever a C function that may call back into Go reaches.
func open[Arguments, Result any](opened *callWithResult[Result]) *Arguments {
	frame := new(frame[Arguments, Result])
	opened.pinner.Pin(frame)
	opened.slots, opened.result = &frame.slots, &frame.result
	opened.arguments = unsafe.Slice((*byte)(unsafe.Pointer(&frame.arguments)), unsafe.Sizeof(frame.arguments))
	return &frame.arguments
}

// outcome is where the library reports the call's status.
func (call *call) outcome() *C.ustore_outcome_t { return &call.slots.outcome }

// status reads the outcome word without waiting.
func (call *call) status() Status {
	return Status(C.ustore_outcome_status(call.outcome()))
}

// settle waits until the call is final, releases everything it pinned, and reports its failure, the
// same every time it is asked.
func (call *call) settle() error {
	if call.status() == StatusDeferred {
		C.ustore_outcome_wait(call.outcome())
	}
	call.slots.deleteHandles()
	clear(call.arguments)
	call.pinner.Unpin()
	call.kept = kept{}
	return check(call.slots.outcome)
}

// block settles the call a verb opened and hands back its result, or the verb's refusal.
func block[Result any](call *callWithResult[Result], refusal error) (Result, error) {
	var none Result
	if refusal != nil {
		return none, refusal
	}
	if err := call.settle(); err != nil {
		return none, err
	}
	return call.answer, nil
}

// endregion: Frames

// region: Calls

// configOf reads a nil config as the zero one, by value, so generic verbs allocate nothing for it.
func configOf[Config any](config *Config) Config {
	var options Config
	if config != nil {
		options = *config
	}
	return options
}

// pin keeps a Go object in place until the call is final and hands back its address. It takes no
// type parameter, since a generic call inlined into a generic verb reaches its callee through a
// dictionary, and escape analysis then moves the verb's call to the heap.
func (call *call) pin(pointer unsafe.Pointer) unsafe.Pointer {
	call.pinner.Pin(pointer)
	return pointer
}

// pinSlice pins the backing array of a slice of length elements at data until the call is final,
// and answers nil for an empty slice.
func (call *call) pinSlice(data unsafe.Pointer, length int) unsafe.Pointer {
	if length == 0 {
		return nil
	}
	return call.pin(data)
}

// view passes a string to a call that only reads it before returning.
func view(text string) C.ustore_bytes_view_t {
	view := C.ustore_bytes_view_t{data: (*C.ustore_byte_t)(unsafe.Pointer(unsafe.StringData(text)))}
	// cgo names the length's typedef apart from size_t, though the two are as wide.
	*(*C.size_t)(unsafe.Pointer(&view.length)) = C.size_t(len(text))
	return view
}

// Deferred is a submitted call, which holds its outcome and inputs until it is final, owned by the
// one goroutine that polls or waits on it, so no two may call its methods at once. Status polls
// without blocking, Wait blocks until the call is final and hands back its result, and Close waits
// the same way and drops it. A Deferred dropped without Wait or Close is released by the collector
// once the call is final, never blocking on it: until then every later collection checks it again.
type Deferred[Result any] struct {
	call    callWithResult[Result]
	cleanup runtime.Cleanup
}

// submitted hands the call a verb opened to its caller, who waits on it or closes it, or drops it
// to the collector; a verb's refusal comes back instead, with nothing submitted.
func submitted[Result any](deferred *Deferred[Result], refusal error) (*Deferred[Result], error) {
	if refusal != nil {
		return nil, refusal
	}
	deferred.cleanup = runtime.AddCleanup(deferred, release, deferred.call.call)
	return deferred, nil
}

// release settles a dropped call once it is final, and otherwise arms itself again for the next
// collection, since the collector's goroutine must not block.
func release(call call) {
	if call.status() == StatusDeferred {
		runtime.AddCleanup(&call, release, call)
		return
	}
	_ = call.settle()
}

// Status reports StatusDeferred until the call is final, then its final status, without blocking.
func (deferred *Deferred[Result]) Status() Status {
	status := deferred.call.status()
	runtime.KeepAlive(deferred)
	return status
}

// endregion: Calls

// region: Waits

// Wait blocks until the call is final, releases its pins, then hands back its result, the same
// every time it is asked.
func (deferred *Deferred[Result]) Wait() (Result, error) {
	deferred.cleanup.Stop()
	return block(&deferred.call, nil)
}

// Close blocks until the call is final, releases its pins, and reports the call's failure. It is
// idempotent, safe on nil and after Wait.
func (deferred *Deferred[Result]) Close() error {
	if deferred == nil || deferred.call.slots == nil {
		return nil
	}
	deferred.cleanup.Stop()
	return deferred.call.settle()
}

// endregion: Waits

// region: Receivers

// receiver is a handle's field, so a Close is seen, and the executor its verbs run on.
type receiver[Handle comparable] struct {
	handle   *Handle
	executor *Executor
}

// lower reports the handles a verb hands across, refusing a closed handle before C dereferences it,
// and has the call keep them until it settles.
func (receiver receiver[Handle]) lower(kept *kept) (Handle, C.ustore_executor_t, error) {
	var none Handle
	if receiver.handle == nil || *receiver.handle == none {
		return none, nil, fail(StatusUninitialized, "the handle is closed or was never initialized")
	}
	kept.handle = unsafe.Pointer(receiver.handle)
	executor, err := receiver.executor.lower(kept)
	return *receiver.handle, executor, err
}

// lower reports the handle a verb hands across: nil for the null executor, and a refusal for one
// never spawned rather than a silent fall back to the calling goroutine, while the library refuses
// a closed one. The call keeps the executor until it settles.
func (executor *Executor) lower(kept *kept) (C.ustore_executor_t, error) {
	if executor == nil {
		return nil, nil
	}
	if executor.handle == nil {
		return nil, fail(StatusUninitialized, "the executor was never spawned")
	}
	kept.executor = executor
	return executor.handle, nil
}

// Close closes the executor, so every later call naming it fails with StatusUninitialized, waits
// out the call holding it, and releases all it holds at once, while the arenas made with it keep
// their outputs. It fails with StatusDevice, the executor closed all the same, when a device could
// not finish its work, as the memory that device may still write stays allocated. Closing again
// does nothing; the finalizer frees the shell. Calls ustore_executor_close.
// Never call it from a callback of the call it holds: the thread serving that call gets
// StatusContended and keeps the executor open, and any other waits forever.
func (executor *Executor) Close() error {
	if executor == nil {
		return nil
	}
	defer runtime.KeepAlive(executor)
	var call callWithResult[struct{}]
	arguments := open[C.ustore_executor_close_t](&call)
	*arguments = C.ustore_executor_close_t{executor: executor.handle, outcome: call.outcome()}
	C.ustore_executor_close(arguments)
	return call.settle()
}

// lower reports the handle a verb hands across: nil for a nil arena, which the call refuses as it
// does a closed one.
func (arena *Arena) lower() (C.ustore_arena_t, error) {
	if arena == nil {
		return nil, nil
	}
	if arena.handle == nil {
		return nil, fail(StatusUninitialized, "the arena was never made")
	}
	return arena.handle, nil
}

// Close closes the arena, so every later call naming it fails with StatusUninitialized, waits out
// the calls naming it, and frees its memory, which invalidates every view over it. While its
// outputs are held, as another goroutine reading them does, it fails with StatusContended and
// leaves the arena usable. It fails with StatusDevice, the arena closed all the same, when some of
// its memory could not be freed; closing again does nothing. The finalizer frees the shell, which
// keeps the executor that made it reachable until then. Never call it from a callback of a call
// naming the arena. Calls ustore_arena_close.
func (arena *Arena) Close() error {
	if arena == nil {
		return nil
	}
	defer runtime.KeepAlive(arena)
	var call callWithResult[struct{}]
	arguments := open[C.ustore_arena_close_t](&call)
	*arguments = C.ustore_arena_close_t{arena: arena.handle, outcome: call.outcome()}
	C.ustore_arena_close(arguments)
	return call.settle()
}

// endregion: Receivers

// region: Lowering

// lowerInto is lower for a verb writing into arena, which the library refuses once closed.
func (receiver receiver[Handle]) lowerInto(kept *kept, arena *Arena) (Handle, C.ustore_executor_t, C.ustore_arena_t, error) {
	handle, executor, err := receiver.lower(kept)
	if err != nil {
		return handle, executor, nil, err
	}
	outputs, err := arena.lower()
	return handle, executor, outputs, err
}

// inputs is what a verb passes the library by address but holds by value: the collection and the
// role every task shares, and the end key of a walk.
type inputs struct {
	collection C.ustore_collection_id_t
	key        C.ustore_key_t
	role       C.ustore_vertex_role_t
}

// staged is a verb's argument structure beside the fixed-width inputs it points into, in one frame.
type staged[Arguments any] struct {
	arguments Arguments
	inputs    inputs
}

// stage opens a call whose argument structure passes inputs by address from its own frame.
func stage[Arguments, Result any](call *callWithResult[Result]) (*Arguments, *inputs) {
	frame := open[staged[Arguments]](call)
	return &frame.arguments, &frame.inputs
}

// text pins a Go string as the pointer-and-length pair a path or a name takes. The string is never
// terminated, by contract, so nothing is copied and nothing is freed.
func (call *call) text(text string) C.ustore_bytes_view_t {
	if len(text) == 0 {
		return C.ustore_bytes_view_t{}
	}
	return C.ustore_bytes_view_t{
		data:   (*C.uint8_t)(call.pin(unsafe.Pointer(unsafe.StringData(text)))),
		length: C.ustore_size_t(len(text)),
	}
}

// paths pins the views of the media paths an NVMe executor reads during its creation.
func (call *call) paths(paths []string) *C.ustore_bytes_view_t {
	if len(paths) == 0 {
		return nil
	}
	views := make([]C.ustore_bytes_view_t, len(paths))
	for index, path := range paths {
		views[index] = call.text(path)
	}
	return (*C.ustore_bytes_view_t)(call.pinSlice(unsafe.Pointer(unsafe.SliceData(views)), len(views)))
}

// strings pins a tape as the view a verb reads, zeroed for the empty batch.
func (call *call) strings(tape TapeView) C.ustore_strings_view_t {
	var view C.ustore_strings_view_t
	lowered := (*stringsTape)(unsafe.Pointer(&view.data))
	switch {
	case len(tape.wide) != 0:
		view.layout = C.ustore_strings_layout_u64_tape_k
		lowered.data, lowered.offsets = call.pinSlice(unsafe.Pointer(unsafe.SliceData(tape.data)), len(tape.data)), call.pinSlice(unsafe.Pointer(unsafe.SliceData(tape.wide)), len(tape.wide))
	case len(tape.offsets) != 0:
		view.layout = C.ustore_strings_layout_u32_tape_k
		lowered.data, lowered.offsets = call.pinSlice(unsafe.Pointer(unsafe.SliceData(tape.data)), len(tape.data)), call.pinSlice(unsafe.Pointer(unsafe.SliceData(tape.offsets)), len(tape.offsets))
	}
	return view
}

// patterns pins the patterns a scan or a walk matches, zeroed to match everything.
func (call *call) patterns(patterns Patterns) C.ustore_patterns_t {
	return C.ustore_patterns_t{
		patterns:    call.strings(patterns.Patterns),
		count:       C.ustore_size_t(patterns.Patterns.Len()),
		kind:        C.ustore_pattern_kind_t(patterns.Kind),
		sensitivity: C.ustore_case_sensitivity_t(patterns.Sensitivity),
		weights:     (*C.float)(call.pinSlice(unsafe.Pointer(unsafe.SliceData(patterns.Weights)), len(patterns.Weights))),
	}
}

// endregion: Lowering

// region: Lives

// life owns one handle for the finalizer that frees it, kept apart from the binding object whose
// receivers point into that object, as an object reaching itself never runs its finalizer.
type life[Handle comparable] struct {
	handle Handle
	free   func(Handle)
}

// childLife is the life of a handle made from a parent, which names the parent's handle field, an
// interior pointer into the parent object, so a child's finalizer always runs before its parent's.
type childLife[Handle comparable, Parent any] struct {
	life[Handle]
	parent *Parent
}

// releaser is a cursor's life, whatever handle the cursor was opened on.
type releaser interface {
	release()
}

// newLife registers the finalizer freeing handle through free once nothing reaches the life.
func newLife[Handle comparable](handle Handle, free func(Handle)) *life[Handle] {
	owned := &life[Handle]{handle: handle, free: free}
	runtime.SetFinalizer(owned, (*life[Handle]).release)
	return owned
}

// newChildLife registers the finalizer freeing handle through free once nothing reaches the life,
// which keeps parent reachable until then.
func newChildLife[Handle comparable, Parent any](handle Handle, free func(Handle), parent *Parent) *childLife[Handle, Parent] {
	owned := &childLife[Handle, Parent]{life: life[Handle]{handle: handle, free: free}, parent: parent}
	runtime.SetFinalizer(owned, func(owned *childLife[Handle, Parent]) { owned.release() })
	return owned
}

// release frees the handle once, from the finalizer or from the binding object's own Close.
func (owned *life[Handle]) release() {
	var none Handle
	if owned == nil || owned.handle == none {
		return
	}
	owned.free(owned.handle)
	owned.handle = none
}

// endregion: Lives

// region: Children

// childReceiver is a cursor's or a stream's handle field and the parent handle it was opened on,
// which every pull names, so a Close of either is seen, and the executor a pull runs on, nil for
// the calling goroutine; the child keeps none.
type childReceiver[Child, Parent comparable] struct {
	receiver[Child]
	parent *Parent
}

// lowerInto reports the handles a pull hands across, refusing a closed child, parent, executor or
// arena before C dereferences them, and an arena whose memory the host may not read.
func (on childReceiver[Child, Parent]) lowerInto(kept *kept, arena *Arena) (Child, Parent, C.ustore_executor_t, C.ustore_arena_t, error) {
	var none Parent
	child, executor, outputs, err := on.receiver.lowerInto(kept, arena)
	if err == nil {
		err = arena.host()
	}
	if err != nil {
		return child, none, executor, outputs, err
	}
	if *on.parent == none {
		return child, none, executor, outputs, fail(StatusUninitialized, "the handle it was opened on is closed")
	}
	return child, *on.parent, executor, outputs, nil
}

// endregion: Children

// region: Introspection

// Version reports the version of the library the program runs against, pre-release suffix included,
// such as "1.0.0-rc.1".
func Version() string { return C.GoString(C.ustore_version_name()) }

// readNames returns the list that read writes, in a buffer grown until it fits.
func readNames(read func(names *C.char, capacity C.ustore_size_t) C.ustore_size_t) string {
	for names := make([]byte, 64); ; names = make([]byte, 2*len(names)) {
		length := int(read((*C.char)(unsafe.Pointer(&names[0])), C.ustore_size_t(len(names))))
		if length+1 < len(names) {
			return string(names[:length])
		}
	}
}

// CapabilitiesCompiled lists the hardware capabilities the linked binary was compiled with,
// comma separated.
func CapabilitiesCompiled() string {
	return readNames(func(names *C.char, capacity C.ustore_size_t) C.ustore_size_t {
		return C.ustore_capabilities_compiled(names, capacity)
	})
}

// CapabilitiesAvailable lists the hardware capabilities the current machine offers at
// runtime, comma separated.
func CapabilitiesAvailable() string {
	return readNames(func(names *C.char, capacity C.ustore_size_t) C.ustore_size_t {
		return C.ustore_capabilities_available(names, capacity)
	})
}

// endregion: Introspection
