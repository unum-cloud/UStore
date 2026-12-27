/**
 *  @file verification/plan_lifetime.pml
 *  @author Ash Vardanian
 *  @date December 25, 2026
 *  @brief Spin model of a compaction plan's life: two deferred compactions naming one slot, the
 *      plan's free, another compaction of the database, and the database's close.
 *
 *  Every compaction counts on the database and takes its compaction claim before its pool's thread
 *  reads anything, or is refused as contended. Under the claim it compares its slot with the
 *  database's live plan: it opens a plan where both are null, counting it as a child, continues the
 *  one both name, and is refused otherwise. An opened plan fills the slot and the live plan once it
 *  ran. The owner submits its second compaction while the first may still run, then frees what its
 *  slot names: once the call that may open it is final, or at once for a plan it continued. The
 *  free takes the claim once no compaction holds it, deletes the engine's plan, forgets the live
 *  one, gives the claim back and leaves the database, releasing a closed one. A neighbour tries one
 *  compaction naming no plan in between, then closes the database. The counts are those of
 *  ForkUnion's @c lifetime_t, scaled down: three bits of calls, one child.
 *
 *  - At most one compaction runs at a time, a plan opens once, and it is freed exactly once.
 *  - The database is released exactly once, and only after its plan was freed.
 *  - No call touches a freed plan or a released database, and the free sees every write the calls
 *    made before it.
 *  - Another compaction runs only with no plan live, and sees what the freed one compacted.
 *
 *  @budget 4096
 *  @verify pass sc,rc11
 *  @verify fail sc free_waits=false: a free that waits for no compaction deletes the plan that a
 *      deferred one is still running
 *  @verify fail sc owner_waits=false: an owner reading its slot before the call opening the plan is
 *      final leaks the plan
 *  @verify fail sc claims_before_reading=false: a second call reading the slot before it takes the
 *      claim opens another plan once the first call filled that slot
 *  @verify fail sc plan_is_child=false: a database that does not count its plan is released while
 *      the plan still compacts it
 *  @verify fail sc frees_before_release=false: a claim given back before the engine's plan is gone
 *      lets another compaction run beside it
 *  @verify fail rc11 release_order=order_relaxed: a claim given back without a release hides what
 *      one compaction wrote from the next
 *  @verify fail rc11 final_order=order_relaxed: an outcome published without a release lets the
 *      owner read its slot from before the plan opened
 */
#define thread_count 4
#define location_count 7
#define history_depth 12
#include <weak_memory.pml>
#include <monitor_wait.pml>

/** The words: the database's lifetime, its compaction claim, its live plan, the owner's slot, the
 *  outcomes of its two calls, and what every compaction writes, through the plan it runs on. */
#define database_word 0
#define compaction 1
#define live_plan 2
#define slot 3
#define outcome 4
#define compacted 6

/** A lifetime's fields, scaled down from bits 31, 30, 16 and 0. */
#define closed 32
#define released 16
#define child_unit 8
#define calls_mask 7
#define calls_of(w) ((w) & calls_mask)
#define has_child(w) (((w) & child_unit) != 0)
#define closed_of(w) (((w) & closed) != 0)
#define released_of(w) (((w) & released) != 0)

/** The threads: the first threads of the two pools serving the owner's calls, numbered as those
 *  calls are, the plan's owner and the neighbour. */
#define first_call 0
#define second_call 1
#define owner_thread 2
#define neighbour_thread 3

/** What became of one of the owner's calls: undecided, dispatched to its pool, or refused. */
#define undecided 0
#define dispatched 1
#define refused 2

/** The knobs: the library's choices, each overridden by a <tt>@verify</tt> line. */
#ifndef free_waits
#define free_waits true
#endif
#ifndef owner_waits
#define owner_waits true
#endif
#ifndef claims_before_reading
#define claims_before_reading true
#endif
#ifndef plan_is_child
#define plan_is_child true
#endif
#ifndef frees_before_release
#define frees_before_release true
#endif
#ifndef release_order
#define release_order order_release
#endif
#ifndef final_order
#define final_order order_release
#endif

byte submissions[2];    // what became of each of the owner's calls
int early;              // the slot as the second call read it before its claim
bool plan_is_live;      // the plan was live before the first call
bool plan_opened;       // the plan exists
bool plan_freed;        // the engine's plan was deleted
bool compacting;        // a compaction is running
bool database_released; // the database gave up what it holds
byte writes;            // compactions that wrote what they compacted
byte roles_finished;    // roles returned, so the last one checks that nothing leaked

/** Waits until at most @p allowed calls are inside the database's lifetime. */
inline wait_for_calls(t, allowed, seen) {
    do
    :: load(t, database_word, order_acquire, seen);
       if
       :: calls_of(seen) <= (allowed) -> break
       :: else -> wait_on(t, database_word, seen, false)
       fi
    od
}

/** A call or a claimer goes out of the database's lifetime. */
inline leave(t, seen) {
    atomic { read_modify_write(t, database_word, order_release, seen, seen - 1); wake(database_word) }
}

/** Gives the compaction claim back to the next compaction or free. */
inline release_claim(t) {
    atomic { store(t, compaction, release_order, 0); wake(compaction) }
}

/** Takes the release of a closed database no child holds, waits to be the only one inside, releases
 *  what the database holds and leaves; finding the release taken, waits for it to end. */
inline claim_release(t, seen, wrote) {
    read_modify_write_if(t, database_word, order_relaxed, !released_of(seen) && !has_child(seen), seen,
                         seen + released + 1);
    if
    :: released_of(seen) -> wait_for_calls(t, 0, seen)
    :: !released_of(seen) && has_child(seen) -> skip
    :: else ->
        wait_for_calls(t, 1, seen);
        atomic {
            load(t, compacted, order_relaxed, wrote);
            assert(!database_released && wrote == writes);
            database_released = true;
            wrote = 0
        };
        leave(t, seen)
    fi
}

/** Deletes the engine's plan, which names the database it compacts. */
inline delete_plan(t, wrote) {
    atomic {
        load(t, compacted, order_relaxed, wrote);
        assert(!plan_freed && !compacting && !database_released && wrote == writes);
        plan_freed = true;
        wrote = 0
    }
}

/** Frees the plan as @c ustore_database_compact_plan_free does: takes the claim once no compaction
 *  holds it, deletes the engine's plan, forgets the live one, gives the claim back, then leaves the
 *  database, and releases one closed meanwhile. */
inline free_plan(t, seen, wrote, taken) {
    do
    :: free_waits ->
        seen = 0;
        compare_exchange(t, compaction, order_acquire, seen, 1, taken);
        if
        :: taken -> break
        :: else -> wait_on(t, compaction, 1, false)
        fi
    :: !free_waits -> break
    od;
    if
    :: frees_before_release -> delete_plan(t, wrote); store(t, live_plan, order_relaxed, 0); release_claim(t)
    :: else -> store(t, live_plan, order_relaxed, 0); release_claim(t); delete_plan(t, wrote)
    fi;
    if
    :: plan_is_child ->
        atomic {
            read_modify_write(t, database_word, order_release, seen, seen - child_unit);
            wake(database_word)
        };
        if
        :: closed_of(seen) -> claim_release(t, seen, wrote)
        :: else
        fi
    :: else
    fi
}

/** Runs one compaction under the claim, on the engine's plan where @p on_plan. */
inline compact(t, wrote, on_plan) {
    atomic {
        assert(!compacting && !database_released && (!(on_plan) || !plan_freed));
        compacting = true;
        load(t, compacted, order_relaxed, wrote);
        assert(wrote == writes)
    };
    atomic { store(t, compacted, order_relaxed, wrote + 1); writes++; compacting = false; wrote = 0 }
}

/** The last role to return checks that an opened plan was freed and the database released. */
inline return_role() {
    atomic {
        roles_finished++;
        if
        :: roles_finished == thread_count ->
            assert(plan_freed == plan_opened && database_released && newest_value(compaction) == 0)
        :: else
        fi
    }
}

/** Serves the owner's call number @p t, which holds the claim: opens a plan where neither its slot
 *  nor the database names one and the database admits it, or continues the one both name, then
 *  gives the claim back, publishes its outcome and leaves the database. */
proctype pool(byte t) {
    int seen, live, wrote;
    bool opens;
    (submissions[t] != undecided);
    if
    :: submissions[t] == dispatched ->
        atomic {
            load(t, live_plan, order_relaxed, live);
            if
            :: claims_before_reading || t == first_call -> load(t, slot, order_relaxed, seen)
            :: else -> seen = early; live = early
            fi
        };
        if
        :: seen != live
        :: seen == live && live != 0 -> compact(t, wrote, true)
        :: else ->
            read_modify_write_if(t, database_word, order_relaxed, !closed_of(seen), seen,
                                 seen + (plan_is_child -> child_unit : 0));
            if
            :: closed_of(seen)
            :: else ->
                atomic { assert(!plan_opened || plan_freed); plan_opened = true };
                compact(t, wrote, true);
                atomic { store(t, slot, order_relaxed, 1); store(t, live_plan, order_relaxed, 1) }
            fi
        fi;
        release_claim(t);
        atomic { store(t, outcome + t, final_order, 1); wake(outcome + t); live = 0 };
        leave(t, seen)
    :: else
    fi;
    return_role()
}

/** Submits the owner's call number @p call as its thread, refused where the database is closed or
 *  another compaction holds the claim. */
inline submit(t, call, seen, taken) {
    read_modify_write(t, database_word, order_relaxed, seen, seen + 1);
    if
    :: closed_of(seen) -> taken = false
    :: else -> seen = 0; compare_exchange(t, compaction, order_acquire, seen, 1, taken)
    fi;
    if
    :: taken -> atomic { merge_view(t, call); submissions[call] = dispatched }
    :: else -> leave(t, seen); submissions[call] = refused
    fi
}

/** Submits both compactions, waits for those that may open the plan, then frees its slot's plan. */
proctype owner(byte t) {
    int seen, wrote;
    bool taken;
    byte call;
    submit(t, first_call, seen, taken);
    if
    :: !claims_before_reading -> load(t, slot, order_relaxed, early)
    :: else
    fi;
    submit(t, second_call, seen, taken);
    for (call : first_call .. second_call) {
        do
        :: plan_is_live || !owner_waits || submissions[call] == refused -> break
        :: else ->
            load(t, outcome + call, order_acquire, seen);
            if
            :: seen == 1 -> break
            :: else -> wait_on(t, outcome + call, seen, false)
            fi
        od
    };
    load(t, slot, order_relaxed, seen);
    if
    :: seen == 1 -> free_plan(t, seen, wrote, taken)
    :: else
    fi;
    return_role()
}

/** Tries one compaction naming no plan, then closes the database, releasing it or leaving that to
 *  the plan's free. */
proctype neighbour(byte t) {
    int seen, wrote;
    bool taken;
    read_modify_write(t, database_word, order_relaxed, seen, seen + 1);
    seen = 0;
    compare_exchange(t, compaction, order_acquire, seen, 1, taken);
    if
    :: taken ->
        load(t, live_plan, order_relaxed, seen);
        if
        :: seen == 0 -> assert(plan_opened == plan_freed); compact(t, wrote, false)
        :: else
        fi;
        release_claim(t)
    :: else
    fi;
    leave(t, seen);
    read_modify_write(t, database_word, order_relaxed, seen, seen | closed);
    wait_for_calls(t, 0, seen);
    claim_release(t, seen, wrote);
    return_role()
}

/** The plan is live, named by the owner's slot and counted by its database, or not opened yet. */
init {
    atomic {
        if
        :: true
        :: true ->
            plan_is_live = true;
            plan_opened = true;
            seed(slot, 1);
            seed(live_plan, 1);
            if
            :: plan_is_child -> seed(database_word, child_unit)
            :: else
            fi
        fi;
        run pool(first_call);
        run pool(second_call);
        run owner(owner_thread);
        run neighbour(neighbour_thread)
    }
}
