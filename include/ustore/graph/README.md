# Graph Headers

`graph/` turns the ordered stores of `blobs/` into directed multigraphs, where every edge holds a source, a target and its own identifier.
It keeps three layouts of one graph, one per kind of engine, and the rules every template of `include/ustore/` follows.

## Files

- `half_edges.hpp`: `half_edge_t`, the entry the RAM engine files every vertex and both ends of every edge under, with its order and hash.
- `ram_store.hpp`: `half_edges_store`, the RAM store of a graph collection, its degree and edge exports, and staged edge and vertex changes.
- `vertex_values.hpp`: the dense codec keeping every vertex as one value of its degrees and sorted neighborships, over any engine.
- `adjacency_fold.hpp`: `adjacency_fold_t`, the 48-byte half-edge records a vertex value and its change deltas share, and the reads merging both.
- `vram_adjacency_fold.hpp`: the host face of `vram_adjacency_fold_t`, the device fold every vendor's compactor composes through.
- `vram_adjacency_fold.cuh`: the kernels behind it, which compile into the library's device bundles.
- `nvme_store.hpp`: `nvme_store`, the NVMe store of a graph collection, keyed by vertex and folded by `adjacency_fold_t`.

## Ordering Half-Edges

The RAM engine files every vertex and both ends of every edge as one `half_edge_t`, so a vertex's entries form one contiguous run of an ordered set.
Adding an edge writes two entries rather than rewriting either vertex:

```cpp
#include <algorithm> // `std::ranges::sort`
#include <array>     // `std::array`

#include <ustore/graph/half_edges.hpp> // `half_edge_t`, `half_edge_order_t`

namespace ug = unum::ustore::graph;
namespace uu = unum::ustore::utilities;

int main() {
    ustore_key_t const a = uu::key_from_integer(1), b = uu::key_from_integer(2), edge = uu::key_from_integer(12);
    // One edge from `a` to `b` files twice, outgoing under `a` and incoming under `b`, beside each vertex's own entry.
    std::array entries {
        ug::half_edge_t {b, ug::half_edge_direction_t::incoming_k, a, edge},
        ug::half_edge_t::vertex_entry(b),
        ug::half_edge_t {a, ug::half_edge_direction_t::outgoing_k, b, edge},
        ug::half_edge_t::vertex_entry(a),
    };
    std::ranges::sort(entries, ug::half_edge_order_t {});
    // Bytewise order groups each run: `a`, its edge to `b`, then `b`, its edge from `a`.
    return entries.front() == ug::half_edge_t::vertex_entry(a) ? 0 : 1;
}
```

## Adjacency Folds

The NVMe engine keeps one value per vertex: its half-edges, sorted by neighbor, edge and role, 48 bytes each.
A write appends a change delta of the same record layout instead of rewriting the value, so two transactions adding edges to one vertex both commit.
Folding is then a merge of two sorted arrays of one record type, which a GPU runs as well as a CPU, and a read seeks either array by binary search without decoding it.
A compaction on a device composes the chains of a whole merge in two launches, and Apple devices fold chains of at most 4096 records in threadgroup memory, handing longer ones back to the host.

Engines without stores of their own, RocksDB and LevelDB, keep the denser layout of `vertex_values.hpp`: two degrees, then 32-byte neighborships, outgoing before incoming, each rewritten whole on a change.

## Template Rules

Every template that owns a shared word or waits on one takes the atomic reference and the waiter as template parameters, wrapping the waiter in SmashTable's parking policy itself.
No template names a CPU class, an instruction or a ForkUnion `preferred_*` alias, so `src/` picks both per CPU class and instantiates each template once per class.
The suites instantiate them with ForkUnion's standard atomic reference and a yielding waiter, since no suite picks a CPU class.

## Limits

A graph lands in the NVMe store only with variable-width values, and a graph collection of any other width is refused, as no store keeps it.
The C ABI takes no edge weights or labels, so attributes of vertices and edges live in document collections under the same keys, as the Python graph views keep them.
