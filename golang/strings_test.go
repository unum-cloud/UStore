// Strings mapping onto keys: writes, reads, prefix scans and walks.
//
// File: golang/strings_test.go
// Author: Ash Vardanian
// Date: November 18, 2026

package ustore_test

import (
	"errors"
	"slices"
	"testing"

	ustore "github.com/unum-cloud/ustore/golang"
)

func TestStringsMapOntoKeys(t *testing.T) {
	if !ustore.ModalityStrings.Compiled() {
		t.Skip("built without the strings modality")
	}
	database, _, arena, _ := fixture(t)
	names, err := database.CollectionCreate("names", ustore.ModalityStrings)
	if err != nil {
		t.Fatalf("the collection must be created: %v", err)
	}
	if err := database.StringsWrite(names, ustore.TapeOf("ada", "alan", "grace"), keys(1, 2, 3), nil); err != nil {
		t.Fatalf("the strings must be written: %v", err)
	}
	mapped, err := database.StringsRead(names, ustore.TapeOf("grace", "kent"), arena)
	if err != nil {
		t.Fatalf("the strings must read: %v", err)
	}
	if key, ok, err := mapped.Get(0); err != nil || !ok || key != ustore.KeyFromUint64(3) {
		t.Fatalf("grace maps onto %v, %v, %v", key, ok, err)
	}
	if _, ok, err := mapped.Get(1); err != nil || ok {
		t.Fatal("a missing string mapped onto a key")
	}
	listing, err := database.StringsScan(names, 10, arena, &ustore.StringsScanConfig{Prefixes: ustore.TapeOf("a")})
	if err != nil || must(listing.Count(0)) != 2 || string(must(listing.Get(0, 1))) != "alan" {
		t.Fatalf("the scan must list ada and alan: %v", err)
	}
	cursor, err := database.StringsCursorInit(names, &ustore.StringsCursorConfig{Prefix: "a"})
	if err != nil {
		t.Fatalf("the cursor must open: %v", err)
	}
	defer cursor.Close()
	page, err := cursor.NextPairs(10, arena)
	if err != nil || page.Len() != 2 || string(must(must(page.Strings()).Get(0))) != "ada" || !slices.Equal(must(page.Values()), keys(1, 2)) {
		t.Fatalf("pulled %d strings, %v", page.Len(), err)
	}
	pulled := must(page.Strings())
	var schema ustore.ArrowSchema
	var array ustore.ArrowDeviceArray
	if err := ustore.StringsViewToArrow(pulled, ustore.StringsU32Tape, &schema, &array); err != nil {
		t.Fatalf("the strings must export: %v", err)
	}
	viewed, err := ustore.StringsViewFromArrow(&schema, array.Array())
	if err != nil || viewed.Len() != 2 {
		t.Fatalf("viewed %d strings, %v", viewed.Len(), err)
	}
	array.Release()
	schema.Release()
	if err := arena.Close(); err != nil {
		t.Fatalf("the arena must close: %v", err)
	}
	if _, err := pulled.Get(0); !errors.Is(err, ustore.StatusUninitialized) {
		t.Fatalf("strings of a closed arena answered %v", err)
	}
}
