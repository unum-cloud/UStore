# UStore Templates

`include/ustore/` holds the header-only classes and templates UStore's own engines are built from: multi-version stores, LSM trees and their compactions, document, graph and page folds, and the NVMe transports under them.
They serve advanced users who build their own low-level stores rather than calling the engines.
These headers carry no stability promise, so pin a commit, not a version, when building on them; the C ABI of `c/ustore/*.h` and the C++ SDK of `cpp/ustore/*.hpp` are the versioned surfaces.

## Getting Them

`ustore::header` is the whole `include/ustore/` tree as a header-only target, linking `ustore::abi`, the header targets of ForkUnion, SmashTable and StringZilla, and the headers of yyjson and fmt that the tree includes.
Vendoring UStore through `FetchContent` fetches those siblings at the commits UStore pins, and the one target brings them all:

```cmake
FetchContent_Declare(ustore GIT_REPOSITORY https://github.com/unum-cloud/UStore.git GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(ustore)
target_link_libraries(your_target PRIVATE ustore::header)
```

An install carries the tree only when configured with `USTORE_INSTALL_HEADER=ON`, and then finds each sibling's own package instead of shipping its headers.
Headers that call ForkUnion's C ABI, such as `utilities/ram_buffers.hpp` and `utilities/ram_device.hpp`, also need `forkunion::static` or `ustore::static` at link time.
`docs/json_paths.hpp` calls StringZilla's dispatched kernels, which a header-only build answers with `sz_missing_library_k`, so without `stringzilla::static` or `ustore::static` its callers fall back to yyjson.

## Layers

Every folder opens the namespace of its name, `unum::ustore::<folder>`, and its headers are spelled `<ustore/<folder>/...>`.
Inside a folder, a file's prefix names where it lives: `ram_` in memory, `nvme_` on drives, `vram_` on a GPU, and none for code every residency shares.

| Folder                                   | What it holds                                                   |
| :--------------------------------------- | :-------------------------------------------------------------- |
| [`utilities/`](utilities/README.md)      | Statuses, keys, arenas, devices and the NVMe transports         |
| [`blobs/`](blobs/README.md)              | The RAM store and the NVMe LSM tree every other modality reuses |
| [`strings/`](strings/README.md)          | Collections keyed by whole strings                              |
| [`docs/`](docs/README.md)                | JSON documents, their patches, paths and fold                   |
| [`graph/`](graph/README.md)              | Half-edges, adjacency folds and the graph stores                |
| [`pages/`](pages/README.md)              | Element trees, markup and the page fold                         |

Each modality folder holds a `ram_store.hpp` and an `nvme_store.hpp`, so the RAM and NVMe engines differ only in which one they instantiate.
The rules every template follows, from atomics to CPU classes, are under [Template Rules](graph/README.md#template-rules).

## Deeper Layers

Below these headers sit the siblings UStore pins.
SmashTable provides the ordered and hash containers, the transactions and snapshots the RAM stores and NVMe ledgers run on.
ForkUnion owns threads, topology and memory placed on its domains, and nothing else calls its `fu_*` functions.
StringZilla compares, hashes and searches strings, and yyjson parses documents and configurations.

Above them, `src/` keeps the glue of the C ABI and the explicit instantiations, one per CPU class, as [its own guide](../../src/README.md) describes.
