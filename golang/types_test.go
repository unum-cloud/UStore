// Statuses, enums, tapes, arenas, executors and the cost of a call.
//
// File: golang/types_test.go
// Author: Ash Vardanian
// Date: November 18, 2026

package ustore_test

import (
	"errors"
	"fmt"
	"io"
	"runtime"
	"sync"
	"sync/atomic"
	"testing"
	"unsafe"

	ustore "github.com/unum-cloud/ustore/golang"
)

// must reads a result whose arena no later call took, panicking when it is refused.
func must[Value any](value Value, err error) Value {
	if err != nil {
		panic(err)
	}
	return value
}

// fixture opens a database in memory with a blobs collection, an arena and a two-thread executor,
// closing all of them when the test ends.
func fixture(t *testing.T) (*ustore.Database, ustore.CollectionID, *ustore.Arena, *ustore.Executor) {
	t.Helper()
	database, err := ustore.DatabaseInitRAM(nil)
	if err != nil {
		t.Fatalf("the database must open: %v", err)
	}
	t.Cleanup(func() { _ = database.Close() })
	people, err := database.CollectionCreate("people", ustore.ModalityBlobs)
	if err != nil {
		t.Fatalf("the collection must be created: %v", err)
	}
	executor, err := ustore.ExecutorForRAM(&ustore.ExecutorForRAMConfig{Threads: 2})
	if err != nil {
		t.Fatalf("the executor must spawn: %v", err)
	}
	t.Cleanup(func() { _ = executor.Close() })
	arena, err := ustore.NewArena(executor, ustore.ResidencyRAM)
	if err != nil {
		t.Fatalf("the arena must be made: %v", err)
	}
	t.Cleanup(func() { _ = arena.Close() })
	return database, people, arena, executor
}

func TestStatusesRoundTripAndMatch(t *testing.T) {
	if ustore.StatusNotFound.String() != "not-found" {
		t.Fatalf("spelled %q", ustore.StatusNotFound.String())
	}
	status, err := ustore.StatusFromName("write-conflict")
	if err != nil || status != ustore.StatusWriteConflict {
		t.Fatalf("read back %v, %v", status, err)
	}
	if status, err := ustore.StatusFromName("config-mismatch"); err != nil || status != ustore.StatusConfigMismatch {
		t.Fatalf("read back %v, %v", status, err)
	}
	if status, err := ustore.StatusFromName("overflow"); err != nil || status != ustore.StatusOverflow {
		t.Fatalf("read back %v, %v", status, err)
	}
	if class, err := ustore.NVMEClassFromName("linux-spdk"); err != nil || class != ustore.NVMEClassLinuxSPDK {
		t.Fatalf("expected the SPDK class, got %v and %v", class, err)
	}
	if _, err := ustore.MoodFromName("sleepy"); !errors.Is(err, ustore.StatusInvalidArgument) {
		t.Fatalf("an unknown spelling answered %v", err)
	}
	var failure error = &ustore.Error{Status: ustore.StatusContended, Message: "held"}
	if !errors.Is(failure, ustore.StatusContended) {
		t.Fatal("errors.Is missed the status of an Error")
	}
	// The library repeats the name of a status it has no detail for
	if repeated := (&ustore.Error{Status: ustore.StatusNotFound, Message: "not-found"}).Error(); repeated != "ustore: not-found" {
		t.Fatalf("a status without detail printed %q", repeated)
	}
}

func TestTapesPanicOnOverrun(t *testing.T) {
	if ustore.TapeOf("Ada", "", "Grace").Len() != 3 {
		t.Fatal("three strings packed into another count")
	}
	defer func() {
		if recover() == nil {
			t.Fatal("offsets past the bytes did not panic")
		}
	}()
	ustore.U32Tape([]byte("Ada"), []uint32{0, 4})
}

func TestIndicesPastAResultPanic(t *testing.T) {
	database, people, arena, _ := fixture(t)
	scanned := must(database.BlobsScan(people, 1, arena, nil))
	pastTheEnd := map[string]func(){"keys": func() { _, _ = scanned.Keys(scanned.Len()) }}
	other := must(ustore.NewArena(nil, ustore.ResidencyRAM))
	defer other.Close()
	values := must(database.BlobsRead(people, keys(1), other, nil))
	pastTheEnd["values"] = func() { _, _ = values.Get(values.Len()) }
	for name, read := range pastTheEnd {
		func() {
			defer func() {
				if recover() == nil {
					t.Errorf("%s past the end did not panic", name)
				}
			}()
			read()
		}()
	}
	if err := errors.Join(arena.Close(), other.Close()); err != nil {
		t.Fatalf("a panic left its arena held: %v", err)
	}
}

func TestVRAMExecutorsRefuseWhatNoDeviceServes(t *testing.T) {
	// A build without CUDA refuses every device, and one with CUDA refuses a position no device holds
	unknown := []int32{1 << 20}
	if _, err := ustore.ExecutorForVRAM(&ustore.ExecutorForVRAMConfig{Devices: unknown}); !errors.Is(err, ustore.StatusDevice) && !errors.Is(err, ustore.StatusUnsupported) {
		t.Fatalf("a position no device holds answered %v", err)
	}
	if _, err := ustore.DeviceFromName("cuda"); !errors.Is(err, ustore.StatusInvalidArgument) {
		t.Fatalf("a name without a number answered %v", err)
	}
	if _, err := ustore.DeviceFromName("cuda:4096"); !errors.Is(err, ustore.StatusDevice) {
		t.Fatalf("a device this process cannot drive answered %v", err)
	}
	// Streams pair with the devices named beside them, so none are adopted for every device
	stream := new(byte)
	var pinner runtime.Pinner
	pinner.Pin(stream)
	defer pinner.Unpin()
	streams := []unsafe.Pointer{unsafe.Pointer(stream)}
	if _, err := ustore.ExecutorForVRAM(&ustore.ExecutorForVRAMConfig{Streams: streams}); !errors.Is(err, ustore.StatusInvalidArgument) {
		t.Fatalf("streams beside no device answered %v", err)
	}
	if count, err := ustore.GPUDevices(nil); err == nil && count == 0 {
		if _, err := ustore.ExecutorForVRAM(nil); !errors.Is(err, ustore.StatusDevice) {
			t.Fatalf("every device of a machine without GPUs answered %v", err)
		}
	} else if err == nil {
		devices := make([]ustore.GPUDevice, count)
		if _, err := ustore.GPUDevices(devices); err != nil {
			t.Fatalf("the listed devices must fill: %v", err)
		}
		runtimes := map[ustore.GPUVendor]string{ustore.GPUVendorNVIDIA: "cuda", ustore.GPUVendorAMD: "rocm", ustore.GPUVendorApple: "metal"}
		for listed, device := range devices {
			name := fmt.Sprintf("%s:%d", runtimes[device.Vendor], device.VendorOrdinal)
			if position, err := ustore.DeviceFromName(name); err != nil || int(position) != listed {
				t.Fatalf("read %s as position %d, %v", name, position, err)
			}
		}
	}
}

func TestArenasLiveOnTheHost(t *testing.T) {
	_, _, arena, executor := fixture(t)
	if arena.Residency() != ustore.ResidencyRAM {
		t.Fatalf("the arena answered %v", arena.Residency())
	}
	if _, err := ustore.NewArena(nil, ustore.ResidencyVRAM); !errors.Is(err, ustore.StatusDevice) {
		t.Fatalf("device memory without a device answered %v", err)
	}
	if _, err := ustore.NewArena(executor, 0); !errors.Is(err, ustore.StatusInvalidArgument) {
		t.Fatalf("an arena naming no residency answered %v", err)
	}
	if err := errors.Join(arena.Close(), arena.Close()); err != nil || arena.Residency() != ustore.ResidencyRAM {
		t.Fatalf("a closed arena answered %v, %v", arena.Residency(), err)
	}
	if none := (*ustore.Arena)(nil).Residency(); none != 0 {
		t.Fatalf("a nil arena answered %v", none)
	}
}

// keys spells integers as keys.
func keys(values ...uint64) []ustore.Key {
	spelled := make([]ustore.Key, len(values))
	for index, value := range values {
		spelled[index] = ustore.KeyFromUint64(value)
	}
	return spelled
}

func TestAGPUFillsArenasOfEitherResidency(t *testing.T) {
	var devices [1]ustore.GPUDevice
	count, err := ustore.GPUDevices(devices[:])
	if err != nil || count == 0 || devices[0].GPUClass == ustore.GPUClassUnknown {
		t.Skip("no GPU this build compiled kernels for")
	}
	executor, err := ustore.ExecutorForVRAM(&ustore.ExecutorForVRAMConfig{Devices: []int32{0}})
	if err != nil {
		t.Fatalf("the executor must open its device: %v", err)
	}
	defer executor.Close()
	if executor.Residency() != ustore.ResidencyVRAM {
		t.Fatalf("a GPU executor computes in %v", executor.Residency())
	}
	database, people, _, _ := fixture(t)
	if err := database.BlobsWrite(people, keys(1), ustore.TapeOf("Ada"), nil); err != nil {
		t.Fatalf("the write must land: %v", err)
	}
	for _, residency := range []ustore.Residency{ustore.ResidencyRAM, ustore.ResidencyVRAM} {
		arena, err := ustore.NewArena(executor, residency)
		if err != nil {
			t.Fatalf("the %v arena must be made: %v", residency, err)
		}
		defer arena.Close()
		if arena.Residency() != residency {
			t.Fatalf("the %v arena answered %v", residency, arena.Residency())
		}
		values, err := database.On(executor).BlobsRead(people, keys(1), arena, nil)
		if residency == ustore.ResidencyVRAM && devices[0].Vendor != ustore.GPUVendorApple {
			if !errors.Is(err, ustore.StatusDevice) {
				t.Fatalf("a host read of device memory answered %v", err)
			}
			_ = arena.Close()
			if _, err := database.On(executor).BlobsRead(people, keys(1), arena, nil); !errors.Is(err, ustore.StatusUninitialized) {
				t.Fatalf("a read into closed device memory answered %v", err)
			}
			continue
		}
		if err != nil {
			t.Fatalf("the read must land: %v", err)
		}
		if name, err := values.Get(0); err != nil || string(name) != "Ada" {
			t.Fatalf("read %q, %v", name, err)
		}
	}
}

func TestResultsNoCallWroteRefuseReads(t *testing.T) {
	_, value := ustore.Values{}.Get(0)
	_, text := ustore.Strings{}.Get(0)
	_, tape := ustore.Strings{}.TapeView()
	_, valid := ustore.DocsColumn{}.Valid(0)
	for name, err := range map[string]error{"value": value, "string": text, "tape": tape, "validity": valid} {
		if !errors.Is(err, ustore.StatusUninitialized) {
			t.Errorf("a %s no call wrote answered %v", name, err)
		}
	}
}

// A deferred close reaches the nil a refused constructor or verb answers, and handles never opened.
func TestClosingNothingDoesNothing(t *testing.T) {
	for _, nothing := range []io.Closer{
		(*ustore.Executor)(nil), (*ustore.Arena)(nil), (*ustore.Deferred[ustore.Values])(nil), (*ustore.Ingest)(nil),
		(*ustore.Database)(nil), (*ustore.Transaction)(nil), (*ustore.Snapshot)(nil), (*ustore.CompactPlan)(nil),
		(*ustore.BlobsCursor)(nil), (*ustore.DocsCursor)(nil), (*ustore.PagesCursor)(nil),
		(*ustore.StringsCursor)(nil), (*ustore.GraphVerticesCursor)(nil), (*ustore.ChangesCursor)(nil),
		new(ustore.Executor), new(ustore.Arena), new(ustore.Deferred[ustore.Values]), new(ustore.Ingest),
		new(ustore.Database), new(ustore.Transaction), new(ustore.Snapshot), new(ustore.CompactPlan),
		new(ustore.BlobsCursor), new(ustore.DocsCursor), new(ustore.PagesCursor),
		new(ustore.StringsCursor), new(ustore.GraphVerticesCursor), new(ustore.ChangesCursor),
	} {
		if err := nothing.Close(); err != nil {
			t.Errorf("closing a missing %T answers %v", nothing, err)
		}
	}
}

func TestALaterCallEndsEarlierResults(t *testing.T) {
	database, people, arena, executor := withPeople(t)
	first, err := database.BlobsRead(people, keys(1), arena, nil)
	if err != nil {
		t.Fatalf("the first read must run: %v", err)
	}
	if _, err := first.Get(0); err != nil {
		t.Fatalf("a fresh result answered %v", err)
	}
	listed := must(must(database.BlobsScan(people, 1, arena, nil)).KeysView(0))
	second, err := database.BlobsRead(people, keys(1), arena, nil)
	if err != nil {
		t.Fatalf("the second read must run: %v", err)
	}
	if _, err := first.Get(0); !errors.Is(err, ustore.StatusContended) {
		t.Fatalf("a result read after a later call answered %v", err)
	}
	var schema ustore.ArrowSchema
	var array ustore.ArrowDeviceArray
	if err := ustore.KeysViewToArrow(listed, &schema, &array); !errors.Is(err, ustore.StatusContended) {
		t.Fatalf("keys exported after a later call answered %v", err)
	}
	if err := arena.Close(); err != nil {
		t.Fatalf("the arena must close: %v", err)
	}
	if _, err := second.Get(0); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a result of a closed arena answered %v", err)
	}
	if _, err := database.BlobsRead(people, keys(1), arena, nil); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a read into a closed arena answered %v", err)
	}
	if _, err := must(database.Deferred(executor).BlobsRead(people, keys(1), arena, nil)).Wait(); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a deferred read into a closed arena answered %v", err)
	}
}

func TestADroppedCallSettlesAfterItsArenaClosed(t *testing.T) {
	database, people, arena, executor := fixture(t)
	if _, err := database.Deferred(executor).BlobsRead(people, keys(1), arena, nil); err != nil {
		t.Fatalf("the deferred read must submit: %v", err)
	}
	if err := arena.Close(); err != nil {
		t.Fatalf("the arena must close: %v", err)
	}
	runtime.GC()
	runtime.GC()
}

// Two closers race a reader of the closed state, which -race watches.
func TestClosesRunFromAnyGoroutine(t *testing.T) {
	database, people, arena, executor := fixture(t)
	snapshot, transaction := must(database.SnapshotInit()), must(database.TransactionInit())
	var racing sync.WaitGroup
	for range 2 {
		racing.Add(3)
		go func() { defer racing.Done(); _, _ = database.On(executor).BlobsRead(people, keys(1), arena, nil) }()
		go func() { defer racing.Done(); _ = transaction.BlobsWrite(people, keys(1), ustore.TapeOf("Ada"), nil) }()
		go func() {
			defer racing.Done()
			_ = errors.Join(transaction.Close(), snapshot.Close(), arena.Close(), executor.Close(), database.Close())
		}()
	}
	racing.Wait()
	if _, err := database.Describe(); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a closed database answered %v", err)
	}
}

// Nothing but the call names the database and the executor while its predicate runs the collector.
func TestBlockingCallsKeepTheirHandles(t *testing.T) {
	_, _, arena, _ := fixture(t)
	var dropped atomic.Uint32
	drop := func(dropped *atomic.Uint32) { dropped.Add(1) }
	on, people := func() (ustore.DatabaseOn, ustore.CollectionID) {
		database := must(ustore.DatabaseInitRAM(nil))
		executor := must(ustore.ExecutorForRAM(&ustore.ExecutorForRAMConfig{Threads: 1}))
		people := must(database.CollectionCreate("people", ustore.ModalityBlobs))
		if err := database.BlobsWrite(people, keys(1), ustore.TapeOf("Ada"), nil); err != nil {
			t.Fatalf("the value must be written: %v", err)
		}
		runtime.AddCleanup(database, drop, &dropped)
		runtime.AddCleanup(executor, drop, &dropped)
		return database.On(executor), people
	}()
	var asked, early atomic.Uint32
	collecting := ustore.Predicate(func(ustore.Key) bool {
		for range 10 {
			runtime.GC()
			runtime.Gosched()
		}
		asked.Add(1)
		early.Store(dropped.Load())
		return true
	})
	if _, err := on.BlobsScan(people, 1, arena, &ustore.BlobsScanConfig{Predicate: collecting}); err != nil {
		t.Fatalf("the scan must run: %v", err)
	}
	if asked.Load() == 0 || early.Load() != 0 {
		t.Fatalf("%d of the call's handles were dropped under it, asked %d times", early.Load(), asked.Load())
	}
}

func TestClosedHandlesRefuseBeforeCrossing(t *testing.T) {
	database, people, arena, executor := fixture(t)
	closed, err := ustore.ExecutorForRAM(&ustore.ExecutorForRAMConfig{Threads: 1})
	if err != nil {
		t.Fatalf("the executor must spawn: %v", err)
	}
	_ = closed.Close()
	if none := (*ustore.Executor)(nil); closed.Residency() != ustore.ResidencyRAM || none.Residency() != ustore.ResidencyRAM {
		t.Fatalf("a closed executor computes in %v, and none in %v", closed.Residency(), none.Residency())
	}
	if _, err := ustore.NewArena(closed, ustore.ResidencyRAM); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a closed executor answered %v", err)
	}
	_ = database.Close()
	if _, err := database.BlobsRead(people, keys(1), arena, nil); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a closed database answered %v", err)
	}
	if deferred, err := database.Deferred(executor).Describe(); deferred != nil || !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("a deferred verb on a closed database answered %v, %v", deferred, err)
	}
}

func TestDeferredCallsAnswerTheSameEveryTime(t *testing.T) {
	database, people, arena, executor := fixture(t)
	if err := database.BlobsWrite(people, keys(1), ustore.TapeOf("Ada"), nil); err != nil {
		t.Fatalf("the value must be written: %v", err)
	}
	reading, err := database.Deferred(executor).BlobsRead(people, keys(1), arena, nil)
	if err != nil {
		t.Fatalf("the read must be submitted: %v", err)
	}
	first, err := reading.Wait()
	if err != nil {
		t.Fatalf("the read must finish: %v", err)
	}
	second, err := reading.Wait()
	if err != nil || first != second || reading.Status() != ustore.StatusSuccess || reading.Close() != nil {
		t.Fatalf("waited twice into %v and %v, %v", first, second, err)
	}
	if value, err := second.Get(0); err != nil || string(value) != "Ada" {
		t.Fatalf("read %q, %v", value, err)
	}
}

func TestDroppedDeferredCallsReleaseThemselves(t *testing.T) {
	database, people, arena, executor := fixture(t)
	for range 8 {
		if _, err := database.Deferred(executor).BlobsSample(people, 4, arena); err != nil {
			t.Fatalf("the sample must be submitted: %v", err)
		}
		if err := executor.Drain(ustore.MoodParked); err != nil {
			t.Fatalf("the executor must drain: %v", err)
		}
		runtime.GC()
	}
	runtime.GC()
	if _, err := database.On(executor).BlobsSample(people, 4, arena); err != nil {
		t.Fatalf("the arena stayed held after its dropped calls: %v", err)
	}
}

func TestCallsAllocateOnlyTheirFrames(t *testing.T) {
	database, people, arena, executor := fixture(t)
	written := keys(1, 2)
	values := ustore.TapeOf("Ada", "Grace")
	spanned := ustore.Each{people, people}
	unmade := &ustore.Arena{}
	on, deferred := database.On(executor), database.Deferred(executor)
	for name, verb := range map[string]func(){
		"blocking write":    func() { _ = on.BlobsWrite(people, written, values, nil) },
		"blocking read":     func() { _, _ = on.BlobsRead(spanned, written, arena, nil) },
		"blocking scan":     func() { _, _ = on.BlobsScan(people, 4, arena, nil) },
		"blocking describe": func() { _, _ = on.Describe() },
		"refused read":      func() { _, _ = on.BlobsRead(people, written, unmade, nil) },
	} {
		if allocations := testing.AllocsPerRun(100, verb); allocations != 1 {
			t.Errorf("a %s allocated %v times", name, allocations)
		}
	}
	// The holder stands for the Deferred, whose cleanup the runtime registers the same way.
	cleanup := testing.AllocsPerRun(100, func() { runtime.AddCleanup(new([2]uintptr), func(uint) {}, 0) })
	for name, verb := range map[string]func(){
		"deferred read": func() {
			call, _ := deferred.BlobsRead(people, written, arena, nil)
			_, _ = call.Wait()
		},
		"deferred describe": func() {
			call, _ := deferred.Describe()
			_, _ = call.Wait()
		},
	} {
		if allocations := testing.AllocsPerRun(100, verb); allocations != 1+cleanup {
			t.Errorf("a %s allocated %v times, %v of them registering its cleanup", name, allocations, cleanup)
		}
	}
}
