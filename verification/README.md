# Verification

UStore's engines publish shared state through atomics rather than locks, and its storage layer publishes bytes through syscalls whose order is the only thing standing between a crash and a corrupt database.
Both are checked here rather than argued about in review: Spin checks a Promela model of a protocol, and GenMC checks the C++ against the real header.

## Running

`verification/check.sh` runs every model and client through ForkUnion's runner, from the `forkunion` submodule or from the checkout `FORKUNION_SOURCE` names.
It needs `spin` and a C compiler, and a GenMC on the path, or named by `GENMC`, also runs the clients.
[ForkUnion's verification README](https://github.com/ashvardanian/ForkUnion/blob/main/verification/README.md) documents the runner, the `@verify` grammar and the memory budgets.

- `durability.pml`: the two-flush manifest commit of both volumes, rename and owner block, with a crash injected at every step.
- `nvme_ring.pml`: an owner's credit against a bounded completion queue and the overflow list behind it.
- `nvme_ring_ownership.pml`: one issuing thread per ring, and the queue pairs that move between them.
- `epoch_domain.cpp`: the reader epochs a writer waits out before it frees a replaced view of a collection, under GenMC.
- `epoch_claim/`: the parking claim a database's maintenance, catalog and blob writes run under, in Spin and GenMC.
- `collection_drop.pml`: the dropping mark a collection drop claims on the readers' count, against opens that back out.
- `staged_holds.pml`: the keys a staged NVMe transaction holds against other transactions, head writes and ingests, and the memory record it keeps until its commit.
- `arena_lifetime.pml`: an arena's calls, generation and holds, its closes and free beside a call's final status, and its executor's close and free, one file for every engine.
- `plan_lifetime.pml`: a compaction plan's free beside two deferred compactions naming its slot, another compaction and the database's close.
- `arena_lifetime.cpp`: the same arena's words under GenMC, with the engine's orders, where an unordered output or freed word is a data race.

## What the Models Found

Each finding below is a rule the code now follows, because the model fails without it.

- An arena's free waits out the calls naming it, or a deferred call writes outputs the free deleted; with every hold released first and the executor freed after the arena, nothing touches either after its free: [`arena_lifetime.pml`](arena_lifetime.pml), [`arena_lifetime.cpp`](arena_lifetime.cpp).
- An executor closed while its arena lives waits for its claim, releases its memory and seals the claim, and the arena freed after that close reads none of the executor's memory: [`arena_lifetime.cpp`](arena_lifetime.cpp).
- A new arena takes no claim, so it reads only the settings its executor's creation wrote, or it reads a stream a close is destroying: [`arena_lifetime.cpp`](arena_lifetime.cpp).
- An executor's close waits for its streams and destroys them whatever arenas are open, and a second close waits for the first, or its caller destroys an adopted stream the first still drains: [`arena_lifetime.pml`](arena_lifetime.pml).
- Memory a failed device may still write is never freed: UStore gives it up as the call fails, while an engine deciding at the arena's free goes by what the close recorded: [`arena_lifetime.pml`](arena_lifetime.pml).
- A call advances its arena's generation once, as its body rewinds the arena, and a binding copies an output only while it holds the outputs, re-reading the generation meanwhile: [`arena_lifetime.pml`](arena_lifetime.pml).
- A call takes the arena and a hold raises the count each with a sequentially consistent read-modify-write before reading the other's word, or the call rewinds outputs a view holds: [`arena_lifetime.pml`](arena_lifetime.pml), [`arena_lifetime.cpp`](arena_lifetime.cpp).
- A call refused before its body rewinds the arena, at its claims, by the pool or by the body's own checks, leaves the generation, or the earlier outputs it never touched read as stale; one that fails after the rewind has advanced it, as those outputs are gone: [`arena_lifetime.pml`](arena_lifetime.pml).
- A call publishes its outcome before it leaves the handles it names, or a close returns while the outcome still reads deferred; one naming a list of handles in the caller's own arrays leaves them first, as the caller may free those arrays once the outcome is final: [`arena_lifetime.pml`](arena_lifetime.pml), [`arena_lifetime.cpp`](arena_lifetime.cpp).
- A close holds its arena until the memory is gone, or a second close returns while the first still releases it: [`arena_lifetime.pml`](arena_lifetime.pml), [`arena_lifetime.cpp`](arena_lifetime.cpp).
- A hold counts, then refuses a held claim and a closed arena alike, or it reads memory a close released: [`arena_lifetime.pml`](arena_lifetime.pml), [`arena_lifetime.cpp`](arena_lifetime.cpp).
- A compaction plan's free waits out the call running it, deletes the engine's plan before it gives the compaction claim back, and leaves the database last, or another compaction runs beside the plan and a closed database is released under it; the owner reads its slot only once the call that opened the plan is final: [`plan_lifetime.pml`](plan_lifetime.pml).
- A compaction takes the database's claim before it reads the plan's slot, or a second call naming that slot opens another plan once the first one filled it: [`plan_lifetime.pml`](plan_lifetime.pml).
- A head write and an ingest ask the staged holds under the leader word before they land, or a staged commit publishes over a version its stage never saw: [`staged_holds.pml`](staged_holds.pml).
- A held string is copied onto its store's own tape, or the first of two watchers to finish frees the text the other's hold still names: [`staged_holds.pml`](staged_holds.pml).
- A release asks whether a watched key is also written by its key alone, as the commit has already moved the values out, and gives back only what the stage held, never a later read: [`staged_holds.pml`](staged_holds.pml).
- A refused stage and a rollback give their memory records back while the transaction stays open, or the next writer waits for one for good: [`staged_holds.pml`](staged_holds.pml).
- A staged commit keeps the memory record its stage claimed, or claiming one again waits for a flush that only the ingest refused over its keys could run: [`staged_holds.pml`](staged_holds.pml).
- The reader epochs catch a freed view once either fence is dropped: [`epoch_domain.cpp`](epoch_domain.cpp).
- A crash after the manifest commit and before its flush names missing bytes, and a commit torn across two blocks points at a copy it does not measure: [`durability.pml`](durability.pml).

## What Is Not Covered

The models check protocols in isolation, so no guarantee here reads stronger than what each one abstracts.

- __Assumed atomic steps:__ `durability.pml` takes a rename and a one-block write as atomic and a crash as keeping exactly what was durable, and checks neither.
- __Assumed kernel promises:__ `nvme_ring.pml` trusts `IORING_SETUP_CQ_NODROP` to lose nothing in the overflow list.
- __Transactions:__ `staged_holds.pml` takes one string of one collection, so staging and committing across collections at both isolation levels rests on the conformance and stress suites.
- __Snapshots:__ snapshots created, exported and dropped while writers publish have no model yet.
- __The RAM commit path:__ the in-memory engine's commits are not yet checked under GenMC against its real header.
- __Compaction:__ LSM compaction against concurrent readers, with a crash at every step, has no model yet, and GPU kernels have none at all.
- __Third-party engines:__ RocksDB and LevelDB are trusted as their own projects test them.
