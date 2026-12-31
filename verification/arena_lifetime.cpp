/**
 *  @file verification/arena_lifetime.cpp
 *  @author Ash Vardanian
 *  @date November 26, 2026
 *  @brief GenMC client for an arena's lifetime: the claim, count of holds and generation of
 *      @c ustore_arena_handle_t in @c ram_buffers.hpp, and the claim of its executor, spelled step
 *      for step over @c std::atomic.
 *
 *  The header pulls in SmashTable and StringZilla, which the runner's include roots do not carry,
 *  so the client spells the words with the orders the engine writes: @c take_claims in @c lib.hpp
 *  takes the claim with a sequentially consistent compare-exchange and re-reads @c holds, and
 *  @c hold_outputs there counts, then reads the claim, refusing a held one and a sealed one alike.
 *  A call ends by giving back both claims, storing its final status, then leaving @c named_calls .
 *  Outputs and the memory the arena and the executor release are plain words, so an unordered
 *  access is a data race. The owner closes the executor once the binding dropped its result and
 *  released its outputs, while the arena lives: the close waits for its claim, releases its memory
 *  and seals the claim, which a later take fails on and leaves sealed. The arena is freed after
 *  that close, reading no executor memory, then the executor's shell. The close waits for its claim
 *  and then compare-exchanges, where @c take_idle_claim compare-exchanges first, since GenMC's
 *  spin-assume reads a failed loop as a wait that never ends.
 *
 *  Two more entries race @c ustore_arena_close , which takes the claim, refuses held outputs,
 *  waits out @c named_calls , releases the memory and only then seals the claim: against a hold
 *  and a second close, and against a deferred call. A close that succeeds returns once the memory
 *  is gone and the call's outcome is final, and nothing holds released memory.
 *
 *  A last entry races @c ustore_arena_init with the executor's close: the init takes no claim, so
 *  it reads only the settings the executor's creation wrote, which no close changes.
 *
 *  The binding's copy under a hold whose generation reads its stamp reads its own outputs. No
 *  call writes outputs a hold reads, and no free deletes memory a call or a free still reads.
 *
 *  @verify pass sc,tso,rc11,imm arena_lifetime
 *  @verify pass sc,tso arena_lifetime_take_order_acq_rel: on x86 the exchange is a locked
 *      instruction, which drains the store buffer before the load of the holds
 *  @verify fail rc11,imm arena_lifetime_take_order_acq_rel: the take and the load of the holds
 *      reorder, so the call writes outputs the binding holds
 *  @verify fail sc,tso,rc11,imm arena_lifetime_copy_bracket_false: the copy checks the generation
 *      with no hold, so the deferred call rewinds the outputs under it
 *  @verify fail sc,tso,rc11,imm arena_lifetime_take_by_exchange_true: a take that exchanges
 *      overwrites the closed executor's seal, so the claim reads held and the close is lost
 *  @verify pass sc,tso,rc11,imm arena_close_held
 *  @verify fail sc,tso,rc11,imm arena_close_held_admits_sealed_true: a hold that refuses a
 *      held claim alone lands on a sealed one, and reads the memory the close released
 *  @verify fail sc,tso,rc11,imm arena_close_held_seals_first_true: sealed before the release,
 *      the claim lets a second close return while the first still releases the memory
 *  @verify pass sc,tso,rc11,imm arena_close_called
 *  @verify fail sc,tso,rc11,imm arena_close_called_leaves_first_true: a call that leaves the arena
 *      before it stores its status lets a close return while the outcome still reads deferred
 *  @verify pass sc,tso,rc11,imm arena_init_closing
 *  @verify fail sc,tso,rc11,imm arena_init_closing_reads_memory_true: an init asking the executor's
 *      stream where to place the arena reads memory the close is releasing
 */
#include <cstdint> // `std::uint32_t`, `std::uint64_t`

#include <atomic> // `std::atomic`

#include <genmc.hpp>

/** The engine's choices; each mutant entry changes one. */
struct knobs_t {
    std::memory_order take_order = std::memory_order_seq_cst;
    bool copy_bracket = true;
    bool take_by_exchange = false;
    bool admits_sealed = false;
    bool seals_first = false;
    bool leaves_first = false;
    bool reads_memory = false;
};

constexpr knobs_t engine_k {};
constexpr knobs_t take_order_acq_rel_k {.take_order = std::memory_order_acq_rel};
constexpr knobs_t copy_bracket_false_k {.copy_bracket = false};
constexpr knobs_t take_by_exchange_k {.take_by_exchange = true};
constexpr knobs_t admits_sealed_k {.admits_sealed = true};
constexpr knobs_t seals_first_k {.seals_first = true};
constexpr knobs_t leaves_first_k {.leaves_first = true};
constexpr knobs_t reads_memory_k {.reads_memory = true};

/** The claim word's states: no call holds it, one does, or a close sealed it for good. */
constexpr std::uint32_t free_k = 0, held_k = 1, closed_k = 2;

/** The arena's words: @c claim, held while a call fills it or a close empties it, @c named_calls,
 *  @c holds and @c generation; then the executor's call claim and the deferred call's status. */
std::atomic<std::uint32_t> claim {0};
std::atomic<std::uint32_t> named_calls {0};
std::atomic<std::uint32_t> holds {0};
std::atomic<std::uint64_t> generation {0};
std::atomic<std::uint32_t> holding {0};
std::atomic<std::uint32_t> status {0};

/** The values of @c status : submitted, or final. */
constexpr std::uint32_t deferred_k = 0, final_k = 1;

/** What the outputs read once their memory was released. */
constexpr std::uint64_t released_k = ~std::uint64_t {0};

/** The arena's outputs, tagged with the generation that wrote them, and a word of the executor's
 *  memory; each is deleted by overwriting it. */
std::uint64_t outputs = 0;
std::uint32_t executor_memory = 0;

/** The executor's first device, scratch limit and memory domain, written at its creation alone. */
std::uint32_t executor_settings = 1;

/** Takes @p word as @c take does, a compare-exchange from free that leaves a held or sealed word
 *  untouched, or the exchange the mutant spells. */
template <knobs_t const& knobs_>
bool take(std::atomic<std::uint32_t>& word, std::memory_order order) noexcept {
    if constexpr (knobs_.take_by_exchange) return word.exchange(held_k, order) == free_k;
    std::uint32_t expected = free_k;
    return word.compare_exchange_strong(expected, held_k, order, std::memory_order_relaxed);
}

/** Takes the arena as @c take_claims does: the claim, then the count of holds. */
template <knobs_t const& knobs_>
bool take_arena() noexcept {
    if (!take<knobs_>(claim, knobs_.take_order)) return false;
    if (holds.load(std::memory_order_seq_cst) == 0) return true;
    claim.store(free_k, std::memory_order_release);
    return false;
}

/** Admits a call as @c dispatch does: the executor's claim, then the arena, letting the executor go
 *  when the arena refuses. */
template <knobs_t const& knobs_>
bool take_call() noexcept {
    if (!take<knobs_>(holding, std::memory_order_seq_cst)) return false;
    if (take_arena<knobs_>()) return true;
    holding.store(free_k, std::memory_order_release);
    return false;
}

/** Holds the outputs as @c hold_outputs does: the count raised, then the claim read. */
template <knobs_t const& knobs_>
bool hold_outputs_() noexcept {
    holds.fetch_add(1, std::memory_order_seq_cst);
    std::uint32_t const seen = claim.load(std::memory_order_seq_cst);
    if (seen == free_k || (knobs_.admits_sealed && seen == closed_k)) return true;
    holds.fetch_sub(1, std::memory_order_release);
    return false;
}

/** Ends a call as @c end_call does: the arena let go, the executor read and its claim given back,
 *  the call's status in @p outcome made final, and the call counted off last. */
template <knobs_t const& knobs_>
void end_call(std::atomic<std::uint32_t>& outcome) noexcept {
    claim.store(free_k, std::memory_order_release);
    verify(executor_memory == 0);
    holding.store(free_k, std::memory_order_release);
    if constexpr (knobs_.leaves_first) named_calls.fetch_sub(1, std::memory_order_release);
    outcome.store(final_k, std::memory_order_release);
    if constexpr (!knobs_.leaves_first) named_calls.fetch_sub(1, std::memory_order_release);
}

/** The owner's deferred call, served on a pool thread once the owner dispatched it. */
template <knobs_t const& knobs_>
void* serve(void*) noexcept {
    outputs = generation.load(std::memory_order_relaxed);
    end_call<knobs_>(status);
    return nullptr;
}

/** The binding: reads the generation, runs its call, and copies its stamped result. */
template <knobs_t const& knobs_>
void* bind(void*) noexcept {
    std::uint64_t const before = generation.load(std::memory_order_relaxed);
    if (!take_call<knobs_>()) return nullptr;
    named_calls.fetch_add(1, std::memory_order_relaxed);
    outputs = generation.fetch_add(1, std::memory_order_relaxed) + 1;
    std::atomic<std::uint32_t> outcome {deferred_k};
    end_call<knobs_>(outcome);
    std::uint64_t const stamp = before + 1;
    if constexpr (knobs_.copy_bracket) {
        if (!hold_outputs_<knobs_>()) return nullptr;
        if (generation.load(std::memory_order_relaxed) == stamp) verify(outputs == stamp);
        holds.fetch_sub(1, std::memory_order_release);
    }
    else if (generation.load(std::memory_order_relaxed) == stamp) verify(outputs == stamp);
    return nullptr;
}

/** Frees the arena, which cannot fail: the calls naming it waited out, then its memory given back
 *  through the process's drivers, reading nothing of its executor, which may be closed. */
void free_arena() noexcept {
    while (named_calls.load(std::memory_order_acquire) != 0) {}
    verify(holds.load(std::memory_order_relaxed) == 0);
    outputs = released_k;
}

/** Closes the executor while its arena lives: waits for the claim, releases its memory, then seals
 *  the claim. */
void close_executor() noexcept {
    for (;;) {
        while (holding.load(std::memory_order_acquire) != free_k) {}
        std::uint32_t expected = free_k;
        if (holding.compare_exchange_strong(expected, held_k, std::memory_order_seq_cst, std::memory_order_relaxed))
            break;
    }
    executor_memory = 1;
    holding.store(closed_k, std::memory_order_release);
}

/** The owner: makes the arena, submits its deferred call, and frees the arena once the binding
 *  dropped its result and released its outputs, while the call may still run, then the executor. */
template <knobs_t const& knobs_>
int arena_lifetime_() noexcept {
    thread_t const binding = spawn(bind<knobs_>);
    thread_t pool {};
    bool const served = take_call<knobs_>();
    if (served) {
        named_calls.fetch_add(1, std::memory_order_relaxed);
        generation.fetch_add(1, std::memory_order_relaxed);
        pool = spawn(serve<knobs_>);
    }
    join(binding);
    close_executor();
    // A later call finds the executor closed and leaves the seal for the calls after it
    verify(!take<knobs_>(holding, std::memory_order_seq_cst));
    verify(holding.load(std::memory_order_acquire) == closed_k);
    free_arena();
    if (served) join(pool);
    return 0;
}

/** Takes the claim as @c take_when_free does, answering false once a close sealed it. One rival at
 *  most holds it, so a second take after the wait is the last, where the engine's is a loop. */
template <knobs_t const& knobs_>
bool take_when_free() noexcept {
    if (take<knobs_>(claim, std::memory_order_seq_cst)) return true;
    while (claim.load(std::memory_order_acquire) == held_k) {}
    if (claim.load(std::memory_order_acquire) == closed_k) return false;
    verify(take<knobs_>(claim, std::memory_order_seq_cst));
    return true;
}

/** Closes the arena as @c ustore_arena_close does, answering whether no hold refused it; a sealed
 *  claim means an earlier close released the memory. */
template <knobs_t const& knobs_>
bool close_arena() noexcept {
    if (!take_when_free<knobs_>()) return true;
    if (holds.load(std::memory_order_seq_cst) != 0) return claim.store(free_k, std::memory_order_release), false;
    if constexpr (knobs_.seals_first) claim.store(closed_k, std::memory_order_release);
    while (named_calls.load(std::memory_order_acquire) != 0) {}
    outputs = released_k;
    if constexpr (!knobs_.seals_first) claim.store(closed_k, std::memory_order_release);
    return true;
}

/** One of two closes, whose caller finds the memory gone where it succeeded. */
template <knobs_t const& knobs_>
void* close(void*) noexcept {
    if (close_arena<knobs_>()) verify(outputs == released_k);
    return nullptr;
}

/** A consumer reading the outputs it holds, which no close released. */
template <knobs_t const& knobs_>
void* read_held(void*) noexcept {
    if (!hold_outputs_<knobs_>()) return nullptr;
    verify(outputs != released_k);
    holds.fetch_sub(1, std::memory_order_release);
    return nullptr;
}

/** Two closes racing one hold. */
template <knobs_t const& knobs_>
int arena_close_held_() noexcept {
    thread_t const reader = spawn(read_held<knobs_>);
    thread_t const closer = spawn(close<knobs_>);
    close<knobs_>(nullptr);
    join(closer);
    join(reader);
    return 0;
}

/** A close racing the end of the deferred call that names the arena. */
template <knobs_t const& knobs_>
int arena_close_called_() noexcept {
    verify(take_call<knobs_>());
    named_calls.fetch_add(1, std::memory_order_relaxed);
    thread_t const pool = spawn(serve<knobs_>);
    verify(close_arena<knobs_>());
    verify(status.load(std::memory_order_relaxed) == final_k);
    join(pool);
    return 0;
}

/** Closes the executor beside the init. */
void* close_beside(void*) noexcept { return close_executor(), nullptr; }

/** An arena's init racing its executor's close: refused once the claim is sealed, and otherwise
 *  placed by the settings. */
template <knobs_t const& knobs_>
int arena_init_closing_() noexcept {
    thread_t const closer = spawn(close_beside);
    if (holding.load(std::memory_order_acquire) != closed_k) {
        verify(executor_settings == 1);
        if constexpr (knobs_.reads_memory) verify(executor_memory == 0);
    }
    join(closer);
    return 0;
}

extern "C" int arena_lifetime() { return arena_lifetime_<engine_k>(); }
extern "C" int arena_lifetime_take_order_acq_rel() { return arena_lifetime_<take_order_acq_rel_k>(); }
extern "C" int arena_lifetime_copy_bracket_false() { return arena_lifetime_<copy_bracket_false_k>(); }
extern "C" int arena_lifetime_take_by_exchange_true() { return arena_lifetime_<take_by_exchange_k>(); }
extern "C" int arena_close_held() { return arena_close_held_<engine_k>(); }
extern "C" int arena_close_held_admits_sealed_true() { return arena_close_held_<admits_sealed_k>(); }
extern "C" int arena_close_held_seals_first_true() { return arena_close_held_<seals_first_k>(); }
extern "C" int arena_close_called() { return arena_close_called_<engine_k>(); }
extern "C" int arena_close_called_leaves_first_true() { return arena_close_called_<leaves_first_k>(); }
extern "C" int arena_init_closing() { return arena_init_closing_<engine_k>(); }
extern "C" int arena_init_closing_reads_memory_true() { return arena_init_closing_<reads_memory_k>(); }
