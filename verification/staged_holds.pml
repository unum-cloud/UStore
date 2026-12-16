/**
 *  @file verification/staged_holds.pml
 *  @author Ash Vardanian
 *  @date December 16, 2026
 *  @brief Spin model of the hold a staged NVMe transaction keeps on one string, of the memory
 *      record it keeps beside it, and of an ingest landing the string.
 *
 *  Each transaction writes the string, watches it, does both, or leaves it alone, then commits at
 *  once or stages first, and a staged one commits or rolls back. A head write of the string, or of
 *  another sharing its records, lands outside every transaction. The ledger's leader word orders
 *  every check, hold, publication and release, so each turn under it is one atomic step here. A
 *  record is claimed before the leader word and goes to the run a commit publishes, until a flush
 *  under the maintenance claim frees it. An ingest holds that claim from its start until it lands,
 *  flushing before every finish, and a finish refused over a hold is tried again once the hold is
 *  gone, as by a caller driving both. A transaction that rolled back or was refused may stay open,
 *  and one that landed is freed.
 *
 *  - A staged transaction commits over the version its stage checked.
 *  - Nothing reads a hold's text once the tape it sits on is freed, nor a value a commit moved out.
 *  - Every claim of a record is answered, even beside transactions that stay open, and a staged
 *    commit waits for neither a record nor the maintenance claim.
 *  - Once everybody returned, nothing is held.
 *
 *  @budget 4096
 *  @verify pass sc
 *  @verify pass sc transactions=3
 *  @verify fail sc head_asks_holds=false: a head write lands over a held string, so the staged
 *      commit publishes over a version its stage never saw
 *  @verify fail sc text_copied=false: a hold naming the first watcher's own tape outlives that
 *      watcher, so the next look at the hold reads freed memory
 *  @verify fail sc release_asks_values=true: a release asking whether a watched string is also
 *      written through its value reads the buffer the publication moved out
 *  @verify fail sc counts_late_reads=true: a release counting a read taken after the stage gives
 *      back the hold of another watcher, which is still staged
 *  @verify stuck sc gives_records_back=false: a transaction left open after a refused stage or a
 *      rollback keeps its record, so the next claim waits for good
 *  @verify fail sc ingest_asks_holds=false: an ingest lands over a held string, so the staged
 *      commit publishes over a version its stage never saw
 *  @verify stuck sc commit_claims_again=true: a staged commit giving its record back and claiming
 *      one again finds it gone to another writer's run, which only the flush of the ingest waiting
 *      for this very commit would free
 */

#ifndef transactions
#define transactions 2
#endif

#ifndef head_asks_holds
#define head_asks_holds true
#endif

#ifndef text_copied
#define text_copied true
#endif

#ifndef release_asks_values
#define release_asks_values false
#endif

#ifndef counts_late_reads
#define counts_late_reads false
#endif

#ifndef gives_records_back
#define gives_records_back true
#endif

#ifndef ingest_asks_holds
#define ingest_asks_holds true
#endif

#ifndef commit_claims_again
#define commit_claims_again false
#endif

/** The text of a hold sits on the store's own tape rather than a transaction's. */
#define store_tape transactions

/** How many times the string was published. */
byte version = 0;

/** The hold: whether a staged transaction writes the string, how many watch it, and whose tape
 *  its text sits on. */
bool written = false;
byte watchers = 0;
byte tape = store_tape;

/** The tapes freed with their transactions. */
bool freed[transactions + 1];

/** Memory records nobody claimed, and those the published runs hold until a flush. */
byte records = 1;
byte runs = 0;

/** The maintenance claim, which a flush needs. */
bool maintained = false;

/** The transactions and writers that returned. */
byte finished = 0;

/** One look at the hold, which compares its text. */
inline look() { assert((!written && watchers == 0) || !freed[tape]) }

/** Every published run written out, under the maintenance claim, giving their records back. */
inline flush() { records = records + runs; runs = 0 }

/** A memory record claimed before the leader word, flushing the runs for one while nobody holds the
 *  maintenance claim, else waiting: @c claim_memory_record. */
inline claim_record() {
    atomic {
        if
        :: records != 0 -> records--
        :: records == 0 && runs != 0 && !maintained -> flush(); records--
        fi
    }
}

/** What a stage held given back, under the leader word: @c release_ of the strings share. */
inline release(t) {
    look();
    if
    :: writes -> assert(written); written = false
    :: else
    fi;
    if
    :: watches -> assert(!release_asks_values || !writes || !moved)
    :: else
    fi;
    if
    :: watches && !writes -> assert(watchers != 0); watchers--
    :: counts_late_reads && read_late && watchers != 0 -> watchers--
    :: else
    fi
}

/** One transaction over the string: its record claimed, then a commit, or a stage with a commit or
 *  a rollback behind it. */
proctype transaction(byte t) {
    byte opened_at;
    bool writes, watches, sealed, staged, landed, moved, read_late;
    atomic {
        opened_at = version;
        if
        :: writes = true
        :: watches = true
        :: writes = true; watches = true
        :: skip
        fi
    }
    if
    :: writes -> claim_record(); sealed = true
    :: else
    fi;

    // The checks, then the publication of a commit that never staged or the hold of a stage
    atomic {
        look();
        if
        :: (writes || watches) && (version != opened_at || written || (writes && watchers != 0)) -> skip
        :: else ->
            if
            :: version = version + writes; runs = runs + writes; sealed = false; landed = true
            :: staged = true;
               if
               :: (writes || watches) && !written && watchers == 0 ->
                   tape = (text_copied -> store_tape : t)
               :: else
               fi;
               if
               :: writes -> written = true
               :: watches && !writes -> watchers++
               :: else
               fi
            fi
        fi
    }

    if
    :: staged ->
        // A read after the stage watches the string and holds nothing
        if
        :: !writes && !watches -> read_late = true
        :: skip
        fi;
        if
        :: skip ->
            if
            :: commit_claims_again && writes -> atomic { records++; sealed = false }; claim_record()
            :: else
            fi;
            atomic {
                assert((!writes && !watches) || version == opened_at);
                version = version + writes;
                runs = runs + writes;
                sealed = false;
                moved = writes;
                release(t);
                landed = true
            }
        :: skip -> atomic { release(t) }
        fi
    :: else
    fi;

    // A landed transaction gives everything back, and any other one may stay open
    atomic {
        if
        :: sealed && gives_records_back -> records++; sealed = false
        :: else
        fi;
        if
        :: landed -> freed[t] = true
        :: !landed -> skip
        :: !landed && !sealed -> freed[t] = true
        fi;
        // Dead from here on, so runs differing in them alone meet again
        opened_at = 0; writes = false; watches = false; staged = false; moved = false;
        read_late = false; landed = false;
        finished++
    }
}

/** One write outside every transaction: @c prepare_head_ and @c publish_head_. */
proctype head_write() {
    claim_record();
    atomic {
        look();
        if
        :: skip -> runs++ // another string, which nobody holds
        :: head_asks_holds && (written || watchers != 0) -> records++
        :: !head_asks_holds || (!written && watchers == 0) -> version++; runs++
        fi;
        finished++
    }
}

/** One ingest: the maintenance claim taken, then finishes until one lands, each flushing and then
 *  asking the holds under the leader word: @c publish_ingest. */
proctype ingest() {
    atomic { !maintained -> maintained = true };
    do
    :: atomic { flush() };
       atomic {
           look();
           if
           :: ingest_asks_holds && (written || watchers != 0) -> skip
           :: else -> version++; maintained = false; finished++; break
           fi
       };
       (!written && watchers == 0)
    od
}

/** Once everybody returned, nothing is held. */
proctype auditor() {
    (finished == transactions + 2);
    assert(!written && watchers == 0)
}

init {
    byte index = 0;
    atomic {
        do
        :: index < transactions -> run transaction(index); index++
        :: else -> break
        od;
        run head_write();
        run ingest();
        run auditor()
    }
}
