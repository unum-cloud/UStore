# Utilities Headers

`utilities/` holds the vocabulary every other folder speaks: statuses, keys and value views, the arenas outputs land in, the threads and devices calls run on, and the NVMe transports beneath the LSM trees.
Nothing here knows a modality, so `blobs/`, `strings/`, `docs/`, `graph/` and `pages/` all build on it.

## Files

- `types.hpp`: `status_t`, `status_code_t` and `expected`, UUIDs, keys and collection IDs with their orders and hashes, edges, value and byte views.
- `ranges.hpp`: strided iterators, spans and tapes viewing the batched arguments and results of the C ABI.
- `algorithm.hpp`: searches over sorted batches, sorted merges, reservoir sampling, buffer inserts and erases, and a loser tree.
- `folds.hpp`: `a_fold`, which folds a key's base with its newer deltas, and `last_write_fold_t`, where the newest delta wins.
- `blocking_files.hpp`: positioned file I/O, whole-file mappings, durable replaces and shared libraries opened by name.
- `arenas.hpp`: the growing buffer and arena USearch shares, the allocators placing their chunks through each vendor's driver, and the host pages an arena starts as.
- `ram_buffers.hpp`: the growing arena behind `ustore_arena_t` and every call's scratch, and the allocators over it.
- `ram_device.hpp`: threads and topology over ForkUnion's C ABI, claim and residency words, and the domain nearest a PCI function.
- `tapes.hpp` and `tapes.cuh`: a tape's strings, the segments a device gathers them in, and both residencies' assembly.
- `vram_device.hpp`: the vendor-neutral GPU residency, every vendor's driver, the device listing and the shared kernels.
- `vram_nvidia_device.hpp`, `vram_amd_device.hpp`, `vram_apple_device.hpp`: each vendor's devices, streams, modules and executor.
- `vram_apple_shared.hpp`: the argument bindings and fixed extents every Apple launch and its Metal kernels share.
- `vram_matching.hpp` and `vram_matching.cuh`: the device matching kernels of a scan's patterns and filters.
- `vram_scan.cuh`, `vram_nvidia_scan.cuh`, `vram_amd_scan.hip`: block scan kits per GPU generation and the chained scan over them.
- `nvme_ring.hpp`: the submission and completion ring every NVMe transport exposes, with extents and identifiers.
- `nvme_disks.hpp`: the ring machinery every disk shares, the memory volume and the blocking floor.
- `nvme_linux_uring_disk.hpp`, `nvme_linux_aio_disk.hpp`: the io_uring and Linux AIO transports over `O_DIRECT` files.
- `nvme_linux_cufile_disk.hpp`, `nvme_linux_spdk_disk.hpp`: the cuFile and SPDK transports.
- `nvme_channels.hpp`: the blocks a channel views, the channels holding a thread's queue, and the pipelines holding a ring at depth.
- `nvme_queues.hpp`: one reading and one writing queue per executor thread, over that thread's own blocks.
- `nvme_slots.hpp`: the 1 GB slots of a raw medium and the owner block opening each held slot.
- `nvme_manifest.hpp`: the `<database>.ustore.json` manifest naming a database's collections and run files.
- `nvme_volume.hpp`: data directory addresses, the slot allocator, and the directory and slotted volumes.
- `nvme_mounts.hpp`: the mount of one database's storage, the transport it probes and the shared resources over it.

## Statuses & Keys

Every fallible template answers a `status_t` or an `expected`, and nothing throws.
`cpp/ustore/types.hpp` keeps an identical copy of both, so a status reads the same on both sides of the C layer.
Keys are 16 bytes compared bytewise, and `key_from_integer` spells a non-negative integer big-endian, so integer keys order as integers.

## Arenas & Scratch

`ram_buffers.hpp` grows the arena behind every `ustore_arena_t` and the scratch every call works in.
An arena's first chunk spans its first allocation rounded up to a page, and every later chunk at least doubles the newest, so a small call's one-off arena takes one page.
It also hands SmashTable's containers an `arena_allocator`, and the aligned, budgeted allocators unbuffered I/O needs.

## Devices

`ram_device.hpp` spawns ForkUnion pools and places memory on their domains, while the `vram_*` headers drive GPUs through runtimes they open at first use.
One binary drives NVIDIA, AMD and Apple devices at once, never linking `libcuda`, the CUDA runtime or `libamdhip64`, and reaches Metal through `objc_msgSend`.

## Transports

The `nvme_*` headers are the I/O stack the NVMe engine mounts, from the ring every transport meets to the volumes placing runs across drives.
How a mount probes a transport, lays out slots and commits its manifest is described once, in [`src/nvme/README.md`](../../../src/nvme/README.md#storage-io).

## Limits

`nvme_ring.hpp` reaches no StringZilla, so CUDA translation units include it, while every header reaching StringZilla's string stays out of nvcc, whose front end crashes instantiating it.
No transport links liburing, libaio or cuFile: rings are raw system calls and cuFile opens through `dlopen`, while SPDK's archives link only under `USTORE_WITH_LINUX_SPDK`.
