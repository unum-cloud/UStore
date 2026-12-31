"""Binary values over the C ABI: single and batch access, scans, samples, measurements and deferred calls.

File: test/blobs.py
Author: Ash Vardanian
Date: September 18, 2026
"""

import asyncio
import contextlib
import ctypes
import functools
import gc
import operator
import threading
import time
import weakref
from uuid import UUID

import numpy as np
import pytest
from base import BATCH_SIZES, NEEDS_DOCS, NEEDS_TRANSACTIONS, executor_for, key, keys, location, pyarrow_available

import ustore
from ustore.keys import scan_keys

# Empty, short, and longer than one page of the engine's memory.
VALUE_SHAPES = {
    "empty": b"",
    "short": b"x",
    "binary": bytes(range(256)),
    "paged": bytes(range(256)) * 4096,
}


def records(integers: list[int]) -> np.ndarray:
    """Integer keys as the 16-byte records a batch views without converting them."""
    return np.frombuffer(b"".join(uuid.bytes for uuid in keys(integers)), dtype="V16")


KEY_CONTAINERS = {
    "list": list,
    "tuple": tuple,
    "uuids": keys,
    "records": records,
    "rows": lambda integers: records(integers).view(np.uint8).reshape(-1, 16),
    "int64": lambda integers: np.array(integers, dtype=np.int64),
    "uint64": lambda integers: np.array(integers, dtype=np.uint64),
    "int32": lambda integers: np.array(integers, dtype=np.int32),
}


# region Single Access


@pytest.mark.parametrize("shape", VALUE_SHAPES)
def test_single_round_trip(view, blobs, shape: str):
    """A value reads back byte for byte, whatever its length."""
    value = VALUE_SHAPES[shape]
    view.set(3, value, collection=blobs)
    assert view.contains(3, collection=blobs)
    assert view.get(3, collection=blobs) == value
    view.remove(3, collection=blobs)
    assert not view.contains(3, collection=blobs)
    assert view.get(3, collection=blobs) is None


@pytest.mark.parametrize(("first", "second"), [(b"y", b"jjjjjjjj"), (b"jjjjjjjj", b"yy"), (b"", b"z"), (b"z", b"")])
def test_overwrite_changes_length(view, blobs, first: bytes, second: bytes):
    """An overwrite replaces the whole value, growing or shrinking it."""
    view.set(7, first, collection=blobs)
    view.set(7, second, collection=blobs)
    assert view.get(7, collection=blobs) == second


def test_set_refuses_none(view, blobs):
    """A None never removes, since `remove` does."""
    view.set(9, b"here", collection=blobs)
    with pytest.raises(TypeError):
        view.set(9, None, collection=blobs)
    assert view.get(9, collection=blobs) == b"here"


@pytest.mark.parametrize("boundary", [0, 2**63, 2**64 - 2])
def test_keys_span_the_lower_64_bits(view, blobs, boundary: int):
    """Every engine addresses the integer keys that fit 64 bits."""
    view.set(boundary, b"edge", collection=blobs)
    assert view.get(boundary, collection=blobs) == b"edge"


@pytest.mark.parametrize("boundary", [2**64, 2**128 - 2, UUID("0190b8f2-6c4e-7a31-9d4f-2b6c8e1a5f37")])
def test_keys_span_128_bits(view, blobs, boundary: int | UUID):
    """Every key but the one reserved for unknown keys addresses a value."""
    view.set(boundary, b"edge", collection=blobs)
    assert view.get(boundary, collection=blobs) == b"edge"


@pytest.mark.any_engine
@pytest.mark.parametrize("boundary", [2**128, -1])
def test_rejects_an_integer_outside_128_bits(view, blobs, boundary: int):
    """An integer key past 128 bits, or a negative one, raises OverflowError."""
    with pytest.raises(OverflowError):
        view.get(boundary, collection=blobs)


@pytest.mark.any_engine
@pytest.mark.parametrize(
    "spelling",
    [5, np.uint64(5), key(5), str(key(5)), key(5).bytes],
    ids=["integer", "numpy", "uuid", "text", "bytes"],
)
def test_every_spelling_of_a_key_addresses_one_value(view, blobs, arena, spelling):
    """An integer, a NumPy scalar, a UUID, its text and its bytes all address one key."""
    view.set(spelling, b"v", collection=blobs)
    assert view.get(5, collection=blobs) == b"v"
    assert view.scan(0, 2, arena, collection=blobs)[0] == (key(5),)


# endregion Single Access

# region Batches


@pytest.mark.any_engine
@pytest.mark.parametrize("count", BATCH_SIZES)
@pytest.mark.parametrize("container", KEY_CONTAINERS)
def test_batch_round_trip(view, blobs, arena, count: int, container: str):
    """A batch reads back in the order it was asked for, viewed as 16-byte keys or converted from integers."""
    keys = KEY_CONTAINERS[container](list(range(count)))
    values = [str(key).encode() * (key % 3 + 1) for key in range(count)]
    view.write(keys, values, collection=blobs)
    found = view.read(keys, arena, collection=blobs)
    assert len(found) == count
    assert [bytes(value) for value in found] == values
    assert found.lengths == tuple(len(value) for value in values)


@pytest.mark.parametrize("missing", [[0], [1], [0, 2], [0, 1, 2]])
def test_batch_reports_missing_keys(view, blobs, arena, missing: list[int]):
    """An absent key reads as None in its own position and nowhere else."""
    present = [key for key in range(3) if key not in missing]
    view.write(present, [b"v%d" % key for key in present], collection=blobs)
    found = view.read([0, 1, 2], arena, collection=blobs)
    assert [value is None for value in found] == [key in missing for key in range(3)]
    assert found.lengths == tuple(None if key in missing else 2 for key in range(3))


@pytest.mark.parametrize("count", BATCH_SIZES)
def test_batch_broadcasts_one_value(view, blobs, arena, count: int):
    """One value written to a batch of keys reads back under every key."""
    view.write(list(range(count)), b"same", collection=blobs)
    assert [bytes(value) for value in view.read(list(range(count)), arena, collection=blobs)] == [b"same"] * count


@pytest.mark.parametrize("count", BATCH_SIZES)
def test_batch_removes_every_key(view, blobs, arena, count: int):
    """A batch removal leaves every key of the batch absent."""
    keys = list(range(count))
    view.write(keys, b"value", collection=blobs)
    view.remove(keys, collection=blobs)
    assert all(value is None for value in view.read(keys, arena, collection=blobs))


@pytest.mark.any_engine
@pytest.mark.parametrize("values", [[None, b"kept"], [b"kept", None], None], ids=["first", "second", "whole"])
def test_none_in_a_batch_is_refused(view, blobs, arena, values):
    """A None inside a written batch is refused before anything is written, rather than read as a removal."""
    view.write([30, 31], [b"a", b"b"], collection=blobs)
    with pytest.raises(TypeError):
        view.write([30, 31], values, collection=blobs)
    assert [bytes(value) for value in view.read([30, 31], arena, collection=blobs)] == [b"a", b"b"]


@pytest.mark.parametrize("keys", [[40], [40, 41], np.array([40, 41], dtype=np.int64)], ids=["one", "two", "numpy"])
def test_batch_remove(view, blobs, keys):
    """A removal takes one key, several, or a NumPy array of them."""
    view.write([40, 41], [b"a", b"b"], collection=blobs)
    view.remove(keys, collection=blobs)
    assert not any(view.contains(int(key), collection=blobs) for key in keys)


def test_remove_takes_a_bare_key(view, blobs):
    """A removal takes a bare key as well as a batch."""
    view.set(40, b"a", collection=blobs)
    view.remove(40, collection=blobs)
    assert not view.contains(40, collection=blobs)


@pytest.mark.any_engine
@pytest.mark.parametrize("values", [[b"a", b"b"], [b"a", b"b", b"c", b"d"]], ids=["short", "long"])
def test_rejects_mismatched_batch_widths(view, blobs, values: list[bytes]):
    """A batch of values longer or shorter than its keys raises InvalidArgumentError."""
    with pytest.raises(ustore.InvalidArgumentError):
        view.write([1, 2, 3], values, collection=blobs)


# endregion Batches

# region Tapes and Arenas


@pytest.mark.any_engine
def test_values_are_viewed_not_copied(view, blobs, arena):
    """A read answers read-only memoryviews into the arena rather than copies."""
    view.set(1, b"owned", collection=blobs)
    found = view.read([1], arena, collection=blobs)[0]
    assert isinstance(found, memoryview)
    assert found.readonly
    assert bytes(found) == b"owned"


@pytest.mark.any_engine
def test_a_view_outlives_the_tape_that_exported_it(view, blobs, arena):
    """A value's memoryview stays readable after its tape is collected."""
    view.set(1, b"owned", collection=blobs)
    held = view.read([1], arena, collection=blobs)[0]
    gc.collect()
    assert bytes(held) == b"owned"


def test_one_arena_serves_every_verb_in_turn(view, blobs, arena):
    """Each verb rewinds the arena it is handed, so one arena serves reads, scans and samples one after another."""
    view.write([1, 2, 3], [b"a", b"bb", b"ccc"], collection=blobs)
    assert [bytes(value) for value in view.read([1, 2], arena, collection=blobs)] == [b"a", b"bb"]
    assert view.scan(0, 3, arena, collection=blobs)[0] == tuple(keys([1, 2, 3]))
    assert set(view.sample(2, arena, collection=blobs)[0]) <= set(keys([1, 2, 3]))
    assert isinstance(view.measure(0, 100, arena, collection=blobs), ustore.Measurement)
    assert view.read([3], arena, collection=blobs).lengths == (3,)


def test_an_exported_buffer_outlives_calls_on_other_arenas(view, blobs, arena):
    """A memoryview over an output stays valid until a call naming its own arena rewinds it."""
    view.write([1, 2], [b"first", b"second"], collection=blobs)
    held = view.read([1], arena, collection=blobs)[0]
    assert bytes(view.read([2], ustore.Arena(), collection=blobs)[0]) == b"second"
    assert bytes(held) == b"first"


@pytest.mark.any_engine
@pytest.mark.parametrize("refused", [b"bytes", 42], ids=["bytes", "integer"])
def test_a_verb_takes_an_arena(view, blobs, refused):
    """A batch verb given anything but an Arena or None raises TypeError."""
    with pytest.raises(TypeError):
        view.read([1], refused, collection=blobs)


@pytest.mark.any_engine
def test_a_verb_given_no_arena_makes_one_its_result_owns(view, blobs):
    """Without an arena, or given None, a batch verb answers into a fresh one, so results of two calls coexist."""
    view.write([1, 2], [b"first", b"second"], collection=blobs)
    first = view.read([1], collection=blobs)
    second = view.read([2], None, collection=blobs)
    assert [bytes(first[0]), bytes(second[0])] == [b"first", b"second"]
    assert runs_of(view.scan(1, 2, collection=blobs)) == [[1, 2]]


def runs_of(found) -> list[list[int]]:
    """Every task's run of keys, as lists of the integers they spell."""
    return [[key.int for key in found[task]] for task in range(len(found))]


@pytest.mark.any_engine
def test_reusing_an_arena_with_a_live_view_raises(view, blobs, arena):
    """A memoryview over an output holds its arena's outputs, so a call naming it raises until the view is released."""
    view.write([1, 2], [b"first", b"second"], collection=blobs)
    held = view.read([1], arena, collection=blobs)[0]
    with pytest.raises(BufferError) as refused:
        view.read([2], arena, collection=blobs)
    assert isinstance(refused.value, ustore.ContendedError)
    assert bytes(held) == b"first"
    held.release()
    assert bytes(view.read([2], arena, collection=blobs)[0]) == b"second"


@pytest.mark.any_engine
def test_a_result_of_a_reused_arena_goes_stale(view, blobs, arena):
    """Once a later call names its arena, an earlier result raises ValueError instead of reading rewound memory."""
    view.write([1, 2], [b"first", b"second"], collection=blobs)
    earlier = view.read([1], arena, collection=blobs)
    later = view.read([2], arena=arena, collection=blobs)
    with pytest.raises(ValueError):
        earlier[0]
    with pytest.raises(ValueError):
        memoryview(earlier)
    assert len(earlier) == 1
    assert bytes(later[0]) == b"second"


@pytest.mark.parametrize(
    "tape_type", [ustore.Values, ustore.Keys, ustore.Columns, ustore.Neighborhoods, ustore.Deferred]
)
def test_tape_types_are_named_but_not_constructible(tape_type: type):
    """The output types are exported for annotations, yet none constructs from Python."""
    with pytest.raises(TypeError):
        tape_type()


@pytest.mark.any_engine
def test_whole_tape_exports_a_buffer(view, blobs, arena):
    """A read's values export as one contiguous buffer, through the buffer protocol and DLPack."""
    view.write([1, 2], [b"ab", b"cd"], collection=blobs)
    assert bytes(memoryview(view.read([1, 2], arena, collection=blobs))) == b"abcd"
    found = view.read([1, 2], arena, collection=blobs)
    assert found.__dlpack_device__() == (1, 0)
    assert np.from_dlpack(found).tobytes() == b"abcd"


@pytest.mark.parametrize(
    "spelling",
    [
        *(
            pytest.param(spelling, marks=pytest.mark.skipif(not pyarrow_available, reason="PyArrow is not installed"))
            for spelling in ("binary", "large_binary", "string", "large_string")
        ),
        "u32",
        "u64",
    ],
)
def test_a_tape_writes_as_it_is(view, blobs, arena, spelling: str):
    """An Arrow array or a pair of NumPy buffers reaches the ABI as the u32 or u64 tape it already is."""
    values = [b"a", b"", b"ccc"]
    if spelling in ("u32", "u64"):
        offsets = np.cumsum([0, *map(len, values)], dtype=np.uint32 if spelling == "u32" else np.uint64)
        tape = (np.frombuffer(b"".join(values), dtype=np.uint8), offsets)
    else:
        import pyarrow

        texts = [value.decode() for value in values] if "string" in spelling else values
        tape = pyarrow.array(texts, type=getattr(pyarrow, spelling)())
    view.write([1, 2, 3], tape, collection=blobs)
    assert [bytes(value) for value in view.read([1, 2, 3], arena, collection=blobs)] == values


def test_values_write_back_as_the_tape_they_are(view, blobs, arena):
    """The values one read answers write back as they are, empty ones included."""
    view.write([1, 2], [b"first", b""], collection=blobs)
    view.write([3, 4], view.read([1, 2], arena, collection=blobs), collection=blobs)
    assert [bytes(value) for value in view.read([3, 4], arena, collection=blobs)] == [b"first", b""]


@pytest.mark.parametrize(
    "tape",
    [
        (b"ab", np.array([0, 2], dtype=np.uint32)),
        (b"ab", np.array([0, 2, 1], dtype=np.uint32)),
        (b"ab", np.array([0, 1, 3], dtype=np.uint64)),
    ],
    ids=["one-value", "falling", "past-the-data"],
)
def test_a_malformed_tape_is_refused(view, blobs, tape):
    """Offsets that miss a value, fall, or run past the data are refused."""
    with pytest.raises(ustore.InvalidArgumentError):
        view.write([1, 2], tape, collection=blobs)


@pytest.mark.skipif(not pyarrow_available, reason="PyArrow is not installed")
def test_an_arrow_null_is_refused(view, blobs):
    """A null has no bytes to write, and removing keys takes a verb of its own."""
    import pyarrow

    with pytest.raises(ustore.InvalidArgumentError):
        view.write([1, 2], pyarrow.array([b"a", None]), collection=blobs)


@pytest.mark.any_engine
def test_keys_export_as_16_byte_records(view, blobs, arena):
    """Scanned keys export as a two-dimensional buffer of 16-byte rows."""
    view.write([5, 6], b"v", collection=blobs)
    found = view.scan(0, 2, arena, collection=blobs)
    assert found[0] == (key(5), key(6))
    exported = memoryview(found)
    assert (exported.format, exported.shape) == ("B", (2, 16))
    assert exported.tobytes() == key(5).bytes + key(6).bytes


@pytest.mark.any_engine
@pytest.mark.parametrize("index", [1, -2, 5])
def test_rejects_an_index_past_the_batch(view, blobs, arena, index: int):
    """Indexing a read past either end of its batch raises IndexError."""
    view.set(1, b"a", collection=blobs)
    with pytest.raises(IndexError):
        view.read([1], arena, collection=blobs)[index]


# endregion Tapes and Arenas

# region Scans and Samples


@pytest.mark.parametrize(
    ("start", "count", "expected"),
    [(10, 6, [10, 20, 30, 40, 50, 60]), (20, 5, [20, 30, 40, 50, 60]), (30, 1, [30]), (40, 2, [40, 50]), (61, 5, [])],
)
def test_scan(view, blobs, arena, start: int, count: int, expected: list[int]):
    """A scan answers at most `count` keys from `start` on, in ascending order."""
    view.write([10, 20, 30, 40, 50, 60], b"v", collection=blobs)
    page = view.scan(start, count, arena, collection=blobs)
    assert list(page[0]) == keys(expected)
    assert page.counts == (len(expected),)


@pytest.mark.parametrize("page_size", [1, 2, 3, 7, 8])
def test_scan_paginates_from_the_last_key(view, blobs, arena, page_size: int):
    """Scans restarted past the last key walk every key once, whatever the page size."""
    view.write(list(range(1, 8)), b"v", collection=blobs)
    walked: list[UUID] = []
    start = 0
    while page := list(view.scan(start, page_size, arena, collection=blobs)[0]):
        walked.extend(page)
        start = page[-1].int + 1
    assert walked == keys(range(1, 8))


@pytest.mark.parametrize("count", [0, 1, 3, 9, 20])
def test_sample(view, blobs, arena, count: int):
    """A sample draws distinct stored keys, as many as asked or as the collection holds."""
    view.write(list(range(1, 10)), b"v", collection=blobs)
    drawn = list(view.sample(count, arena, collection=blobs)[0])
    assert len(drawn) == len(set(drawn)) == min(count, 9)
    assert set(drawn) <= set(keys(range(1, 10)))


def test_measure(view, blobs, arena):
    """A measurement bounds the cardinality and value bytes of a range, each lower bound below its upper."""
    view.write([1, 2, 3], [b"a", b"bb", b"ccc"], collection=blobs)
    bounds = view.measure(0, 100, arena, collection=blobs)
    assert isinstance(bounds, ustore.Measurement)
    assert bounds.max_cardinality >= bounds.min_cardinality
    assert bounds.max_value_bytes >= bounds.min_value_bytes


def test_scan_bounds_and_directions(view, blobs, arena):
    """A scan or a cursor stops before its end key, in either direction."""
    view.write([10, 20, 30, 40], b"v", collection=blobs)
    descending = ustore.ScanDirection.DESCENDING
    assert list(view.scan(10, 8, arena, collection=blobs, end=30)[0]) == keys([10, 20])
    assert list(view.scan(None, 8, arena, collection=blobs, direction=descending)[0]) == keys([40, 30, 20, 10])
    assert list(view.scan(30, 8, arena, collection=blobs, end=10, direction=descending)[0]) == keys([30, 20])
    with view.cursor(collection=blobs, end=20, direction=descending) as cursor:
        assert list(cursor.next(8, arena)) == keys([40, 30])


def test_ranges_remove_and_values_read_in_slices(view, blobs, arena):
    """A read slices each value by offset and limit, and a ranged removal stops before its end."""
    view.write([1, 2, 3], [b"alpha", b"beta", b"gamma"], collection=blobs)
    sliced = view.read([1, 3], arena, collection=blobs, offset=1, limit=2)
    assert [bytes(value) for value in sliced] == [b"lp", b"am"]
    view.remove(1, ends=3, collection=blobs)
    assert list(view.scan(0, 8, arena, collection=blobs)[0]) == keys([3])


def test_change_feeds_yield_writes_then_removals(engine, database, blobs, arena):
    """A change feed yields a write then its removal in stamp order, where LevelDB refuses one."""
    if engine == "leveldb":
        with pytest.raises(ustore.UnsupportedError):
            database.changes_cursor(collection=blobs)
        return
    with database.snapshot() as head:
        since = head.read_stamp
    with pytest.raises(TypeError):
        database.changes_cursor(since, arena=arena, collection=blobs)
    with database.changes_cursor(since, collection=blobs) as feed:
        database.set(1, b"a", collection=blobs)
        database.remove(1, collection=blobs)
        changes = feed.next(8, arena=arena, values=True)
        assert list(changes.keys) == keys([1, 1])
        assert changes.kinds == (ustore.ChangeKind.WRITE, ustore.ChangeKind.REMOVAL)
        assert changes.stamps[0] < changes.stamps[1]
        assert bytes(changes.values[0]) == b"a"
        assert not feed.next(8, arena).keys


def test_scan_patterns_predicates_and_scores(view, blobs, arena, unraisable):
    """Patterns narrow a scan by value, weighted substrings score BM25, and a predicate admits keys page by page."""
    view.write([1, 2, 3, 4], [b"Apple", b"banana", b"cherry", b"avocado"], collection=blobs)
    matched = view.scan(0, 8, arena, collection=blobs, patterns=["^a"], sensitivity=ustore.CaseSensitivity.UNCASED)
    assert list(matched[0]) == keys([1, 4])
    scored = view.scan(
        0, 8, arena, collection=blobs, patterns=[b"an"], pattern_kind=ustore.PatternKind.SUBSTRINGS, weights=[2.0]
    )
    assert list(scored[0]) == keys([2])
    assert scored.scores == pytest.approx((2.0 * 2.0 * 2.2 / (2.0 + 1.2),))
    each = view.scan(0, 8, arena, collection=blobs, predicate=lambda key: key.int % 2 == 1)
    assert list(each[0]) == keys([1, 3])
    asked: list[int] = []

    def even(keys_bytes, admissions):
        asked.append(len(admissions))
        for row in range(len(admissions)):
            admissions[row] = keys_bytes[row, 15] % 2 == 0

    admitted = view.scan(0, 2, arena, collection=blobs, predicate=ustore.Batch(even))
    assert list(admitted[0]) == keys([2, 4])
    assert asked == [2, 2]
    refused = view.scan(0, 8, arena, collection=blobs, predicate=lambda key: 1 / 0)
    assert list(refused[0]) == []
    assert unraisable
    assert {report.exc_type for report in unraisable} == {ZeroDivisionError}
    with pytest.raises(ustore.InvalidArgumentError):
        view.scan(0, 8, arena, collection=blobs, patterns=["("])


# endregion Scans and Samples

# region Cursors


@pytest.mark.parametrize("page_size", [1, 3, 10, 11])
def test_a_cursor_walks_a_collection_whole(view, blobs, arena, page_size: int):
    """Pages resume past their last key, hold the values when asked, and an empty one ends the walk."""
    stored = [bytes([index]) * index for index in range(10)]
    view.write(list(range(10)), stored, collection=blobs)
    walked, values = [], []
    with view.cursor(collection=blobs) as cursor:
        while page := cursor.next(page_size, arena, values=True):
            walked.extend(page)
            values.extend(bytes(value) for value in page.values)
        assert not cursor.next(page_size, arena)
    assert (walked, values) == (keys(range(10)), stored)


def test_a_cursor_resumes_past_its_last_key(database, blobs, arena):
    """A key written behind the walk never comes, one ahead of it does, and a short page ends the walk for good."""
    database.write([2, 4, 6], b"v", collection=blobs)
    with database.cursor(1, collection=blobs) as cursor:
        assert list(cursor.next(2, arena)) == keys([2, 4])
        database.write([3, 5], b"v", collection=blobs)
        assert list(cursor.next(3, arena)) == keys([5, 6])
        database.write([7], b"v", collection=blobs)
        assert not cursor.next(3, arena)


def test_a_page_exports_its_keys(database, blobs, arena):
    """A cursor page exports its keys as 16-byte rows, holding no values unless asked."""
    database.write([5, 6], b"v", collection=blobs)
    with database.cursor(collection=blobs) as cursor:
        page = cursor.next(2, arena=arena)
        assert page.values is None
        exported = memoryview(page)
        assert (exported.format, exported.shape) == ("B", (2, 16))
        assert exported.tobytes() == key(5).bytes + key(6).bytes
        exported.release()
        assert not cursor.next(2, arena)


def test_a_cursor_refuses_to_pull_once_its_database_closes(database, blobs):
    """A cursor opened before its database closes raises UninitializedError on the next pull."""
    database.write([1, 2], b"v", collection=blobs)
    cursor = database.cursor(collection=blobs)
    database.close()
    with pytest.raises(ustore.UninitializedError):
        cursor.next(4, ustore.Arena())
    cursor.close()


@NEEDS_TRANSACTIONS
def test_a_view_without_an_executor_opens_an_on(database, blobs):
    """A cursor opened through any view is an `On`, one without an executor pulling on the calling thread."""
    database.write([1], b"v", collection=blobs)
    with database.transaction() as transaction:
        cursor = transaction.unwatched().cursor(collection=blobs)
        assert isinstance(cursor, ustore.On)
        assert cursor.executor is None
        assert list(cursor.next(2, ustore.Arena())) == keys([1])


def test_a_cursor_pulls_on_the_executor_each_pull_names(database, blobs, engine: str):
    """A cursor keeps no executor: `on(executor)` blocks one pull there, as the `On` a blocking view opens does, a
    bare pull runs on the calling thread, no deferred view offers a cursor, only a view of a cursor pulls, and a
    closed executor or cursor refuses the next pull."""
    database.write([1, 2, 3], b"v", collection=blobs)
    with executor_for(engine, 2) as executor:
        opened = database.on(executor).cursor(collection=blobs)
        assert isinstance(opened, ustore.On)
        assert list(opened.next(3, ustore.Arena(executor, residency=ustore.Residency.RAM))) == keys([1, 2, 3])
        with pytest.raises(TypeError):
            _ = opened.database
        with pytest.raises(TypeError):
            database.on(executor).next(1)
        cursor = database.cursor(collection=blobs)
        assert list(cursor.on(executor).next(2, ustore.Arena(executor, residency=ustore.Residency.RAM))) == keys([1, 2])
        assert not hasattr(database.deferred(executor), "cursor")
        pulls = cursor.on(executor)
    with pytest.raises(ustore.UninitializedError):
        pulls.next(2, ustore.Arena())
    assert list(cursor.next(2, ustore.Arena())) == keys([3])
    cursor.close()
    cursor.close()
    with pytest.raises(ustore.UninitializedError):
        cursor.next(2, ustore.Arena())


# endregion Cursors

# region Executors and Deferred Calls


def outcomes_of(calls: list[ustore.Deferred]) -> list[ustore.Status]:
    """The status every call finished with, waiting for each in turn."""
    outcomes = []
    for call in calls:
        try:
            call.wait()
        except ustore.Error as failure:
            outcomes.append(failure.status)
        else:
            outcomes.append(call.status)
    return outcomes


def test_a_deferred_read_answers_once_waited(database, blobs, engine: str):
    """A deferred read answers a Deferred that turns successful with the values once waited."""
    database.write([1, 2], [b"a", b"bb"], collection=blobs)
    with executor_for(engine, 2) as executor:
        reading = database.deferred(executor).read(
            [1, 2, 3], ustore.Arena(executor, residency=ustore.Residency.RAM), collection=blobs
        )
        assert isinstance(reading, ustore.Deferred)
        assert reading.status in (ustore.Status.DEFERRED, ustore.Status.SUCCESS)
        assert [None if value is None else bytes(value) for value in reading.wait()] == [b"a", b"bb", None]
        assert reading.status is ustore.Status.SUCCESS
        del reading


def test_a_deferred_call_holds_its_arena(database, blobs, engine: str):
    """A deferred call holds its arena until it is waited on, then its result views the arena as a blocking one does."""
    database.write([1, 2], [b"a", b"bb"], collection=blobs)
    with executor_for(engine, 1) as executor:
        arena = ustore.Arena(executor, residency=ustore.Residency.RAM)
        reading = database.deferred(executor).read([1, 2], arena, collection=blobs)
        values = reading.wait()
        assert [bytes(value) for value in values] == [b"a", b"bb"]
        assert database.on(executor).read([2], arena, collection=blobs).lengths == (2,)
        del arena, reading, values


def test_closing_an_executor_stops_its_verbs_and_keeps_results(database, blobs, engine: str):
    """Closing an executor, or leaving its block on an exception, stops its verbs, and results over it stay readable."""
    database.write([1], [b"a"], collection=blobs)
    executor = executor_for(engine, 1)
    values = database.on(executor).read([1], collection=blobs)
    executor.close()
    assert executor.__exit__(KeyError, KeyError(1), None) is None
    assert bytes(values[0]) == b"a"
    with pytest.raises(ustore.UninitializedError):
        database.on(executor).read([1], collection=blobs)
    refused = database.deferred(executor).read([1], ustore.Arena(), collection=blobs)
    with pytest.raises(ustore.UninitializedError):
        refused.wait()
    with pytest.raises(ustore.UninitializedError):
        executor.drain()
    assert executor.residency is ustore.Residency.RAM


def test_a_callback_cannot_close_the_executor_running_it(database, blobs, engine: str):
    """A callback closing the executor that runs its call raises there, and the executor serves the next call."""
    database.write([1], [b"a"], collection=blobs)
    refusals: list[bool] = []

    def report(finished: int, total: int) -> None:
        with pytest.raises(ustore.ContendedError):
            executor.close()
        refusals.append(True)

    # Its one thread serves the deferred call, so each callback runs on the thread the close knows
    with executor_for(engine, 1) as executor:
        database.deferred(executor).scan(None, 2, collection=blobs, progress=report).wait()
        assert refusals
        assert database.on(executor).get(1, collection=blobs) == b"a"


def test_a_deferred_call_naming_the_arena_makes_earlier_results_stale(database, blobs, engine: str):
    """A deferred call takes its arena as it is submitted, so an earlier result over the arena reads as stale at once."""
    database.write([1, 2], [b"a", b"bb"], collection=blobs)
    with executor_for(engine, 1) as executor:
        arena = ustore.Arena(executor, residency=ustore.Residency.RAM)
        earlier = database.on(executor).read([1], arena, collection=blobs)
        pending = database.deferred(executor).read([2], arena, collection=blobs)
        with pytest.raises(ValueError):
            earlier[0]
        assert bytes(pending.wait()[0]) == b"bb"


def test_a_deferred_result_answered_after_a_rewind_is_stale(database, blobs, engine: str):
    """A deferred call answered only after a later call rewound its arena raises ValueError, never reading the rewind."""
    database.write([1, 2], [b"a", b"bb"], collection=blobs)
    with executor_for(engine, 1) as executor:
        later, arena = database.deferred(executor), ustore.Arena(executor, residency=ustore.Residency.RAM)
        first = later.read([1], arena, collection=blobs)
        while first.status is ustore.Status.DEFERRED:
            pass
        second = later.read([2], arena, collection=blobs)
        values = second.wait()
        assert bytes(values[0]) == b"bb"
        # Answered by the poll already or by the wait now, it never reads the rewound arena
        with pytest.raises(ValueError):
            first.wait()[0]
        del later, arena, first, second, values


def test_shorthand_on_a_deferred_view_owns_its_arena(database, blobs, arena, engine: str):
    """`get`, `contains` and a mapping view answer a Deferred of the copy they make, through an arena of their own,
    each on an executor of its own, since an executor runs one call at a time."""
    database.write([1, 2], [b"a", b"bb"], collection=blobs)
    with contextlib.ExitStack() as executors:
        later = [database.deferred(executors.enter_context(executor_for(engine, 1))) for _ in range(4)]
        getting, holding, subscripting = (
            later[0].get(1, collection=blobs),
            later[1].contains(2, collection=blobs),
            later[2]["blobs"].blobs[[1, 3]],
        )
        held = database.read([2], arena, collection=blobs)[0]
        missing = later[3]["blobs"].blobs[3]
        assert (getting.wait(), holding.wait(), subscripting.wait()) == (b"a", True, [b"a", None])
        assert later[0]["blobs"].blobs[2].wait() == b"bb"
        with pytest.raises(KeyError):
            missing.wait()
        assert bytes(held) == b"bb"


def test_await_under_asyncio(database, blobs, arena, engine: str):
    """Gathered calls run at once, so each takes an executor of its own."""
    with contextlib.ExitStack() as executors:
        later = [database.deferred(executors.enter_context(executor_for(engine, 1))) for _ in range(4)]

        async def main() -> tuple[list[bytes], list[bytes | None]]:
            await later[0].write([1, 2], [b"a", b"bb"], collection=blobs)
            values = await later[0].read([1, 2], arena, collection=blobs)
            found = await asyncio.gather(*(later[key].get(key, collection=blobs) for key in range(4)))
            return [bytes(value) for value in values], found

        assert asyncio.run(main()) == ([b"a", b"bb"], [None, b"a", b"bb", None])


def test_await_raises_what_wait_raises(database, blobs, engine: str):
    """Awaiting answers through `wait()` once the call is final, so a refusal reaches the task as it would the
    thread."""
    with executor_for(engine, 1) as executor:
        missing = database.deferred(executor)["blobs"].blobs[404]

        async def main() -> bytes:
            return await missing

        with pytest.raises(KeyError):
            asyncio.run(main())
        assert missing.status is ustore.Status.SUCCESS


def test_await_yields_the_loop_between_polls(database, blobs, engine: str):
    """Awaiting a call in flight yields the running loop between polls, so a task it waits on runs meanwhile."""
    database.write([1, 2], b"v", collection=blobs)
    ticked = threading.Event()
    with executor_for(engine, 2) as executor:

        async def main() -> None:
            async def tick() -> None:
                ticked.set()

            ticker = asyncio.create_task(tick())
            scanning = database.deferred(executor).scan(
                None, 2, collection=blobs, progress=lambda finished, total: ticked.wait(10)
            )
            await scanning
            await ticker

        asyncio.run(main())


def test_a_cancelled_await_logs_nothing(database, blobs, engine: str):
    """Cancelling an `await` leaves its turn of the loop resolved, which the loop must not hear about."""
    database.write([1, 2], b"v", collection=blobs)
    released = threading.Event()
    reports: list[dict[str, object]] = []
    with executor_for(engine, 2) as executor:

        async def main() -> None:
            asyncio.get_running_loop().set_exception_handler(lambda loop, report: reports.append(report))
            scanning = database.deferred(executor).scan(
                None, 2, collection=blobs, progress=lambda finished, total: released.wait(10)
            )
            for turns in (1, 2):  # one of them cancels before the poll's turn resolves
                awaiting = asyncio.ensure_future(scanning)
                for _ in range(turns):
                    await asyncio.sleep(0)
                awaiting.cancel()
                with pytest.raises(asyncio.CancelledError):
                    await awaiting
                await asyncio.sleep(0)
            released.set()
            scanning.wait()

        asyncio.run(main())
    assert not reports


def test_an_arena_waits_for_its_executor_without_the_interpreter(database, blobs, engine: str):
    """Making an arena waits for the call holding its executor, whose callable still needs the interpreter."""
    database.write([1, 2], b"v", collection=blobs)
    entered = threading.Event()

    def pause(finished: int, total: int) -> None:
        entered.set()
        time.sleep(0.05)

    with executor_for(engine, 2) as executor:
        scanning = database.deferred(executor).scan(None, 2, collection=blobs, progress=pause)
        assert entered.wait(10)
        assert ustore.Arena(executor, residency=ustore.Residency.RAM).residency is ustore.Residency.RAM
        scanning.wait()


def test_closing_an_arena_under_a_view_is_refused(database, blobs):
    """Closing raises while a view of a result is alive, leaving the arena serving calls, and works once it is gone."""
    database.write([1], b"held", collection=blobs)
    with ustore.Arena() as arena:
        found = database.read([1], arena, collection=blobs)
        held = found[0]
        with pytest.raises(BufferError) as refused:
            arena.close()
        assert refused.value.status is ustore.Status.CONTENDED
        assert bytes(held) == b"held"
        held.release()
        found = database.read([1], arena, collection=blobs)
        assert bytes(found[0]) == b"held"
    with pytest.raises(ustore.UninitializedError):
        database.read([1], arena, collection=blobs)
    with pytest.raises(ustore.UninitializedError):
        found.__dlpack_device__()


def test_a_refused_close_keeps_what_its_block_raised(database, blobs):
    """A `with` block raising under a live view leaves its error as the context of the close's refusal."""
    database.write([1], b"held", collection=blobs)
    arena = ustore.Arena()
    held = database.read([1], arena, collection=blobs)[0]
    with pytest.raises(ustore.ContendedError) as refused, arena:
        raise KeyError(1)
    assert isinstance(refused.value.__context__, KeyError)
    held.release()
    arena.close()


def test_a_deferred_call_finishes_by_polling(database, blobs, engine: str):
    """The executor's own thread serves a deferred call, so polling its status alone sees it final."""
    with executor_for(engine, 2) as executor:
        writing = database.deferred(executor).write([1], [b"a"], collection=blobs)
        while writing.status is ustore.Status.DEFERRED:
            pass
        on = database.on(executor)
        assert on.get(1, collection=blobs) == b"a"
        assert on["blobs"].blobs[1] == b"a"
        assert writing.wait() is None


def test_a_held_executor_refuses_the_next_call(database, blobs, engine: str):
    """An executor serves one call at a time, so submissions finding it held raise once waited for."""
    with executor_for(engine, 1) as executor:
        later = database.deferred(executor)
        calls = [later.write(list(range(256)), b"v" * 1024, collection=blobs) for _ in range(64)]
        outcomes = outcomes_of(calls)
    assert ustore.Status.CONTENDED in outcomes
    assert set(outcomes) <= {ustore.Status.SUCCESS, ustore.Status.CONTENDED}


def test_a_drain_frees_the_executor_in_either_mood(database, blobs, engine: str):
    """A drain only waits until no call holds the executor, so the next call on it runs, whichever mood it left."""
    with executor_for(engine, 2) as executor:
        for mood in (ustore.Mood.SPINNING, ustore.Mood.PARKED):
            writing = database.deferred(executor).write(list(range(256)), b"v" * 1024, collection=blobs)
            executor.drain(mood)
            assert database.on(executor).get(255, collection=blobs) == b"v" * 1024
            assert writing.wait() is None


def test_close_spares_deferred_calls(open_database, engine: str):
    """Closing a database turns later calls away at once, while a deferred call holding it still finishes, even one
    whose callable needs the interpreter while the close waits for it."""
    database = open_database()
    blobs = database.collection_create("blobs", modality=ustore.Modality.BLOBS)
    database.write([1, 2], b"v", collection=blobs)
    reporting = threading.Event()

    def report(finished: int, total: int) -> None:
        reporting.set()
        time.sleep(0.05)

    with executor_for(engine, 1) as executor:
        scanning = database.deferred(executor).scan_batch(
            [1, 2], 1, ustore.Arena(executor, residency=ustore.Residency.RAM), progress=report, collection=blobs
        )
        assert reporting.wait(10)
        database.close()
        with pytest.raises(ustore.UninitializedError):
            database.get(1, collection=blobs)
        scanning.wait()
        assert scanning.status is ustore.Status.SUCCESS


def test_the_nvme_opens_take_their_manifest_by_name(tmp_path):
    """Both NVMe opens name their path `manifest`, and refuse the `directory` other engines take."""
    manifest = location("nvme", tmp_path)
    if "nvme" in ustore.engines_compiled:
        with ustore.Database.open_nvme(manifest=manifest) as database:
            database.collection_create("blobs", modality=ustore.Modality.BLOBS)
            database.set(1, b"a", collection="blobs")
            database.flush()
        with ustore.Database.view_nvme(manifest=manifest) as database:
            assert database.get(1, collection="blobs") == b"a"
    for opens in (ustore.Database.open_nvme, ustore.Database.view_nvme):
        with pytest.raises(TypeError):
            opens(directory=manifest)


def test_every_open_takes_one_path(tmp_path, engine: str):
    """An open without its path, with None for it, or with two of them raises TypeError."""
    opens, path = getattr(ustore.Database, f"open_{engine}"), location(engine, tmp_path)
    name = "manifest" if engine == "nvme" else "directory"
    for arguments, keywords in (((), {}), ((None,), {}), ((None,), {name: path}), ((path,), {name: path})):
        with pytest.raises(TypeError):
            opens(*arguments, **keywords)


def test_an_executor_serves_the_memory_domains_named(database, blobs, tmp_path, engine: str):
    """Every host has NUMA node zero, an identifier no node holds is refused, and paths place an NVMe executor."""
    with executor_for(engine, 1, memory_domains=[0]) as executor:
        database.on(executor).set(1, b"a", collection=blobs)
        assert database.deferred(executor).get(1, collection=blobs).wait() == b"a"
    with pytest.raises(ustore.InvalidArgumentError):
        ustore.Executor.for_ram(memory_domains=[1 << 20])
    with pytest.raises(ustore.InvalidArgumentError):
        ustore.Executor.for_nvme(1, nvme_class=ustore.NVMEClass.POSIX, memory_domains=[1 << 20])
    with ustore.Executor.for_nvme(nvme_class=ustore.NVMEClass.POSIX, paths=[tmp_path]):
        pass
    # Merges take a VRAM executor alone, and a build without NVMe refuses the open before reading it
    with (
        ustore.Executor.for_nvme(1, nvme_class=ustore.NVMEClass.POSIX, queue_depth=32) as executor,
        pytest.raises((ustore.DeviceError, ustore.UnsupportedError)),
    ):
        ustore.Database.open_nvme(location("nvme", tmp_path), compactions=executor)
    # A build without CUDA refuses every device, and one with CUDA refuses a position no device has
    with pytest.raises((ustore.UnsupportedError, ustore.DeviceError)):
        ustore.Executor.for_vram(devices=[1 << 20], gds=ustore.GDS.COMPATIBILITY)
    for name, refusal in (("cuda", ustore.InvalidArgumentError), ("cuda:4096", ustore.DeviceError)):
        with pytest.raises(refusal):
            ustore.Executor.for_vram(devices=[name])
        with pytest.raises(refusal):
            ustore.device_from_name(name)
    # One GPU is no sequence of them
    with pytest.raises(TypeError):
        ustore.Executor.for_vram(devices="cuda:0")  # type: ignore[arg-type]
    # Devices are taken by keyword alone, and a machine without GPUs has none to take
    with pytest.raises(TypeError):
        ustore.Executor.for_vram([0])  # type: ignore[misc]
    if not ustore.gpu_devices:
        with pytest.raises(ustore.DeviceError):
            ustore.Executor.for_vram()


DRIVEN_GPUS = [gpu for gpu in ustore.gpu_devices if gpu.gpu_class is not None]
DEVICE_MEMORY_GPUS = [gpu for gpu in DRIVEN_GPUS if gpu.vendor is not ustore.GPUVendor.APPLE]


@pytest.mark.any_engine
@pytest.mark.skipif(not DRIVEN_GPUS, reason="No GPU this build compiled kernels for")
def test_a_device_answers_to_its_entry_its_position_and_its_name():
    """An executor takes one device by its entry, its position and its vendor's name for it, driving it once."""
    device = DRIVEN_GPUS[0]
    runtimes = {ustore.GPUVendor.NVIDIA: "cuda", ustore.GPUVendor.AMD: "rocm", ustore.GPUVendor.APPLE: "metal"}
    runtime = runtimes[device.vendor]
    named = f"{runtime}:{device.vendor_ordinal}"
    position = [gpu.gpu_class is not None for gpu in ustore.gpu_devices].index(True)
    assert ustore.device_from_name(named) == position
    with ustore.Executor.for_vram(devices=[device, position, named]) as executor:
        assert executor.residency is ustore.Residency.VRAM
        assert ustore.Arena(executor, residency=ustore.Residency.VRAM).residency is ustore.Residency.VRAM


def test_an_arena_of_an_executor_names_its_residency(database, blobs, engine: str):
    """A caller's arena on an executor raises without a residency, while the views' walks name RAM themselves."""
    database.write([1, 2], [b"a", b"b"], collection=blobs)
    with executor_for(engine, 1) as executor:
        with pytest.raises(ustore.InvalidArgumentError):
            ustore.Arena(executor)  # type: ignore[call-overload]
        assert list(scan_keys(database.on(executor), blobs)) == keys([1, 2])


def device_array_address(capsule: object) -> int:
    """Where the `ArrowDeviceArray` of a capsule lies, its `ArrowArray` first."""
    pointer_of = ctypes.pythonapi.PyCapsule_GetPointer
    pointer_of.argtypes, pointer_of.restype = [ctypes.py_object, ctypes.c_char_p], ctypes.c_void_p
    return pointer_of(capsule, b"arrow_device_array")


def device_array(
    result: ustore.Page | ustore.Values | ustore.Columns, child: int | None = None
) -> tuple[object, int, list[int | None]]:
    """The capsule of an Arrow device array, with the length and the buffers of the array, or of its child."""
    capsule = result.__arrow_c_device_array__()[1]
    address = device_array_address(capsule)
    pointers = ctypes.POINTER(ctypes.c_void_p)
    if child is not None:
        address = pointers.from_address(address + 48)[child]
    count, _, _, buffers_count, _ = (ctypes.c_int64 * 5).from_address(address)
    return capsule, count, pointers.from_address(address + 40)[:buffers_count]


class DeviceKeys:
    """The 16-byte items at the end of an Arrow device array, or of its child, as a CUDA array describes its own."""

    def __init__(self, result: ustore.Values | ustore.Columns, child: int | None = None) -> None:
        self.capsule, count, buffers = device_array(result, child)
        self.__cuda_array_interface__ = {
            "shape": (count, 16),
            "typestr": "|u1",
            "data": (buffers[-1], True),
            "version": 3,
        }


class UnplacedKeys:
    """Exports keys through DLPack without `__dlpack_device__`, keeping the stream it was passed."""

    def __init__(self, keys: np.ndarray) -> None:
        self.keys, self.stream = keys, None

    def __dlpack__(self, *, stream: int | None = None) -> object:
        self.stream = stream
        return self.keys.__dlpack__()


HOST_READS = {
    "numpy": np.asarray,
    "memoryview": memoryview,
    "index": operator.itemgetter(0),
    "arrow": operator.methodcaller("__arrow_c_array__"),
}


@pytest.mark.any_engine
@pytest.mark.skipif(not DEVICE_MEMORY_GPUS, reason="No GPU this build compiled kernels for and the host cannot read")
@pytest.mark.parametrize("residency", [ustore.Residency.RAM, ustore.Residency.VRAM])
def test_a_gpu_reads_its_results_where_they_landed(database, blobs, residency: ustore.Residency):
    """Keys pulled and values read on a GPU are the keys of its next reads from either residency, while the host reads
    them in RAM and raises DeviceError in VRAM, or a buffer's BufferError, as does a verb copying its answer out."""
    gpu = DEVICE_MEMORY_GPUS[0]
    for integer in (1, 2, 3):
        database.set(integer, key(integer % 3 + 1).bytes, collection=blobs)
    with ustore.Executor.for_vram(devices=[gpu]) as executor:
        head = database.on(executor)
        page = head.cursor(collection=blobs).on(executor).next(3, ustore.Arena(executor, residency=residency))
        values = head.read(page, ustore.Arena(executor, residency=residency), collection=blobs)
        followed = head.read(DeviceKeys(values), collection=blobs)
        assert [bytes(value) for value in followed] == [key(integer).bytes for integer in (3, 1, 2)]
        assert bytes(head.read(np.array([3]), collection=blobs)[0]) == key(1).bytes
        legacy = UnplacedKeys(np.array([3]))
        assert bytes(head.read(legacy, collection=blobs)[0]) == key(1).bytes
        assert legacy.stream  # it may be writing on the device still, and cannot say where it lives

        refused = residency is ustore.Residency.VRAM
        device = 2 if gpu.vendor is ustore.GPUVendor.NVIDIA else 10
        for result in (page, values):
            assert result.__dlpack_device__() == ((device, gpu.vendor_ordinal) if refused else (1, 0))
            capsule = result.__arrow_c_device_array__()[1]
            place = device_array_address(capsule) + 80  # past the `ArrowArray`
            assert ctypes.c_int64.from_address(place).value == (gpu.vendor_ordinal if refused else -1)
            assert ctypes.c_int32.from_address(place + 8).value == (device if refused else 1)
            for name, read in HOST_READS.items():
                raised = BufferError if name == "memoryview" else ustore.DeviceError
                with pytest.raises(raised) if refused else contextlib.nullcontext():
                    read(result)
        with pytest.raises(BufferError) if refused else contextlib.nullcontext():
            values.__dlpack__()  # the length of the tape lies on the device too
        with pytest.raises(ustore.DeviceError) if refused else contextlib.nullcontext():
            head.scan(1, 3, ustore.Arena(executor, residency=residency), collection=blobs)
        if not refused:  # PyTorch refuses page-locked memory by any name but `kDLCPU`
            torch = pytest.importorskip("torch")
            assert torch.from_dlpack(page).data_ptr() == np.asarray(page).ctypes.data
        del page, values, result, capsule


@NEEDS_DOCS
@pytest.mark.any_engine
@pytest.mark.parametrize("gpu", [None, *DEVICE_MEMORY_GPUS[:1]], ids=lambda gpu: "gpu" if gpu else "cpu")
def test_an_arrow_child_moved_out_holds_its_arena(database, docs, engine: str, gpu: ustore.GPUDevice | None):
    """A child released after its parent and result reads its rows still, and stops no later call."""
    database.docs_write([1, 2], ['{"born": 1815}', '{"born": 1912}'], collection=docs)
    with ustore.Executor.for_vram(devices=[gpu]) if gpu else executor_for(engine, 2) as executor:
        gather = functools.partial(database.on(executor).docs_gather, [1, 2], ["born"], ustore.FieldType.I64)
        columns = gather(collection=docs)
        capsule, _, (_, born) = device_array(columns, 0)
        children = ctypes.POINTER(ctypes.c_void_p).from_address(device_array_address(capsule) + 48)
        child = ctypes.create_string_buffer(ctypes.string_at(children[0], 80), 80)
        release = ctypes.c_void_p.from_address(children[0] + 64)
        release_child = ctypes.CFUNCTYPE(None, ctypes.c_void_p)(release.value)
        release.value = None  # which marks the child as moved out
        del columns, capsule
        assert gather(collection=docs).rows == 2
        assert list((ctypes.c_int64 * 2).from_address(born)) == [1815, 1912]
        release_child(child)
        assert gather(collection=docs).rows == 2


@pytest.mark.any_engine
@pytest.mark.skipif(not DEVICE_MEMORY_GPUS, reason="No GPU this build compiled kernels for and the host cannot read")
def test_pyarrow_imports_a_default_result_of_a_gpu(database, blobs):
    """A result of a call given no arena imports as any host array does, though its pages are page-locked."""
    pyarrow = pytest.importorskip("pyarrow")
    database.write([1, 2], [b"a", b"b"], collection=blobs)
    with ustore.Executor.for_vram(devices=[DEVICE_MEMORY_GPUS[0]]) as executor:
        assert pyarrow.array(database.on(executor).read([1, 2], collection=blobs)).to_pylist() == [b"a", b"b"]


@NEEDS_DOCS
@pytest.mark.any_engine
@pytest.mark.skipif(not DEVICE_MEMORY_GPUS, reason="No GPU this build compiled kernels for and the host cannot read")
@pytest.mark.parametrize("residency", [ustore.Residency.RAM, ustore.Residency.VRAM])
def test_a_gpu_reads_its_gathered_columns_where_they_landed(database, docs, residency: ustore.Residency):
    """A column of UUIDs gathered on a GPU holds the keys of its next read from either residency, while the host
    reads it in RAM and raises DeviceError in VRAM."""
    database.docs_write([1, 2], [f'{{"next": "{key(2)}"}}', f'{{"next": "{key(1)}"}}'], collection=docs)
    with ustore.Executor.for_vram(devices=[DEVICE_MEMORY_GPUS[0]]) as executor:
        head = database.on(executor)
        arena = ustore.Arena(executor, residency=residency)
        columns = head.docs_gather([1, 2], ["next"], ustore.FieldType.UUID, arena, collection=docs)
        followed = head.docs_read(DeviceKeys(columns, 0), collection=docs, field="next")
        assert [bytes(value) for value in followed] == [f'"{key(integer)}"'.encode() for integer in (1, 2)]
        for read in (operator.methodcaller("validities", 0), HOST_READS["index"], HOST_READS["arrow"]):
            with pytest.raises(ustore.DeviceError) if residency is ustore.Residency.VRAM else contextlib.nullcontext():
                read(columns)


@NEEDS_DOCS
@pytest.mark.any_engine
@pytest.mark.skipif(not DEVICE_MEMORY_GPUS, reason="No GPU this build compiled kernels for and the host cannot read")
@pytest.mark.parametrize("residency", [ustore.Residency.RAM, ustore.Residency.VRAM])
def test_a_gpu_exports_an_empty_buffer_without_a_host_address(database, blobs, docs, residency: ustore.Residency):
    """What holds no bytes exports a null pointer from VRAM, and an address the host may read from RAM."""
    readable = residency is ustore.Residency.RAM
    with ustore.Executor.for_vram(devices=[DEVICE_MEMORY_GPUS[0]]) as executor:
        head = database.on(executor)
        page = head.cursor(collection=blobs).on(executor).next(3, ustore.Arena(executor, residency=residency))
        absent = head.read([1, 2], ustore.Arena(executor, residency=residency), collection=blobs)
        types = [ustore.FieldType.STRING, ustore.FieldType.I64]
        columns, empty_columns = (
            head.docs_gather(keys, ["a", "b"], types, ustore.Arena(executor, residency=residency), collection=docs)
            for keys in ([1, 2], [])
        )
        _, page_count, page_buffers = device_array(page)
        assert page_count == 0
        assert (page_buffers[1] is not None) == readable
        _, absent_count, (_, offsets, tape) = device_array(absent)
        assert absent_count == 2
        assert offsets
        assert (tape is not None) == readable
        _, _, (_, offsets, texts) = device_array(columns, 0)
        assert offsets
        assert (texts is not None) == readable
        for child in range(2):
            _, count, (_, *buffers) = device_array(empty_columns, child)
            assert count == 0
            assert all((buffer is not None) == readable for buffer in buffers)
        if not readable and DEVICE_MEMORY_GPUS[0].vendor is ustore.GPUVendor.NVIDIA:
            assert page.__cuda_array_interface__["data"][0] == 0


@pytest.mark.any_engine
@pytest.mark.skipif(not DEVICE_MEMORY_GPUS, reason="No GPU this build compiled kernels for and the host cannot read")
@pytest.mark.parametrize("named", [False, True])
def test_an_unordered_dropped_export_keeps_its_arena(database, blobs, unraisable, named: bool):
    """A tensor dropped after its executor closed cannot be ordered, so the arena stays allocated and says so."""
    database.write([1, 2], b"v", collection=blobs)
    with ustore.Executor.for_vram(devices=[DEVICE_MEMORY_GPUS[0]]) as executor:
        arena = ustore.Arena(executor, residency=ustore.Residency.VRAM)
        page = database.on(executor).cursor(collection=blobs).on(executor).next(2, arena)
        default = 1 if DEVICE_MEMORY_GPUS[0].vendor is ustore.GPUVendor.NVIDIA else 0
        with pytest.raises(ValueError):
            page.__dlpack__(stream=2)
        capsule = page.__dlpack__(stream=default if named else None)
    del page, capsule
    with pytest.raises(ustore.UninitializedError):
        arena.close()
    assert not unraisable
    del arena
    assert [report.exc_type for report in unraisable] == [ustore.UninitializedError]


def test_an_arena_in_device_memory_needs_a_device():
    """Residency.VRAM without a VRAM executor raises, and Residency.RAM is where a host arena lives anyway."""
    with pytest.raises(ustore.DeviceError):
        ustore.Arena(None, residency=ustore.Residency.VRAM)
    with pytest.raises(ustore.InvalidArgumentError):
        ustore.Arena(None, residency=3)  # type: ignore[arg-type]
    assert ustore.Arena(None, residency=ustore.Residency.RAM).residency is ustore.Residency.RAM
    assert ustore.Arena().residency is ustore.Residency.RAM


def test_a_database_opens_on_an_executor(engine: str, tmp_path):
    """A constructor given an executor blocks on it, one given a closed executor opens nothing, and a
    closed database releases its files and locks at once, so its directory reopens while it lives."""
    with (
        executor_for(engine, 2) as executor,
        getattr(ustore.Database, f"open_{engine}")(location(engine, tmp_path), executor=executor) as database,
    ):
        blobs = database.collection_create("blobs", modality=ustore.Modality.BLOBS)
        database.set(1, b"a", collection=blobs)
        database.flush()  # closing writes nothing
    with pytest.raises(ustore.UninitializedError):
        getattr(ustore.Database, f"open_{engine}")(location(engine, tmp_path), executor=executor)
    with getattr(ustore.Database, f"open_{engine}")(location(engine, tmp_path)) as reopened:
        assert reopened.get(1, collection=blobs) == b"a"


def test_the_collector_frees_a_cycle_through_a_finished_deferred(database, blobs, engine: str):
    """A cycle through what a final Deferred raised is garbage the collector frees, rather than a leak."""

    class Holder:
        call: ustore.Deferred[bytes]

    with executor_for(engine, 1) as executor:
        holder = Holder()
        holder.call = database.deferred(executor)["blobs"].blobs[404]
        with pytest.raises(KeyError) as raised:
            holder.call.wait()
        raised.value.holder = holder
        alive = weakref.ref(holder)
        del holder, raised
        gc.collect()
        assert alive() is None


def test_a_deferred_contains_answers_a_bool_once_waited(view, blobs, later):
    """A deferred contains answers True or False once waited."""
    view.set(1, b"a", collection=blobs)
    assert later.contains(1, collection=blobs).wait() is True
    assert later.contains(2, collection=blobs).wait() is False


def test_a_deferred_view_names_the_verb_it_takes_instead(database, blobs, docs, engine: str):
    """What cannot answer a Deferred raises TypeError."""
    with executor_for(engine, 1) as executor:
        values, documents = database.deferred(executor)["blobs"], database.deferred(executor)["docs"]
        with pytest.raises(TypeError):
            values.blobs[1] = b"a"
        with pytest.raises(TypeError):
            documents.docs[1] = {"a": 1}
        with pytest.raises(TypeError):
            del values.blobs[1]
        with pytest.raises(TypeError):
            _ = 1 in values.blobs
        with pytest.raises(TypeError):
            _ = 1 in documents.docs
        with pytest.raises(TypeError):
            _ = documents.table


# endregion Executors and Deferred Calls

# region Refusals


@pytest.mark.any_engine
@pytest.mark.parametrize(
    ("call", "failure"),
    [
        (lambda view: view.get(1, colection=None, collection="blobs"), TypeError),
        (lambda view: view.set(1, 42, collection="blobs"), TypeError),
        (lambda view: view.set(1, "text", collection="blobs"), TypeError),
        (lambda view: view.get("one", collection="blobs"), ValueError),
        (lambda view: view.get(b"short", collection="blobs"), ValueError),
        (lambda view: view.get(1.0, collection="blobs"), TypeError),
        (lambda view: view.read(1, ustore.Arena(), collection="blobs"), TypeError),
        (lambda view: view.read(str(key(1)), ustore.Arena(), collection="blobs"), TypeError),
        (lambda view: view.read(collection="blobs"), TypeError),
        (lambda view: view.scan(0, -1, ustore.Arena(), collection="blobs"), ustore.InvalidArgumentError),
        (lambda view: view.get(collection="blobs"), TypeError),
        (lambda view: view.read([1], ustore.Arena(), arena=ustore.Arena(), collection="blobs"), TypeError),
        (lambda view: view.set(1, b"a", arena=ustore.Arena(), collection="blobs"), TypeError),
        (lambda view: view.cursor(arena=ustore.Arena(), collection="blobs"), TypeError),
    ],
    ids=[
        "keyword",
        "integer-value",
        "string-value",
        "malformed-text-key",
        "short-bytes-key",
        "float-key",
        "bare-key-read",
        "text-key-read",
        "no-keys-read",
        "negative-count",
        "no-key",
        "two-arenas",
        "arena-of-a-write",
        "arena-of-a-cursor",
    ],
)
def test_rejects_malformed_arguments(view, blobs, call, failure: type):
    """Misspelled keywords, wrong value types, malformed keys, negative counts and unwanted arenas raise."""
    with pytest.raises(failure):
        call(view)


def test_refuses_a_closed_database(open_database):
    """A closed database raises UninitializedError on the next call."""
    closed = open_database()
    blobs = closed.collection_create("blobs", modality=ustore.Modality.BLOBS)
    closed.close()
    with pytest.raises(ustore.UninitializedError):
        closed.get(1, collection=blobs)


def test_closing_twice_is_safe(open_database):
    """Closing a database a second time does nothing."""
    database = open_database()
    database.close()
    database.close()


# endregion Refusals
