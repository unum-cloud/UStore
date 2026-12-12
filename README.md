<h1 align="center">UStore</h1>
<h3 align="center">
GPU-Accelerated Multi-Modal Transactional Database Engine<br/>
Built around Kernel Bypass
</h3>
<br/>

<p align="center">
<a href="https://discord.gg/4mxGrenbNt"><img height="25" src="https://github.com/unum-cloud/.github/raw/main/assets/discord.svg" alt="Discord"></a>
&nbsp;&nbsp;&nbsp;
<a href="https://www.linkedin.com/company/unum-cloud/"><img height="25" src="https://github.com/unum-cloud/.github/raw/main/assets/linkedin.svg" alt="LinkedIn"></a>
&nbsp;&nbsp;&nbsp;
<a href="https://twitter.com/unum_cloud"><img height="25" src="https://github.com/unum-cloud/.github/raw/main/assets/twitter.svg" alt="Twitter"></a>
&nbsp;&nbsp;&nbsp;
<a href="https://www.unum.cloud/blog"><img height="25" src="https://github.com/unum-cloud/.github/raw/main/assets/blog.svg" alt="Blog"></a>
&nbsp;&nbsp;&nbsp;
<a href="https://github.com/unum-cloud/UStore"><img height="25" src="https://github.com/unum-cloud/.github/raw/main/assets/github.svg" alt="GitHub"></a>
</p>

<p align="center">
Blobs • Strings • Documents • Graphs • Pages
<br/>
<a href="https://github.com/unum-cloud/UStore/blob/main/c/README.md">C</a> •
<a href="https://github.com/unum-cloud/UStore/blob/main/cpp/README.md">C++</a> •
<a href="https://github.com/unum-cloud/UStore/blob/main/python/README.md">Python</a> •
<a href="https://github.com/unum-cloud/UStore/blob/main/rust/README.md">Rust</a> •
<a href="https://github.com/unum-cloud/UStore/blob/main/golang/README.md">Go</a> •
<a href="https://github.com/unum-cloud/UStore/blob/main/mojo/README.md">Mojo</a>
<br/>
<a href="https://www.unum.cloud/docs/ustore">Documentation</a> •
<a href="https://www.unum.cloud/engines/ustore">Overview</a>
<br/>
Linux • macOS • Windows
<br/>
x86 • Arm • RISC-V • POWER • CUDA • ROCm
</p>

---

A server full of PCIe 5 NVMe drives reads faster than the network in front of it, and a GPU beside them could merge sorted data while bytes still cross the wire.
UStore is an embedded transactional database built for that one box: blobs, documents, graphs, strings and markup pages live in collections addressed by 128-bit UUID keys, and one transaction spans them all.

Its NVMe engine reaches drives through io_uring and SPDK, searches immutable sorted runs with SIMD S+ trees, and merges them on GPUs that read through GPUDirect Storage.
It links into the process that uses it, with no server to deploy, and an in-memory engine, RocksDB and LevelDB serve the same C ABI.

- ✔ __Transactions Across Modalities:__ blobs, documents & graphs commit together.
- ✔ __1 C ABI, 4 Engines:__ NVMe, in-memory, RocksDB & LevelDB serve the same calls.
- ✔ __Kernel Bypass:__ io_uring & SPDK reach the drives, and GPUs merge sorted runs.
- ✔ __Isolation Chosen at Open:__ `strict_serializable` or `snapshot` on the RAM engine.
- ✔ __No Query Language:__ documents change by JSON Pointer, Patch & MergePatch.
- ✔ __Batches with Strides:__ every call takes arrays of keys, values & collections.
- ✔ __Sampling as a Primitive:__ random keys sit next to read, write & scan.

## Quickstart

UStore builds with CMake, fetching StringZilla, ForkUnion and SmashTable at the commits it pins:

```cmake
FetchContent_Declare(ustore GIT_REPOSITORY https://github.com/unum-cloud/UStore.git)
FetchContent_MakeAvailable(ustore)
target_link_libraries(my_app PRIVATE ustore::cpp)
```

The program opens a database in memory, writes a blob, a document and an edge in one transaction, and reads them back, as every binding's Quickstart does.

```cpp
#include <cassert>

#include <ustore/ustore.hpp>

using namespace unum::ustore;

int main() {
    auto [db, open_status] = database_t::init_ram();
    auto [posters, posters_status] = db.create<blobs_collection_t>("posters");
    auto [movies, movies_status] = db.create<docs_collection_t>("movies");
    auto [similar, similar_status] = db.create<graph_collection_t>("similar");
    assert(open_status.succeeded() && posters_status.succeeded() && movies_status.succeeded() &&
           similar_status.succeeded());

    // One transaction writes a blob, a document and an edge, and commits all three or none
    ustore_key_t const avatar = key_from_integer(1), titanic = key_from_integer(2);
    auto [transaction, transaction_status] = db.transaction();
    transaction_t const& inside = transaction;
    status_t const poster = inside["posters"].value.at(avatar).assign("\x89PNG");
    status_t const movie = inside.find<docs_collection_t>("movies").value.at(avatar).assign(
        R"({"title":"Avatar","year":2009})");
    status_t const edge = inside.find<graph_collection_t>("similar").value.write_edge(edge_t {avatar, titanic});
    auto [committed, commit_status] = inside.commit();
    assert(transaction_status.succeeded() && poster.succeeded() && movie.succeeded() && edge.succeeded() &&
           commit_status.succeeded());

    // Reads at the head see the commit: the poster, the title and the one edge leaving Avatar
    auto [stored, stored_status] = posters[avatar].value();
    auto [title, title_status] = movies[collection_key_field_t {avatar, "title"}].value(ustore_docs_field_type_string_k);
    auto [degree, degree_status] = similar.degree(avatar, ustore_vertex_role_source_k);
    assert(stored_status.succeeded() && stored == "\x89PNG" && title_status.succeeded() && title == "Avatar" &&
           degree_status.succeeded() && degree == 1);
}
```

A persistent engine opens through its own constructor, which takes the directory, and the rest of the code stays the same.

```cpp
auto [db, status] = database_t::open_rocksdb({.directory = bytes_of("/var/lib/ustore/")});
```

> `open_ram` keeps the in-memory engine in a directory as one image, and `view_rocksdb` serves a RocksDB directory read-only.

Each language guide opens with the same program, in [C](c/README.md), [C++](cpp/README.md), [Python](python/README.md), [Rust](rust/README.md), [Go](golang/README.md) and [Mojo](mojo/README.md), and every CMake target is listed in [`cmake/README.md`](cmake/README.md).

## Performance

These are guidance numbers for rough expectations, not percent-accurate measurements.
[`ustore_bench_twitter`](bench/README.md#twitter) indexes them as 200,000 documents and 500,000 edges through the same C ABI, so the RocksDB row is RocksDB behind UStore's documents and graphs.

| Items per second over 100,000 generated tweets | Blob put | Blob get ¹ | Doc put | Doc get | Edge put ² | 2‑hop walk ² |
| :--------------------------------------------- | -------: | ---------: | ------: | ------: | ---------: | -----------: |
| UStore RAM                                     |    765 k |     5.25 M |   502 k |  12.3 M |      107 k |       4.64 M |
| UStore NVMe                                    |   99.4 k |     67.5 k |  19.7 k |   562 k |     35.3 k |        139 k |
| RocksDB                                        |    242 k |      880 k |   279 k |   946 k |      641 k |       30.3 M |

> Measured with 16 threads on 8 P-cores of an Intel Core i9-13950HX and 1 PCIe 4 NVMe SSD.
> ¹ One key per call, while the other columns move batches of 128 keys.
> ² Conflicting batches fail without a retry, so walks cover slightly different graphs.

The in-memory engine leads on blobs and documents, while RocksDB leads on graph writes and walks.
RocksDB also leads the younger NVMe engine in every column, though NVMe's GPU merges already outpace RocksDB's single-threaded compaction, as the [compaction results](bench/README.md#compaction) show.

## Architecture

Every layer forwards to the one below it, and only the C ABI is an interface others build against.

| Layer      | What it is                                         | Where                                          |
| :--------- | :------------------------------------------------- | :--------------------------------------------- |
| Bindings   | C++, Python, Rust, Go and Mojo ¹                   | `cpp/`, `python/`, `rust/`, `golang/`, `mojo/` |
| C ABI      | One argument struct per call, 128-bit UUID keys    | `c/ustore/*.h`                                 |
| Modalities | Documents and graphs, written once over any engine | `src/*.cpp`                                    |
| Engines    | `ram` and `nvme`, and two oracles ²                | `src/`, `src_oracles/`                         |
| Templates  | The stores and codecs the engines instantiate      | `include/ustore/`                              |
| Hardware   | NVMe drives, GPUs and CPU cores, in one box        | -                                              |

> ¹ Each forwarding rather than reimplementing.
> ² `rocksdb` and `leveldb`, which the suites check the engines against.

The modalities in `src/docs_layer.hpp` and `src/graph_layer.hpp` implement documents and graphs once, over whichever engine the library links, while the `ram` and `nvme` engines keep stores of their own for each modality, as [`src/README.md`](src/README.md) describes.

## Blobs

A collection maps UUID keys to binary values, and a database holds any number of them, each under its own name.
`find_or_create` opens one by name, creating it on first use.

```cpp
auto [archive, archive_status] = db.find_or_create("archive");
status_t status = archive[key_from_integer(7)].assign("poster bytes");
auto lengths = archive[{key_from_integer(1), key_from_integer(2), key_from_integer(7)}].length();
status = archive[key_from_integer(7)].remove();
```

A value sits inside the same transaction as its metadata, so a media file and the document describing it commit or fail together.
A cursor walks a collection in pages, reading the values of each page in the same call, and resumes past the last key it handed out, so it sees keys written ahead of it and never those behind.

Sampling is how a training loop shuffles a dataset whose metadata does not fit in RAM.
`ustore_blobs_sample` returns a random subset of a collection's keys, and the reads that follow fetch only those.

## Documents

A document collection stores JSON, parsed and modified with yyjson.
A field is either a top-level key or an RFC 6901 JSON Pointer starting with a slash.

```cpp
auto [users, users_status] = db.find_or_create<docs_collection_t>("users");
status_t status = users[key_from_integer(1)].assign(R"({"name": "Alice", "follows": [2, 3]})");

auto name = users[collection_key_field_t {key_from_integer(1), "/name"}].value();
status = users[key_from_integer(1)].patch(R"([{"op": "add", "path": "/age", "value": 24}])");
status = users[key_from_integer(1)].merge(R"({"follows": null})");
```

Modifications follow open RFCs rather than a proprietary query language, and each maps onto one `ustore_docs_modification_t` mode of `ustore_docs_write`:

- [JSON Pointer, RFC 6901][pointer] addresses nested fields.
- [JSON Patch, RFC 6902][patch] applies field-level updates.
- [JSON MergePatch, RFC 7386][merge-patch] applies document-level updates.

`insert`, `update` and `upsert` differ only in whether the document must be absent, present, or either.
`gist` lists the unique paths to the leaves of a set of documents, and `gather` reads chosen fields of many documents into typed columns.

[pointer]: https://datatracker.ietf.org/doc/html/rfc6901
[patch]: https://datatracker.ietf.org/doc/html/rfc6902
[merge-patch]: https://datatracker.ietf.org/doc/html/rfc7386

## Graphs

A graph collection stores a directed multigraph, where every edge holds a source, a target and its own identifier.

```cpp
auto [friends, friends_status] = db.find_or_create<graph_collection_t>("friends");
status_t status = friends.write_edge(edge_t {key_from_integer(1), key_from_integer(2), key_from_integer(100)});
status = friends.write_edge(edge_t {key_from_integer(2), key_from_integer(3), key_from_integer(101)});

auto [arena, arena_status] = arena_t::make();
auto neighbors = friends.neighbors(key_from_integer(2), arena);
auto degree = friends.degree(key_from_integer(2), ustore_vertex_role_source_k);
auto present = friends.present(key_from_integer(3));
```

The neighbors land in the arena the call is given, while `degree` and `present` of one vertex copy a scalar out of a one-off arena.
Upserting an edge upserts its vertices, removing an edge keeps them, and removing a vertex removes every edge that touches it.
Documents and graphs share one key type, so a user's profile and a user's vertex hold the same key, in one box, inside one transaction.

## Transactions

A transaction reads and writes through the same collection types as the database, and its commit applies every staged write or none of them.

```cpp
auto [transaction, transaction_status] = db.transaction();
auto [users, users_status] = transaction.find<docs_collection_t>("users");
auto [friends, friends_status] = transaction.find<graph_collection_t>("friends");

status_t status = users[key_from_integer(4)].assign(R"({"name": "Dana"})");
status = friends.write_edge(edge_t {key_from_integer(1), key_from_integer(4), key_from_integer(102)});

if (auto [commit_stamp, commit_status] = transaction.commit(); commit_status.failed())
    return 1;
```

A transaction watches the keys it reads and writes, and a commit fails when another transaction committed a colliding write in between.
`ustore_watch_none_k` turns that detection off for one call, trading the guarantee for cheaper commits, and changes nothing on a `ram` database at `strict_serializable`, which validates every read.
A snapshot pins a consistent view of the whole database for reads, and `snapshot.save(path)` writes exactly what it sees out as a new database of the same engine.
Spin models in [`verification/`](verification/README.md) check the ring's completion credit, the one-issuer rule that moves a queue pair between threads, and the write, flush, record and sync order behind durability.

### Durability

Commits do not flush by default, since a database built on top of a key-value store usually keeps its own write-ahead log.
Durability at commit is one option away.

```c
ustore_transaction_commit_t commit = {
    .database = database,
    .outcome = &outcome,
    .transaction = transaction,
    .durability = ustore_durability_flushed_k,
};
ustore_transaction_commit(&commit);
```

A `ram` database without a directory has no durability to offer.

## Engines

Every engine implements the same C ABI of `c/ustore/db.h`, `c/ustore/blobs.h` and `c/ustore/strings.h`, and documents and graphs run on top of any of them.

| Engine    | Role                  | Storage                        | Transactions | Snapshots | Collections |
| :-------- | :-------------------- | :----------------------------- | :----------- | :-------- | :---------- |
| `ram`     | reference, in memory  | memory, with an optional image | yes          | yes       | yes         |
| `nvme`    | hyper-converged       | LSM trees on NVMe or files     | yes          | yes       | yes         |
| `rocksdb` | baseline, third-party | LSM tree on a filesystem       | yes          | yes       | yes         |
| `leveldb` | baseline, third-party | LSM tree on a filesystem       | no           | yes       | yes         |

Each holds a limit worth knowing before choosing it.
The `ram` engine rewrites its whole image on a flush and keeps no log, so a crash loses everything written since the last one.
NVMe keeps no write-ahead log, so a crash loses the commits its memory runs held, a suffix of them and never half of one.
RocksDB takes a transaction's snapshot at its first read or write rather than when it began, and validates every watched read and buffered write against it at stage.
LevelDB has no transactions.

An engine reports itself through `ustore_database_describe`: its name, what it supports, its isolation, and its estimates of the keys, memory and disk the data takes.
`ustore_database_clear` empties every collection at once, and `ustore_database_compact` reclaims the space overwritten and removed data still takes.
How the NVMe engine reaches its drives, lays out its runs and merges them on GPUs is described in [`src/nvme/README.md`](src/nvme/README.md).

> 🚧 The NVMe engine and GPU compaction work today, but their formats and interfaces may still change before the final release.

## Keys & Values

Keys are 128-bit UUIDs in `c/ustore/db.h`, compared bytewise, and `key_from_integer` spells a non-negative integer as its big-endian bytes, so keys made from integers order as the integers.
Collections are named by UUIDv7 identifiers the catalog mints once and never reuses, and the main collection by the nil UUID.

Value lengths are `ustore_length_t`, a 64-bit unsigned integer, and a batch of values is one `ustore_strings_view_t`: an Apache Arrow tape of 32-bit offsets as in `binary`, of 64-bit offsets as in `large_binary`, or an accessor callback over any other layout.
A call writes its tapes with 32-bit offsets while the bytes fit in 4 GB and 64-bit beyond, so neither one value nor one batch stops at 4 GB.

## Differences & Limitations

UStore makes opinionated choices: fixed-width keys, one box per database and a C ABI in front of every engine.

- __Fixed-width keys:__ blobs, documents, graphs and pages key by 128-bit UUIDs, compared as machine words.
  Variable-length keys would force character-wise comparisons and join keys and values on disk.
- __Strings as a trampoline:__ a strings collection maps each variable-length string onto one UUID key, in byte order with prefix walks.
  A name resolves there once, at the edge of the application, and every other collection takes the key it maps onto.
- __One box per database:__ replication and sharding stay above the database, where a data-lake layer composes boxes through two-phase commits.
- __No query language:__ documents change through JSON Pointer, Patch and MergePatch, and nothing indexes a field's values.

### Why Hyper-Converged

Disaggregated storage puts a network between every query and its data, and a server full of PCIe 5 NVMe drives reads faster than the links in front of it carry.
Compaction then turns into a remote copy, and a GPU that could merge sorted runs waits on bytes crossing the network twice.
UStore argues for the opposite design: storage, compute and accelerators in one box, each device reached through the most direct path its platform offers.
Kernel bypass removes the system calls and page-cache copies between the drive and the engine, GPUDirect Storage reads data from drives into GPU memory without staging it in host memory, and SIMD kits keep point lookups on the CPU, where a single lookup is too small to ship anywhere.

### Why Not RocksDB

LevelDB and RocksDB expose C++ interfaces built on standard library strings and containers.
A caller cannot bring its own strings, arena or allocator, and an allocation failure surfaces as an exception, which a database under memory pressure hits routinely.
Keys are variable-length strings, and the classes rely on virtual calls and inheritance, so the interface is neither ABI-stable nor portable to other languages.

UStore puts a C ABI in front of the same engines instead.
Each call takes one argument struct, so optional arguments keep their defaults and the argument order stops mattering.
Outputs are allocated from an arena the caller owns and reuses across calls.

## Compatibility

Builds target the baseline instruction set of each architecture, so one artifact runs on any CPU of it.
The C headers are C11, checked by `c/test.c` under every platform's compiler against both libraries, and the CPython core is C11, with Pandas and NetworkX adapters on top.
The C++ headers and the engines need a C++23 compiler: GCC 15, Clang 22 with libstdc++ 15 or libc++ 22, Xcode 26 or VS 2026, and CUDA code needs nvcc 13.5.
Building from source needs CMake 4.3, or 4.4 with CUDA, which `pip install cmake` provides where the system package is older.

Every ✔ is built and tested by CI in `.github/workflows/prerelease.yml`, the C ABI under each engine and each binding over it:

| Platform       | RAM | RocksDB  | LevelDB  |  NVMe ¹  |  Python  |   Rust   |    Go    | Mojo |
| :------------- | :-: | :------: | :------: | :------: | :------: | :------: | :------: | :--: |
| Linux x86‑64   |  ✔  |    ✔     |    ✔     |    ✔     |    ✔     |    ✔     |  stub ²  |  ✔   |
| Linux AArch64  |  ✔  |    ✔     |    ✔     |    ✔     |    ✔     |    ✔     | untested |  ✔   |
| Linux RISC‑V   |  ✔  | untested | untested |   ✔ ³    | untested | untested | untested |  -   |
| Linux POWER10  |  ✔  | untested | untested |   ✔ ³    | untested | untested | untested |  -   |
| macOS arm64    |  ✔  |    ✔     |    ✔     | untested |    ✔     |    ✔     | untested |  ✔   |
| Windows x86‑64 |  ✔  |    ✔     |    ✔     | untested |    ✔     |    ✔     | untested |  -   |

> ¹ Over blocking positioned I/O, while io_uring and SPDK run their suites on two Linux x86-64 machines.
> ² Go's suite runs against the brute-force stand-in `USTORE_BUILD_STUB` compiles, not the engines.
> ³ Under QEMU, where the RAM suites run as well.

## Build Variants

A build grows with the engines and modalities it pulls in, and every part left out answers `ustore_status_unsupported_k` rather than failing to link.
Multiversioned builds pick each CPU's and GPU's class at runtime for distribution, while monoversioned builds hold only the best code for one machine.
[`cmake/README.md`](cmake/README.md) lists every switch, target and preset.

## Repository Layout

The C ABI, its C++ wrappers, the templates and engines behind them, and each binding keep a top-level folder of their own:

```bash
ustore/
├── c/                the C SDK: the C ABI in ustore/*.h and its plain C11 test
├── cpp/              the C++ wrappers of the C ABI in ustore/*.hpp
├── include/ustore/   the header-only templates the engines instantiate
│   ├── utilities/    statuses, keys, arenas, devices & NVMe transports
│   ├── blobs/        binary values
│   ├── strings/      the string-to-UUID trampoline
│   ├── docs/         JSON documents
│   ├── graph/        half-edge adjacency & vertex values
│   └── pages/        markup documents as trees of keyed elements
├── src/              the router, documents and graphs, over any engine
│   ├── ram/          the in-memory engine
│   └── nvme/         the on-disk engine
├── src_oracles/
│   ├── rocksdb/      the RocksDB baseline
│   └── leveldb/      the LevelDB baseline
├── python/           the CPython extension and the package around it
├── rust/             the crate over the C ABI
├── golang/           the cgo package over the C ABI
├── mojo/             the Mojo package, opening the shared library at runtime
├── cmake/            the build switches, targets and presets
├── tools/            the command line interface, dataset import and export
├── test/             suites, one file per topic
├── bench/            benchmarks, one file per topic
├── verification/     models of the concurrency and durability protocols
└── examples/         one script per modality
```

Conventions, hooks and the commit format are described in [`CONTRIBUTING.md`](https://github.com/unum-cloud/UStore/blob/main/CONTRIBUTING.md).

## Citation

If UStore helps your work, please cite it:

```bibtex
@software{Vardanian_UStore,
  author = {Vardanian, Ash},
  title = {{UStore: GPU-Accelerated Multi-Modal Transactional Database Engine Built around Kernel Bypass}},
  doi = {10.5281/zenodo.7537042},
  url = {https://github.com/unum-cloud/UStore},
  license = {Apache-2.0}
}
```

## License

Licensed under the Apache License, Version 2.0.
See `LICENSE` for details.
