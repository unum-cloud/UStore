# Blob Headers

`blobs/` holds the stores that map 16-byte keys onto opaque bytes: the multi-version RAM store and the NVMe engine's LSM tree, with its compactions and transactions.
Every other modality reuses them, filing documents, graphs, pages and strings as values or folds of these stores.

## Files

- `ram_store.hpp`: `ordered_store`, the multi-version SmashTable store every RAM collection is, and `values_by_key_store` of blobs.
- `nvme_key_slot.hpp`: identifiers, value layouts, stored keys and values, key slots and the sorted run index over them.
- `nvme_sorted_run.hpp`: `lsm_sorted_run`, one immutable run on a volume.
- `nvme_collection_view.hpp`: the immutable list of runs a collection's readers walk, and the word it is published through.
- `nvme_memory_run.hpp`: one commit's deltas for one collection, sealed into sorted columns and stamped into an immutable run.
- `nvme_lsm_level.hpp`: `lsm_level`, the runs of one level in the order lookups walk them.
- `nvme_level_merger.hpp`: the merge of one level into the next, reading on one channel and writing on another.
- `nvme_tree.hpp`: `lsm_tree`, its configurations and the level set readers see.
- `nvme_schemas.hpp`: the background states of the engine's jobs and its on-disk schemas, kept as JSON.
- `nvme_compaction.hpp`: the rules of a merge, the host compactor and the readers a device compactor reads through.
- `vram_nvidia_compaction.hpp` and `.cuh`: `cuda_compactor_t` and its three kernels, which the AMD bundle compiles too.
- `vram_amd_compaction.hpp` and `.hip`: `hip_compactor_t`, the AMD twin.
- `vram_apple_compaction.hpp`: `metal_compactor_t`, the Apple twin, whose kernels are the MSL of `src/vram/`.
- `nvme_published_runs.hpp`: the commit ledger, stamp pins, the maintenance claim and the runs every NVMe store owns.
- `nvme_value_cache.hpp`: the value cache a point read refills in place.
- `nvme_store.hpp`: `nvme_store`, memory runs and a value cache in front of a tree, with its snapshots.
- `nvme_store_cursor.hpp`: `nvme_store_cursor`, the ordered walk over every key of one store.
- `nvme_transactions.hpp`: transaction deltas, read sets, `transaction_registry` and `transaction_core`.
- `nvme_database.hpp`: databases of named collections, with snapshots and optimistic transactions.
- `nvme_single_collection_database.hpp`: single-collection databases over the same registry and core.

## Multi-Version Stores

The RAM engine keeps every collection in an `ordered_store`, a SmashTable `partitioned_store` stamped by one commit order.
A transaction joins whichever stores it reaches and publishes under one stamp, so a snapshot reads all of them at it.

## LSM Trees

The NVMe engine keeps every collection as an `nvme_store`: memory runs in front of an `lsm_tree` of `lsm_level`s of `lsm_sorted_run`s.
Each run opens with a sorted run index of `key_slot`s, a saved S+ tree every lookup descends in place, and SmashTable's SIMD row kits search it.
The full layout, from value layouts to stamps, tombstones and crash atomicity, is described in [`src/nvme/README.md`](../../../src/nvme/README.md#data-layout).

## Device Compactors

The host and device compactors share one comparator, survival rule, run split and placement, so their outputs match field by field.
Each device compactor launches three kernels per merge, ranking, packing and placing, and takes its devices, streams and buffers from the `vram_*_device.hpp` headers of `utilities/`.

## Limits

A collection fixes its value layout at compile time, so one store holds values of one width class: inline, fixed-width or variable-width.
Backup, move and sorted-run export are not implemented, and belong on the run files and manifest of `utilities/nvme_volume.hpp`.
