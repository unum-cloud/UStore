//! Binary values - the Rust twin of `c/ustore/blobs.h`.
//!
//! Every verb takes a batch, and one operation is a batch of one. Keys cross as strided runs the
//! ABI reads in place, and values as a tape or through an accessor over the entries holding them,
//! so nothing is staged on the way in; outputs land in the [`Arena`] the call holds, so nothing
//! is copied on the way out. A blocking view takes viewed or owned inputs, while a deferred one
//! takes only owned ones, and both hold the arena.
//!
//! File: rust/blobs.rs
//! Author: Ash Vardanian
//! Date: September 16, 2026

use std::marker::PhantomData;
use std::ops::{Bound, Range, RangeBounds};
use std::ptr;

use stringtape::BytesTape;

use crate::db::ffi::{
    ustore_arena_t, ustore_bytes_view_t, ustore_collection_id_t, ustore_collections_view_t, ustore_completion_t,
    ustore_database_t, ustore_durability_t, ustore_executor_t, ustore_key_t, ustore_keys_view_t, ustore_length_t,
    ustore_lengths_view_t, ustore_octet_t, ustore_outcome_t, ustore_patterns_t, ustore_predicate_t, ustore_progress_t,
    ustore_scan_direction_t, ustore_scan_mode_t, ustore_size_t, ustore_strided_view_t, ustore_strings_view_t,
    ustore_transaction_t, ustore_view_t, ustore_watch_t,
};
use crate::db::sealed::{Accepts, Calling, Completion, Handles, TapeOffset, Writable};
use crate::db::{
    Address, Arena, CollectionID, Collections, CursorOn, Deferrable, Deferring, Durability, Executor, Key, KeyRange,
    Matching, On, Progress, Result, Rows, ScanMode, Status, Strings, Tape, ViewVerbs, check, executor_handle,
    exported_slice, fail, lowered_progress,
};
use crate::docs::Bitmap;

// region: Raw Declarations

/// One-to-one mirror of `c/ustore/blobs.h`.
pub(crate) mod ffi {
    #![allow(non_camel_case_types)]

    use super::*;

    #[repr(C)]
    pub struct ustore_blobs_write_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub transaction: ustore_transaction_t,
        pub count: ustore_size_t,
        pub collections: ustore_collections_view_t,
        pub keys: ustore_keys_view_t,
        pub values: ustore_strings_view_t,
        pub durability: ustore_durability_t,
        pub watch: ustore_watch_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_remove_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub transaction: ustore_transaction_t,
        pub count: ustore_size_t,
        pub collections: ustore_collections_view_t,
        pub keys: ustore_keys_view_t,
        pub end_keys: ustore_keys_view_t,
        pub durability: ustore_durability_t,
        pub watch: ustore_watch_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_read_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub view: ustore_view_t,
        pub count: ustore_size_t,
        pub collections: ustore_collections_view_t,
        pub keys: ustore_keys_view_t,
        pub offsets: ustore_lengths_view_t,
        pub limits: ustore_lengths_view_t,
        pub presences: *mut *const ustore_octet_t,
        pub lengths: *mut *const ustore_length_t,
        pub values: *mut ustore_strings_view_t,
        pub arena: ustore_arena_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_scan_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub view: ustore_view_t,
        pub count: ustore_size_t,
        pub collections: ustore_collections_view_t,
        pub start_keys: ustore_keys_view_t,
        pub end_keys: ustore_keys_view_t,
        pub direction: ustore_scan_direction_t,
        pub patterns: ustore_patterns_t,
        pub predicate: ustore_predicate_t,
        pub offsets: *mut *const ustore_length_t,
        pub keys: *mut *const ustore_key_t,
        pub scores: *mut *const f32,
        pub arena: ustore_arena_t,
        pub wanted: ustore_size_t,
        pub mode: ustore_scan_mode_t,
        pub progress: ustore_progress_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_cursor_handle_t {
        _private: [u8; 0],
    }

    pub type ustore_blobs_cursor_t = *mut ustore_blobs_cursor_handle_t;

    #[repr(C)]
    pub struct ustore_blobs_cursor_init_t {
        pub cursor: *mut ustore_blobs_cursor_t,
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub view: ustore_view_t,
        pub collection: ustore_collection_id_t,
        pub start_key: ustore_key_t,
        pub end_key: *const ustore_key_t,
        pub direction: ustore_scan_direction_t,
        pub patterns: ustore_patterns_t,
        pub predicate: ustore_predicate_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_cursor_next_t {
        pub cursor: ustore_blobs_cursor_t,
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub keys: *mut *const ustore_key_t,
        pub values: *mut ustore_strings_view_t,
        pub written: *mut ustore_size_t,
        pub arena: ustore_arena_t,
        pub wanted: ustore_size_t,
        pub progress: ustore_progress_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_sample_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub view: ustore_view_t,
        pub count: ustore_size_t,
        pub collections: ustore_collections_view_t,
        pub offsets: *mut *const ustore_length_t,
        pub keys: *mut *const ustore_key_t,
        pub arena: ustore_arena_t,
        pub wanted: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_blobs_measure_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub view: ustore_view_t,
        pub count: ustore_size_t,
        pub collections: ustore_collections_view_t,
        pub start_keys: ustore_keys_view_t,
        pub end_keys: ustore_keys_view_t,
        pub direction: ustore_scan_direction_t,
        pub min_cardinalities: *mut *const ustore_size_t,
        pub max_cardinalities: *mut *const ustore_size_t,
        pub min_value_bytes: *mut *const ustore_size_t,
        pub max_value_bytes: *mut *const ustore_size_t,
        pub min_space_usages: *mut *const ustore_size_t,
        pub max_space_usages: *mut *const ustore_size_t,
        pub arena: ustore_arena_t,
    }

    unsafe extern "C" {
        pub fn ustore_blobs_write(arguments: *mut ustore_blobs_write_t);
        pub fn ustore_blobs_remove(arguments: *mut ustore_blobs_remove_t);
        pub fn ustore_blobs_read(arguments: *mut ustore_blobs_read_t);
        pub fn ustore_blobs_scan(arguments: *mut ustore_blobs_scan_t);
        pub fn ustore_blobs_cursor_init(arguments: *mut ustore_blobs_cursor_init_t);
        pub fn ustore_blobs_cursor_next(arguments: *mut ustore_blobs_cursor_next_t);
        pub fn ustore_blobs_cursor_free(cursor: ustore_blobs_cursor_t);
        pub fn ustore_blobs_sample(arguments: *mut ustore_blobs_sample_t);
        pub fn ustore_blobs_measure(arguments: *mut ustore_blobs_measure_t);
    }
}

// endregion: Raw Declarations

// region: Inputs

/// One key and the bytes stored under it, laid out so a slice of them crosses as it stands: the keys as one strided
/// run, and the values through an accessor over the same entries.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Entry<'value> {
    key: Key,
    value: ustore_bytes_view_t,
    caller_bytes: PhantomData<&'value [u8]>,
}

impl<'value> Entry<'value> {
    /// Pairs a key with the bytes to store under it.
    pub fn new(key: Key, value: &'value [u8]) -> Self {
        Entry { key, value: value.into(), caller_bytes: PhantomData }
    }

    /// The key this entry stores under.
    pub fn key(&self) -> Key {
        self.key
    }

    /// The bytes this entry stores.
    pub fn value(&self) -> &'value [u8] {
        // SAFETY: the view came from one slice the caller keeps alive for `'value`.
        unsafe { exported_slice(self.value.data, self.value.length as usize) }
    }
}

/// Keeps the inputs of a write closed over the forms this module names.
mod sealed {
    use super::*;

    /// The keys and values one write holds: viewed entries, or owned keys beside an owned tape
    /// of their values.
    pub trait Pairs {
        /// The keys and the values of the pairs, pointing into `self`.
        fn pairs(&self) -> Result<PairsView>;
    }

    /// The keys and the values a write reads its pairs from, zeroed for no pairs at all.
    #[derive(Default)]
    pub struct PairsView {
        pub count: usize,
        pub keys: ustore_keys_view_t,
        pub values: ustore_strings_view_t,
    }
}

use sealed::{Pairs, PairsView};

impl Pairs for &[Entry<'_>] {
    fn pairs(&self) -> Result<PairsView> {
        Ok(self.first().map_or_else(PairsView::default, |first| PairsView {
            count: self.len(),
            keys: ustore_strided_view_t::inside::<Entry<'_>>(&first.key),
            values: ustore_strings_view_t::inside::<Entry<'_>>(&first.value),
        }))
    }
}

impl<const COUNT: usize> Pairs for &[Entry<'_>; COUNT] {
    fn pairs(&self) -> Result<PairsView> {
        self.as_slice().pairs()
    }
}

/// Keys beside a tape of their values, one more offset than keys into one run of bytes, which a deferred write owns.
impl<Keys: AsRef<[Key]>, Offset: TapeOffset> Pairs for (Keys, BytesTape<Offset>) {
    fn pairs(&self) -> Result<PairsView> {
        let (keys, tape) = self;
        let keys = keys.as_ref();
        if keys.len() != tape.len() {
            return Err(fail(Status::InvalidArgument, "the tape holds a value per key"));
        }
        let (bytes, offsets) = tape.arrow_slices();
        Ok(PairsView {
            count: keys.len(),
            keys: ustore_strided_view_t::packed(keys),
            values: Offset::tape(bytes, offsets),
        })
    }
}

/// The keys a scan keeps, what admits them and how it reports; see [`BlobsVerbs::scan`].
#[derive(Debug)]
pub struct BlobsScanConfig<'config> {
    /// Keys kept, at most.
    pub wanted: usize,
    /// Admits only the keys it approves; every key by default.
    pub matching: Matching<'config>,
    /// In what order the keys come.
    pub mode: ScanMode,
    /// Reports the scans finished and stops wherever it says to.
    pub progress: Option<Progress<'config>>,
    /// Reports the call makes at most, the last at completion; zero derives to ten.
    pub progress_steps: usize,
}

impl From<usize> for BlobsScanConfig<'_> {
    fn from(wanted: usize) -> Self {
        BlobsScanConfig {
            wanted,
            matching: Matching::default(),
            mode: ScanMode::Ordered,
            progress: None,
            progress_steps: 0,
        }
    }
}

/// The keys a sample draws; see [`BlobsVerbs::sample`].
#[derive(Clone, Copy, Debug)]
pub struct BlobsSampleConfig {
    /// Keys drawn, at most.
    pub wanted: usize,
}

impl From<usize> for BlobsSampleConfig {
    fn from(wanted: usize) -> Self {
        BlobsSampleConfig { wanted }
    }
}

/// What admits the keys a cursor hands out; see [`On::cursor`].
#[derive(Debug, Default)]
pub struct BlobsCursorConfig<'config> {
    /// Admits only the keys it approves; every key by default.
    pub matching: Matching<'config>,
}

impl<'config> From<Matching<'config>> for BlobsCursorConfig<'config> {
    fn from(matching: Matching<'config>) -> Self {
        BlobsCursorConfig { matching }
    }
}

impl Accepts<BlobsScanConfig<'static>> for Deferring {}

// endregion: Inputs

// region: Outputs

/// The values one read exported, addressed by the position of their key in the batch.
///
/// The presences, the offsets and the bytes all live in the arena, so the run views it, and the
/// next call through it cannot overwrite them while the run lives.
#[derive(Clone, Copy, Debug)]
pub struct Values<'arena> {
    presences: Bitmap<'arena>,
    values: Strings<'arena>,
}

impl<'arena> Values<'arena> {
    /// The run a read of `count` tasks exported into an arena: a presence bit per task, and the tape of the values.
    ///
    /// # Safety
    /// A successful read of `count` tasks exported its presences and the tape `values` into an arena alive for
    /// `'arena`, or `count` is zero.
    pub(crate) unsafe fn exported(
        count: usize,
        presences: Address<ustore_octet_t>,
        values: ustore_strings_view_t,
    ) -> Result<Self> {
        unsafe {
            if count == 0 {
                return Ok(Values { presences: Bitmap::new(&[], 0), values: Strings::empty() });
            }
            Ok(Values {
                presences: Bitmap::new(exported_slice(presences.0, count.div_ceil(8)), count),
                values: Strings::exported(values, count)?,
            })
        }
    }

    /// How many keys the read covered.
    pub fn len(&self) -> usize {
        self.presences.len()
    }

    /// Whether the read covered no keys at all.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// The value of the key at `index`, or `None` for a key the database does not hold.
    pub fn get(&self, index: usize) -> Option<&'arena [u8]> {
        match self.presences.get(index) {
            true => self.values.get(index),
            false => None,
        }
    }

    /// Every value in the order its key was asked for.
    pub fn iter(&self) -> Rows<Values<'arena>, Option<&'arena [u8]>> {
        Rows::new(*self, self.len(), Values::get)
    }

    /// Which keys the read found, one bit per key as Arrow reads a validity buffer.
    pub fn presences(&self) -> Bitmap<'arena> {
        self.presences
    }

    /// Every value on the one tape the read exported, without a copy.
    ///
    /// A missing value is empty on the tape, and [`Values::presences`] tells it apart from an empty one.
    pub fn tape(&self) -> Tape<'arena> {
        self.values.tape()
    }
}

impl<'arena> IntoIterator for Values<'arena> {
    type Item = Option<&'arena [u8]>;
    type IntoIter = Rows<Values<'arena>, Option<&'arena [u8]>>;

    fn into_iter(self) -> Self::IntoIter {
        self.iter()
    }
}

impl<'arena> IntoIterator for &Values<'arena> {
    type Item = Option<&'arena [u8]>;
    type IntoIter = Rows<Values<'arena>, Option<&'arena [u8]>>;

    fn into_iter(self) -> Self::IntoIter {
        self.iter()
    }
}

/// The bounds one measurement reported over a range of keys, each a lower and an upper estimate.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub struct Measurement {
    /// Lower bound on the keys in the range.
    pub min_cardinality: usize,
    /// Upper bound on the keys in the range.
    pub max_cardinality: usize,
    /// Lower bound on the bytes of values in the range.
    pub min_value_bytes: u64,
    /// Upper bound on the bytes of values in the range.
    pub max_value_bytes: u64,
    /// Lower bound on the disk space the range takes.
    pub min_space_usage: u64,
    /// Upper bound on the disk space the range takes.
    pub max_space_usage: u64,
}

// endregion: Outputs

// region: Verbs

/// The verbs over binary values, written once for every receiver of [`ViewVerbs`]: a handle blocks
/// on the calling thread, and an [`On`] runs on its executor, blocking or deferred.
///
/// Rust-only.
pub trait BlobsVerbs<'view>: ViewVerbs<'view> {
    /// Upserts a batch of values, where an empty value is still a value; [`BlobsVerbs::remove`]
    /// is what removes keys.
    ///
    /// The entries are viewed [`Entry`] values, or owned keys beside a `stringtape::BytesTape` of
    /// their values with 32-bit or 64-bit offsets, which a deferred write needs. The batch spans as
    /// many collections as it has entries, and a bare [`CollectionID`] gives every entry the same
    /// one. A transaction flushes at its commit, so [`Durability::Flushed`] is refused inside one.
    ///
    /// Calls `ustore_blobs_write`.
    fn write<'collections, Entries: Pairs>(
        self,
        collections: impl Into<Collections<'collections>>,
        entries: Entries,
        durability: Durability,
    ) -> Deferrable<'view, Self, Write<'collections, Entries>>
    where
        Self::Parent: Writable,
        Self::Completion: Accepts<Collections<'collections>> + Accepts<Entries>,
    {
        let verb = Write { collections: collections.into(), entries, durability };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Removes a batch of keys with their values, whether or not the database holds them.
    ///
    /// Calls `ustore_blobs_remove`.
    fn remove<'collections, Keys: AsRef<[Key]>>(
        self,
        collections: impl Into<Collections<'collections>>,
        keys: Keys,
        durability: Durability,
    ) -> Deferrable<'view, Self, Remove<'collections, Keys>>
    where
        Self::Parent: Writable,
        Self::Completion: Accepts<Collections<'collections>> + Accepts<Keys>,
    {
        let verb = Remove { collections: collections.into(), keys, durability };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Removes every key of one collection from `range.start`, inclusive, to `range.end`,
    /// exclusive, with its value, in one atomic call.
    fn remove_range(
        self,
        collection: CollectionID,
        range: Range<Key>,
        durability: Durability,
    ) -> Deferrable<'view, Self, RemoveRange>
    where
        Self::Parent: Writable,
    {
        let verb = RemoveRange { collection, range, durability };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Reads a batch of keys into the arena, one collection per key or one for all of them, and hands back the
    /// [`Values`].
    ///
    /// Calls `ustore_blobs_read`.
    fn read<'arena, 'collections, Keys: AsRef<[Key]>>(
        self,
        collections: impl Into<Collections<'collections>>,
        keys: Keys,
        arena: &'arena mut Arena<'_>,
    ) -> Deferrable<'view, Self, Read<'arena, 'collections, Keys>>
    where
        Self::Completion: Accepts<Collections<'collections>> + Accepts<Keys>,
    {
        let verb = Read {
            collections: collections.into(),
            keys,
            arena,
            offset: 0,
            limit: None,
            count: 0,
            presences: Address::default(),
            values: ustore_strings_view_t::default(),
        };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Reads the same byte range of every value of a batch into the arena, as [`BlobsVerbs::read`]
    /// reads whole values, where a range past the end of a value reads empty and one running past
    /// it stops there.
    fn read_slices<'arena, 'collections, Keys: AsRef<[Key]>>(
        self,
        collections: impl Into<Collections<'collections>>,
        keys: Keys,
        bytes: impl RangeBounds<u64>,
        arena: &'arena mut Arena<'_>,
    ) -> Deferrable<'view, Self, Read<'arena, 'collections, Keys>>
    where
        Self::Completion: Accepts<Collections<'collections>> + Accepts<Keys>,
    {
        let offset = match bytes.start_bound() {
            Bound::Included(&start) => start,
            Bound::Excluded(&start) => start.saturating_add(1),
            Bound::Unbounded => 0,
        };
        let limit = match bytes.end_bound() {
            Bound::Included(&end) => Some(end.saturating_add(1).saturating_sub(offset)),
            Bound::Excluded(&end) => Some(end.saturating_sub(offset)),
            Bound::Unbounded => None,
        };
        let verb = Read {
            collections: collections.into(),
            keys,
            arena,
            offset,
            limit,
            count: 0,
            presences: Address::default(),
            values: ustore_strings_view_t::default(),
        };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Lists up to `wanted` keys of one collection's `range` into the arena, keeping those its
    /// `matching` admits, while a [`Cursor`] walks one with its values. Weighted patterns write one
    /// BM25 score per key beside them.
    ///
    /// Calls `ustore_blobs_scan`.
    fn scan<'config, 'arena>(
        self,
        collection: CollectionID,
        range: impl Into<KeyRange>,
        config: impl Into<BlobsScanConfig<'config>>,
        arena: &'arena mut Arena<'_>,
    ) -> Deferrable<'view, Self, Scan<'arena, 'config>>
    where
        Self::Completion: Accepts<BlobsScanConfig<'config>>,
    {
        let range = range.into();
        let verb = Scan {
            collection,
            start: range.start_key(),
            range,
            arena,
            config: config.into(),
            found: Found::default(),
            scores: Address::default(),
        };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Draws up to `wanted` keys uniformly at random from one collection into the arena.
    ///
    /// Calls `ustore_blobs_sample`.
    fn sample<'arena>(
        self,
        collection: CollectionID,
        config: impl Into<BlobsSampleConfig>,
        arena: &'arena mut Arena<'_>,
    ) -> Deferrable<'view, Self, Sample<'arena>> {
        let verb = Sample { collection, arena, wanted: config.into().wanted, found: Found::default() };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }

    /// Estimates the keys and the space a range of keys takes in one collection, through the arena its bounds land in.
    ///
    /// Calls `ustore_blobs_measure`.
    fn measure<'arena>(
        self,
        collection: CollectionID,
        range: impl Into<KeyRange>,
        arena: &'arena mut Arena<'_>,
    ) -> Deferrable<'view, Self, Measure<'arena>> {
        let range = range.into();
        let verb = Measure { collection, start: range.start_key(), range, arena, bounds: Default::default() };
        <Self::Completion as Completion>::answer(&self.receiver(), verb)
    }
}

impl<'view, Receiver: ViewVerbs<'view>> BlobsVerbs<'view> for Receiver {}

impl<'view, Parent> On<'view, Parent> {
    /// Opens a walk over the keys of one collection's `range`, reading nothing until its first
    /// pull, which then sees what this view sees, pull by pull, on this view's executor.
    ///
    /// The cursor is dropped before the database and whatever this view reads through.
    ///
    /// The patterns of `matching` are compiled here once, and its predicate is asked on every pull, so it lives as long
    /// as the cursor.
    ///
    /// Calls `ustore_blobs_cursor_init`.
    pub fn cursor(
        &self,
        collection: CollectionID,
        range: impl Into<KeyRange>,
        config: impl Into<BlobsCursorConfig<'view>>,
    ) -> Result<Cursor<'view>> {
        let range: KeyRange = range.into();
        let matching = config.into().matching;
        let mut cursor = Cursor { handle: ptr::null_mut(), database: self.database(), view: PhantomData };
        let mut outcome = ustore_outcome_t::default();
        let mut arguments = ffi::ustore_blobs_cursor_init_t {
            cursor: &mut cursor.handle,
            database: self.database(),
            executor: self.executor(),
            outcome: &mut outcome,
            view: self.view(),
            collection,
            start_key: range.start_key(),
            end_key: range.end.as_ref().map_or(ptr::null(), ptr::from_ref),
            direction: range.direction,
            patterns: matching.lowered_patterns()?,
            predicate: matching.lowered_predicate(),
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_blobs_cursor_init(&mut arguments) };
        check(outcome).map(|()| cursor)
    }

    /// Which of `keys` one collection holds, exporting no value.
    pub fn contains<'arena>(
        &self,
        collection: CollectionID,
        keys: &[Key],
        arena: &'arena mut Arena<'_>,
    ) -> Result<Bitmap<'arena>> {
        let mut presences: *const ustore_octet_t = ptr::null();
        let mut outcome = ustore_outcome_t::default();
        let mut arguments = ffi::ustore_blobs_read_t {
            database: self.database(),
            executor: self.executor(),
            outcome: &mut outcome,
            completion: ustore_completion_t::Blocking,
            view: self.view(),
            count: keys.len() as ustore_size_t,
            collections: ustore_strided_view_t::repeated(&collection),
            keys: ustore_strided_view_t::packed(keys),
            offsets: ustore_lengths_view_t::default(),
            limits: ustore_lengths_view_t::default(),
            presences: &mut presences,
            lengths: ptr::null_mut(),
            values: ptr::null_mut(),
            arena: arena.handle,
        };
        // SAFETY: the keys, the collection and the output outlive the call, which is final on return.
        unsafe { ffi::ustore_blobs_read(&mut arguments) };
        check(outcome)?;
        arena.host()?;
        // SAFETY: a successful read exported a presence bit per key into the arena, which stays
        // held for `'arena`.
        let presences = unsafe { exported_slice(presences, keys.len().div_ceil(8)) };
        Ok(Bitmap::new(presences, keys.len()))
    }
}

/// An upsert of a batch of values; see [`BlobsVerbs::write`].
#[derive(Debug)]
pub struct Write<'collections, Entries> {
    collections: Collections<'collections>,
    entries: Entries,
    durability: Durability,
}

impl<Entries: Pairs> Calling for Write<'_, Entries> {
    type Arguments = ffi::ustore_blobs_write_t;
    type Output = ();
    type Inputs = Entries;

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        let pairs = self.entries.pairs()?;
        Ok(ffi::ustore_blobs_write_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            transaction: handles.transaction(),
            count: pairs.count as ustore_size_t,
            collections: self.collections.view(pairs.count)?,
            keys: pairs.keys,
            values: pairs.values,
            durability: self.durability,
            watch: handles.watch(),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_write(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, Entries) {
        (status, self.entries)
    }
}

/// A removal of a batch of keys; see [`BlobsVerbs::remove`].
#[derive(Debug)]
pub struct Remove<'collections, Keys> {
    collections: Collections<'collections>,
    keys: Keys,
    durability: Durability,
}

impl<Keys: AsRef<[Key]>> Calling for Remove<'_, Keys> {
    type Arguments = ffi::ustore_blobs_remove_t;
    type Output = ();
    type Inputs = Keys;

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        let keys = self.keys.as_ref();
        Ok(ffi::ustore_blobs_remove_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            transaction: handles.transaction(),
            count: keys.len() as ustore_size_t,
            collections: self.collections.view(keys.len())?,
            keys: ustore_strided_view_t::packed(keys),
            end_keys: ustore_keys_view_t::default(),
            durability: self.durability,
            watch: handles.watch(),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_remove(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, Keys) {
        (status, self.keys)
    }
}

/// A removal of one range of keys; see [`BlobsVerbs::remove_range`].
#[derive(Debug)]
pub struct RemoveRange {
    collection: CollectionID,
    range: Range<Key>,
    durability: Durability,
}

impl Calling for RemoveRange {
    type Arguments = ffi::ustore_blobs_remove_t;
    type Output = ();
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_blobs_remove_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            transaction: handles.transaction(),
            count: 1,
            collections: ustore_strided_view_t::repeated(&self.collection),
            keys: ustore_strided_view_t::repeated(&self.range.start),
            end_keys: ustore_strided_view_t::repeated(&self.range.end),
            durability: self.durability,
            watch: handles.watch(),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_remove(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, ()) {
        (status, ())
    }
}

/// A read of a batch of keys; see [`BlobsVerbs::read`].
#[derive(Debug)]
pub struct Read<'arena, 'collections, Keys> {
    collections: Collections<'collections>,
    keys: Keys,
    arena: &'arena Arena<'arena>,
    offset: ustore_length_t,
    limit: Option<ustore_length_t>,
    /// How many keys the call names, once its arguments are filled.
    count: usize,
    presences: Address<ustore_octet_t>,
    values: ustore_strings_view_t,
}

impl<'arena, Keys: AsRef<[Key]>> Calling for Read<'arena, '_, Keys> {
    type Arguments = ffi::ustore_blobs_read_t;
    type Output = Values<'arena>;
    type Inputs = Keys;

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        let keys = self.keys.as_ref();
        self.count = keys.len();
        Ok(ffi::ustore_blobs_read_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            view: handles.view(),
            count: keys.len() as ustore_size_t,
            collections: self.collections.view(keys.len())?,
            keys: ustore_strided_view_t::packed(keys),
            offsets: match self.offset {
                0 => ustore_lengths_view_t::default(),
                _ => ustore_strided_view_t::repeated(&self.offset),
            },
            limits: match &self.limit {
                Some(limit) => ustore_strided_view_t::repeated(limit),
                None => ustore_lengths_view_t::default(),
            },
            presences: &mut self.presences.0,
            lengths: ptr::null_mut(),
            values: &mut self.values,
            arena: self.arena.handle,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_read(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<Values<'arena>>, Keys) {
        let output = status.and_then(|()| {
            self.arena.host()?;
            // SAFETY: the read succeeded over every key, and the arena stays held for `'arena`.
            unsafe { Values::exported(self.count, self.presences, self.values) }
        });
        (output, self.keys)
    }
}

/// Where one scan or sample exports the two offsets around its keys, and the keys between them.
#[derive(Debug, Default)]
pub(crate) struct Found {
    pub(crate) offsets: Address<ustore_length_t>,
    pub(crate) keys: Address<Key>,
}

impl Found {
    /// The keys a successful scan or sample of one task exported.
    ///
    /// # Safety
    /// The call succeeded, exporting two offsets and the keys between them into an arena alive for `'arena`.
    pub(crate) unsafe fn keys<'arena>(&self) -> &'arena [Key] {
        unsafe {
            let offsets = exported_slice(self.offsets.0, 2);
            let (begin, end) = (offsets[0] as usize, offsets[1] as usize);
            exported_slice(self.keys.0.wrapping_add(begin), end - begin)
        }
    }
}

/// A walk over the keys of one collection; see [`BlobsVerbs::scan`].
#[derive(Debug)]
pub struct Scan<'arena, 'matching> {
    collection: CollectionID,
    start: Key,
    range: KeyRange,
    arena: &'arena Arena<'arena>,
    config: BlobsScanConfig<'matching>,
    found: Found,
    scores: Address<f32>,
}

/// The keys one scan listed, and their BM25 scores when its patterns held weights; see
/// [`BlobsVerbs::scan`].
#[derive(Clone, Copy, Debug)]
pub struct Scanned<'arena> {
    /// The keys, in the order of the scan's direction.
    pub keys: &'arena [Key],
    /// One score per key when the patterns held weights.
    pub scores: Option<&'arena [f32]>,
}

impl<'arena, 'matching> Calling for Scan<'arena, 'matching> {
    type Arguments = ffi::ustore_blobs_scan_t;
    type Output = Scanned<'arena>;
    type Inputs = BlobsScanConfig<'matching>;

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_blobs_scan_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            view: handles.view(),
            count: 1,
            collections: ustore_strided_view_t::repeated(&self.collection),
            start_keys: ustore_strided_view_t::repeated(&self.start),
            end_keys: self.range.end_keys(),
            direction: self.range.direction,
            patterns: self.config.matching.lowered_patterns()?,
            predicate: self.config.matching.lowered_predicate(),
            offsets: &mut self.found.offsets.0,
            keys: &mut self.found.keys.0,
            scores: match self.config.matching.scores() {
                true => &mut self.scores.0,
                false => ptr::null_mut(),
            },
            arena: self.arena.handle,
            wanted: self.config.wanted as ustore_size_t,
            mode: self.config.mode,
            progress: lowered_progress(&self.config.progress, self.config.progress_steps),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_scan(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<Scanned<'arena>>, Self::Inputs) {
        let output = status.and_then(|()| {
            self.arena.host()?;
            // SAFETY: the scan succeeded, and the arena stays held for `'arena`.
            let keys = unsafe { self.found.keys() };
            // SAFETY: a scan with weighted patterns wrote one score per key into the same arena.
            let scores = self.config.matching.scores().then(|| unsafe { exported_slice(self.scores.0, keys.len()) });
            Ok(Scanned { keys, scores })
        });
        (output, self.config)
    }
}

/// A random draw of keys from one collection; see [`BlobsVerbs::sample`].
#[derive(Debug)]
pub struct Sample<'arena> {
    collection: CollectionID,
    arena: &'arena Arena<'arena>,
    wanted: usize,
    found: Found,
}

impl<'arena> Calling for Sample<'arena> {
    type Arguments = ffi::ustore_blobs_sample_t;
    type Output = &'arena [Key];
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_blobs_sample_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            view: handles.view(),
            count: 1,
            collections: ustore_strided_view_t::repeated(&self.collection),
            offsets: &mut self.found.offsets.0,
            keys: &mut self.found.keys.0,
            arena: self.arena.handle,
            wanted: self.wanted as ustore_size_t,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_sample(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<&'arena [Key]>, ()) {
        let output = status.and_then(|()| {
            self.arena.host()?;
            // SAFETY: the sample succeeded, and the arena stays held for `'arena`.
            Ok(unsafe { self.found.keys() })
        });
        (output, ())
    }
}

/// An estimate of what a range of keys holds; see [`BlobsVerbs::measure`].
#[derive(Debug)]
pub struct Measure<'arena> {
    collection: CollectionID,
    start: Key,
    range: KeyRange,
    arena: &'arena Arena<'arena>,
    bounds: Bounds,
}

impl Calling for Measure<'_> {
    type Arguments = ffi::ustore_blobs_measure_t;
    type Output = Measurement;
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ustore_outcome_t,
        completion: ustore_completion_t,
    ) -> Result<Self::Arguments> {
        let [
            min_cardinalities,
            max_cardinalities,
            min_value_bytes,
            max_value_bytes,
            min_space_usages,
            max_space_usages,
        ] = &mut self.bounds.0;
        Ok(ffi::ustore_blobs_measure_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            view: handles.view(),
            count: 1,
            collections: ustore_strided_view_t::repeated(&self.collection),
            start_keys: ustore_strided_view_t::repeated(&self.start),
            end_keys: self.range.end_keys(),
            direction: self.range.direction,
            min_cardinalities: &mut min_cardinalities.0,
            max_cardinalities: &mut max_cardinalities.0,
            min_value_bytes: &mut min_value_bytes.0,
            max_value_bytes: &mut max_value_bytes.0,
            min_space_usages: &mut min_space_usages.0,
            max_space_usages: &mut max_space_usages.0,
            arena: self.arena.handle,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_blobs_measure(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<Measurement>, ()) {
        let output = status.and_then(|()| {
            self.arena.host()?;
            // SAFETY: the measurement of one range succeeded.
            Ok(unsafe { self.bounds.measurement() })
        });
        (output, ())
    }
}

/// Where the six bounds of one range's measurement land, in the order [`Measurement`] lists them.
#[derive(Debug, Default)]
pub(crate) struct Bounds(pub(crate) [Address<ustore_size_t>; 6]);

impl Bounds {
    /// The bounds a measurement exported.
    ///
    /// # Safety
    /// A measurement of one range succeeded, exporting every bound into an arena still alive.
    pub(crate) unsafe fn measurement(&self) -> Measurement {
        unsafe {
            let [min_cardinality, max_cardinality, min_value_bytes, max_value_bytes, min_space_usage, max_space_usage] =
                self.0.each_ref().map(|bound| *bound.0);
            Measurement {
                min_cardinality: min_cardinality as usize,
                max_cardinality: max_cardinality as usize,
                min_value_bytes,
                max_value_bytes,
                min_space_usage,
                max_space_usage,
            }
        }
    }
}

// endregion: Verbs

// region: Cursors

/// A walk over the keys of one collection, which every pull resumes past the last key the pull before it handed out,
/// so a key written behind the walk is never handed out and one written ahead of it is; see
/// [`On::cursor`].
///
/// A page shorter than `wanted` exhausts the walk for good, so every pull after it hands out nothing, even once more
/// keys are written. A pull that fails leaves the cursor where it was.
///
/// Mirrors `ustore_blobs_cursor_t`; dropping it calls `ustore_blobs_cursor_free`.
#[derive(Debug)]
pub struct Cursor<'view> {
    handle: ffi::ustore_blobs_cursor_t,
    database: ustore_database_t,
    view: PhantomData<&'view ()>,
}

impl Cursor<'_> {
    /// The receiver whose pulls block on `executor`.
    pub fn on<'cursor>(&'cursor mut self, executor: &'cursor Executor) -> CursorOn<'cursor, Self> {
        CursorOn::new(self, Some(executor))
    }

    /// Pulls up to `wanted` next keys into `arena`, fewer near the walk's end and none past it.
    ///
    /// Calls `ustore_blobs_cursor_next`.
    ///
    /// Runs on the calling thread; [`Cursor::on`] names an executor for one pull.
    pub fn next<'arena>(&mut self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<&'arena [Key]> {
        CursorOn::new(self, None).next(wanted, arena)
    }

    /// Pulls up to `wanted` next keys with their values into `arena` in one call, where a key
    /// removed at the head between the listing and the read of one pull reads as an empty value.
    ///
    /// Calls `ustore_blobs_cursor_next`.
    ///
    /// Runs on the calling thread; [`Cursor::on`] names an executor for one pull.
    pub fn next_pairs<'arena>(&mut self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<Page<'arena>> {
        CursorOn::new(self, None).next_pairs(wanted, arena)
    }
}

impl CursorOn<'_, Cursor<'_>> {
    /// Pulls up to `wanted` next keys into `arena`, fewer once the walk nears its end and none past it.
    ///
    /// Calls `ustore_blobs_cursor_next`.
    pub fn next<'arena>(self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<&'arena [Key]> {
        self.pull(wanted, arena, ptr::null_mut())
    }

    /// Pulls up to `wanted` next keys with their values into `arena` in one call, where a key removed at the head
    /// between the listing and the read of one pull reads as an empty value.
    ///
    /// Calls `ustore_blobs_cursor_next`.
    pub fn next_pairs<'arena>(self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<Page<'arena>> {
        let mut values = ustore_strings_view_t::default();
        let keys = self.pull(wanted, arena, &mut values)?;
        // SAFETY: the pull succeeded, writing a value per key as a tape into the result's arena.
        let values = unsafe { Strings::exported(values, keys.len())? };
        Ok(Page { keys, values })
    }

    /// Pulls a page of keys into `arena`, with their values into `values` unless it is null.
    fn pull<'arena>(
        self,
        wanted: usize,
        arena: &'arena mut Arena<'_>,
        values: *mut ustore_strings_view_t,
    ) -> Result<&'arena [Key]> {
        let mut keys: *const ustore_key_t = ptr::null();
        let mut written: ustore_size_t = 0;
        let mut outcome = ustore_outcome_t::default();
        let mut arguments = ffi::ustore_blobs_cursor_next_t {
            cursor: self.cursor.handle,
            database: self.cursor.database,
            executor: executor_handle(self.executor),
            outcome: &mut outcome,
            completion: ustore_completion_t::Blocking,
            keys: &mut keys,
            values,
            written: &mut written,
            arena: arena.handle,
            wanted: wanted as ustore_size_t,
            progress: lowered_progress(&None, 0),
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_blobs_cursor_next(&mut arguments) };
        check(outcome)?;
        arena.host()?;
        // SAFETY: a successful pull wrote `written` keys into the arena the result views.
        Ok(unsafe { exported_slice(keys, written as usize) })
    }
}

impl Drop for Cursor<'_> {
    fn drop(&mut self) {
        // SAFETY: the handle came from a successful init, or is the null a failed one leaves, which the free ignores,
        // and is freed once, giving back the holds the cursor kept.
        unsafe { ffi::ustore_blobs_cursor_free(self.handle) };
    }
}

/// The keys one pull of a [`Cursor`] handed out, with their values on one tape in the arena; see
/// [`Cursor::next_pairs`].
#[derive(Clone, Copy, Debug)]
pub struct Page<'arena> {
    keys: &'arena [Key],
    values: Strings<'arena>,
}

impl<'arena> Page<'arena> {
    /// The page of `keys` and their `values`, as every pull of keys with values answers.
    pub(crate) fn new(keys: &'arena [Key], values: Strings<'arena>) -> Self {
        Page { keys, values }
    }

    /// The keys of the page, in their order.
    pub fn keys(&self) -> &'arena [Key] {
        self.keys
    }

    /// The value of the key at `index`, or `None` past the end of the page.
    pub fn get(&self, index: usize) -> Option<&'arena [u8]> {
        self.values.get(index)
    }

    /// Every value of the page on the one tape the pull exported, without a copy.
    pub fn tape(&self) -> Tape<'arena> {
        self.values.tape()
    }
}

// endregion: Cursors

// region: Tests

#[cfg(test)]
mod tests {
    use std::ops::ControlFlow;
    use std::sync::atomic::{AtomicUsize, Ordering};

    use super::*;
    use crate::db::{
        Admission, CollectionID, Collections, Database, DropMode, Executor, ExecutorForRAMConfig, Modality,
        PatternKind, Predicate, RAMOptions, Residency, SaveConfig, ScanDirection, Status, UUID,
    };
    use crate::testing::{block_on, created, key, keys};

    /// A database whose blobs collection holds `alpha`, `beta` and `gamma` under the keys one, two and three.
    fn populated() -> (Database, CollectionID, Arena<'static>) {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let entries = [Entry::new(key(1), b"alpha"), Entry::new(key(2), b"beta"), Entry::new(key(3), b"gamma")];
        database.head().write(blobs, &entries, Durability::Buffered).unwrap();
        (database, blobs, Arena::new().unwrap())
    }

    /// A tape holding `values` in order.
    fn tape<const COUNT: usize>(values: [&[u8]; COUNT]) -> BytesTape<u64> {
        values.into_iter().collect()
    }

    #[test]
    fn batches_write_and_read_back_in_order() {
        let (database, blobs, mut arena) = populated();
        let values = database.head().read(blobs, keys([3, 1, 2]), &mut arena).unwrap();
        assert_eq!(values.len(), 3);
        assert!(!values.is_empty());
        let read: Vec<Option<&[u8]>> = values.iter().collect();
        assert_eq!(read, vec![Some(b"gamma".as_slice()), Some(b"alpha".as_slice()), Some(b"beta".as_slice())]);
        // A key past the batch is absent rather than a panic.
        assert_eq!(values.get(3), None);
        // The rows also walk backwards, know their count, and serve a `for` loop over a reference.
        assert_eq!(values.iter().len(), 3);
        assert_eq!(values.iter().next_back(), Some(Some(b"beta".as_slice())));
        let mut lengths = 0;
        for value in &values {
            lengths += value.map_or(0, <[u8]>::len);
        }
        assert_eq!(lengths, "gammaalphabeta".len());
    }

    #[test]
    fn reads_report_a_missing_key_apart_from_an_empty_value() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        let blobs = created(&database, Modality::Blobs);
        let entries = [Entry::new(key(1), b"")];
        database.head().write(blobs, &entries, Durability::Buffered).unwrap();

        let values = database.head().read(blobs, keys([1, 2]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"".as_slice()), "an empty value is present");
        assert_eq!(values.get(1), None, "a key nobody wrote is missing");
    }

    #[test]
    fn empty_batches_change_and_answer_nothing() {
        let (database, blobs, mut arena) = populated();
        let head = database.head();
        head.write(blobs, &[], Durability::Buffered).unwrap();
        head.write(blobs, ([], tape([])), Durability::Buffered).unwrap();
        head.remove(blobs, [], Durability::Buffered).unwrap();
        assert!(head.contains(blobs, &[], &mut arena).unwrap().is_empty());
        let values = head.read(blobs, [], &mut arena).unwrap();
        assert!(values.is_empty());
        assert_eq!(values.get(0), None);
        assert!(values.tape().is_empty() && values.presences().is_empty());
    }

    #[test]
    fn removals_take_every_key_they_name() {
        let (database, blobs, mut arena) = populated();
        database.head().remove(blobs, keys([1, 3]), Durability::Buffered).unwrap();
        let values = database.head().read(blobs, keys([1, 2, 3]), &mut arena).unwrap();
        assert_eq!(values.get(0), None);
        assert_eq!(values.get(1), Some(b"beta".as_slice()));
        assert_eq!(values.get(2), None);
    }

    #[test]
    fn tapes_of_either_width_write_a_value_per_key() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        let blobs = created(&database, Modality::Blobs);
        database.head().write(blobs, (keys([1, 2, 3]), tape([b"alpha", b"", b"gamma"])), Durability::Buffered).unwrap();
        let narrow: BytesTape<u32> = [b"delta".as_slice()].into_iter().collect();
        database.head().write(blobs, (keys([4]), narrow), Durability::Buffered).unwrap();

        // A read whose bytes fit in 4 GiB answers a tape of 32-bit offsets.
        let values = database.head().read(blobs, keys([1, 2, 3, 4]), &mut arena).unwrap();
        let read: Vec<Option<&[u8]>> = values.iter().collect();
        assert_eq!(read, [Some(b"alpha".as_slice()), Some(b""), Some(b"gamma"), Some(b"delta")]);
        assert!(matches!(values.tape(), Tape::U32(tape) if tape.len() == 4));

        let failure = database.head().write(blobs, (keys([1, 2]), tape([b"alpha"])), Durability::Buffered).unwrap_err();
        assert_eq!(failure.status, Status::InvalidArgument);
    }

    #[test]
    fn verbs_block_or_defer_on_an_executor() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() }).unwrap();
        let blocking = database.head().on(&executor);
        let deferred = database.head().deferred(&executor);
        let blobs = created(&database, Modality::Blobs);
        let pairs = (keys([1, 2, 3]), tape([b"alpha", b"beta", b"gamma"]));

        deferred.write(blobs, pairs, Durability::Buffered).unwrap().wait().unwrap();
        blocking.remove(blobs, keys([3]), Durability::Buffered).unwrap();
        let removing = deferred.remove(blobs, keys([3]), Durability::Buffered).unwrap();
        let (removed, named) = removing.with_inputs().wait();
        removed.unwrap();
        assert_eq!(named, keys([3]));

        // Reads hold one arena on either view, and each call rewinds it for the next.
        let mut arena = Arena::new_in(&executor, Residency::RAM).unwrap();
        let read = blocking.read(blobs, keys([1, 3]), &mut arena).unwrap();
        assert_eq!(read.get(0), Some(b"alpha".as_slice()));
        let read = deferred.read(blobs, vec![key(2), key(3)], &mut arena).unwrap().wait().unwrap();
        assert_eq!(read.get(0), Some(b"beta".as_slice()));
        assert_eq!(read.get(1), None);

        let scanned = deferred.scan(blobs, key(2), 10, &mut arena).unwrap().wait().unwrap();
        assert_eq!(scanned.keys, &keys([2]));
        assert_eq!(blocking.scan(blobs, key(0), 1, &mut arena).unwrap().keys, &keys([1]));
        let sampled = deferred.sample(blobs, 10, &mut arena).unwrap().wait().unwrap();
        assert_eq!(sampled.len(), 2);
        assert_eq!(blocking.sample(blobs, 1, &mut arena).unwrap().len(), 1);
        let measured = deferred.measure(blobs, key(1)..key(3), &mut arena).unwrap().wait().unwrap();
        assert!(measured.max_cardinality >= measured.min_cardinality);
        let measured = blocking.measure(blobs, key(1)..key(3), &mut arena).unwrap();
        assert!(measured.max_value_bytes >= measured.min_value_bytes);
    }

    /// A call the library refuses hands its buffers back, awaited or waited on, so a retry takes
    /// them as they are, and an accepted one hands back the very same allocations.
    #[test]
    fn a_deferred_write_hands_its_buffers_back() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let deferred = database.head().deferred(&executor);
        let pairs = (vec![key(1), key(2)], tape([b"alpha", b"beta"]));
        let (keys_at, values_at) = (pairs.0.as_ptr(), pairs.1.data_slice().as_ptr());
        let unknown = CollectionID::from(4242u64);

        let refused = deferred.write(unknown, pairs, Durability::Buffered).unwrap().with_inputs();
        let (answer, pairs) = block_on(refused);
        assert_eq!(answer.unwrap_err().status, Status::NotFound);
        let refused = deferred.write(unknown, pairs, Durability::Buffered).unwrap().with_inputs();
        let (answer, pairs) = refused.wait();
        assert_eq!(answer.unwrap_err().status, Status::NotFound);

        let (answer, pairs) = deferred.write(blobs, pairs, Durability::Buffered).unwrap().with_inputs().wait();
        answer.unwrap();
        assert_eq!((pairs.0.as_ptr(), pairs.1.data_slice().as_ptr()), (keys_at, values_at));
        let mut arena = Arena::new().unwrap();
        let read = database.head().read(blobs, &pairs.0, &mut arena).unwrap();
        assert_eq!(read.get(1), Some(b"beta".as_slice()));
    }

    /// A scan or a save hands back the handlers it borrowed for the whole call, so the next one
    /// takes them.
    #[test]
    fn a_deferred_scan_hands_its_handlers_back() {
        let (database, blobs, mut arena) = populated();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let reports: &'static AtomicUsize = Box::leak(Box::default());
        let counting = Box::leak(Box::new(move |_: usize, _: usize| {
            reports.fetch_add(1, Ordering::Relaxed);
            ControlFlow::Continue(())
        }));
        let config = BlobsScanConfig { progress: Some(Progress::new(counting)), ..BlobsScanConfig::from(8) };
        let deferred = database.head().deferred(&executor);
        let (answer, config) = deferred.scan(blobs, key(0), config, &mut arena).unwrap().with_inputs().wait();
        assert!(!answer.unwrap().keys.is_empty());
        assert_eq!(reports.load(Ordering::Relaxed), 1);

        let config = SaveConfig { path: "/nonexistent/ustore/saved", progress: config.progress };
        let snapshot = database.snapshot().unwrap();
        let (answer, config) = snapshot.deferred(&executor).save(config).unwrap().with_inputs().wait();
        assert!(answer.is_err() && config.progress.is_some());
    }

    /// Keys that answer one more of themselves every time they are asked, as a safe `AsRef` may.
    struct Growing(Vec<Key>, std::cell::Cell<usize>);

    impl AsRef<[Key]> for Growing {
        fn as_ref(&self) -> &[Key] {
            self.1.set(self.0.len().min(self.1.get() + 1));
            &self.0[..self.1.get()]
        }
    }

    /// A result spans the keys the library was given, whatever the input answers afterwards.
    #[test]
    fn results_span_the_keys_submitted() {
        let (database, blobs, mut arena) = populated();
        let growing = Growing(keys([1, 2, 3]).to_vec(), std::cell::Cell::new(0));
        let values = database.head().read(blobs, growing, &mut arena).unwrap();
        assert_eq!(values.iter().collect::<Vec<_>>(), [Some(b"alpha".as_slice())]);
    }

    #[test]
    fn a_refused_deferred_call_never_reaches_the_library() {
        let (database, blobs, mut arena) = populated();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        static ONE_ALONE: [CollectionID; 1] = [CollectionID(UUID([0; 16]))];
        let refused = database
            .head()
            .deferred(&executor)
            .read(Collections::Each(&ONE_ALONE), keys([1, 2]), &mut arena)
            .unwrap_err();
        assert_eq!(refused.status, Status::InvalidArgument, "a collection per task");

        let empty = database.head().deferred(&executor).read(blobs, [], &mut arena).unwrap();
        assert!(empty.wait().unwrap().is_empty());
    }

    #[test]
    fn entries_view_what_they_hold() {
        let value = [1u8, 2, 3];
        let entry = Entry::new(key(42), &value);
        assert_eq!(entry.key(), key(42));
        assert_eq!(entry.value(), value.as_slice());
        assert_eq!(Entry::new(key(42), b"").value(), b"".as_slice());
    }

    #[test]
    fn writes_land_in_the_collection_they_name() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        let named = database.collection_create("people", Modality::Blobs).unwrap();
        let other = created(&database, Modality::Blobs);
        let entries = [Entry::new(key(1), b"in the named one")];
        database.head().write(named, &entries, Durability::Buffered).unwrap();

        let there = database.head().read(named, keys([1]), &mut arena).unwrap();
        assert_eq!(there.get(0), Some(b"in the named one".as_slice()));
        let elsewhere = database.head().read(other, keys([1]), &mut arena).unwrap();
        assert_eq!(elsewhere.get(0), None);

        // Dropping the collection takes its contents with it.
        database.collection_drop(named, DropMode::Pairs).unwrap();
        assert_eq!(database.head().read(named, keys([1]), &mut arena).unwrap().get(0), None);
    }

    #[test]
    fn scans_match_patterns_score_weights_and_ask_predicates() {
        let (database, blobs, mut arena) = populated();
        let starting_with_a = Matching { patterns: &["^a"], ..Matching::default() };
        let matched = database
            .head()
            .scan(blobs, key(0), BlobsScanConfig { matching: starting_with_a, ..BlobsScanConfig::from(8) }, &mut arena)
            .unwrap();
        assert_eq!(matched.keys, &keys([1]));
        assert!(matched.scores.is_none());

        let weighted = Matching {
            patterns: &["a"],
            pattern_kind: PatternKind::Substrings,
            weights: Some(&[1.0]),
            ..Matching::default()
        };
        let scored = database
            .head()
            .scan(blobs, key(0), BlobsScanConfig { matching: weighted, ..BlobsScanConfig::from(8) }, &mut arena)
            .unwrap();
        assert_eq!(scored.keys, &keys([1, 2, 3]));
        // "alpha" and "gamma" hold "a" twice, "beta" once, and no length normalization applies
        let expected = |count: f32| count * 2.2 / (count + 1.2);
        assert_eq!(scored.scores, Some([expected(2.0), expected(1.0), expected(2.0)].as_slice()));

        let unpaired = Matching { patterns: &["a", "b"], ..weighted };
        let refused = database
            .head()
            .scan(blobs, key(0), BlobsScanConfig { matching: unpaired, ..BlobsScanConfig::from(8) }, &mut arena)
            .unwrap_err();
        assert_eq!(refused.status, Status::InvalidArgument, "a weight per pattern");

        let asked = AtomicUsize::new(0);
        let only_the_second = |listed: &[Key], admissions: &mut [Admission]| {
            asked.fetch_add(1, Ordering::Relaxed);
            for (admission, listed) in admissions.iter_mut().zip(listed) {
                *admission = if *listed == key(2) { Admission::Admit } else { Admission::Reject };
            }
        };
        let predicated = Matching { predicate: Some(Predicate::batch(&only_the_second)), ..Matching::default() };
        let admitted = database
            .head()
            .scan(blobs, key(0), BlobsScanConfig { matching: predicated, ..BlobsScanConfig::from(2) }, &mut arena)
            .unwrap();
        assert_eq!(admitted.keys, &keys([2]));
        assert_eq!(asked.load(Ordering::Relaxed), 2, "an expensive predicate is asked once per page");

        let second = |listed: Key| listed == key(2);
        let each = Matching { predicate: Some(Predicate::each(&second)), ..Matching::default() };
        let admitted = database
            .head()
            .scan(blobs, key(0), BlobsScanConfig { matching: each, ..BlobsScanConfig::from(2) }, &mut arena)
            .unwrap();
        assert_eq!(admitted.keys, &keys([2]));

        let unbalanced = Matching { patterns: &["("], ..Matching::default() };
        let refused = database
            .head()
            .scan(blobs, key(0), BlobsScanConfig { matching: unbalanced, ..BlobsScanConfig::from(8) }, &mut arena)
            .unwrap_err();
        assert_eq!(refused.status, Status::InvalidArgument);
    }

    #[test]
    fn scans_walk_in_key_order_and_paginate() {
        let (database, blobs, mut arena) = populated();
        let first_page = database.head().scan(blobs, key(0), 2, &mut arena).unwrap().keys;
        assert_eq!(first_page, &keys([1, 2]));

        let resume = first_page[first_page.len() - 1].next();
        let second_page = database.head().scan(blobs, resume, 2, &mut arena).unwrap().keys;
        assert_eq!(second_page, &keys([3]));

        // A walk starting past the last key finds nothing.
        assert!(database.head().scan(blobs, key(99), 2, &mut arena).unwrap().keys.is_empty());

        // A descending walk starts at the largest key and stops before its end.
        let descending = KeyRange { start: None, end: Some(key(1)), direction: ScanDirection::Descending };
        let found = database.head().scan(blobs, descending, 8, &mut arena).unwrap().keys;
        assert_eq!(found, &keys([3, 2]));
    }

    #[test]
    fn values_read_in_slices_and_ranges_remove_at_once() {
        let (database, blobs, mut arena) = populated();
        let head = database.head();
        let sliced = head.read_slices(blobs, keys([1, 3]), 1..3, &mut arena).unwrap();
        assert_eq!((sliced.get(0), sliced.get(1)), (Some(b"lp".as_slice()), Some(b"am".as_slice())));
        head.remove_range(blobs, key(1)..key(3), Durability::Buffered).unwrap();
        let left = head.scan(blobs, key(0), 8, &mut arena).unwrap().keys;
        assert_eq!(left, &keys([3]));
    }

    #[test]
    fn scans_wanting_nothing_walk_nothing() {
        let (database, blobs, mut arena) = populated();
        let found = database.head().scan(blobs, key(0), 0, &mut arena).unwrap().keys;
        assert!(found.is_empty());
    }

    #[test]
    fn cursors_resume_past_the_last_key_until_a_short_page() {
        let (database, blobs, mut arena) = populated();
        let head = database.head();
        let mut cursor = head.cursor(blobs, key(0), Matching::default()).unwrap();
        let page = cursor.next_pairs(2, &mut arena).unwrap();
        assert_eq!(page.keys(), &keys([1, 2]));
        let values = (page.get(0), page.get(1), page.get(2));
        assert_eq!(values, (Some(b"alpha".as_slice()), Some(b"beta".as_slice()), None));

        // A key written behind the walk is never handed out, and one written ahead of it is.
        let late = [Entry::new(key(0), b"behind"), Entry::new(key(4), b"ahead")];
        head.write(blobs, &late, Durability::Buffered).unwrap();
        assert_eq!(cursor.next(2, &mut arena).unwrap(), &keys([3, 4]));

        // A page shorter than wanted exhausts the walk for good.
        assert!(cursor.next(2, &mut arena).unwrap().is_empty());
        let later = [Entry::new(key(5), b"later")];
        head.write(blobs, &later, Durability::Buffered).unwrap();
        assert!(cursor.next(2, &mut arena).unwrap().is_empty());
    }

    #[test]
    fn cursors_read_through_the_snapshot_they_were_opened_at() {
        let (database, blobs, mut arena) = populated();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let snapshot = database.snapshot().unwrap();
        let mut cursor = snapshot.on(&executor).cursor(blobs, key(0), Matching::default()).unwrap();
        database.head().remove(blobs, keys([2]), Durability::Buffered).unwrap();

        let page = cursor.on(&executor).next_pairs(10, &mut arena).unwrap();
        assert_eq!(page.keys(), &keys([1, 2, 3]));
        assert_eq!(page.get(1), Some(b"beta".as_slice()));
        assert!(matches!(page.tape(), Tape::U32(tape) if tape.len() == 3));
    }

    #[test]
    fn samples_draw_from_what_the_collection_holds() {
        let (database, blobs, mut arena) = populated();
        let drawn = database.head().sample(blobs, 2, &mut arena).unwrap();
        assert_eq!(drawn.len(), 2);
        for drawn_key in drawn {
            assert!((key(1)..=key(3)).contains(drawn_key), "{drawn_key} is not one of the written keys");
        }
    }

    #[test]
    fn measurements_bound_what_a_range_holds() {
        let (database, blobs, mut arena) = populated();
        let measured = database.head().measure(blobs, key(1)..key(3), &mut arena).unwrap();
        assert!(measured.min_cardinality <= 3 && measured.max_cardinality >= measured.min_cardinality);
        assert!(measured.max_value_bytes >= measured.min_value_bytes);
        assert!(measured.max_space_usage >= measured.min_space_usage);
    }

    #[test]
    fn one_batch_spans_several_collections() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        let people = database.collection_create("people", Modality::Blobs).unwrap();
        let places = database.collection_create("places", Modality::Blobs).unwrap();

        let entries = [Entry::new(key(1), b"Ada"), Entry::new(key(1), b"Kent")];
        let written = [people, places];
        database.head().write(written.as_slice(), &entries, Durability::Buffered).unwrap();

        let values = database.head().read(Collections::Each(&written), keys([1, 1]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"Ada".as_slice()));
        assert_eq!(values.get(1), Some(b"Kent".as_slice()));

        // One collection for the whole batch is the same call with the ergonomic argument.
        let inside = database.head().read(people, keys([1]), &mut arena).unwrap();
        assert_eq!(inside.get(0), Some(b"Ada".as_slice()));

        database.head().remove(written.as_slice(), keys([1, 1]), Durability::Buffered).unwrap();
        let removed = database.head().read(Collections::Each(&written), keys([1, 1]), &mut arena).unwrap();
        assert_eq!((removed.get(0), removed.get(1)), (None, None));
    }

    #[test]
    fn a_batch_of_collections_matches_the_batch_of_tasks() {
        let (database, blobs, mut arena) = populated();
        let one = [blobs];
        let failure = database.head().read(Collections::Each(&one), keys([1, 2]), &mut arena).unwrap_err();
        assert_eq!(failure.status, Status::InvalidArgument);

        let entries = [Entry::new(key(1), b"alpha"), Entry::new(key(2), b"beta")];
        let failure = database.head().write(Collections::Each(&one), &entries, Durability::Buffered).unwrap_err();
        assert_eq!(failure.status, Status::InvalidArgument);
    }

    #[test]
    fn an_unknown_collection_is_refused() {
        let (database, _, mut arena) = populated();
        // Every call resolves its collections first, so an identifier nobody created reaches nothing.
        let failure = database.head().read(CollectionID::from(4242u64), keys([1]), &mut arena).unwrap_err();
        assert_eq!(failure.status, Status::NotFound);

        let failure = database.collection_drop(CollectionID::from(4242u64), DropMode::Collection).unwrap_err();
        assert_eq!(failure.status, Status::NotFound);
    }
}

// endregion: Tests
