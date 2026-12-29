// Graphs: edges, degrees, neighborhoods and vertex removals.
//
// File: golang/graph_test.go
// Author: Ash Vardanian
// Date: November 18, 2026

package ustore_test

import (
	"errors"
	"testing"

	ustore "github.com/unum-cloud/ustore/golang"
)

func TestGraphsReadNeighborhoods(t *testing.T) {
	if !ustore.ModalityGraph.Compiled() {
		t.Skip("built without the graph modality")
	}
	database, _, arena, _ := fixture(t)
	follows, err := database.CollectionCreate("follows", ustore.ModalityGraph)
	if err != nil {
		t.Fatalf("the collection must be created: %v", err)
	}
	vertices := keys(1, 2, 3, 7)
	first, second, third, seventh := vertices[0], vertices[1], vertices[2], vertices[3]
	edges := []ustore.Edge{
		{Source: first, Target: second, ID: ustore.EdgeIDDefault},
		{Source: first, Target: third, ID: ustore.EdgeIDDefault},
		{Source: second, Target: third, ID: seventh},
	}
	if err := database.GraphWriteEdges(follows, edges, nil); err != nil {
		t.Fatalf("the edges must be written: %v", err)
	}
	found, err := database.GraphReadEdges(follows, []ustore.Key{first, third}, ustore.VertexRoleAny, arena)
	if err != nil {
		t.Fatalf("the edges must read: %v", err)
	}
	if degree, ok, err := found.Degree(0); err != nil || !ok || degree != 2 {
		t.Fatalf("the first vertex has degree %d, %v, %v", degree, ok, err)
	}
	incoming := must(found.Edges(1))
	if len(incoming) != 2 || incoming[1].Neighbor(third) != second || incoming[1].ID != seventh {
		t.Fatalf("the third vertex meets %v", incoming)
	}
	if err := database.GraphRemoveVertices(follows, []ustore.Key{first}, nil); err != nil {
		t.Fatalf("the vertex must be removed: %v", err)
	}
	found, err = database.GraphReadEdges(follows, []ustore.Key{first, third}, ustore.VertexRoles{ustore.VertexRoleSource, ustore.VertexRoleTarget}, arena)
	if err != nil {
		t.Fatalf("the edges must read again: %v", err)
	}
	if _, ok, err := found.Degree(0); err != nil || ok {
		t.Fatal("a removed vertex still has a degree")
	}
	if degree, _, err := found.Degree(1); err != nil || degree != 1 {
		t.Fatalf("the third vertex kept %d incoming edges", degree)
	}
	cursor, err := database.GraphVerticesCursorInit(follows, ustore.Key{}, nil)
	if err != nil {
		t.Fatalf("the cursor must open: %v", err)
	}
	defer cursor.Close()
	page, err := cursor.NextKeys(1, arena)
	if err != nil || len(must(page.Keys())) != 1 {
		t.Fatalf("the cursor must pull one vertex: %v", err)
	}
	if _, err := cursor.NextKeys(1, arena); err != nil {
		t.Fatalf("the cursor must pull again: %v", err)
	}
	if _, err := page.Keys(); !errors.Is(err, ustore.StatusContended) {
		t.Fatalf("a page read after a later pull answered %v", err)
	}
}
