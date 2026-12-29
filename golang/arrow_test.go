// Arrow columns exported from an arena and viewed back as inputs.
//
// File: golang/arrow_test.go
// Author: Ash Vardanian
// Date: November 18, 2026

package ustore_test

import (
	"errors"
	"runtime"
	"slices"
	"testing"
	"time"

	ustore "github.com/unum-cloud/ustore/golang"
)

func TestArrowColumnsRoundTrip(t *testing.T) {
	database, people, arena, _ := withPeople(t)
	scanned, err := database.BlobsScan(people, 10, arena, nil)
	if err != nil {
		t.Fatalf("the scan must run: %v", err)
	}
	var schema ustore.ArrowSchema
	var array ustore.ArrowDeviceArray
	if err := ustore.KeysViewToArrow(must(scanned.Keys(0)), arena, &schema, &array); err != nil {
		t.Fatalf("the keys must export: %v", err)
	}
	defer schema.Release()
	defer array.Release()
	viewed, err := ustore.KeysViewFromArrow(&schema, array.Array())
	if err != nil || !slices.Equal(viewed, keys(1, 2, 3)) {
		t.Fatalf("viewed %v, %v", viewed, err)
	}
	// The keys live in arena, which the read would rewind under them, so it writes into another.
	fetched, err := ustore.NewArena(nil, ustore.ResidencyRam)
	if err != nil {
		t.Fatalf("the arena must be made: %v", err)
	}
	defer fetched.Close()
	values, err := database.BlobsRead(people, viewed, fetched, nil)
	if err != nil {
		t.Fatalf("the exported keys must read: %v", err)
	}
	if value, _, err := values.Get(2); err != nil || string(value) != "Kent" {
		t.Fatalf("read %q", value)
	}
}

func TestAnExportKeepsItsArenaOpen(t *testing.T) {
	database, people, arena, _ := withPeople(t)
	scanned, err := database.BlobsScan(people, 10, arena, nil)
	if err != nil {
		t.Fatalf("the scan must run: %v", err)
	}
	var schema ustore.ArrowSchema
	var array ustore.ArrowDeviceArray
	if err := ustore.KeysViewToArrow(must(scanned.Keys(0)), arena, &schema, &array); err != nil {
		t.Fatalf("the keys must export: %v", err)
	}
	if err := arena.Close(); !errors.Is(err, ustore.StatusContended) {
		t.Errorf("an arena closed under its export with %v", err)
	}
	if read, err := scanned.Keys(0); err != nil || !slices.Equal(read, keys(1, 2, 3)) {
		t.Errorf("a refused close ended the views: %v, %v", read, err)
	}
	array.Release()
	schema.Release()
	if _, err := database.BlobsRead(people, keys(1), arena, nil); err != nil {
		t.Errorf("a refused close left the arena unusable: %v", err)
	}
	if err := arena.Close(); err != nil {
		t.Errorf("the arena must close once its export is released: %v", err)
	}
}

func TestAnExportOutlivesItsArena(t *testing.T) {
	database, people, _, _ := withPeople(t)
	var schema ustore.ArrowSchema
	var array ustore.ArrowDeviceArray
	func() {
		arena := must(ustore.NewArena(nil, ustore.ResidencyRam))
		scanned := must(database.BlobsScan(people, 10, arena, nil))
		if err := ustore.KeysViewToArrow(must(scanned.Keys(0)), arena, &schema, &array); err != nil {
			t.Fatalf("the keys must export: %v", err)
		}
	}()
	for range 10 {
		runtime.GC()
		time.Sleep(time.Millisecond)
	}
	if viewed, err := ustore.KeysViewFromArrow(&schema, array.Array()); err != nil || !slices.Equal(viewed, keys(1, 2, 3)) {
		t.Fatalf("viewed %v, %v", viewed, err)
	}
	array.Release()
	schema.Release()
}
