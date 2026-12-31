# Engines

`src/` holds the router every exported call of the C ABI goes through, the modality layers written once over any engine, and the in-memory, NVMe and GPU engines themselves.
Contributors read it to follow a call from `c/ustore/*.h` down to the templates of [`include/ustore/`](../include/ustore/README.md) that serve it.

## Files

- `lib.hpp`: the router every exported call goes through, with dispatch, claims and the CPU class picked per open.
- `engine.hpp`: the verb tables every engine fills, and the handles of databases, transactions, snapshots and executors.
- `types.cpp`, `db.cpp`, `blobs.cpp`, `strings.cpp`, `docs.cpp`, `graph.cpp`, `pages.cpp`, `arrow.cpp`: one source per public header.
- `docs_layer.hpp`, `graph_layer.hpp`, `pages_layer.hpp`: documents, graphs and pages as read-modify-writes over whole values.
- `ingest_layer.hpp`: the values an ingest lands per modality, for engines keeping each document and page as one value.
- `match.hpp`: the match a scan or a cursor compiles once from its patterns, filter and predicate.
- `ram_spawn.hpp`: the topology harvest behind every executor.
- `ram/`: the in-memory reference engine.
- `nvme/`: the NVMe engine, described in [its own guide](nvme/README.md).
- `vram/`: the GPU classes, their kernel bundles and the upload tower serving reads and scans on a device.
- `utilities/`: batched arguments, output columns, progress, reader counts and task slices every engine shares.
- `../src_oracles/rocksdb/`, `../src_oracles/leveldb/`: the third-party engines.
- `../src_stub/`: the brute-force stand-in Go's suite runs against.

The engines fill three roles: `ram` is the reference in memory, NVMe the hyper-converged engine on drives and GPUs, and RocksDB and LevelDB bring third-party stores behind the same calls.
Each reports the isolation its transactions actually deliver, and the conformance suite checks every advertised level against behavior.

| Engine  | Directory              | Builds   | Isolation                              |
| :------ | :--------------------- | :------- | :------------------------------------- |
| `ram`   | `src/ram/`             | always   | `strict_serializable` or `snapshot`    |
| NVMe    | `src/nvme/`            | optional | start snapshot, validated by stamps    |
| RocksDB | `src_oracles/rocksdb/` | optional | start snapshot, validated when staging |
| LevelDB | `src_oracles/leveldb/` | optional | snapshot reads, no transactions        |

## Call Path

A verb travels from its public source through the router to the verb table of the engine behind its handle.
The public sources only route, and each engine includes the layers it serves a modality through.
`docs_layer.hpp` and `graph_layer.hpp` keep documents and graphs as read-modify-writes over the codecs of `include/ustore/docs/` and `include/ustore/graph/`, through the unchecked whole-value verbs of the engine instantiating their `*_over_blobs` templates, and `pages_layer.hpp` keeps each page as its dense element tree the same way.
The document and page paths take an engine's reads and writes as an object, so `ram` runs them over its own stores.
Every verb serves only collections of its own modality: each engine's resolver refuses any other with `collection_holds_another_modality`, and its public blobs verbs wrap the unchecked ones in that check.

### Dispatch

`dispatch` in `lib.hpp` refuses an unknown enumerator and an arena whose outputs are in use.
It then takes the executor's `holding_call.claim` with one compare-exchange, refuses an executor the database or an open does not admit, as a close resets the device that check reads, and only then takes the arena, cursor, ingest and transaction claims, so a refused call never holds what another executor's call wants.
A second call from any thread finishes `ustore_status_contended_k`, so nothing waits in line and no thread drives the executor.
The router refuses a `NULL` arena as `ustore_status_uninitialized_k` and an arena in memory the call's executor cannot write, serves every call through the verb table of its executor's residency, `engine_t::host` or `engine_t::vram_nvidia`, and leaves every output `NULL` or zero until the engine writes it, and again after a failure or a cancellation.
Every handle holds an `access`, and the router refuses every change on a database `ustore_database_view_rocksdb` or `ustore_database_view_nvme` opened with `ustore_status_read_only_k`.
An engine's opens name their open as the template argument of `route_init`, which routes it as any other call, since no handle names the engine yet.
`ustore_database_init_ram` alone skips the router and is final on return, as an empty database leaves an executor nothing to run.

### Executors

`spawn_pool` in `include/ustore/utilities/ram_device.hpp` spawns the one kind of pool, ForkUnion's `fu::pool_t`, parked when idle and deleted with its owner, an empty one running every dispatch on the calling thread.
Every `ustore_executor_t` that `types.cpp` builds holds one, one scratch per pool thread plus one for the call holding it, and its `holding_call_t`.
Its `device` variant is the kind tag: nothing beyond the pool on RAM, the rings' options on NVMe, and on VRAM a `cuda_executor_t`, `hip_executor_t` or `metal_executor_t` holding one record per device, each with the one stream calls there submit to.
`ustore_executor_for_ram` spawns its pool caller-exclusive wherever ForkUnion spawns threads, through `harvest_topology` in `ram_spawn.hpp`: near one named domain, or over the whole machine for several, since ForkUnion has no spawn over a subset.
Zero threads take all but one in eight of the cores near that domain or machine, at least one, and a build without OS threads takes one, running every call inline.
Every pool sleeps from the end of its executor's creation until the first call, whose dispatch wakes it.
At creation each pool thread's scratch lands on its local memory domain when the options name it, and the call's scratch and every arena the executor makes live where the first thread's does.
The class, first device, scratch limit and memory domain are written once there, so `ustore_arena_init`, a cursor's init and a database's GPU compactions read them without the claim, refusing a closed executor and working on a busy one.
A VRAM executor is caller-inclusive with one thread, the submitting one: the upload tower's calls on NVIDIA and AMD devices are finished by the stream through `hand_to_stream`, while Metal's run inline, as its copies are host copies.

### Deferred Calls

A blocking call, and every call on a caller-inclusive pool, runs its sequential steps on the submitting thread through `call_view`, with the call's own scratch at the index past every pool thread's.
A deferred call on a caller-exclusive pool is copied into `holding_call.delegated_arguments`, a `std::variant` of every struct an executor serves, and dispatched with `fu_pool_unsafe_for_threads`, where the pool's first thread serves it in the submitting thread's place while the others return at once.
The pool may finish the call before the submitting thread returns, so the next call, a drain and a free each take the claim first and only then call `fu_pool_unsafe_join` with a zero token, waiting out at most the last instructions of the previous call.
Only the claim holder joins, parks or dispatches on the pool, and a refused `fu_pool_unsafe_for_threads` finishes the call `ustore_status_contended_k` instead of asserting.
Inside a call, every `for_threads`, `for_n` and `for_n_dynamic` forks the other threads, the serving thread running its slice in place, so a verb splits its batch the same way whoever serves it.
`end_call` finishes every call in one order: its claims, the executor claim, the message and the status with release ordering, then its counts on the handles it names, so a caller seeing the status final may submit again or free the executor at once, and a close of a named handle returns with the outcome final.
`holding_call.body_thread` names the thread serving the body, so a drain from a callback on that thread answers `contended` instead of waiting on itself.

### Scratch & Outputs

Each scratch holds what a call needs only while it runs, such as parsed documents or staged edges, rewound before use and kept at its high-water mark until the executor is freed.
`utilities/outputs.hpp` names one output column per verb, and whatever grows while a call runs grows in scratch, so each output is copied into the arena once at its final length, with no growth slack and no partial copies.
The router gathers the views an accessor writes into the call's scratch, in blocks of up to 64 indices on the serving thread, so an engine reads every ragged input as a tape, which `strings_arg_t` of `utilities/batches.hpp` reads in any of its three layouts.
A call without an executor works in a scratch of its own whose first page lies on the stack, so a small call allocates nothing and nothing keeps state behind the caller's back.

### Lifetimes

An arena, every transaction and every cursor hold a claim word, which the router takes before a call and releases once the engine returns, so a second call on any of them is refused as contended.
Every handle but an arena counts the calls naming it in a ForkUnion `fu::lifetime_t`, and an arena in its `named_calls` word, so each close and free waits the calls out and no binding keeps counts of its own.
`ustore_arena_close` holds the arena's claim while it frees the memory and seals it last, so a second close returns only once the memory is gone, and it hands the claim back as `contended` while a view holds the outputs.
A device call writes its arena from the executor's first stream alone, and waits for that stream or gives the arena up in `settle_arena` or `abandon_arena` before its outcome is final, so an arena freed after its executor's close has no device left to ask.
After a call that failed on its device, the executor's next holder waits for each stream and gives up the scratch of one that cannot drain, as `abandon_failed_scratch` says.
A database's transactions, snapshots, changes cursors, ingests and compaction plans count as its children on the same word, so a closed database releases its state when the last of them is freed.
The engine's `database_close` releases everything whatever fails and answers the first failure, which the close of the database, or of the transaction or snapshot it waited for, reports and every free drops.
A transaction, a snapshot and a cursor each hold their database open, and a cursor also holds the transaction or snapshot it reads through, so the last free releases the handle through its engine.
`ustore_executor_drain` takes the claim once it is free, parks an owned pool for `ustore_mood_parked_k` and releases it, `ustore_executor_close` takes it the same way, drains the streams, answering `device` for one that cannot and giving up its scratch, then releases the pool, the streams and the scratch and seals it last, and `ustore_executor_follow` tries it, answering `contended` while a call holds it.

### Compaction Plans

A compaction is a plan: each engine's `compact_plan_t` holds `tasks()`, `run(task, context)`, `advance()` and `status()`, and `compact_plan_open` reserves everything the plan keeps, its only allocation.
`run_plan` of `utilities/progress.hpp` fans each phase's tasks out over the executor's pool and ticks the phase's units at its barrier, where a cancel stops, so a live plan resumes at the phase it reached and reruns its idempotent tasks after a failure.
The router refuses a compaction before taking any claim, so `uninitialized`, `invalid_argument`, `read_only` and `unsupported` come ahead of `contended`, and the call holding a database's `compaction` claim reads `live_plan`, the one plan the database admits from its open to its free.
`progress_t` is the one reporter of a call's progress, running its callback on one thread at a time, so the counts it sees never decrease.

### Cursors

Cursors live in `lib.hpp`, `blobs.cpp` and `strings.cpp`, with no engine slot of their own.
A pull calls the engine's scan slot into the call's scratch, then its read slot into the caller's arena when values are asked for, and copies the keys or strings into the arena.
A blobs cursor resumes at `key_after` of its last key, and a strings cursor at its last string followed by a zero byte, the smallest string after it.
A page shorter than `wanted`, or one ending at the largest key, sets the cursor's `exhausted` flag, after which every pull writes zero without reading.

## RAM

`src/ram/` is the reference in-memory engine, and the one every other engine is checked against.
Every collection keeps a stamp-based SmashTable `partitioned_store` of the kind its modality picks: UUID keys onto values for blobs, onto JSON text for documents and onto element trees for pages, strings onto keys for strings, and the half-edges of a graph, so no stored key holds its collection.
`ram/docs.hpp` and `ram/pages.hpp` edit documents and pages in place, inside the caller's transaction or one of the call's own retried on conflicts.
The `_collections` system collection maps every collection's UUID onto its modality, name and store, and `_names` maps every name onto its UUID.
Every store is built into one commit order, and a `dynamic_transaction_group` joins whichever stores a transaction reaches, so it publishes under one stamp and a snapshot reads all of them at it.
A stage reports the group's `snapshot()` as its read stamp and a commit its `commit_stamp()`, never the `generation()` that only tags uncommitted versions.
Dropping a collection retires its store at the drop's stamp, freed once no reader holds an older one.

One library serves both isolation levels, picked by the `isolation` field of the open:

- `strict_serializable_k` validates every read and window, so `ustore_watch_none_k` has nothing to switch off.
- `snapshot_k` validates only the reads a transaction watches, trading write skew for cheaper commits.

`ustore_database_init_ram` starts a database in memory alone, while `ustore_database_open_ram` persists in its directory as one binary image, rewritten whole on a flushed commit and on `ustore_database_flush`, never on free.
A compaction vacuums each collection's store in a task of its own, the tasks running at once on the executor's threads, then frees the retired stores and rewrites the image in one more task.
A save writes the snapshot's collections as an image into the directory it names, removing `ram.image.tmp` when cancelled.

## NVMe

`src/nvme/` is the hyper-converged engine, and the one UStore's hardware paths serve.
`nvme/variants.hpp` serves every slot of `engine_t` the RAM engine serves, once per CPU class, `nvme/opens.hpp` opens a database with the newest class its ceiling fits, and `nvme/engine.cpp` exports that open, so a build that replaces the exported functions keeps it.
Every collection of the C ABI is one collection of the engine's database under its UUID, while strings, graphs, documents and pages live in the stores of their own modality folders, joined to the database's transactions.
Its layout, transactions, NVMe classes and compactions are described in [`nvme/README.md`](nvme/README.md).

## RocksDB

`src_oracles/rocksdb/` keeps each collection as a column family of a RocksDB `TransactionDB`, named after its UUID, and the `_names` and `_collections` system collections in families of their own, while the `default` family stores nothing.
Every write reaches RocksDB's log, which stays in memory until a flushed write or commit, a full buffer or a clean close writes it out, so a crash keeps a consistent prefix of the commits across every collection.
A transaction reads the snapshot its first read or write took, and records the keys it watches unless a call passes `ustore_watch_none_k`.
Nothing is locked until it stages, when RocksDB's pessimistic transaction locks and validates every watched read and buffered write and prepares them into the log, so conflicts surface at stage or commit as on `ram`.
A stage reports its snapshot's sequence number as the read stamp, a commit the sequence number it was written at, and a snapshot the one it pins.
Scans are not validated, and a prepared transaction a crash leaves behind is rolled back when the database opens.
This is one design for durability and two-phase commits rather than the settled one, and a log kept above the engine, as a data-lake coordinator would own, remains open.

An ingest of blobs, documents or pages writes SST files into the first data directory and moves them into the column family with one `IngestExternalFile`, while strings and graphs answer unsupported.
RocksDB validates a staged key only against the sequence numbers its memtables and files hold, so every ingest records the key range it landed, and a transaction that began before it and touched a key there fails at stage.
`ustore_database_view_rocksdb` opens a directory through `DB::OpenForReadOnly`, with the data directories the database was opened with, since RocksDB finds table files placed outside the directory only through them.
A family dropped while a snapshot is open stays retired until the last snapshot is freed, so a save copies exactly the snapshot's collections and names.
A compaction flushes every family, then compacts each one's whole key range, one task per family per phase, while RocksDB runs one exclusive manual compaction at a time.

## LevelDB

`src_oracles/leveldb/` wraps one LevelDB database with snapshots and collections, but without transactions: `ustore_transaction_init` answers `ustore_status_unsupported_k`.
LevelDB keeps one keyspace in bytewise order, so every stored key leads with the UUID of its collection, keeping each collection one contiguous run, and the system collections sit under reserved UUIDs:

```c
struct pairs       { uint8_t collection[16]; uint8_t key[16]; };    // blobs, documents, graphs and pages
struct strings     { uint8_t collection[16]; char string[]; };      // strings collections
struct collections { uint8_t collection[16]; uint8_t listed[16]; }; // all 0xFF, valued by the modality and the name
struct names       { uint8_t collection[16]; char name[]; };        // all 0xFF but a last 0xFE, valued by UUID
```

A create writes the collections entry and the name in one synced batch, and a drop removes both first, synced, then the collection's run, so a crash leaves an unlisted run rather than a listed empty collection.
Isolation stops at reading from a snapshot, whose read stamp reads zero, as LevelDB keeps sequence numbers private, and a description reports zero keys, as LevelDB keeps no count.
A compaction merges once per collection's run, the system collections last, and a save copies the snapshot into a new database a memtable-sized batch at a time, destroying it when cancelled.

## Compilation Units

Both `ustore_static` and `ustore_shared` build from one source list: the public sources, `ram/engine.cpp`, `vram/bundles.cpp`, and every enabled engine's open.
The RAM and NVMe engines compile one object per CPU class from `ram/variants_<class>.cpp` and `nvme/variants_<class>.cpp`, compiled position-independent once and linked into both libraries.
`vram/` compiles one unit per kept GPU class from `vram_kernels_nvidia.cu`, `vram_kernels_amd.hip` or the Metal sources, and `bundles.cpp` embeds their code objects as raw bytes, or as MSL source an Apple device compiles at its first spawn.
`nvme/compaction.cpp` binds each vendor's compactor to its executor, compiled once for every key slot layout the engine stores.
Which classes compile is a build switch, as [`cmake/README.md`](../cmake/README.md#cpu-classes) describes.

## Dependencies

Every engine reaches its siblings through the templates of `include/ustore/`, where only `ram_device.hpp` and the arenas of `ram_buffers.hpp` call ForkUnion's `fu_*` functions.

| Dependency        | Used by                  | Role                                                              |
| :---------------- | :----------------------- | :---------------------------------------------------------------- |
| SmashTable        | `ram` engine, NVMe       | Ordered and hash collections, transactions, snapshots, `expected` |
| StringZilla       | Every engine             | Strings                                                           |
| ForkUnion         | `ram_device.hpp`         | Threads, topology and domain-placed memory                        |
| yyjson            | Every engine             | JSON documents and configuration                                  |
| RocksDB           | RocksDB engine           | Persistent LSM trees with two-phase transactions                  |
| LevelDB           | LevelDB engine           | Persistent LSM tree with snapshots                                |
| fmt               | RocksDB, LevelDB, NVMe   | Formatting responses, logs and file names                         |
| CUDA toolkit      | NVMe, optional           | Compiling the GPU compaction kernels into the NVIDIA bundle       |
| GPUDirect Storage | NVMe, optional           | Reads sorted runs from NVMe drives into GPU memory                |
| liburing          | RocksDB engine, on Linux | Batched SST reads through io_uring, falling back to `pread`       |
| SPDK              | NVMe, optional           | User-space NVMe access                                            |
