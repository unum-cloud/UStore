//! Databases, views, transactions, snapshots, arenas and executors - the Rust twin of `c/ustore/types.h` and
//! `c/ustore/db.h`.
//!
//! Every call addresses exactly one view of the data: the head of the database, a transaction, or a
//! snapshot. [`On`] is that view, so a call naming two cannot be spelled here, and its parent type
//! names which one it is, so a verb only one of them serves, such as a commit, a collection drop or
//! a write, cannot be spelled on the others. Results land in an [`Arena`] an executor makes and the
//! next call reuses, which is why a call holds it through `&mut` and every exported result views
//! it.
//!
//! The view also chooses how its verbs complete: every verb of an [`On`] blocks and answers what
//! its call produced, while the same verb of a [`DeferredOn`] submits the call to an [`Executor`]
//! and answers a [`Deferred`] at once.
//!
//! File: rust/db.rs
//! Author: Ash Vardanian
//! Date: September 16, 2026

use std::borrow::BorrowMut;
use std::cell::UnsafeCell;
use std::ffi::{CStr, c_char, c_void};
use std::fmt;
use std::future::Future;
use std::iter::FusedIterator;
use std::marker::{PhantomData, PhantomPinned};
use std::mem::{ManuallyDrop, MaybeUninit};
use std::ops::{ControlFlow, Range};
use std::pin::{Pin, pin};
use std::ptr;
use std::str::FromStr;
use std::task::{Context, Poll};

use stringtape::{BytesTape, BytesTapeViewU32, BytesTapeViewU64, CharsTape};

use self::sealed::Handles;
use crate::docs::{Column, KeyedBy};
use crate::graph::{Edge, Roles};

// region: Raw Declarations

/// One-to-one mirror of `c/ustore/types.h` and `c/ustore/db.h`.
pub(crate) mod ffi {
    #![allow(non_camel_case_types)]

    use std::ffi::{c_char, c_int, c_void};
    use std::fmt;
    use std::ptr;

    /// The opaque structs the C ABI hands out pointers to, which Rust never reads through.
    #[repr(C)]
    pub struct ustore_database_handle_t {
        _private: [u8; 0],
    }
    #[repr(C)]
    pub struct ustore_transaction_handle_t {
        _private: [u8; 0],
    }
    #[repr(C)]
    pub struct ustore_snapshot_handle_t {
        _private: [u8; 0],
    }
    #[repr(C)]
    pub struct ustore_view_handle_t {
        _private: [u8; 0],
    }
    #[repr(C)]
    pub struct ustore_arena_handle_t {
        _private: [u8; 0],
    }
    #[repr(C)]
    pub struct ustore_executor_handle_t {
        _private: [u8; 0],
    }

    pub type ustore_database_t = *mut ustore_database_handle_t;
    pub type ustore_transaction_t = *mut ustore_transaction_handle_t;
    pub type ustore_snapshot_t = *mut ustore_snapshot_handle_t;
    pub type ustore_view_t = *mut ustore_view_handle_t;
    pub type ustore_arena_t = *mut ustore_arena_handle_t;
    pub type ustore_executor_t = *mut ustore_executor_handle_t;

    // The public identifiers and choices are `#[repr(C)]` twins of what the header declares, so the ABI names them
    pub type ustore_collection_id_t = super::CollectionID;
    pub type ustore_durability_t = super::Durability;
    pub type ustore_watch_t = super::Watch;
    pub type ustore_mood_t = super::Mood;
    pub type ustore_gds_t = super::GDS;
    pub type ustore_scan_direction_t = super::ScanDirection;
    pub type ustore_scan_mode_t = super::ScanMode;
    pub type ustore_key_t = super::Key;
    pub type ustore_byte_t = u8;
    pub type ustore_length_t = u64;
    pub type ustore_size_t = u64;
    pub type ustore_octet_t = u8;
    pub type ustore_stamp_t = u64;

    /// The `ustore_drop_mode_t`, `ustore_capabilities_t`, `ustore_isolation_t`,
    /// `ustore_nvme_class_t`, `ustore_engine_t`, `ustore_modality_t`, `ustore_continuation_t` and
    /// `ustore_strings_layout_t` enumerations, each of which lowers to the platform `int`.
    pub type ustore_enum_t = c_int;

    /// A run of bytes the caller keeps and its length, never null-terminated.
    #[repr(C)]
    #[derive(Clone, Copy, Debug)]
    pub struct ustore_bytes_view_t {
        pub data: *const u8,
        pub length: ustore_size_t,
    }

    impl Default for ustore_bytes_view_t {
        fn default() -> Self {
            ustore_bytes_view_t { data: ptr::null(), length: 0 }
        }
    }

    impl From<&[u8]> for ustore_bytes_view_t {
        fn from(bytes: &[u8]) -> Self {
            ustore_bytes_view_t { data: bytes.as_ptr(), length: bytes.len() as ustore_size_t }
        }
    }

    /// The shape `ustore_keys_view_t`, `ustore_collections_view_t` and every other typed strided view shares: one
    /// element per task, `stride` bytes apart, where a zero stride repeats the first.
    #[repr(C)]
    #[derive(Clone, Copy, Debug)]
    pub struct ustore_strided_view_t<Element> {
        pub data: *const Element,
        pub stride: ustore_size_t,
    }

    impl<Element> ustore_strided_view_t<Element> {
        /// The run of `elements` packed one after another, null for none, as a write refuses an
        /// address for no tasks.
        pub fn packed(elements: &[Element]) -> Self {
            let data = if elements.is_empty() { ptr::null() } else { elements.as_ptr() };
            ustore_strided_view_t { data, stride: size_of::<Element>() as ustore_size_t }
        }

        /// The run repeating `element` for every task.
        pub fn repeated(element: &Element) -> Self {
            ustore_strided_view_t { data: element, stride: 0 }
        }

        /// The run of one `Element` inside each of `records`, starting at `first` inside the first record.
        pub fn inside<Record>(first: &Element) -> Self {
            ustore_strided_view_t { data: first, stride: size_of::<Record>() as ustore_size_t }
        }
    }

    impl<Element> Default for ustore_strided_view_t<Element> {
        fn default() -> Self {
            ustore_strided_view_t { data: ptr::null(), stride: 0 }
        }
    }

    pub type ustore_keys_view_t = ustore_strided_view_t<ustore_key_t>;
    pub type ustore_collections_view_t = ustore_strided_view_t<ustore_collection_id_t>;
    pub type ustore_lengths_view_t = ustore_strided_view_t<ustore_length_t>;

    /// Writes the views of the strings at `indices` into `views`, for a batch no tape holds.
    pub type ustore_strings_get_t = unsafe extern "C" fn(
        handle: *const c_void,
        indices: *const ustore_size_t,
        count: ustore_size_t,
        views: *mut ustore_bytes_view_t,
    );

    pub const USTORE_STRINGS_LAYOUT_U32_TAPE_K: ustore_enum_t = 0;
    pub const USTORE_STRINGS_LAYOUT_U64_TAPE_K: ustore_enum_t = 1;
    pub const USTORE_STRINGS_LAYOUT_ACCESSOR_K: ustore_enum_t = 2;

    /// The accessor of a `ustore_strings_layout_accessor_k` batch.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ustore_strings_accessor_t {
        pub get: Option<ustore_strings_get_t>,
        pub handle: *const c_void,
    }

    /// The tape of a `ustore_strings_layout_u32_tape_k` or a `ustore_strings_layout_u64_tape_k`
    /// batch.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ustore_strings_tape_t<Offset> {
        pub data: *const u8,
        pub offsets: *const Offset,
    }

    /// The `data` union of `ustore_strings_view_t`, read through the member its `layout` names.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub union ustore_strings_data_t {
        pub accessor: ustore_strings_accessor_t,
        pub u32_tape: ustore_strings_tape_t<u32>,
        pub u64_tape: ustore_strings_tape_t<u64>,
    }

    /// A ragged batch of byte strings in one of three layouts, where a zeroed view stands for an input's default.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ustore_strings_view_t {
        pub layout: ustore_enum_t,
        pub data: ustore_strings_data_t,
    }

    impl ustore_strings_view_t {
        /// The strings of an Arrow tape of 32-bit offsets.
        pub fn u32_tape(data: *const u8, offsets: *const u32) -> Self {
            ustore_strings_view_t {
                layout: USTORE_STRINGS_LAYOUT_U32_TAPE_K,
                data: ustore_strings_data_t { u32_tape: ustore_strings_tape_t { data, offsets } },
            }
        }

        /// The strings of an Arrow tape of 64-bit offsets.
        pub fn u64_tape(data: *const u8, offsets: *const u64) -> Self {
            ustore_strings_view_t {
                layout: USTORE_STRINGS_LAYOUT_U64_TAPE_K,
                data: ustore_strings_data_t { u64_tape: ustore_strings_tape_t { data, offsets } },
            }
        }

        /// The strings `get` finds in `handle`.
        pub fn accessor(get: ustore_strings_get_t, handle: *const c_void) -> Self {
            ustore_strings_view_t {
                layout: USTORE_STRINGS_LAYOUT_ACCESSOR_K,
                data: ustore_strings_data_t { accessor: ustore_strings_accessor_t { get: Some(get), handle } },
            }
        }
    }

    impl Default for ustore_strings_view_t {
        fn default() -> Self {
            ustore_strings_view_t::u32_tape(ptr::null(), ptr::null())
        }
    }

    impl fmt::Debug for ustore_strings_view_t {
        fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
            write!(formatter, "ustore_strings_view_t({})", self.layout)
        }
    }

    // SAFETY: a view addresses an input or an output of the call that holds it, which moves between threads with
    // the call, and its accessor reads nothing but what its handle addresses.
    unsafe impl Send for ustore_strings_view_t {}

    /// The `ustore_status_t` a call stores, kept as its integer, since a value no variant of a Rust enum names is
    /// undefined behavior to read.
    #[repr(transparent)]
    #[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
    pub struct ustore_status_t(pub c_int);

    impl ustore_status_t {
        pub const SUCCESS: ustore_status_t = ustore_status_t(0);
        pub const DEFERRED: ustore_status_t = ustore_status_t(1);
    }

    /// The outcome of one call: a status, and a static message that is null exactly on success.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ustore_outcome_t {
        pub status: ustore_status_t,
        pub message: *const c_char,
    }

    impl Default for ustore_outcome_t {
        fn default() -> Self {
            ustore_outcome_t { status: ustore_status_t::SUCCESS, message: core::ptr::null() }
        }
    }

    /// Whether a call returns final or once submitted.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub enum ustore_completion_t {
        Blocking = 0,
        Deferred = 1,
    }

    /// A progress callback answering a `ustore_continuation_t`.
    pub type ustore_progress_callback_t =
        Option<unsafe extern "C" fn(ustore_size_t, ustore_size_t, *mut c_void) -> ustore_enum_t>;

    /// A progress callback, the state handed to it and the reports it hears at most, where zero
    /// steps mean ten.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct ustore_progress_t {
        pub callback: ustore_progress_callback_t,
        pub state: *mut c_void,
        pub steps: ustore_size_t,
    }

    /// Patterns a scan keeps the values or strings matching, where a zeroed structure matches everything.
    #[repr(C)]
    #[derive(Clone, Copy, Debug)]
    pub struct ustore_patterns_t {
        pub patterns: ustore_strings_view_t,
        pub count: ustore_size_t,
        pub kind: ustore_enum_t,
        pub sensitivity: ustore_enum_t,
        pub weights: *const f32,
    }

    impl Default for ustore_patterns_t {
        fn default() -> Self {
            ustore_patterns_t {
                patterns: ustore_strings_view_t::default(),
                count: 0,
                kind: 0,
                sensitivity: 0,
                weights: ptr::null(),
            }
        }
    }

    /// A predicate admitting or rejecting a page of listed keys, writing one `ustore_admission_t` per key.
    pub type ustore_predicate_callback_t =
        Option<unsafe extern "C" fn(*const ustore_key_t, *mut ustore_enum_t, ustore_size_t, *mut c_void)>;

    /// The caller's verdict on the keys a scan lists, where a null callback admits every key.
    #[repr(C)]
    #[derive(Clone, Copy, Debug)]
    pub struct ustore_predicate_t {
        pub callback: ustore_predicate_callback_t,
        pub state: *mut c_void,
        pub cost: ustore_enum_t,
    }

    impl Default for ustore_predicate_t {
        fn default() -> Self {
            ustore_predicate_t { callback: None, state: ptr::null_mut(), cost: 0 }
        }
    }

    pub const USTORE_CONTINUE_K: ustore_enum_t = 0;
    pub const USTORE_CANCEL_K: ustore_enum_t = 1;

    pub const USTORE_CAPABILITIES_TRANSACTIONS_K: ustore_enum_t = 1;

    #[repr(C)]
    pub struct ustore_changes_cursor_handle_t {
        _private: [u8; 0],
    }

    pub type ustore_changes_cursor_t = *mut ustore_changes_cursor_handle_t;

    #[repr(C)]
    pub struct ustore_changes_cursor_init_t {
        pub cursor: *mut ustore_changes_cursor_t,
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub collection: ustore_collection_id_t,
        pub since_stamp: ustore_stamp_t,
    }

    #[repr(C)]
    pub struct ustore_changes_cursor_next_t {
        pub cursor: ustore_changes_cursor_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub wanted: ustore_size_t,
        pub count: *mut ustore_size_t,
        pub keys: *mut *const ustore_key_t,
        pub stamps: *mut *const ustore_stamp_t,
        pub kinds: *mut *const ustore_enum_t,
        pub values: *mut ustore_strings_view_t,
        pub arena: ustore_arena_t,
    }
    pub const USTORE_CAPABILITIES_SNAPSHOTS_K: ustore_enum_t = 4;
    pub const USTORE_CAPABILITIES_SAVES_SNAPSHOTS_K: ustore_enum_t = 8;

    #[repr(C)]
    pub struct ustore_ram_options_t {
        pub memory_domains: *const i32,
        pub memory_domains_count: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_executor_for_ram_t {
        pub executor: *mut ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub ram: ustore_ram_options_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub threads: ustore_size_t,
        pub scratch_limit: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_nvme_options_t {
        pub queue_depth: ustore_size_t,
        pub request_buffer_bytes: ustore_size_t,
        pub request_buffers_count: ustore_size_t,
        pub stream_buffer_bytes: ustore_size_t,
        pub stream_buffers_count: ustore_size_t,
        pub paths: *const ustore_bytes_view_t,
        pub paths_count: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_executor_for_nvme_t {
        pub executor: *mut ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub nvme: ustore_nvme_options_t,
        pub ram: ustore_ram_options_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub threads: ustore_size_t,
        pub nvme_class: ustore_enum_t,
        pub scratch_limit: ustore_size_t,
    }

    #[derive(Clone, Copy)]
    #[repr(C)]
    pub struct ustore_gpu_device_t {
        pub vendor: ustore_enum_t,
        pub vendor_ordinal: u32,
        pub gpu_class: ustore_enum_t,
        pub compute_units: u32,
        pub memory_bytes: u64,
        pub name: [c_char; 64],
    }

    #[repr(C)]
    pub struct ustore_gpu_devices_t {
        pub outcome: *mut ustore_outcome_t,
        pub devices: *mut ustore_gpu_device_t,
        pub devices_capacity: ustore_size_t,
        pub devices_count: *mut ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_vram_options_t {
        pub devices: *const i32,
        pub devices_count: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_executor_for_vram_t {
        pub executor: *mut ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub vram: ustore_vram_options_t,
        pub gpu_class_ceiling: ustore_enum_t,
        pub streams: *const *mut c_void,
        pub scratch_limit: ustore_size_t,
        pub gds: ustore_gds_t,
    }

    #[repr(C)]
    pub struct ustore_executor_drain_t {
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub mood: ustore_mood_t,
    }

    #[repr(C)]
    pub struct ustore_arena_init_t {
        pub arena: *mut ustore_arena_t,
        pub executor: ustore_executor_t,
        pub residency: ustore_enum_t,
        pub outcome: *mut ustore_outcome_t,
    }

    #[repr(C)]
    #[derive(Debug)]
    pub struct ustore_data_directory_t {
        pub path: ustore_bytes_view_t,
        pub max_bytes: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_database_init_ram_t {
        pub database: *mut ustore_database_t,
        pub outcome: *mut ustore_outcome_t,
        pub isolation: ustore_enum_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub memory_limit: ustore_size_t,
        pub commit_conflicts_limit: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_database_open_ram_t {
        pub database: *mut ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub directory: ustore_bytes_view_t,
        pub isolation: ustore_enum_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub memory_limit: ustore_size_t,
        pub commit_conflicts_limit: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_database_open_rocksdb_t {
        pub database: *mut ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub directory: ustore_bytes_view_t,
        pub data_directories: *const ustore_data_directory_t,
        pub data_directories_count: ustore_size_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub memory_limit: ustore_size_t,
        pub background_threads: ustore_size_t,
    }

    /// The header declares the same members under a second name.
    pub type ustore_database_view_rocksdb_t = ustore_database_open_rocksdb_t;

    #[repr(C)]
    pub struct ustore_database_open_leveldb_t {
        pub database: *mut ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub directory: ustore_bytes_view_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub memory_limit: ustore_size_t,
        pub background_threads: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_database_open_nvme_t {
        pub database: *mut ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub directory: ustore_bytes_view_t,
        pub data_directories: *const ustore_data_directory_t,
        pub data_directories_count: ustore_size_t,
        pub compactions: ustore_executor_t,
        pub memory_limit: ustore_size_t,
        pub transaction_max_bytes: ustore_size_t,
        pub transaction_max_deltas: ustore_size_t,
        pub collection_concurrency_limit: ustore_size_t,
        pub collection_cache_limit: ustore_size_t,
        pub collection_memory_runs_max_bytes: ustore_size_t,
        pub collection_memory_runs_max_deltas: ustore_size_t,
        pub collection_level_enlarge_factor: ustore_size_t,
        pub collection_value_size: ustore_size_t,
        pub collection_value_max_size: ustore_size_t,
        pub cpu_class_ceiling: ustore_enum_t,
        pub commit_conflicts_limit: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_database_view_nvme_t {
        pub database: *mut ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub directory: ustore_bytes_view_t,
        pub data_directories: *const ustore_data_directory_t,
        pub data_directories_count: ustore_size_t,
        pub memory_limit: ustore_size_t,
        pub collection_concurrency_limit: ustore_size_t,
        pub collection_cache_limit: ustore_size_t,
        pub cpu_class_ceiling: ustore_enum_t,
    }

    #[repr(C)]
    #[derive(Default)]
    pub struct ustore_database_description_t {
        pub capabilities: ustore_enum_t,
        pub engine: ustore_enum_t,
        pub isolation: ustore_enum_t,
        pub cpu_class: ustore_enum_t,
        pub keys: ustore_size_t,
        pub memory_bytes: ustore_size_t,
        pub disk_bytes: ustore_size_t,
        pub unpinned_staging_bytes: ustore_size_t,
        pub requests_across_registered_slots: ustore_size_t,
        pub commit_conflicts_limit: ustore_size_t,
    }

    #[repr(C)]
    pub struct ustore_database_describe_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub description: *mut ustore_database_description_t,
    }

    #[repr(C)]
    pub struct ustore_database_clear_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub mode: ustore_enum_t,
    }

    #[repr(C)]
    pub struct ustore_database_compact_plan_handle_t {
        _private: [u8; 0],
    }
    pub type ustore_database_compact_plan_t = *mut ustore_database_compact_plan_handle_t;
    pub type ustore_phase_progress_t = super::PhaseProgress;

    #[repr(C)]
    pub struct ustore_database_compact_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub progress: ustore_progress_t,
        pub plan: *mut ustore_database_compact_plan_t,
        pub phase: *mut ustore_phase_progress_t,
    }

    #[repr(C)]
    pub struct ustore_database_flush_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
    }

    #[repr(C)]
    pub struct ustore_snapshot_init_t {
        pub snapshot: *mut ustore_snapshot_t,
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub read_stamp: *mut ustore_stamp_t,
    }

    #[repr(C)]
    pub struct ustore_snapshot_save_t {
        pub snapshot: ustore_snapshot_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub path: ustore_bytes_view_t,
        pub progress: ustore_progress_t,
    }

    #[repr(C)]
    pub struct ustore_collection_list_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub snapshot: ustore_snapshot_t,
        pub collections: *mut *const ustore_collection_id_t,
        pub modalities: *mut *const ustore_enum_t,
        pub names: *mut ustore_strings_view_t,
        pub written: *mut ustore_size_t,
        pub arena: ustore_arena_t,
    }

    #[repr(C)]
    pub struct ustore_collection_create_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub name: ustore_bytes_view_t,
        pub modality: ustore_enum_t,
        pub collection: *mut ustore_collection_id_t,
    }

    #[repr(C)]
    pub struct ustore_collection_find_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub snapshot: ustore_snapshot_t,
        pub count: ustore_size_t,
        pub names: ustore_strings_view_t,
        pub presences: *mut *const ustore_octet_t,
        pub collections: *mut *const ustore_collection_id_t,
        pub modalities: *mut *const ustore_enum_t,
        pub arena: ustore_arena_t,
    }

    #[repr(C)]
    pub struct ustore_collection_drop_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub collection: ustore_collection_id_t,
        pub mode: ustore_enum_t,
    }

    #[repr(C)]
    pub struct ustore_transaction_init_t {
        pub transaction: *mut ustore_transaction_t,
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
    }

    #[repr(C)]
    pub struct ustore_transaction_stage_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub transaction: ustore_transaction_t,
        pub read_stamp: *mut ustore_stamp_t,
    }

    #[repr(C)]
    pub struct ustore_transaction_commit_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub transaction: ustore_transaction_t,
        pub commit_stamp: *mut ustore_stamp_t,
        pub durability: ustore_durability_t,
    }

    #[repr(C)]
    pub struct ustore_transaction_rollback_t {
        pub database: ustore_database_t,
        pub executor: ustore_executor_t,
        pub outcome: *mut ustore_outcome_t,
        pub completion: ustore_completion_t,
        pub transaction: ustore_transaction_t,
    }

    unsafe extern "C" {
        pub fn ustore_status_name(status: ustore_status_t) -> *const c_char;
        pub fn ustore_status_from_name(name: ustore_bytes_view_t, status: *mut ustore_status_t) -> ustore_status_t;
        pub fn ustore_outcome_wait(outcome: *mut ustore_outcome_t) -> ustore_status_t;
        pub fn ustore_outcome_status(outcome: *mut ustore_outcome_t) -> ustore_status_t;
        pub fn ustore_version_name() -> *const c_char;
        pub fn ustore_capabilities_compiled(names: *mut c_char, capacity: ustore_size_t) -> ustore_size_t;
        pub fn ustore_capabilities_available(names: *mut c_char, capacity: ustore_size_t) -> ustore_size_t;

        pub fn ustore_mood_name(mood: ustore_enum_t) -> *const c_char;
        pub fn ustore_mood_from_name(name: ustore_bytes_view_t, mood: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_cpu_class_name(cpu_class: ustore_enum_t) -> *const c_char;
        pub fn ustore_cpu_class_from_name(name: ustore_bytes_view_t, cpu_class: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_durability_name(durability: ustore_enum_t) -> *const c_char;
        pub fn ustore_durability_from_name(
            name: ustore_bytes_view_t,
            durability: *mut ustore_enum_t,
        ) -> ustore_status_t;
        pub fn ustore_phase_name(phase: ustore_enum_t) -> *const c_char;
        pub fn ustore_phase_from_name(name: ustore_bytes_view_t, phase: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_watch_name(watch: ustore_enum_t) -> *const c_char;
        pub fn ustore_watch_from_name(name: ustore_bytes_view_t, watch: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_drop_mode_name(drop_mode: ustore_enum_t) -> *const c_char;
        pub fn ustore_drop_mode_from_name(name: ustore_bytes_view_t, drop_mode: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_scan_direction_name(scan_direction: ustore_enum_t) -> *const c_char;
        pub fn ustore_change_kind_name(change_kind: ustore_enum_t) -> *const c_char;
        pub fn ustore_change_kind_from_name(
            name: ustore_bytes_view_t,
            change_kind: *mut ustore_enum_t,
        ) -> ustore_status_t;
        pub fn ustore_scan_direction_from_name(
            name: ustore_bytes_view_t,
            scan_direction: *mut ustore_enum_t,
        ) -> ustore_status_t;
        pub fn ustore_scan_mode_name(scan_mode: ustore_enum_t) -> *const c_char;
        pub fn ustore_scan_mode_from_name(name: ustore_bytes_view_t, scan_mode: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_isolation_name(isolation: ustore_enum_t) -> *const c_char;
        pub fn ustore_isolation_from_name(name: ustore_bytes_view_t, isolation: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_pattern_kind_name(kind: ustore_enum_t) -> *const c_char;
        pub fn ustore_pattern_kind_from_name(name: ustore_bytes_view_t, kind: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_case_sensitivity_name(sensitivity: ustore_enum_t) -> *const c_char;
        pub fn ustore_case_sensitivity_from_name(
            name: ustore_bytes_view_t,
            sensitivity: *mut ustore_enum_t,
        ) -> ustore_status_t;
        pub fn ustore_predicate_cost_name(cost: ustore_enum_t) -> *const c_char;
        pub fn ustore_predicate_cost_from_name(name: ustore_bytes_view_t, cost: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_gds_name(gds: ustore_enum_t) -> *const c_char;
        pub fn ustore_gds_from_name(name: ustore_bytes_view_t, gds: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_residency_name(residency: ustore_enum_t) -> *const c_char;
        pub fn ustore_gpu_vendor_name(vendor: ustore_enum_t) -> *const c_char;
        pub fn ustore_gpu_class_name(gpu_class: ustore_enum_t) -> *const c_char;
        pub fn ustore_gpu_class_from_name(name: ustore_bytes_view_t, gpu_class: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_nvme_class_name(nvme_class: ustore_enum_t) -> *const c_char;
        pub fn ustore_nvme_class_from_name(
            name: ustore_bytes_view_t,
            nvme_class: *mut ustore_enum_t,
        ) -> ustore_status_t;
        pub fn ustore_engine_name(engine: ustore_enum_t) -> *const c_char;
        pub fn ustore_engine_from_name(name: ustore_bytes_view_t, engine: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_modality_name(modality: ustore_enum_t) -> *const c_char;
        pub fn ustore_modality_from_name(name: ustore_bytes_view_t, modality: *mut ustore_enum_t) -> ustore_status_t;
        pub fn ustore_modalities_compiled() -> u64;

        pub fn ustore_executor_for_ram(arguments: *mut ustore_executor_for_ram_t);
        pub fn ustore_executor_for_nvme(arguments: *mut ustore_executor_for_nvme_t);
        pub fn ustore_executor_for_vram(arguments: *mut ustore_executor_for_vram_t);
        pub fn ustore_gpu_devices(arguments: *mut ustore_gpu_devices_t);
        /// Reads a device's position in [`ustore_gpu_devices`] from its name, like "cuda:0".
        pub fn ustore_device_from_name(name: ustore_bytes_view_t, device: *mut i32) -> ustore_status_t;
        pub fn ustore_executor_drain(arguments: *mut ustore_executor_drain_t);
        pub fn ustore_executor_free(executor: ustore_executor_t);

        pub fn ustore_executor_residency(executor: ustore_executor_t) -> ustore_enum_t;

        pub fn ustore_arena_init(arguments: *mut ustore_arena_init_t);
        pub fn ustore_arena_residency(arena: ustore_arena_t) -> ustore_enum_t;
        pub fn ustore_arena_device(arena: ustore_arena_t, device_type: *mut i32, device_id: *mut i64);

        pub fn ustore_database_init_ram(arguments: *mut ustore_database_init_ram_t);
        pub fn ustore_database_open_ram(arguments: *mut ustore_database_open_ram_t);
        pub fn ustore_database_open_rocksdb(arguments: *mut ustore_database_open_rocksdb_t);
        pub fn ustore_database_view_rocksdb(arguments: *mut ustore_database_view_rocksdb_t);
        pub fn ustore_database_open_leveldb(arguments: *mut ustore_database_open_leveldb_t);
        pub fn ustore_database_open_nvme(arguments: *mut ustore_database_open_nvme_t);
        pub fn ustore_database_view_nvme(arguments: *mut ustore_database_view_nvme_t);

        pub fn ustore_database_describe(arguments: *mut ustore_database_describe_t);
        pub fn ustore_database_clear(arguments: *mut ustore_database_clear_t);
        pub fn ustore_database_compact(arguments: *mut ustore_database_compact_t);
        pub fn ustore_database_compact_plan_free(plan: ustore_database_compact_plan_t);
        pub fn ustore_database_flush(arguments: *mut ustore_database_flush_t);

        pub fn ustore_snapshot_init(arguments: *mut ustore_snapshot_init_t);
        pub fn ustore_snapshot_save(arguments: *mut ustore_snapshot_save_t);
        pub fn ustore_snapshot_view(snapshot: ustore_snapshot_t) -> ustore_view_t;

        pub fn ustore_collection_list(arguments: *mut ustore_collection_list_t);
        pub fn ustore_collection_create(arguments: *mut ustore_collection_create_t);
        pub fn ustore_collection_find(arguments: *mut ustore_collection_find_t);
        pub fn ustore_collection_drop(arguments: *mut ustore_collection_drop_t);

        pub fn ustore_transaction_init(arguments: *mut ustore_transaction_init_t);
        pub fn ustore_transaction_view(transaction: ustore_transaction_t, watch: ustore_watch_t) -> ustore_view_t;
        pub fn ustore_transaction_stage(arguments: *mut ustore_transaction_stage_t);
        pub fn ustore_transaction_commit(arguments: *mut ustore_transaction_commit_t);
        pub fn ustore_transaction_rollback(arguments: *mut ustore_transaction_rollback_t);

        pub fn ustore_arena_free(arena: ustore_arena_t);
        pub fn ustore_transaction_free(transaction: ustore_transaction_t);
        pub fn ustore_snapshot_free(snapshot: ustore_snapshot_t);

        pub fn ustore_changes_cursor_init(arguments: *mut ustore_changes_cursor_init_t);
        pub fn ustore_changes_cursor_next(arguments: *mut ustore_changes_cursor_next_t);
        pub fn ustore_changes_cursor_free(cursor: ustore_changes_cursor_t);
        pub fn ustore_database_free(database: ustore_database_t);
    }
}

// endregion: Raw Declarations

// region: Errors

/// What went wrong, in the vocabulary of `ustore_status_t`, whose success is left to `Result`.
///
/// An [`Error`] never holds [`Status::Deferred`], the status of a call not yet final.
#[repr(i32)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
#[non_exhaustive]
pub enum Status {
    /// A deferred call that has not finished; the one status that is never final.
    Deferred = 1,
    /// An allocation could not be satisfied.
    OutOfMemory = 2,
    /// The call would change a database opened read-only, as [`Database::view_rocksdb`] opens one.
    ReadOnly = 6,
    /// A file or directory could not be opened, read, written, or closed.
    IO = 7,
    /// A device could not be selected, or its memory could not be claimed.
    Device = 8,
    /// Stored or supplied data could not be decoded.
    Malformed = 9,
    /// The engine failed in a way no other status names.
    Internal = 10,
    /// A count passed what its word holds, like the views holding one arena's outputs.
    Overflow = 11,
    /// The call needs a database or transaction that was never opened.
    Uninitialized = 12,
    /// The handles or arguments are each well-formed but cannot be joined.
    ConfigMismatch = 13,
    /// The call was refused rather than waited for.
    Contended = 14,
    /// A progress callback stopped the call, which published nothing.
    Cancelled = 15,
    /// The engine or build does not implement what the call asks for.
    Unsupported = 16,
    /// An argument is null, contradicts another one, or holds unaccepted options.
    InvalidArgument = 17,
    /// A snapshot, collection, or document the call addresses does not exist.
    NotFound = 18,
    /// A snapshot, collection, or document the call creates already exists.
    AlreadyExists = 19,
    /// A concurrent writer changed a key this transaction wrote.
    WriteConflict = 20,
    /// A concurrent writer changed a key this transaction read.
    ReadConflict = 21,
    /// A concurrent writer inserted into a range this transaction scanned.
    PhantomConflict = 22,
    /// A hard design ceiling was reached.
    CapacityExhausted = 23,
}

/// Views a static null-terminated string the library owns.
unsafe fn static_string(raw: *const c_char) -> &'static str {
    unsafe {
        if raw.is_null() {
            return "";
        }
        CStr::from_ptr(raw).to_str().unwrap_or("")
    }
}

impl Status {
    /// Lifts the C status word, reading a value this binding has no name for as `Internal`.
    fn from_raw(status: ffi::ustore_status_t) -> std::result::Result<(), Self> {
        let status = match status.0 {
            0 => return Ok(()),
            1 => Status::Deferred,
            2 => Status::OutOfMemory,
            6 => Status::ReadOnly,
            7 => Status::IO,
            8 => Status::Device,
            9 => Status::Malformed,
            11 => Status::Overflow,
            12 => Status::Uninitialized,
            13 => Status::ConfigMismatch,
            14 => Status::Contended,
            15 => Status::Cancelled,
            16 => Status::Unsupported,
            17 => Status::InvalidArgument,
            18 => Status::NotFound,
            19 => Status::AlreadyExists,
            20 => Status::WriteConflict,
            21 => Status::ReadConflict,
            22 => Status::PhantomConflict,
            23 => Status::CapacityExhausted,
            _ => Status::Internal,
        };
        Err(status)
    }

    /// The canonical lowercase spelling the library gives this status, such as "out-of-memory".
    fn name(self) -> &'static str {
        // SAFETY: the library answers a static null-terminated spelling for every value.
        unsafe { static_string(ffi::ustore_status_name(ffi::ustore_status_t(self as ffi::ustore_enum_t))) }
    }
}

impl fmt::Display for Status {
    /// Calls `ustore_status_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(self.name())
    }
}

impl FromStr for Status {
    type Err = Error;

    /// Calls `ustore_status_from_name`, refusing "success", which names no failure.
    fn from_str(text: &str) -> Result<Self> {
        let mut raw = ffi::ustore_status_t(0);
        // SAFETY: the name and the output outlive the call, which reads the name unterminated.
        let read = unsafe { ffi::ustore_status_from_name(text.as_bytes().into(), &mut raw) };
        Status::from_raw(read).map_err(|status| fail(status, "no status is spelled that way"))?;
        match Status::from_raw(raw) {
            Err(status) => Ok(status),
            Ok(()) => Err(fail(Status::InvalidArgument, "no status is spelled that way")),
        }
    }
}

/// A failure the library reported, or the binding caught before the call, with a static message so
/// nothing allocates on the failure path.
#[derive(Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub struct Error {
    /// The identity of the failure, shared with the C ABI.
    pub status: Status,
    /// The detail the status alone cannot hold.
    pub message: &'static str,
}

impl fmt::Display for Error {
    /// Writes the status and then the message, where it says more than the status.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        let status = self.status.name();
        match self.message {
            "" => formatter.write_str(status),
            message if message == status => formatter.write_str(status),
            message => write!(formatter, "{status}: {message}"),
        }
    }
}

impl fmt::Debug for Error {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(formatter, "Error({:?}, {:?})", self.status, self.message)
    }
}

impl std::error::Error for Error {}

/// The result of every fallible call in this crate.
pub type Result<Value> = std::result::Result<Value, Error>;

/// Turns the outcome of a final call into a `Result`.
///
/// It reads the status as plainly as the message beside it, which has no accessor: the blocking call or the
/// `ustore_outcome_wait` before it returned, ordering the final store first, and nothing writes the outcome after.
pub(crate) fn check(outcome: ffi::ustore_outcome_t) -> Result<()> {
    match Status::from_raw(outcome.status) {
        Ok(()) => Ok(()),
        Err(Status::Deferred) => Err(fail(Status::Internal, "the outcome was read before it was final")),
        // SAFETY: a failed call stores a static null-terminated message, or null.
        Err(status) => Err(fail(status, unsafe { static_string(outcome.message) })),
    }
}

/// Reports a failure the binding caught before the call crossed the boundary, under the status the
/// engine would have used had the ABI let it see the same thing.
pub(crate) fn fail(status: Status, message: &'static str) -> Error {
    Error { status, message }
}

/// The canonical spelling the library gives `value` through one of its `ustore_*_name` functions.
pub(crate) fn spelling(
    name: unsafe extern "C" fn(ffi::ustore_enum_t) -> *const c_char,
    value: ffi::ustore_enum_t,
) -> &'static str {
    // SAFETY: every name function answers a static null-terminated spelling, "unrecognized" included.
    unsafe { static_string(name(value)) }
}

/// Reads a spelling back through one of the library's `ustore_*_from_name` functions, which
/// refuse a name they do not know.
pub(crate) fn read_spelling<Value>(
    text: &str,
    from_name: unsafe extern "C" fn(ffi::ustore_bytes_view_t, *mut ffi::ustore_enum_t) -> ffi::ustore_status_t,
    lift: fn(ffi::ustore_enum_t) -> Option<Value>,
) -> Result<Value> {
    let mut value: ffi::ustore_enum_t = 0;
    // SAFETY: the text and the output outlive the call, which reads the text without a terminator.
    let read = unsafe { from_name(text.as_bytes().into(), &mut value) };
    Status::from_raw(read).map_err(|status| fail(status, "no enumerator is spelled that way"))?;
    lift(value).ok_or(fail(Status::InvalidArgument, "no enumerator is spelled that way"))
}

// endregion: Errors

// region: Keys and Collections

/// Sixteen bytes naming one thing everywhere, ordered and hashed as their bytes, and printed in the canonical
/// thirty-six character form.
///
/// An integer spells as its 128-bit big-endian bytes, as Python's `uuid.UUID(int=...)` does, so identifiers made from
/// integers order as the integers.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Default)]
pub struct UUID(pub [u8; 16]);

impl From<[u8; 16]> for UUID {
    fn from(bytes: [u8; 16]) -> Self {
        UUID(bytes)
    }
}

impl From<u128> for UUID {
    fn from(integer: u128) -> Self {
        UUID(integer.to_be_bytes())
    }
}

impl From<u64> for UUID {
    fn from(integer: u64) -> Self {
        UUID::from(u128::from(integer))
    }
}

impl fmt::Display for UUID {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        for (index, byte) in self.0.iter().enumerate() {
            if matches!(index, 4 | 6 | 8 | 10) {
                formatter.write_str("-")?;
            }
            write!(formatter, "{byte:02x}")?;
        }
        Ok(())
    }
}

impl fmt::Debug for UUID {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(self, formatter)
    }
}

/// The identifier of a value within one collection.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Default)]
pub struct Key(pub UUID);

impl Key {
    /// The key right after this one in their order, where a scan resuming past it starts; the last key wraps to the
    /// first.
    pub fn next(self) -> Key {
        Key(UUID::from(u128::from_be_bytes(self.0.0).wrapping_add(1)))
    }
}

impl From<UUID> for Key {
    fn from(uuid: UUID) -> Self {
        Key(uuid)
    }
}

impl From<[u8; 16]> for Key {
    fn from(bytes: [u8; 16]) -> Self {
        Key(UUID::from(bytes))
    }
}

impl From<u128> for Key {
    fn from(integer: u128) -> Self {
        Key(UUID::from(integer))
    }
}

impl From<u64> for Key {
    fn from(integer: u64) -> Self {
        Key(UUID::from(integer))
    }
}

impl fmt::Display for Key {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(&self.0, formatter)
    }
}

impl fmt::Debug for Key {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(&self.0, formatter)
    }
}

/// The stamp a transaction or a snapshot reads at, which a stage reports and the commit after it validates against.
#[repr(transparent)]
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Debug, Default)]
pub struct ReadStamp(pub ffi::ustore_stamp_t);

/// The position of a commit in commit order, visible to every snapshot whose read stamp is at or above it.
#[repr(transparent)]
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Debug, Default)]
pub struct CommitStamp(pub ffi::ustore_stamp_t);

/// The identifier of a collection: a UUIDv7 its create mints once and never reuses, so it stays the same across
/// restarts and never names two collections. The nil UUID names none.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Default)]
pub struct CollectionID(pub UUID);

impl From<UUID> for CollectionID {
    fn from(uuid: UUID) -> Self {
        CollectionID(uuid)
    }
}

impl From<[u8; 16]> for CollectionID {
    fn from(bytes: [u8; 16]) -> Self {
        CollectionID(UUID::from(bytes))
    }
}

impl From<u128> for CollectionID {
    fn from(integer: u128) -> Self {
        CollectionID(UUID::from(integer))
    }
}

impl From<u64> for CollectionID {
    fn from(integer: u64) -> Self {
        CollectionID(UUID::from(integer))
    }
}

impl fmt::Display for CollectionID {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(&self.0, formatter)
    }
}

impl fmt::Debug for CollectionID {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(&self.0, formatter)
    }
}

/// The collections a batch addresses: one for every task, or one per task.
///
/// The ABI holds a collection per task, so a batch may span as many collections as it has entries;
/// [`Collections::Every`] is the common case, and every verb takes a bare [`CollectionID`] as one.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum Collections<'collections> {
    /// Every task of the batch addresses the same collection.
    Every(CollectionID),
    /// The task at each position addresses the collection at the same position.
    Each(&'collections [CollectionID]),
}

impl From<CollectionID> for Collections<'_> {
    fn from(collection: CollectionID) -> Self {
        Collections::Every(collection)
    }
}

impl<'collections> From<&'collections [CollectionID]> for Collections<'collections> {
    fn from(collections: &'collections [CollectionID]) -> Self {
        Collections::Each(collections)
    }
}

impl Collections<'_> {
    /// The strided run of collections for `count` tasks, refusing a run of another length.
    ///
    /// The run addresses either the identifier inside this value or the caller's slice, so the
    /// call it feeds must run while both are alive.
    pub(crate) fn view(&self, count: usize) -> Result<ffi::ustore_collections_view_t> {
        match self {
            Collections::Every(collection) => Ok(ffi::ustore_strided_view_t::repeated(collection)),
            Collections::Each(collections) if collections.len() == count => {
                Ok(ffi::ustore_strided_view_t::packed(collections))
            }
            Collections::Each(_) => Err(fail(Status::InvalidArgument, "the batch holds a collection per task")),
        }
    }
}

/// The key that stands for no key, every bit of it set.
pub const fn key_unknown() -> Key {
    Key(UUID([0xFF; 16]))
}

/// Whether a write reaches the drive before the call returns, as `ustore_durability_t` spells it.
///
/// A transaction flushes at its commit, so `Flushed` on a transaction's write is refused.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum Durability {
    /// The engine decides when the bytes reach the drive.
    #[default]
    Buffered = 0,
    /// The call returns once the bytes are on the drive, at a cost that varies by engine.
    Flushed = 1,
}

impl Durability {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(Durability::Buffered),
            1 => Some(Durability::Flushed),
            _ => None,
        }
    }
}

impl fmt::Display for Durability {
    /// Calls `ustore_durability_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_durability_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Durability {
    type Err = Error;

    /// Calls `ustore_durability_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_durability_from_name, Durability::from_raw)
    }
}

/// Whether the calls of a transaction watch the keys they touch for conflicts, as `ustore_watch_t` spells it.
///
/// Only a transaction watches anything, so the head of a database and a snapshot never hold this,
/// and it changes what a call does only at [`Isolation::Snapshot`]: a strictly serializable
/// transaction puts every read it makes into the one serial order whatever this says.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum Watch {
    /// Every key the view reads or writes is recorded, so a concurrent writer conflicts at the commit.
    #[default]
    Keys = 0,
    /// Nothing the view touches is watched, so a snapshot-isolated transaction commits over a concurrent
    /// writer instead of conflicting with it.
    None = 1,
}

impl Watch {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(Watch::Keys),
            1 => Some(Watch::None),
            _ => None,
        }
    }
}

impl fmt::Display for Watch {
    /// Calls `ustore_watch_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_watch_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Watch {
    type Err = Error;

    /// Calls `ustore_watch_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_watch_from_name, Watch::from_raw)
    }
}

/// What dropping a collection or clearing a database removes, as `ustore_drop_mode_t` spells it.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum DropMode {
    /// The collection together with its name and every pair it holds.
    Collection = 0,
    /// Every key and value, keeping the collection.
    Pairs = 1,
    /// Every value, keeping the keys.
    Values = 2,
}

impl DropMode {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(DropMode::Collection),
            1 => Some(DropMode::Pairs),
            2 => Some(DropMode::Values),
            _ => None,
        }
    }
}

impl fmt::Display for DropMode {
    /// Calls `ustore_drop_mode_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_drop_mode_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for DropMode {
    type Err = Error;

    /// Calls `ustore_drop_mode_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_drop_mode_from_name, DropMode::from_raw)
    }
}

/// Which way a scan, a cursor or a measure walks its range from the start key.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum ScanDirection {
    /// Up from the start key, smallest key first.
    #[default]
    Ascending = 0,
    /// Down from the start key, largest key first.
    Descending = 1,
}

impl ScanDirection {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(ScanDirection::Ascending),
            1 => Some(ScanDirection::Descending),
            _ => None,
        }
    }
}

impl fmt::Display for ScanDirection {
    /// Spells the direction as "ascending" or "descending".
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_scan_direction_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for ScanDirection {
    type Err = Error;

    /// Reads "ascending" or "descending" back.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_scan_direction_from_name, ScanDirection::from_raw)
    }
}

/// In what order a scan hands its keys over.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum ScanMode {
    /// In the order of the scan's direction.
    #[default]
    Ordered = 0,
    /// In any order, possibly removed or repeated, to speed up the read after the scan.
    Unordered = 1,
}

impl ScanMode {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(ScanMode::Ordered),
            1 => Some(ScanMode::Unordered),
            _ => None,
        }
    }
}

impl fmt::Display for ScanMode {
    /// Spells the mode as "ordered" or "unordered".
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_scan_mode_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for ScanMode {
    type Err = Error;

    /// Reads "ordered" or "unordered" back.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_scan_mode_from_name, ScanMode::from_raw)
    }
}

/// The keys a scan, a cursor or a measure walks: from `start`, inclusive, towards `end`, exclusive,
/// in the order `direction` names.
///
/// A key converts into the ascending range from it, and `start..end` into the one between them.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub struct KeyRange {
    /// The key the walk starts from, or `None` for the first key in its direction.
    pub start: Option<Key>,
    /// The key the walk stops before, or `None` to walk to the last key in its direction.
    pub end: Option<Key>,
    /// Which way the walk goes from `start`.
    pub direction: ScanDirection,
}

impl KeyRange {
    /// The key the walk starts from, the smallest or the largest one when no start is given.
    pub(crate) fn start_key(&self) -> Key {
        match (self.start, self.direction) {
            (Some(start), _) => start,
            (None, ScanDirection::Ascending) => Key::default(),
            (None, ScanDirection::Descending) => key_unknown(),
        }
    }

    /// The view of the end key, or a zeroed one when the walk has no end.
    pub(crate) fn end_keys(&self) -> ffi::ustore_keys_view_t {
        match &self.end {
            Some(end) => ffi::ustore_strided_view_t::repeated(end),
            None => ffi::ustore_strided_view_t::default(),
        }
    }
}

impl From<Key> for KeyRange {
    fn from(start: Key) -> Self {
        KeyRange { start: Some(start), ..KeyRange::default() }
    }
}

impl From<Range<Key>> for KeyRange {
    fn from(range: Range<Key>) -> Self {
        KeyRange { start: Some(range.start), end: Some(range.end), direction: ScanDirection::Ascending }
    }
}

// endregion: Keys and Collections

// region: Result Tapes

/// An address a call holds into memory it owns, or into an output the library exports into its
/// arena, which moves between threads with the call.
#[repr(transparent)]
#[derive(Clone, Copy)]
pub(crate) struct Address<Value>(pub(crate) *const Value);

impl<Value> Default for Address<Value> {
    fn default() -> Self {
        Address(ptr::null())
    }
}

impl<Value> fmt::Debug for Address<Value> {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Pointer::fmt(&self.0, formatter)
    }
}

// SAFETY: the address points into an arena or an input the same call owns, both of which
// move between threads freely.
unsafe impl<Value> Send for Address<Value> {}
unsafe impl<Value> Sync for Address<Value> {}

/// The rows of a batch result in order, from either end, each read through the result's own `get`.
#[derive(Clone, Debug)]
pub struct Rows<Results, Row> {
    results: Results,
    rows: Range<usize>,
    row: fn(&Results, usize) -> Row,
}

impl<Results, Row> Rows<Results, Row> {
    pub(crate) fn new(results: Results, count: usize, row: fn(&Results, usize) -> Row) -> Self {
        Rows { results, rows: 0..count, row }
    }
}

impl<Results, Row> Iterator for Rows<Results, Row> {
    type Item = Row;

    fn next(&mut self) -> Option<Row> {
        self.rows.next().map(|index| (self.row)(&self.results, index))
    }

    fn size_hint(&self) -> (usize, Option<usize>) {
        self.rows.size_hint()
    }
}

impl<Results, Row> DoubleEndedIterator for Rows<Results, Row> {
    fn next_back(&mut self) -> Option<Row> {
        self.rows.next_back().map(|index| (self.row)(&self.results, index))
    }
}

impl<Results, Row> ExactSizeIterator for Rows<Results, Row> {}

impl<Results, Row> FusedIterator for Rows<Results, Row> {}

/// Writes the view of every string `indices` names out of a slice of `Record`s, each holding its
/// view at the place `handle` addresses inside the first, so a slice of entries passes its
/// values without a copy.
unsafe extern "C" fn record_views<Record>(
    handle: *const c_void,
    indices: *const ffi::ustore_size_t,
    count: ffi::ustore_size_t,
    views: *mut ffi::ustore_bytes_view_t,
) {
    unsafe {
        let first = handle.cast::<u8>();
        for slot in 0..count as usize {
            let index = *indices.add(slot) as usize;
            let view = first.add(index * size_of::<Record>()).cast::<ffi::ustore_bytes_view_t>();
            *views.add(slot) = view.read();
        }
    }
}

impl ffi::ustore_strings_view_t {
    /// The strings a slice of `Record`s passes through an accessor, one view inside each, `first`
    /// addressing the view inside the first record.
    pub(crate) fn inside<Record>(first: &ffi::ustore_bytes_view_t) -> Self {
        ffi::ustore_strings_view_t::accessor(record_views::<Record>, ptr::from_ref(first).cast())
    }
}

impl sealed::TapeOffset for u32 {
    fn tape(bytes: &[u8], offsets: &[u32]) -> ffi::ustore_strings_view_t {
        ffi::ustore_strings_view_t::u32_tape(bytes.as_ptr(), offsets.as_ptr())
    }
}

impl sealed::TapeOffset for u64 {
    fn tape(bytes: &[u8], offsets: &[u64]) -> ffi::ustore_strings_view_t {
        ffi::ustore_strings_view_t::u64_tape(bytes.as_ptr(), offsets.as_ptr())
    }
}

/// The offsets of a tape the library wrote: 32-bit while its bytes fit in 4 GiB, and 64-bit beyond.
#[derive(Clone, Copy, Debug)]
enum Offsets<'arena> {
    U32(&'arena [u32]),
    U64(&'arena [u64]),
}

/// A batch of strings a call wrote into an arena as a tape, one more offset than strings into
/// the bytes they split.
#[derive(Clone, Copy, Debug)]
pub(crate) struct Strings<'arena> {
    bytes: &'arena [u8],
    offsets: Offsets<'arena>,
}

impl<'arena> Strings<'arena> {
    /// The strings of a call that wrote none.
    pub(crate) fn empty() -> Self {
        Strings { bytes: &[], offsets: Offsets::U32(&[0]) }
    }

    /// The `count` strings a call wrote as the tape `view`, which a call with nothing
    /// to report left zeroed.
    ///
    /// # Safety
    /// A successful call wrote `view` as a tape of `count` strings into an arena alive for `'arena`, or left it zeroed.
    pub(crate) unsafe fn exported(view: ffi::ustore_strings_view_t, count: usize) -> Result<Self> {
        unsafe {
            match view.layout {
                ffi::USTORE_STRINGS_LAYOUT_U32_TAPE_K if !view.data.u32_tape.offsets.is_null() => {
                    let offsets = exported_slice(view.data.u32_tape.offsets, count + 1);
                    Ok(Strings {
                        bytes: exported_slice(view.data.u32_tape.data, offsets[count] as usize),
                        offsets: Offsets::U32(offsets),
                    })
                }
                ffi::USTORE_STRINGS_LAYOUT_U64_TAPE_K if !view.data.u64_tape.offsets.is_null() => {
                    let offsets = exported_slice(view.data.u64_tape.offsets, count + 1);
                    Ok(Strings {
                        bytes: exported_slice(view.data.u64_tape.data, offsets[count] as usize),
                        offsets: Offsets::U64(offsets),
                    })
                }
                ffi::USTORE_STRINGS_LAYOUT_U32_TAPE_K | ffi::USTORE_STRINGS_LAYOUT_U64_TAPE_K => Ok(Strings::empty()),
                _ => Err(fail(Status::Internal, "the library wrote strings in no tape layout")),
            }
        }
    }

    /// How many strings the tape holds.
    pub(crate) fn len(&self) -> usize {
        match self.offsets {
            Offsets::U32(offsets) => offsets.len() - 1,
            Offsets::U64(offsets) => offsets.len() - 1,
        }
    }

    /// The string at `index`, or `None` past the end.
    pub(crate) fn get(&self, index: usize) -> Option<&'arena [u8]> {
        let (begin, end) = match self.offsets {
            Offsets::U32(offsets) => (*offsets.get(index)? as usize, *offsets.get(index + 1)? as usize),
            Offsets::U64(offsets) => (*offsets.get(index)? as usize, *offsets.get(index + 1)? as usize),
        };
        self.bytes.get(begin..end)
    }

    /// The tape itself, without a copy.
    pub(crate) fn tape(&self) -> Tape<'arena> {
        // SAFETY: the offsets never decrease, and the last one closes the bytes they split.
        unsafe {
            match self.offsets {
                Offsets::U32(offsets) => Tape::U32(BytesTapeViewU32::from_raw_parts(self.bytes, offsets)),
                Offsets::U64(offsets) => Tape::U64(BytesTapeViewU64::from_raw_parts(self.bytes, offsets)),
            }
        }
    }
}

/// The strings a call wrote as one tape: one more offset than strings, and the bytes between them, as Arrow lays out
/// `binary` while the bytes fit in 4 GiB and `large_binary` beyond.
#[derive(Debug)]
pub enum Tape<'arena> {
    /// A tape of 32-bit offsets, as Arrow lays out `binary`.
    U32(BytesTapeViewU32<'arena>),
    /// A tape of 64-bit offsets, as Arrow lays out `large_binary`.
    U64(BytesTapeViewU64<'arena>),
}

impl Tape<'_> {
    /// How many strings the tape holds.
    pub fn len(&self) -> usize {
        match self {
            Tape::U32(tape) => tape.len(),
            Tape::U64(tape) => tape.len(),
        }
    }

    /// Whether the tape holds no strings.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// The string at `index`, or `None` past the end.
    pub fn get(&self, index: usize) -> Option<&[u8]> {
        match self {
            Tape::U32(tape) => tape.get(index),
            Tape::U64(tape) => tape.get(index),
        }
    }
}

/// Views `count` results the engine exported into an arena, reporting an empty run as an empty
/// slice rather than dereferencing the null an engine may leave behind.
///
/// # Safety
/// `first` addresses `count` initialized values that stay alive for `'arena`.
pub(crate) unsafe fn exported_slice<'arena, Value>(first: *const Value, count: usize) -> &'arena [Value] {
    unsafe {
        match count == 0 || first.is_null() {
            true => &[],
            false => std::slice::from_raw_parts(first, count),
        }
    }
}

// endregion: Result Tapes

// region: Phases

/// The kind of work a plan is doing, shared by every long operation: a compaction's flush, its
/// merges one unit at a time, then its reclaim.
///
/// Mirrors `ustore_phase_t`.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum Phase {
    /// No plan, or one that has not started.
    #[default]
    None = 0,
    /// Writing what memory holds to storage: memory runs on NVMe, memtables on RocksDB.
    Flush = 1,
    /// Merging or vacuuming the stored versions one unit at a time: a collection, a column family
    /// or an NVMe pass.
    Merge = 2,
    /// Freeing what no reader reaches any more and rewriting the image that names the rest.
    Reclaim = 3,
    /// The plan ran to its end, and nothing is pending.
    Done = 4,
}

impl Phase {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(Phase::None),
            1 => Some(Phase::Flush),
            2 => Some(Phase::Merge),
            3 => Some(Phase::Reclaim),
            4 => Some(Phase::Done),
            _ => None,
        }
    }
}

impl fmt::Display for Phase {
    /// Calls `ustore_phase_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_phase_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Phase {
    type Err = Error;

    /// Calls `ustore_phase_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_phase_from_name, Phase::from_raw)
    }
}

/// Where a plan stands: its phase, that phase's position in the plan, and its own count.
///
/// Mirrors `ustore_phase_progress_t`.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub struct PhaseProgress {
    /// The kind of work in hand.
    pub phase: Phase,
    /// This phase's position among the ones the plan runs, from zero.
    pub ordinal: ffi::ustore_size_t,
    /// Units of this phase done: collections, column families, passes or bytes, as the engine
    /// counts them.
    pub completed: ffi::ustore_size_t,
    /// Units of this phase in all.
    pub total: ffi::ustore_size_t,
}

// endregion: Phases

// region: Callbacks

/// Whether a predicate keeps a listed key or passes over it, as `ustore_admission_t` spells it.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum Admission {
    /// Pass over the key.
    #[default]
    Reject = 0,
    /// Keep the key among the listed ones.
    Admit = 1,
}

/// What the patterns of a [`Matching`] are matched as, as `ustore_pattern_kind_t` spells it.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum PatternKind {
    /// Regular expressions, of which a value matches at least one somewhere.
    #[default]
    Regex = 0,
    /// Literal substrings, of which a value holds at least one.
    Substrings = 1,
}

impl PatternKind {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(PatternKind::Regex),
            1 => Some(PatternKind::Substrings),
            _ => None,
        }
    }
}

impl fmt::Display for PatternKind {
    /// Calls `ustore_pattern_kind_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_pattern_kind_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for PatternKind {
    type Err = Error;

    /// Calls `ustore_pattern_kind_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_pattern_kind_from_name, PatternKind::from_raw)
    }
}

/// Whether patterns compare bytes as they are or after Unicode case folding,
/// as `ustore_case_sensitivity_t` spells it.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum CaseSensitivity {
    /// Bytes as they are.
    #[default]
    Cased = 0,
    /// Full Unicode case folding of both the patterns and the values.
    Uncased = 1,
}

impl CaseSensitivity {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(CaseSensitivity::Cased),
            1 => Some(CaseSensitivity::Uncased),
            _ => None,
        }
    }
}

impl fmt::Display for CaseSensitivity {
    /// Calls `ustore_case_sensitivity_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_case_sensitivity_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for CaseSensitivity {
    type Err = Error;

    /// Calls `ustore_case_sensitivity_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_case_sensitivity_from_name, CaseSensitivity::from_raw)
    }
}

/// Where a scan asks its predicate, as `ustore_predicate_cost_t` spells it.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum PredicateCost {
    /// Once per page, before patterns or filters read any value, so it narrows those reads.
    #[default]
    Cheap = 0,
    /// Once per page about the keys patterns and filters kept, for handlers that pay per call.
    Expensive = 1,
}

impl PredicateCost {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(PredicateCost::Cheap),
            1 => Some(PredicateCost::Expensive),
            _ => None,
        }
    }
}

impl fmt::Display for PredicateCost {
    /// Calls `ustore_predicate_cost_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_predicate_cost_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for PredicateCost {
    type Err = Error;

    /// Calls `ustore_predicate_cost_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_predicate_cost_from_name, PredicateCost::from_raw)
    }
}

/// What a scan or a cursor asks of the keys it lists, lowered to the `ustore_predicate_t` its
/// handler shape calls: [`Predicate::each`] answers one key at a time and is cheap, while
/// [`Predicate::batch`] fills a page of [`Admission`]s, each starting as [`Admission::Reject`],
/// and is expensive unless told [`Predicate::cheap`].
///
/// It views its handler, which runs on whichever thread runs the call, so it owes `Sync`.
/// It must not panic: unwinding out of the library's `extern "C"` frame aborts the process.
/// A deferred call needs a `'static` handler, since the library asks it after the verb returns.
///
/// Mirrors `ustore_predicate_t`.
#[derive(Clone, Copy, Debug)]
pub struct Predicate<'handler> {
    raw: ffi::ustore_predicate_t,
    handler: PhantomData<&'handler ()>,
}

// SAFETY: the state addresses a `Sync` handler, which any thread may call through
// a shared reference.
unsafe impl Send for Predicate<'_> {}
unsafe impl Sync for Predicate<'_> {}

/// Admits every key of a page that the handler at `state` approves.
///
/// # Safety
/// `state` addresses the `Handler` a [`Predicate`] views, and `keys` and `admissions` hold
/// `count` entries each.
unsafe extern "C" fn each_trampoline<Handler: Fn(Key) -> bool + Sync>(
    keys: *const ffi::ustore_key_t,
    admissions: *mut ffi::ustore_enum_t,
    count: ffi::ustore_size_t,
    state: *mut c_void,
) {
    unsafe {
        let handler = &*state.cast::<Handler>();
        let count = count as usize;
        let keys = std::slice::from_raw_parts(keys, count);
        // SAFETY: an `Admission` is an `ustore_enum_t` wide, and every slot is overwritten.
        let admissions = std::slice::from_raw_parts_mut(admissions.cast::<Admission>(), count);
        for (key, admission) in keys.iter().zip(admissions) {
            *admission = if handler(*key) { Admission::Admit } else { Admission::Reject };
        }
    }
}

/// Runs the handler at `state` over one page.
///
/// # Safety
/// `state` addresses the `Handler` a [`Predicate`] views, and `keys` and `admissions` hold
/// `count` entries each.
unsafe extern "C" fn batch_trampoline<Handler: Fn(&[Key], &mut [Admission]) + Sync>(
    keys: *const ffi::ustore_key_t,
    admissions: *mut ffi::ustore_enum_t,
    count: ffi::ustore_size_t,
    state: *mut c_void,
) {
    unsafe {
        let handler = &*state.cast::<Handler>();
        let count = count as usize;
        // SAFETY: the library wrote a rejection, a valid `Admission` of that width, into each slot.
        let admissions = std::slice::from_raw_parts_mut(admissions.cast::<Admission>(), count);
        handler(std::slice::from_raw_parts(keys, count), admissions);
    }
}

impl<'handler> Predicate<'handler> {
    fn lowered<Handler>(
        callback: unsafe extern "C" fn(
            *const ffi::ustore_key_t,
            *mut ffi::ustore_enum_t,
            ffi::ustore_size_t,
            *mut c_void,
        ),
        handler: &'handler Handler,
        cost: PredicateCost,
    ) -> Self {
        let raw = ffi::ustore_predicate_t {
            callback: Some(callback),
            state: ptr::from_ref(handler).cast_mut().cast(),
            cost: cost as ffi::ustore_enum_t,
        };
        Predicate { raw, handler: PhantomData }
    }

    /// Answers one key at a time, asked as the keys are listed.
    pub fn each<Handler: Fn(Key) -> bool + Sync>(handler: &'handler Handler) -> Self {
        Predicate::lowered(each_trampoline::<Handler>, handler, PredicateCost::Cheap)
    }

    /// Answers a page at a time, asked once per page unless told it is cheap.
    pub fn batch<Handler: Fn(&[Key], &mut [Admission]) + Sync>(handler: &'handler Handler) -> Self {
        Predicate::lowered(batch_trampoline::<Handler>, handler, PredicateCost::Expensive)
    }

    /// This predicate, asked wherever the engine finds it cheapest.
    pub fn cheap(mut self) -> Self {
        self.raw.cost = PredicateCost::Cheap as ffi::ustore_enum_t;
        self
    }
}

/// What a scan or a cursor narrows its keys by, every part left empty to keep every key:
/// patterns over the values of blobs, a JSONPath or XPath filter over documents and pages, and a
/// predicate over the keys.
///
/// Mirrors the `patterns`, `filter` and `predicate` fields of `ustore_blobs_scan_t` and its kin.
#[derive(Clone, Copy, Debug, Default)]
pub struct Matching<'matching> {
    /// The patterns every listed value matches one of, compiled once per call or once per cursor.
    pub patterns: &'matching [&'matching str],
    /// What the patterns are matched as.
    pub pattern_kind: PatternKind,
    /// Whether matching folds case.
    pub sensitivity: CaseSensitivity,
    /// One weight per substring pattern, which turns on BM25 scores; any other count fails with
    /// [`Status::InvalidArgument`].
    pub weights: Option<&'matching [f32]>,
    /// The JSONPath, root filter or XPath every listed document or page matches.
    pub filter: Option<&'matching str>,
    /// The caller's verdict on the keys of every page.
    pub predicate: Option<Predicate<'matching>>,
}

impl Matching<'_> {
    /// The patterns as the ABI takes them, viewing what `self` views, or a refusal of weights that
    /// do not pair one per pattern, which the library would read past.
    pub(crate) fn lowered_patterns(&self) -> Result<ffi::ustore_patterns_t> {
        let patterns = self.patterns;
        if self.weights.is_some_and(|weights| weights.len() != patterns.len()) {
            return Err(fail(Status::InvalidArgument, "pass no weights or one per pattern"));
        }
        if patterns.is_empty() {
            return Ok(ffi::ustore_patterns_t::default());
        }
        Ok(ffi::ustore_patterns_t {
            patterns: ffi::ustore_strings_view_t::accessor(string_views, patterns.as_ptr().cast()),
            count: patterns.len() as ffi::ustore_size_t,
            kind: self.pattern_kind as ffi::ustore_enum_t,
            sensitivity: self.sensitivity as ffi::ustore_enum_t,
            weights: self.weights.map_or(ptr::null(), <[f32]>::as_ptr),
        })
    }

    /// The filter as the ABI takes it, viewing what `self` views.
    pub(crate) fn lowered_filter(&self) -> ffi::ustore_bytes_view_t {
        self.filter.map_or_else(ffi::ustore_bytes_view_t::default, |filter| filter.as_bytes().into())
    }

    /// Whether the patterns hold weights, so a scan writes scores.
    pub(crate) fn scores(&self) -> bool {
        self.weights.is_some()
    }

    /// The predicate as the ABI takes it, addressing the handler it views.
    pub(crate) fn lowered_predicate(&self) -> ffi::ustore_predicate_t {
        self.predicate.map_or_else(ffi::ustore_predicate_t::default, |predicate| predicate.raw)
    }
}

/// Writes the view of every `&str` that `indices` names out of the slice `handle` addresses.
pub(crate) unsafe extern "C" fn string_views(
    handle: *const c_void,
    indices: *const ffi::ustore_size_t,
    count: ffi::ustore_size_t,
    views: *mut ffi::ustore_bytes_view_t,
) {
    unsafe {
        let texts = handle.cast::<&str>();
        for slot in 0..count as usize {
            let text = *texts.add(*indices.add(slot) as usize);
            *views.add(slot) = text.as_bytes().into();
        }
    }
}

/// A periodic report of the units a call finished and the units it finishes if it runs to the end,
/// passed as the callback and state every reporting verb takes; `ControlFlow::Break` cancels the
/// call, which then fails with [`Status::Cancelled`].
///
/// The handler runs on whichever thread advanced the work, never on two at once and never after the
/// call is final, so it owes `Send` and may be `FnMut`. It must not panic: unwinding out of the
/// library's `extern "C"` frame aborts the process. A deferred call needs a `'static` handler,
/// since the library calls it after the call is submitted.
///
/// Mirrors the `callback` and `state` of `ustore_progress_t`.
#[derive(Debug)]
pub struct Progress<'handler> {
    callback: ffi::ustore_progress_callback_t,
    state: *mut c_void,
    handler: PhantomData<&'handler mut ()>,
}

// SAFETY: it addresses a `Send` handler the caller keeps exclusively for `'handler`.
unsafe impl Send for Progress<'_> {}

/// # Safety
/// `state` must address the `Handler` a [`Progress`] passed to the call.
unsafe extern "C" fn progress_trampoline<Handler: FnMut(usize, usize) -> ControlFlow<()>>(
    finished: ffi::ustore_size_t,
    total: ffi::ustore_size_t,
    state: *mut c_void,
) -> ffi::ustore_enum_t {
    unsafe {
        let handler = &mut *state.cast::<Handler>();
        match handler(finished as usize, total as usize) {
            ControlFlow::Continue(()) => ffi::USTORE_CONTINUE_K,
            ControlFlow::Break(()) => ffi::USTORE_CANCEL_K,
        }
    }
}

impl<'handler> Progress<'handler> {
    /// Passes `handler`, called with the units finished so far and the units the call finishes.
    pub fn new<Handler: FnMut(usize, usize) -> ControlFlow<()> + Send>(handler: &'handler mut Handler) -> Self {
        Progress {
            callback: Some(progress_trampoline::<Handler>),
            state: ptr::from_mut(handler).cast(),
            handler: PhantomData,
        }
    }
}

/// Passes an optional progress and its report count as the structure a reporting verb takes;
/// `None` passes nulls.
pub(crate) fn lowered_progress(progress: &Option<Progress<'_>>, steps: usize) -> ffi::ustore_progress_t {
    let (callback, state) = match progress {
        Some(progress) => (progress.callback, progress.state),
        None => (None, ptr::null_mut()),
    };
    ffi::ustore_progress_t { callback, state, steps: steps as ffi::ustore_size_t }
}

// endregion: Callbacks

// region: Classes

/// How an executor of [`Executor::for_vram`] moves bytes between the drives and its device through
/// GPUDirect Storage, as `ustore_gds_t` spells it.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum GDS {
    /// Direct transfers where the `nvidia_fs` driver is loaded, and
    /// cuFile's compatibility mode elsewhere.
    #[default]
    Automatic = 0,
    /// Direct transfers, refused with [`Status::Device`] where the driver is absent.
    Direct = 1,
    /// cuFile's compatibility mode, which bounces through host pages it manages.
    Compatibility = 2,
}

impl GDS {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(GDS::Automatic),
            1 => Some(GDS::Direct),
            2 => Some(GDS::Compatibility),
            _ => None,
        }
    }
}

impl fmt::Display for GDS {
    /// Calls `ustore_gds_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_gds_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for GDS {
    type Err = Error;

    /// Calls `ustore_gds_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_gds_from_name, GDS::from_raw)
    }
}

/// The vendor whose runtime drives a GPU, as `ustore_gpu_vendor_t` spells it, like "amd".
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
#[non_exhaustive]
pub enum GPUVendor {
    /// No vendor, which host pages report.
    Unknown = 0,
    /// NVIDIA, through the CUDA driver.
    NVIDIA = 1,
    /// AMD, through the HIP runtime.
    AMD = 2,
    /// Apple, through Metal.
    Apple = 3,
}

impl GPUVendor {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(GPUVendor::Unknown),
            1 => Some(GPUVendor::NVIDIA),
            2 => Some(GPUVendor::AMD),
            3 => Some(GPUVendor::Apple),
            _ => None,
        }
    }
}

impl fmt::Display for GPUVendor {
    /// Calls `ustore_gpu_vendor_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_gpu_vendor_name, *self as ffi::ustore_enum_t))
    }
}

/// The generation of a GPU, as `ustore_gpu_class_t` spells it, like "nvidia-hopper".
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
#[non_exhaustive]
pub enum GPUClass {
    /// Ampere-class NVIDIA and every NVIDIA GPU without a class of its own - A100, A10 & RTX 30.
    NVIDIAAmpere = 1,
    /// Ada-class NVIDIA - L4, L40S & RTX 40.
    NVIDIAAda = 2,
    /// Hopper-class NVIDIA - H100 & H200.
    NVIDIAHopper = 3,
    /// Blackwell-class NVIDIA - B200, B300 & GB300.
    NVIDIABlackwell = 4,
    /// Consumer Blackwell NVIDIA - RTX 50, RTX PRO 6000 & DGX Spark.
    NVIDIABlackwellRTX = 5,
    /// Rubin-class NVIDIA - the Vera Rubin platform.
    NVIDIARubin = 6,
    /// CDNA3 AMD - MI300X & MI325X.
    AMDCDNA3 = 7,
    /// CDNA4 AMD - MI350X & MI355X.
    AMDCDNA4 = 8,
    /// CDNA5 AMD - MI400.
    AMDCDNA5 = 9,
    /// Apple7-family GPUs and every Apple GPU without a class of its own - M1 & M2.
    AppleMetal7 = 10,
    /// Apple9-family GPUs - M3 & M4.
    AppleMetal9 = 11,
    /// Apple10-family GPUs - M5.
    AppleMetal10 = 12,
}

impl GPUClass {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            1 => Some(GPUClass::NVIDIAAmpere),
            2 => Some(GPUClass::NVIDIAAda),
            3 => Some(GPUClass::NVIDIAHopper),
            4 => Some(GPUClass::NVIDIABlackwell),
            5 => Some(GPUClass::NVIDIABlackwellRTX),
            6 => Some(GPUClass::NVIDIARubin),
            7 => Some(GPUClass::AMDCDNA3),
            8 => Some(GPUClass::AMDCDNA4),
            9 => Some(GPUClass::AMDCDNA5),
            10 => Some(GPUClass::AppleMetal7),
            11 => Some(GPUClass::AppleMetal9),
            12 => Some(GPUClass::AppleMetal10),
            _ => None,
        }
    }
}

impl fmt::Display for GPUClass {
    /// Calls `ustore_gpu_class_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_gpu_class_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for GPUClass {
    type Err = Error;

    /// Calls `ustore_gpu_class_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_gpu_class_from_name, GPUClass::from_raw)
    }
}

/// One GPU, which [`Executor::for_vram`] names by its position in what [`gpu_devices`] lists.
///
/// Mirrors `ustore_gpu_device_t`.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct GPUDevice(ffi::ustore_gpu_device_t);

impl Default for GPUDevice {
    fn default() -> Self {
        GPUDevice(ffi::ustore_gpu_device_t {
            vendor: 0,
            vendor_ordinal: 0,
            gpu_class: 0,
            compute_units: 0,
            memory_bytes: 0,
            name: [0; 64],
        })
    }
}

impl GPUDevice {
    /// The vendor whose runtime drives the device.
    pub fn vendor(&self) -> Option<GPUVendor> {
        GPUVendor::from_raw(self.0.vendor)
    }

    /// The device's ordinal in its vendor's runtime, as `nvidia-smi` or `rocm-smi` list it.
    pub fn vendor_ordinal(&self) -> u32 {
        self.0.vendor_ordinal
    }

    /// The newest class this build compiled code for that runs on the device, if any does.
    pub fn gpu_class(&self) -> Option<GPUClass> {
        GPUClass::from_raw(self.0.gpu_class)
    }

    /// Streaming multiprocessors, compute units or GPU cores.
    pub fn compute_units(&self) -> u32 {
        self.0.compute_units
    }

    /// Device memory in bytes, or the working set Metal recommends for unified memory.
    pub fn memory_bytes(&self) -> u64 {
        self.0.memory_bytes
    }

    /// The vendor's own name for the device, cut before a character the truncation split.
    pub fn name(&self) -> &str {
        // SAFETY: `c_char` and `u8` share size and alignment, so the name reads as bytes in place.
        let bytes = unsafe { std::slice::from_raw_parts(self.0.name.as_ptr().cast::<u8>(), self.0.name.len()) };
        let name = bytes.split(|&byte| byte == 0).next().unwrap_or_default();
        name.utf8_chunks().next().map_or("", |chunk| chunk.valid())
    }
}

impl fmt::Debug for GPUDevice {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter
            .debug_struct("GPUDevice")
            .field("vendor", &self.vendor())
            .field("vendor_ordinal", &self.vendor_ordinal())
            .field("gpu_class", &self.gpu_class())
            .field("compute_units", &self.compute_units())
            .field("memory_bytes", &self.memory_bytes())
            .field("name", &self.name())
            .finish()
    }
}

/// Lists every GPU this process can drive into `devices`, NVIDIA devices first, then AMD, then
/// Apple, and answers how many there are, which may exceed what `devices` holds and is zero on a
/// machine without GPUs or their runtimes.
///
/// Calls `ustore_gpu_devices`.
pub fn gpu_devices(devices: &mut [GPUDevice]) -> Result<usize> {
    let mut count: ffi::ustore_size_t = 0;
    let mut outcome = ffi::ustore_outcome_t::default();
    let mut arguments = ffi::ustore_gpu_devices_t {
        outcome: &mut outcome,
        devices: devices.as_mut_ptr().cast(),
        devices_capacity: devices.len() as ffi::ustore_size_t,
        devices_count: &mut count,
    };
    // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
    unsafe { ffi::ustore_gpu_devices(&mut arguments) };
    check(outcome).map(|()| count as usize)
}

/// Reads a GPU's position in what [`gpu_devices`] lists from its vendor's name for it: `cuda:N`,
/// `rocm:N` or `metal:N`, where `N` is its ordinal in that vendor's runtime.
///
/// Any other spelling fails with [`Status::InvalidArgument`], and a device this process cannot
/// drive with [`Status::Device`].
///
/// Calls `ustore_device_from_name`.
pub fn device_from_name(name: &str) -> Result<i32> {
    let mut device = -1;
    // SAFETY: the name and the output outlive the call, which reads the name without a terminator.
    let read = unsafe { ffi::ustore_device_from_name(name.as_bytes().into(), &mut device) };
    Status::from_raw(read).map_err(|status| fail(status, "the name spells no GPU this process drives"))?;
    Ok(device)
}

/// The CPU generation a database confines its waits, atomics and string kernels to, where `None`
/// takes what the CPU offers. Prints and parses its stable name, like "intel-icelake".
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
#[non_exhaustive]
pub enum CPUClass {
    /// Portable kernels that run on any CPU.
    Serial = 1,
    /// The one class of a monoversioned build.
    Monoversioned = 2,
    /// x86 cores from Intel Haswell on.
    IntelHaswell = 3,
    /// x86 efficiency cores from Intel Sierra Forest on.
    IntelSierra = 4,
    /// x86 server cores from Intel Skylake on.
    IntelSkylake = 5,
    /// x86 server cores from Intel Ice Lake on.
    IntelIcelake = 6,
    /// Arm cores from AWS Graviton 2 on.
    AWSG2 = 12,
    /// Arm cores from Apple M2 on.
    AppleM2 = 13,
    /// Arm server cores from AWS Graviton 5 on.
    AWSG5 = 15,
    /// RISC-V cores with RVV, Zawrs and Zacas, from Alibaba's C930 on.
    AlibabaC930 = 17,
    /// Power cores with VSX, ISA 3.0 store atomics and `pause_short` waits, from IBM's POWER10 on.
    IBMPower10 = 18,
}

impl CPUClass {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            1 => Some(CPUClass::Serial),
            2 => Some(CPUClass::Monoversioned),
            3 => Some(CPUClass::IntelHaswell),
            4 => Some(CPUClass::IntelSierra),
            5 => Some(CPUClass::IntelSkylake),
            6 => Some(CPUClass::IntelIcelake),
            12 => Some(CPUClass::AWSG2),
            13 => Some(CPUClass::AppleM2),
            15 => Some(CPUClass::AWSG5),
            17 => Some(CPUClass::AlibabaC930),
            18 => Some(CPUClass::IBMPower10),
            _ => None,
        }
    }

    /// The `ustore_cpu_class_t` of `cpu_class`, zero for `None`.
    fn to_raw(cpu_class: Option<CPUClass>) -> ffi::ustore_enum_t {
        cpu_class.map_or(0, |cpu_class| cpu_class as ffi::ustore_enum_t)
    }
}

impl fmt::Display for CPUClass {
    /// Calls `ustore_cpu_class_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_cpu_class_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for CPUClass {
    type Err = Error;

    /// Calls `ustore_cpu_class_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_cpu_class_from_name, CPUClass::from_raw)
    }
}

/// The I/O engine an NVMe executor moves bytes between its files and memory through.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum NVMEClass {
    /// io_uring where the kernel offers it, Linux AIO where it offers only that,
    /// and blocking calls elsewhere.
    #[default]
    Unknown = 0,
    /// Positioned reads and writes that block the polling thread, which every platform has.
    POSIX = 1,
    /// Linux AIO on unbuffered files.
    LinuxAIO = 2,
    /// io_uring on unbuffered files, refused where the kernel creates no ring.
    LinuxUring = 3,
    /// SPDK's user-space driver on NVMe devices the process owns.
    LinuxSPDK = 5,
}

impl NVMEClass {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(NVMEClass::Unknown),
            1 => Some(NVMEClass::POSIX),
            2 => Some(NVMEClass::LinuxAIO),
            3 => Some(NVMEClass::LinuxUring),
            5 => Some(NVMEClass::LinuxSPDK),
            _ => None,
        }
    }
}

impl fmt::Display for NVMEClass {
    /// Calls `ustore_nvme_class_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_nvme_class_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for NVMEClass {
    type Err = Error;

    /// Calls `ustore_nvme_class_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_nvme_class_from_name, NVMEClass::from_raw)
    }
}

// endregion: Classes

// region: Executors

/// What the threads of an [`Executor`] do once it goes idle, as `ustore_mood_t` spells it.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum Mood {
    /// Parked, so the next call pays a wake-up.
    Parked = 0,
    /// Spinning, trading power for the next call's latency.
    Spinning = 1,
}

impl Mood {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(Mood::Parked),
            1 => Some(Mood::Spinning),
            _ => None,
        }
    }
}

impl fmt::Display for Mood {
    /// Calls `ustore_mood_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_mood_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Mood {
    type Err = Error;

    /// Calls `ustore_mood_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_mood_from_name, Mood::from_raw)
    }
}

/// The host threads an executor for the RAM, RocksDB and LevelDB engines spawns; see
/// [`Executor::for_ram`].
///
/// Mirrors `ustore_executor_for_ram_t`.
#[derive(Clone, Copy, Debug, Default)]
pub struct ExecutorForRAMConfig<'config> {
    /// NUMA nodes as the operating system numbers them, whose local compute domains the threads
    /// span and which hold their scratch and every arena the executor makes; empty derives every
    /// domain the process may allocate on, and one no domain holds is refused with
    /// [`Status::InvalidArgument`].
    pub memory_domains: &'config [i32],
    /// The newest class the threads confine their waits and atomics to, where a class the CPU lacks
    /// narrows the pick; `None` sets no ceiling.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Threads to spawn; zero takes all but one in eight of the cores those domains hold, and at
    /// least one, which leaves the rest to blocking calls and to the background work of RocksDB and
    /// LevelDB.
    pub threads: usize,
    /// Bytes of scratch per thread, past which a call fails with [`Status::OutOfMemory`]; zero
    /// takes 16 GiB.
    pub scratch_limit: usize,
}

/// How the threads of an executor of [`Executor::for_nvme`] move bytes between the drives and
/// memory, where every zero size or count keeps the engine's default.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub struct IOOptions {
    /// Submissions a channel holds at once.
    pub queue_depth: usize,
    /// Bytes of each request buffer of a channel.
    pub request_buffer_bytes: u64,
    /// Request buffers of each channel.
    pub request_buffers_count: usize,
    /// Bytes of each streaming buffer of a channel.
    pub stream_buffer_bytes: u64,
    /// Streaming buffers of each channel.
    pub stream_buffers_count: usize,
}

/// The host threads and I/O rings an executor for the NVMe engine spawns; see
/// [`Executor::for_nvme`].
///
/// Mirrors `ustore_executor_for_nvme_t`.
#[derive(Clone, Copy, Debug, Default)]
pub struct ExecutorForNVMEConfig<'config> {
    /// The data directories of the databases it opens.
    pub paths: &'config [&'config str],
    /// How the databases it opens move bytes.
    pub io: IOOptions,
    /// NUMA nodes, the first of which holds the threads and their staging; empty takes the memory
    /// domain `paths` share.
    pub memory_domains: &'config [i32],
    /// The newest class the threads confine their waits and atomics to, where a class the CPU lacks
    /// narrows the pick; `None` sets no ceiling.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Threads to spawn; zero takes the fewest hardware queues of the disks under `paths`, capped
    /// by the cores.
    pub threads: usize,
    /// The I/O engine every thread submits through.
    pub nvme_class: NVMEClass,
    /// Bytes of scratch per thread, past which a call fails with [`Status::OutOfMemory`]; zero
    /// takes 16 GiB.
    pub scratch_limit: usize,
}

/// The devices an executor drives; see [`Executor::for_vram`].
///
/// Mirrors `ustore_executor_for_vram_t`.
#[derive(Clone, Copy, Debug, Default)]
pub struct ExecutorForVRAMConfig<'config> {
    /// Positions in what [`gpu_devices`] lists, of one vendor, one stream each, refused with
    /// [`Status::Device`] where no device holds one; empty takes every listed device of the first
    /// vendor with a known class.
    pub devices: &'config [i32],
    /// The newest class dispatch may pick, refused with [`Status::Unsupported`] when a named device
    /// loads none under it; `None` sets no ceiling.
    pub gpu_class_ceiling: Option<GPUClass>,
    /// Bytes of scratch per device; zero lets it grow as calls ask.
    pub scratch_limit: usize,
    /// How reads and compactions move bytes between the drives and the devices.
    pub gds: GDS,
}

/// The threads that run calls, shared by any number of databases and views.
///
/// An executor serves one call at a time, so a call submitted while another holds it finishes at
/// once with [`Status::Contended`]. A deferred call runs on the executor's first thread in the
/// caller's place, so polling its status alone finishes it, and progress callbacks run on the
/// executor's threads. Dropping the executor waits for the call holding it.
///
/// The default one owns nothing and runs every call on the calling thread.
#[derive(Debug)]
pub struct Executor {
    handle: ffi::ustore_executor_t,
}

// SAFETY: `types.h` shares an executor between any number of databases and threads.
unsafe impl Send for Executor {}
unsafe impl Sync for Executor {}

impl Default for Executor {
    fn default() -> Self {
        Executor { handle: ptr::null_mut() }
    }
}

/// The memory domains an executor serves, viewing `memory_domains`, where an empty list
/// derives every one.
fn ram_options(memory_domains: &[i32]) -> ffi::ustore_ram_options_t {
    ffi::ustore_ram_options_t {
        memory_domains: memory_domains.as_ptr(),
        memory_domains_count: memory_domains.len() as ffi::ustore_size_t,
    }
}

/// The C view of `io` over the media `paths`, which must outlive the call it is passed to.
fn nvme_options(io: &IOOptions, paths: &[ffi::ustore_bytes_view_t]) -> ffi::ustore_nvme_options_t {
    ffi::ustore_nvme_options_t {
        queue_depth: io.queue_depth as ffi::ustore_size_t,
        request_buffer_bytes: io.request_buffer_bytes,
        request_buffers_count: io.request_buffers_count as ffi::ustore_size_t,
        stream_buffer_bytes: io.stream_buffer_bytes,
        stream_buffers_count: io.stream_buffers_count as ffi::ustore_size_t,
        paths: if paths.is_empty() { ptr::null() } else { paths.as_ptr() },
        paths_count: paths.len() as ffi::ustore_size_t,
    }
}

impl Executor {
    /// The executor a constructor wrote, refusing a handle the library left null.
    fn created(handle: ffi::ustore_executor_t, outcome: ffi::ustore_outcome_t) -> Result<Self> {
        check(outcome)?;
        match handle.is_null() {
            true => Err(fail(Status::Internal, "the library returned no executor and no error")),
            false => Ok(Executor { handle }),
        }
    }

    /// Creates an executor of host threads for the RAM, RocksDB and LevelDB engines across the
    /// compute domains local to the memory domains `config` names.
    ///
    /// Calls `ustore_executor_for_ram`.
    pub fn for_ram(config: ExecutorForRAMConfig<'_>) -> Result<Self> {
        let mut handle: ffi::ustore_executor_t = ptr::null_mut();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_executor_for_ram_t {
            executor: &mut handle,
            outcome: &mut outcome,
            ram: ram_options(config.memory_domains),
            cpu_class_ceiling: CPUClass::to_raw(config.cpu_class_ceiling),
            threads: config.threads as ffi::ustore_size_t,
            scratch_limit: config.scratch_limit as ffi::ustore_size_t,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return
        // and copies the domains.
        unsafe { ffi::ustore_executor_for_ram(&mut arguments) };
        Executor::created(handle, outcome)
    }

    /// Creates an executor for the NVMe engine, whose every thread submits and polls its own I/O
    /// ring, and tells every database [`Database::open_nvme`] opens on it to move bytes as `config`
    /// says. Its threads pin to the first cores the calling thread may run on, so make several
    /// executors under narrowed masks.
    ///
    /// Calls `ustore_executor_for_nvme`.
    pub fn for_nvme(config: ExecutorForNVMEConfig<'_>) -> Result<Self> {
        let paths: Vec<ffi::ustore_bytes_view_t> = config.paths.iter().map(|path| path.as_bytes().into()).collect();
        let mut handle: ffi::ustore_executor_t = ptr::null_mut();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_executor_for_nvme_t {
            executor: &mut handle,
            outcome: &mut outcome,
            nvme: nvme_options(&config.io, &paths),
            ram: ram_options(config.memory_domains),
            cpu_class_ceiling: CPUClass::to_raw(config.cpu_class_ceiling),
            threads: config.threads as ffi::ustore_size_t,
            nvme_class: config.nvme_class as ffi::ustore_enum_t,
            scratch_limit: config.scratch_limit as ffi::ustore_size_t,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_executor_for_nvme(&mut arguments) };
        Executor::created(handle, outcome)
    }

    /// Creates an executor on every device `config` names, all of one vendor, with one stream on
    /// each, created and destroyed with it, all fed by the calling thread, which is why this takes
    /// no thread count. Every call computes on the first device, where its arenas in VRAM live, but
    /// a filtered scan, which deals its pages across every device.
    /// [`NVMEOptions::compactions`] places the merges of an NVMe database on its first device.
    ///
    /// Calls `ustore_executor_for_vram`.
    pub fn for_vram(config: ExecutorForVRAMConfig<'_>) -> Result<Self> {
        // SAFETY: no streams are named, so the executor opens its own.
        unsafe { Self::for_vram_adopting(config, &[]) }
    }

    /// Adopts the caller's streams, one per device in `devices` order, an `id<MTLCommandQueue>` on
    /// Apple, in place of the ones [`Executor::for_vram`] opens. The stream stays yours: the
    /// executor waits for it when it closes, and you destroy it after. A null or default stream, a
    /// device named twice or streams beside empty `devices` fail with [`Status::InvalidArgument`],
    /// and a stream on another device than its entry names with [`Status::ConfigMismatch`].
    ///
    /// Calls `ustore_executor_for_vram`.
    ///
    /// # Safety
    /// Every stream must be a live stream of the devices' vendor, and outlive the executor.
    pub unsafe fn for_vram_adopting(config: ExecutorForVRAMConfig<'_>, streams: &[*mut c_void]) -> Result<Self> {
        unsafe {
            if !streams.is_empty() && streams.len() != config.devices.len() {
                return Err(fail(Status::InvalidArgument, "pass no streams or one per device"));
            }
            let mut handle: ffi::ustore_executor_t = ptr::null_mut();
            let mut outcome = ffi::ustore_outcome_t::default();
            let mut arguments = ffi::ustore_executor_for_vram_t {
                executor: &mut handle,
                outcome: &mut outcome,
                vram: ffi::ustore_vram_options_t {
                    devices: config.devices.as_ptr(),
                    devices_count: config.devices.len() as ffi::ustore_size_t,
                },
                gpu_class_ceiling: config.gpu_class_ceiling.map_or(0, |gpu_class| gpu_class as ffi::ustore_enum_t),
                // The C side reads one stream per device from any non-null pointer.
                streams: match streams.is_empty() {
                    true => ptr::null(),
                    false => streams.as_ptr(),
                },
                scratch_limit: config.scratch_limit as ffi::ustore_size_t,
                gds: config.gds,
            };
            // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
            ffi::ustore_executor_for_vram(&mut arguments);
            Executor::created(handle, outcome)
        }
    }

    /// Where its calls compute: [`Residency::VRAM`] when it drives GPUs, else [`Residency::RAM`].
    ///
    /// Calls `ustore_executor_residency`.
    pub fn residency(&self) -> Residency {
        // SAFETY: the handle is the executor's own, which lives until it is dropped.
        match unsafe { ffi::ustore_executor_residency(self.handle) } {
            2 => Residency::VRAM,
            _ => Residency::RAM,
        }
    }

    /// Waits until no call holds the executor, then parks or spins its threads as `mood` asks.
    pub fn drain(&self, mood: Mood) -> Result<()> {
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_executor_drain_t { executor: self.handle, outcome: &mut outcome, mood };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_executor_drain(&mut arguments) };
        check(outcome)
    }
}

impl Drop for Executor {
    fn drop(&mut self) {
        // SAFETY: the handle is null or came from a successful creation, and is freed once, which
        // drains every call first. Arenas borrow the executor, so none lives here.
        unsafe { ffi::ustore_executor_free(self.handle) };
    }
}

// endregion: Executors

// region: Arenas

/// Where an [`Arena`]'s outputs live.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
#[non_exhaustive]
pub enum Residency {
    /// Host pages, which the calling thread reads in place.
    RAM = 1,
    /// One device's memory, which only that device's code reads, or the host too on Apple.
    VRAM = 2,
}

impl fmt::Display for Residency {
    /// Calls `ustore_residency_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_residency_name, *self as ffi::ustore_enum_t))
    }
}

/// Memory the library writes every output whose length scales with a call
/// into, reused across calls.
///
/// It lives in the [`Residency`] it is made in, decided once, and nothing is allocated until a call
/// writes into it. Every call rewinds and refills it, invalidating the previous call's outputs, so
/// a steady loop allocates once. Every verb, blocking or deferred, takes it as `&mut Arena<'_>` and
/// answers outputs that view it in turn, so the compiler both keeps a result from outliving its
/// arena and stops the call that would overwrite it. An arena never outlives the executor that made
/// it, which `'executor` names:
///
/// ```compile_fail,E0505
/// use ustore::{Arena, Executor, ExecutorForRAMConfig, Residency};
///
/// let executor = Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() })?;
/// let arena = Arena::new_in(&executor, Residency::RAM)?;
/// drop(executor);
/// let placed = arena.residency();
/// # Ok::<(), ustore::Error>(())
/// ```
///
/// Mirrors `ustore_arena_t`; dropping it calls `ustore_arena_free`, which waits for the calls
/// still writing into it.
#[derive(Debug)]
pub struct Arena<'executor> {
    pub(crate) handle: ffi::ustore_arena_t,
    executor: PhantomData<&'executor ()>,
}

impl Arena<'static> {
    /// Makes an arena of host pages for calls on the calling thread.
    ///
    /// Calls `ustore_arena_init`.
    pub fn new() -> Result<Self> {
        Arena::made_by(ptr::null_mut(), Residency::RAM)
    }
}

impl<'executor> Arena<'executor> {
    /// The arena `executor` places, where null places it for the calling thread.
    fn made_by(executor: ffi::ustore_executor_t, residency: Residency) -> Result<Self> {
        let mut arena = Arena { handle: ptr::null_mut(), executor: PhantomData };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_arena_init_t {
            arena: &mut arena.handle,
            executor,
            residency: residency as ffi::ustore_enum_t,
            outcome: &mut outcome,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_arena_init(&mut arguments) };
        check(outcome).map(|()| arena)
    }

    /// Makes an arena in `residency`, serving the calls of `executor`, which must compute on a GPU
    /// for [`Residency::VRAM`], or fails with [`Status::Device`]. [`Residency::RAM`] is page-locked
    /// host memory on such an executor, where its calls land their outputs before they are final.
    ///
    /// Calls `ustore_arena_init`.
    pub fn new_in(executor: &'executor Executor, residency: Residency) -> Result<Self> {
        Arena::made_by(executor.handle, residency)
    }

    /// The memory the arena was made in.
    ///
    /// Calls `ustore_arena_residency`.
    pub fn residency(&self) -> Residency {
        // SAFETY: the handle is the arena's own, which lives until it is dropped.
        match unsafe { ffi::ustore_arena_residency(self.handle) } {
            2 => Residency::VRAM,
            _ => Residency::RAM,
        }
    }

    /// Refuses memory host code may not read, before any accessor views it.
    pub(crate) fn host(&self) -> Result<()> {
        host_arena(self.handle)
    }
}

impl Drop for Arena<'_> {
    fn drop(&mut self) {
        // SAFETY: the handle came from the library and is freed once, after the calls still writing
        // into it. Every view and Arrow export borrows the arena, so none outlives it.
        unsafe { ffi::ustore_arena_free(self.handle) };
    }
}

// SAFETY: an arena serves one call at a time, which the `&mut` every verb takes already enforces,
// the library ties it to no thread, and a shared reference only asks the library where it lives.
unsafe impl Send for Arena<'_> {}
unsafe impl Sync for Arena<'_> {}

/// Refuses an arena in the memory of an NVIDIA or AMD device, before any accessor views it.
pub(crate) fn host_arena(handle: ffi::ustore_arena_t) -> Result<()> {
    const ARROW_DEVICE_CUDA: i32 = 2;
    const ARROW_DEVICE_ROCM: i32 = 10;
    let (mut device_type, mut device_id) = (0, 0);
    // SAFETY: both outputs outlive the call, which reads the arena alone.
    unsafe { ffi::ustore_arena_device(handle, &mut device_type, &mut device_id) };
    match device_type {
        ARROW_DEVICE_CUDA | ARROW_DEVICE_ROCM => {
            Err(fail(Status::Device, "the outputs are memory the host may not read"))
        }
        _ => Ok(()),
    }
}

// endregion: Arenas

// region: Database Options

/// What a collection holds, which an engine records beside its name and refuses the verbs
/// of another modality by.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum Modality {
    /// Binary values.
    Blobs = 1,
    /// JSON documents.
    Docs = 2,
    /// Vertices and their edges, which only the graph verbs reach.
    Graph = 3,
    /// Values keyed by strings.
    Strings = 4,
    /// Ordered documents.
    Pages = 5,
}

impl Modality {
    /// The modality an engine reported, or `None` for one a newer library added.
    pub(crate) fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            1 => Some(Modality::Blobs),
            2 => Some(Modality::Docs),
            3 => Some(Modality::Graph),
            4 => Some(Modality::Strings),
            5 => Some(Modality::Pages),
            _ => None,
        }
    }

    /// Whether this build serves collections of the modality; creating one it omits fails with
    /// `Status::Unsupported`.
    ///
    /// Calls `ustore_modalities_compiled`.
    pub fn compiled(self) -> bool {
        // SAFETY: the query reads a constant of the library and takes no arguments.
        let compiled = unsafe { ffi::ustore_modalities_compiled() };
        (compiled >> (self as u32)) & 1 == 1
    }
}

impl fmt::Display for Modality {
    /// Calls `ustore_modality_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_modality_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Modality {
    type Err = Error;

    /// Calls `ustore_modality_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_modality_from_name, Modality::from_raw)
    }
}

/// The isolation the in-memory engine delivers to the transactions of a database.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub enum Isolation {
    /// Reads and writes both take part in one serial order.
    #[default]
    StrictSerializable = 0,
    /// A transaction reads the snapshot it began at and conflicts only on what it wrote.
    Snapshot = 1,
}

impl Isolation {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(Isolation::StrictSerializable),
            1 => Some(Isolation::Snapshot),
            _ => None,
        }
    }
}

impl fmt::Display for Isolation {
    /// Calls `ustore_isolation_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_isolation_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Isolation {
    type Err = Error;

    /// Calls `ustore_isolation_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_isolation_from_name, Isolation::from_raw)
    }
}

/// The engine serving a database, as `ustore_engine_t` spells it.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum Engine {
    /// The in-memory engine of [`Database::init_ram`] and [`Database::open_ram`].
    RAM = 0,
    /// The RocksDB engine of [`Database::open_rocksdb`] and [`Database::view_rocksdb`].
    RocksDB = 1,
    /// The LevelDB engine of [`Database::open_leveldb`].
    LevelDB = 2,
    /// The NVMe engine of [`Database::open_nvme`].
    NVME = 3,
}

impl Engine {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(Engine::RAM),
            1 => Some(Engine::RocksDB),
            2 => Some(Engine::LevelDB),
            3 => Some(Engine::NVME),
            _ => None,
        }
    }
}

impl fmt::Display for Engine {
    /// Calls `ustore_engine_name`.
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_engine_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for Engine {
    type Err = Error;

    /// Calls `ustore_engine_from_name`.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_engine_from_name, Engine::from_raw)
    }
}

/// A directory the data files may occupy, with the bytes they may take there.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub struct DataDirectory<'path> {
    /// The directory, which must exist; on NVMe also an extent of a raw device, like
    /// `/dev/nvme0n1@64GiB+16GiB`.
    pub path: &'path str,
    /// Bytes the files may take there: zero is unlimited on RocksDB and the whole medium on NVMe.
    pub max_bytes: u64,
}

/// How [`Database::init_ram`] starts the in-memory engine.
#[derive(Clone, Copy, Debug, Default)]
pub struct RAMOptions {
    /// How transactions see each other.
    pub isolation: Isolation,
    /// The newest CPU class the database may confine itself to, where a class the CPU lacks narrows
    /// the pick rather than failing and `None` sets no ceiling. [`Database::describe`] reports the
    /// class picked, and [`Status::Unsupported`] means no compiled class fits under it.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Bytes of keys and values the database may hold, past which a write fails with
    /// [`Status::CapacityExhausted`]; zero takes the engine's default.
    pub memory_limit: u64,
    /// Conflicts with concurrent commits a commit of the database's own absorbs before it fails
    /// with [`Status::WriteConflict`]; zero derives 12 per logical core.
    pub commit_conflicts_limit: u64,
}

/// How [`Database::open_ram`] serves a directory through the in-memory engine.
#[derive(Clone, Copy, Debug, Default)]
pub struct RAMOpenOptions<'options> {
    /// The executor the open runs on; `None` opens on the calling thread.
    pub executor: Option<&'options Executor>,
    /// How transactions see each other.
    pub isolation: Isolation,
    /// The newest CPU class the database may confine itself to, where a class the CPU lacks narrows
    /// the pick rather than failing and `None` sets no ceiling. [`Database::describe`] reports the
    /// class picked, and [`Status::Unsupported`] means no compiled class fits under it.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Bytes of keys and values the database may hold, past which a write fails with
    /// [`Status::CapacityExhausted`]; zero takes the engine's default.
    pub memory_limit: u64,
    /// Conflicts with concurrent commits a commit of the database's own absorbs before it fails
    /// with [`Status::WriteConflict`]; zero derives 12 per logical core.
    pub commit_conflicts_limit: u64,
}

/// What [`Database::open_rocksdb`] and [`Database::view_rocksdb`] open.
#[derive(Clone, Copy, Debug, Default)]
pub struct RocksDBOptions<'options> {
    /// The executor the open runs on; `None` opens on the calling thread.
    pub executor: Option<&'options Executor>,
    /// The database's directory, which must exist.
    pub directory: &'options str,
    /// Directories the table files fill in order, or none to keep them in `directory`.
    pub data_directories: &'options [DataDirectory<'options>],
    /// The newest CPU class the database may confine itself to, where a class the CPU lacks narrows
    /// the pick rather than failing and `None` sets no ceiling. [`Database::describe`] reports the
    /// class picked, and [`Status::Unsupported`] means no compiled class fits under it.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Bytes of host memory the engine may cache and buffer; zero takes the engine's default.
    pub memory_limit: u64,
    /// Threads of the pool running the database's flushes and compactions; zero takes the default.
    pub background_threads: usize,
}

impl<'options> RocksDBOptions<'options> {
    /// A database in an existing directory.
    pub fn at(directory: &'options str) -> Self {
        RocksDBOptions { directory, ..RocksDBOptions::default() }
    }
}

/// What [`Database::open_leveldb`] opens.
#[derive(Clone, Copy, Debug, Default)]
pub struct LevelDBOptions<'options> {
    /// The executor the open runs on; `None` opens on the calling thread.
    pub executor: Option<&'options Executor>,
    /// The database's directory, which must exist.
    pub directory: &'options str,
    /// The newest CPU class the database may confine itself to, where a class the CPU lacks narrows
    /// the pick rather than failing and `None` sets no ceiling. [`Database::describe`] reports the
    /// class picked, and [`Status::Unsupported`] means no compiled class fits under it.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Bytes of host memory the engine may cache and buffer; zero takes the engine's default.
    pub memory_limit: u64,
    /// Threads that compact the database, of which LevelDB runs one; zero takes the default.
    pub background_threads: usize,
}

impl<'options> LevelDBOptions<'options> {
    /// A database in an existing directory.
    pub fn at(directory: &'options str) -> Self {
        LevelDBOptions { directory, ..LevelDBOptions::default() }
    }
}

/// What [`Database::open_nvme`] opens, where every zero size or count keeps the engine's default.
#[derive(Clone, Copy, Debug, Default)]
pub struct NVMEOptions<'path> {
    /// The executor the open runs on; `None` opens on the calling thread.
    /// The database moves bytes as one of [`Executor::for_nvme`] says, read once at the open, and
    /// with that call's defaults for any other executor and for none.
    pub executor: Option<&'path Executor>,
    /// The manifest, `<database>.ustore.json` in an existing directory, or the raw address of
    /// the first slot.
    pub manifest: &'path str,
    /// Further data directories the runs land on, the one with the most free bytes taking each.
    pub data_directories: &'path [DataDirectory<'path>],
    /// The executor of [`Executor::for_vram`] whose first device and scratch limit every merge
    /// takes, read once at the open; `None` merges on host threads.
    pub compactions: Option<&'path Executor>,
    /// Bytes of host memory the engine may pin and cache.
    pub memory_limit: u64,
    /// Bytes a transaction may buffer before it must commit.
    pub transaction_max_bytes: u64,
    /// Deltas a transaction may buffer before it must commit.
    pub transaction_max_deltas: usize,
    /// Operations that may run on one collection at once.
    pub collection_concurrency_limit: usize,
    /// Bytes of values each collection may cache.
    pub collection_cache_limit: u64,
    /// Bytes of memory runs a collection holds before the commit that crosses them flushes level 0.
    pub collection_memory_runs_max_bytes: u64,
    /// Deltas of memory runs a collection holds before the commit that crosses
    /// them flushes level 0.
    pub collection_memory_runs_max_deltas: usize,
    /// How many times larger each level of a collection is than the one above it.
    pub collection_level_enlarge_factor: usize,
    /// Bytes of every value of a collection whose values share one size, or zero for varying sizes.
    pub collection_value_size: u64,
    /// Bytes of the largest value of a collection whose values vary in size.
    pub collection_value_max_size: u64,
    /// The newest CPU class the database may confine itself to, where a class the CPU lacks narrows
    /// the pick rather than failing and `None` sets no ceiling. [`Database::describe`] reports the
    /// class picked, and [`Status::Unsupported`] means no compiled class fits under it.
    pub cpu_class_ceiling: Option<CPUClass>,
    /// Conflicts with concurrent commits a commit of the database's own absorbs before it fails
    /// with [`Status::WriteConflict`]; zero derives 12 per logical core.
    pub commit_conflicts_limit: u64,
}

impl<'path> NVMEOptions<'path> {
    /// The database a manifest names, with every default.
    pub fn at(manifest: &'path str) -> Self {
        NVMEOptions { manifest, ..NVMEOptions::default() }
    }
}

/// What [`Database::view_nvme`] opens, where every zero size or count keeps the engine's default.
#[derive(Clone, Copy, Debug, Default)]
pub struct NVMEViewOptions<'path> {
    /// The executor the open runs on; `None` opens on the calling thread.
    pub executor: Option<&'path Executor>,
    /// The manifest of an existing database, `<database>.ustore.json` in its first data directory.
    pub manifest: &'path str,
    /// Further data directories, as the database was opened with.
    pub data_directories: &'path [DataDirectory<'path>],
    /// Bytes of host memory the engine may pin and cache.
    pub memory_limit: u64,
    /// Operations that may run on one collection at once.
    pub collection_concurrency_limit: usize,
    /// Bytes of values each collection may cache.
    pub collection_cache_limit: u64,
    /// The newest CPU class the database may confine itself to; `None` sets no ceiling.
    pub cpu_class_ceiling: Option<CPUClass>,
}

impl<'path> NVMEViewOptions<'path> {
    /// The database a manifest names, with every default.
    pub fn at(manifest: &'path str) -> Self {
        NVMEViewOptions { manifest, ..NVMEViewOptions::default() }
    }
}

/// The executor `executor` names, null for the calling thread.
pub(crate) fn executor_handle(executor: Option<&Executor>) -> ffi::ustore_executor_t {
    executor.map_or(ptr::null_mut(), |executor| executor.handle)
}

// endregion: Database Options

// region: Databases

/// What an open database reports about itself, as `ustore_database_describe` answers it, where every size is the
/// engine's estimate, and zero where the engine keeps none.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub struct Description {
    /// The capabilities of the engine, which `supports_transactions`, `supports_snapshots` and
    /// `saves_snapshots` read.
    capabilities: ffi::ustore_enum_t,
    /// The engine serving the database.
    pub engine: Engine,
    /// How transactions see each other: what the RAM engine was started with, and [`Isolation::Snapshot`] elsewhere.
    pub isolation: Isolation,
    /// The CPU class the engine's calls run as, picked at open under the `cpu_class_ceiling`, or
    /// `None` for RocksDB and LevelDB, which run no class's kernels.
    pub cpu_class: Option<CPUClass>,
    /// Keys across every collection.
    pub keys: usize,
    /// Bytes of memory the engine holds for the data.
    pub memory_bytes: u64,
    /// Bytes the files of the database take on disk.
    pub disk_bytes: u64,
    /// Bytes of the NVMe engine's io_uring arena the locked-memory cap refused to pin, so each
    /// request pins its own.
    pub unpinned_staging_bytes: u64,
    /// Requests the NVMe engine sent unpinned while its arena was pinned, as each crossed a
    /// gibibyte of it.
    pub requests_across_registered_slots: u64,
    /// Conflicts a commit of the database's own absorbs before it fails, as its open named or
    /// derived them, on the RAM and NVMe engines, and zero elsewhere.
    pub commit_conflicts_limit: u64,
}

impl Description {
    /// Whether the engine supports transactions.
    pub fn supports_transactions(self) -> bool {
        self.capabilities & ffi::USTORE_CAPABILITIES_TRANSACTIONS_K != 0
    }

    /// Whether the engine supports snapshots.
    pub fn supports_snapshots(self) -> bool {
        self.capabilities & ffi::USTORE_CAPABILITIES_SNAPSHOTS_K != 0
    }

    /// Whether the engine writes a snapshot out as a database of its own, through
    /// [`Snapshot::save`].
    pub fn saves_snapshots(self) -> bool {
        self.capabilities & ffi::USTORE_CAPABILITIES_SAVES_SNAPSHOTS_K != 0
    }
}

/// An open embedded database, which owns its directory until it is dropped.
///
/// No two processes may open one directory at once, and the handle is shared across threads freely;
/// the transactions taken from it are not. Dropping it waits for every deferred call naming it to
/// finish and never flushes: commits made with [`Durability::Buffered`] and not yet flushed are not
/// on disk, so call [`Database::flush`] first.
#[derive(Debug)]
pub struct Database {
    handle: ffi::ustore_database_t,
}

// SAFETY: `db.h` promises the handle is safe to share across threads from open until free, and
// nothing in this binding keeps per-handle state of its own.
unsafe impl Send for Database {}
unsafe impl Sync for Database {}

/// The C view of `directories`, pointing into the paths they view.
fn data_directories(directories: &[DataDirectory<'_>]) -> Result<Vec<ffi::ustore_data_directory_t>> {
    let mut entries = Vec::new();
    entries
        .try_reserve_exact(directories.len())
        .map_err(|_| fail(Status::OutOfMemory, "the data directories could not be staged"))?;
    entries.extend(directories.iter().map(|directory| ffi::ustore_data_directory_t {
        path: directory.path.as_bytes().into(),
        max_bytes: directory.max_bytes,
    }));
    Ok(entries)
}

impl Database {
    /// This database once its init succeeded, refusing a handle the library left null.
    fn opened(self) -> Result<Self> {
        match self.handle.is_null() {
            true => Err(fail(Status::Internal, "the library returned no database and no error")),
            false => Ok(self),
        }
    }

    /// Starts an empty database of the in-memory engine, on the calling thread, persisting nowhere.
    ///
    /// Calls `ustore_database_init_ram`.
    pub fn init_ram(options: &RAMOptions) -> Result<Self> {
        let mut database = Database { handle: ptr::null_mut() };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_init_ram_t {
            database: &mut database.handle,
            outcome: &mut outcome,
            isolation: options.isolation as ffi::ustore_enum_t,
            cpu_class_ceiling: CPUClass::to_raw(options.cpu_class_ceiling),
            memory_limit: options.memory_limit,
            commit_conflicts_limit: options.commit_conflicts_limit,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_database_init_ram(&mut arguments) };
        check(outcome)?;
        database.opened()
    }

    /// Serves an existing directory in place through the in-memory engine, loading the image it holds, if any, and
    /// rewriting it whole on a flushed commit and on [`Database::flush`], never on drop.
    ///
    /// Calls `ustore_database_open_ram`.
    pub fn open_ram(directory: &str, options: &RAMOpenOptions<'_>) -> Result<Self> {
        let mut database = Database { handle: ptr::null_mut() };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_open_ram_t {
            database: &mut database.handle,
            executor: executor_handle(options.executor),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            directory: directory.as_bytes().into(),
            isolation: options.isolation as ffi::ustore_enum_t,
            cpu_class_ceiling: CPUClass::to_raw(options.cpu_class_ceiling),
            memory_limit: options.memory_limit,
            commit_conflicts_limit: options.commit_conflicts_limit,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_database_open_ram(&mut arguments) };
        check(outcome)?;
        database.opened()
    }

    /// The database `open` serves over `options`, mutable or read-only.
    fn rocksdb(
        options: &RocksDBOptions<'_>,
        open: unsafe extern "C" fn(*mut ffi::ustore_database_open_rocksdb_t),
    ) -> Result<Self> {
        let data_directories = data_directories(options.data_directories)?;
        let mut database = Database { handle: ptr::null_mut() };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_open_rocksdb_t {
            database: &mut database.handle,
            executor: executor_handle(options.executor),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            directory: options.directory.as_bytes().into(),
            data_directories: data_directories.as_ptr(),
            data_directories_count: data_directories.len() as ffi::ustore_size_t,
            cpu_class_ceiling: CPUClass::to_raw(options.cpu_class_ceiling),
            memory_limit: options.memory_limit,
            background_threads: options.background_threads as ffi::ustore_size_t,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { open(&mut arguments) };
        check(outcome)?;
        database.opened()
    }

    /// Serves a directory in place through the RocksDB engine, creating the database when it holds
    /// none, or fails with [`Status::Unsupported`] in a build without the engine.
    ///
    /// Calls `ustore_database_open_rocksdb`.
    pub fn open_rocksdb(options: &RocksDBOptions<'_>) -> Result<Self> {
        Database::rocksdb(options, ffi::ustore_database_open_rocksdb)
    }

    /// Serves an existing directory in place through the RocksDB engine, read-only, or fails with
    /// [`Status::Unsupported`] in a build without the engine.
    ///
    /// The database reads the state its directory held at open, and refuses every call that would
    /// change it with [`Status::ReadOnly`]: writes, removes, transactions, collection creates and
    /// drops, clears and compactions. Snapshots and their saves still serve.
    ///
    /// Calls `ustore_database_view_rocksdb`.
    pub fn view_rocksdb(options: &RocksDBOptions<'_>) -> Result<Self> {
        Database::rocksdb(options, ffi::ustore_database_view_rocksdb)
    }

    /// Serves a directory in place through the LevelDB engine, creating the database when it holds none, or fails
    /// with [`Status::Unsupported`] in a build without the engine.
    ///
    /// Calls `ustore_database_open_leveldb`.
    pub fn open_leveldb(options: &LevelDBOptions<'_>) -> Result<Self> {
        let mut database = Database { handle: ptr::null_mut() };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_open_leveldb_t {
            database: &mut database.handle,
            executor: executor_handle(options.executor),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            directory: options.directory.as_bytes().into(),
            cpu_class_ceiling: CPUClass::to_raw(options.cpu_class_ceiling),
            memory_limit: options.memory_limit,
            background_threads: options.background_threads as ffi::ustore_size_t,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_database_open_leveldb(&mut arguments) };
        check(outcome)?;
        database.opened()
    }

    /// Serves the database a manifest names through the NVMe engine, or fails with
    /// [`Status::Unsupported`] in a build without it.
    ///
    /// Calls `ustore_database_open_nvme`.
    pub fn open_nvme(options: &NVMEOptions<'_>) -> Result<Self> {
        let data_directories = data_directories(options.data_directories)?;
        let mut database = Database { handle: ptr::null_mut() };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_open_nvme_t {
            database: &mut database.handle,
            executor: executor_handle(options.executor),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            directory: options.manifest.as_bytes().into(),
            data_directories: data_directories.as_ptr(),
            data_directories_count: data_directories.len() as ffi::ustore_size_t,
            compactions: executor_handle(options.compactions),
            memory_limit: options.memory_limit,
            transaction_max_bytes: options.transaction_max_bytes,
            transaction_max_deltas: options.transaction_max_deltas as ffi::ustore_size_t,
            collection_concurrency_limit: options.collection_concurrency_limit as ffi::ustore_size_t,
            collection_cache_limit: options.collection_cache_limit,
            collection_memory_runs_max_bytes: options.collection_memory_runs_max_bytes,
            collection_memory_runs_max_deltas: options.collection_memory_runs_max_deltas as ffi::ustore_size_t,
            collection_level_enlarge_factor: options.collection_level_enlarge_factor as ffi::ustore_size_t,
            collection_value_size: options.collection_value_size,
            collection_value_max_size: options.collection_value_max_size,
            cpu_class_ceiling: CPUClass::to_raw(options.cpu_class_ceiling),
            commit_conflicts_limit: options.commit_conflicts_limit,
        };
        // SAFETY: every pointer in `arguments` outlives the call, the paths included.
        unsafe { ffi::ustore_database_open_nvme(&mut arguments) };
        check(outcome)?;
        database.opened()
    }

    /// Serves the database a manifest names through the NVMe engine, read-only, or fails with
    /// [`Status::Unsupported`] in a build without it.
    ///
    /// The database reads the state its manifest named at open and writes nothing to any data
    /// directory, refusing every call that would change it with [`Status::ReadOnly`]. Snapshots and
    /// their saves still serve.
    ///
    /// Calls `ustore_database_view_nvme`.
    pub fn view_nvme(options: &NVMEViewOptions<'_>) -> Result<Self> {
        let data_directories = data_directories(options.data_directories)?;
        let mut database = Database { handle: ptr::null_mut() };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_view_nvme_t {
            database: &mut database.handle,
            executor: executor_handle(options.executor),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            directory: options.manifest.as_bytes().into(),
            data_directories: data_directories.as_ptr(),
            data_directories_count: data_directories.len() as ffi::ustore_size_t,
            memory_limit: options.memory_limit,
            collection_concurrency_limit: options.collection_concurrency_limit as ffi::ustore_size_t,
            collection_cache_limit: options.collection_cache_limit,
            cpu_class_ceiling: CPUClass::to_raw(options.cpu_class_ceiling),
        };
        // SAFETY: every pointer in `arguments` outlives the call, the paths included.
        unsafe { ffi::ustore_database_view_nvme(&mut arguments) };
        check(outcome)?;
        database.opened()
    }

    /// The engine behind this database, what it supports and how much it holds.
    ///
    /// Calls `ustore_database_describe`.
    pub fn describe(&self) -> Result<Description> {
        let mut description = ffi::ustore_database_description_t::default();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_database_describe_t {
            database: self.handle,
            executor: ptr::null_mut(),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            description: &mut description,
        };
        // SAFETY: every pointer in `arguments` outlives the call.
        unsafe { ffi::ustore_database_describe(&mut arguments) };
        check(outcome)?;
        let (Some(engine), Some(isolation)) =
            (Engine::from_raw(description.engine), Isolation::from_raw(description.isolation))
        else {
            return Err(fail(Status::Malformed, "the engine described itself in values a newer library added"));
        };
        Ok(Description {
            capabilities: description.capabilities,
            engine,
            isolation,
            cpu_class: CPUClass::from_raw(description.cpu_class),
            keys: description.keys as usize,
            memory_bytes: description.memory_bytes,
            disk_bytes: description.disk_bytes,
            unpinned_staging_bytes: description.unpinned_staging_bytes,
            requests_across_registered_slots: description.requests_across_registered_slots,
            commit_conflicts_limit: description.commit_conflicts_limit,
        })
    }

    /// Empties every collection at once at the head; see [`On::clear`].
    pub fn clear(&self, mode: DropMode) -> Result<()> {
        self.head().clear(mode)
    }

    /// Reclaims the space overwritten and removed data still takes, one unit at a time; see
    /// [`On::compact`].
    pub fn compact<'config, 'database, Plan: BorrowMut<CompactPlan<'database>>, Phase: BorrowMut<PhaseProgress>>(
        &self,
        config: impl Into<CompactConfig<'config, Plan, Phase>>,
    ) -> Result<()> {
        self.head().compact(config)
    }

    /// A fresh compaction plan of this database, which the first [`On::compact`] holding it opens.
    pub fn compact_plan(&self) -> CompactPlan<'_> {
        CompactPlan { handle: ptr::null_mut(), opened_on: self.handle, database: PhantomData }
    }

    /// Makes every commit that returned before the call durable; see [`On::flush`].
    pub fn flush(&self) -> Result<()> {
        self.head().flush()
    }

    /// The head of the database, where writes land and reads see the latest committed state.
    pub fn head(&self) -> On<'_> {
        On::of(Handles {
            database: self.handle,
            view: ptr::null_mut(),
            transaction: ptr::null_mut(),
            snapshot: ptr::null_mut(),
            executor: ptr::null_mut(),
            watch: Watch::Keys,
        })
    }

    /// Begins a transaction over this database, which conflicts rather than blocks.
    pub fn transaction(&self) -> Result<Transaction<'_>> {
        let mut handle: ffi::ustore_transaction_t = ptr::null_mut();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_transaction_init_t {
            transaction: &mut handle,
            database: self.handle,
            executor: ptr::null_mut(),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
        };
        // SAFETY: every pointer in `arguments` outlives the call.
        unsafe { ffi::ustore_transaction_init(&mut arguments) };
        check(outcome)?;
        match handle.is_null() {
            true => Err(fail(Status::Internal, "the library returned no transaction and no error")),
            false => Ok(Transaction { database: self, handle }),
        }
    }

    /// Pins a point-in-time view of the database, which it releases when dropped.
    pub fn snapshot(&self) -> Result<Snapshot<'_>> {
        let mut handle: ffi::ustore_snapshot_t = ptr::null_mut();
        let mut read_stamp = ReadStamp::default();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_snapshot_init_t {
            snapshot: &mut handle,
            database: self.handle,
            executor: ptr::null_mut(),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            read_stamp: &mut read_stamp.0,
        };
        // SAFETY: every pointer in `arguments` outlives the call.
        unsafe { ffi::ustore_snapshot_init(&mut arguments) };
        check(outcome)?;
        match handle.is_null() {
            true => Err(fail(Status::Internal, "the library returned no snapshot and no error")),
            false => Ok(Snapshot { database: self, handle, read_stamp }),
        }
    }

    /// Creates an empty collection holding `modality` and binds `name` to it, refusing a name already in use.
    ///
    /// Calls `ustore_collection_create`.
    pub fn collection_create(&self, name: &str, modality: Modality) -> Result<CollectionID> {
        crate::strings::create_named(self.handle, name, modality)
    }

    /// Removes the contents of a collection, or the collection itself together with its name.
    pub fn collection_drop(&self, collection: CollectionID, mode: DropMode) -> Result<()> {
        self.head().collection_drop(collection, mode)
    }

    /// The raw handle the modality verbs pass across the boundary.
    pub(crate) fn handle(&self) -> ffi::ustore_database_t {
        self.handle
    }
}

impl Drop for Database {
    fn drop(&mut self) {
        // SAFETY: the handle came from a successful open, or is the null a failed one leaves, which
        // the free ignores, and is freed once, while the library waits for the deferred calls
        // naming it, forgotten ones included. Every handle it began borrows it, so none lives here.
        unsafe { ffi::ustore_database_free(self.handle) };
    }
}

// endregion: Databases

// region: Receivers

/// The one view a call addresses: the head of a [`Database`], a [`Transaction`], or a [`Snapshot`], which is its
/// `Parent`, with the executor its calls run on and how they complete.
///
/// Every read, write and scan hangs off this type, so a call naming two views at once cannot be written. Reads
/// pass the `ustore_view_t` it holds, writes pass its transaction and whether that watches them, and the view is
/// as cheap to copy as the handles it views in its parent.
///
/// The parent decides which verbs exist beyond the reads every view serves: the head and a transaction write, only
/// the head clears, compacts and drops collections, only a transaction stages, commits, rolls back and resets, and
/// only a snapshot saves.
///
/// Every verb of a blocking view returns once its call is final and answers what it produced, on the calling thread
/// or, after [`On::on`], on that executor. The same verb of a [`DeferredOn`], which
/// [`On::deferred`] makes, returns once its call is submitted and answers a [`Deferred`].
#[derive(Debug)]
pub struct On<'view, Parent = Database, Completion = Blocking> {
    handles: Handles,
    parent: PhantomData<(&'view Parent, Completion)>,
}

impl<Parent, Completion> Clone for On<'_, Parent, Completion> {
    fn clone(&self) -> Self {
        *self
    }
}

impl<Parent, Completion> Copy for On<'_, Parent, Completion> {}

/// A view whose verbs defer their calls on an executor, each answering a [`Deferred`].
pub type DeferredOn<'view, Parent = Database> = On<'view, Parent, Deferring>;

impl<'view, Parent, Completion> On<'view, Parent, Completion> {
    /// The view of `handles`, which the parent's reference keeps open for `'view`.
    fn of(handles: Handles) -> Self {
        On { handles, parent: PhantomData }
    }

    /// This view with every call through it running on `executor`.
    pub fn on<'with>(self, executor: &'with Executor) -> On<'with, Parent, Completion>
    where
        'view: 'with,
    {
        On::of(Handles { executor: executor.handle, ..self.handles })
    }

    /// This view with every verb through it deferred on `executor`, answering a [`Deferred`].
    pub fn deferred<'with>(self, executor: &'with Executor) -> DeferredOn<'with, Parent>
    where
        'view: 'with,
    {
        On::of(Handles { executor: executor.handle, ..self.handles })
    }

    /// The database every call through this view reaches.
    pub(crate) fn database(&self) -> ffi::ustore_database_t {
        self.handles.database
    }

    /// The executor every call through this view runs on, null for the calling thread.
    pub(crate) fn executor(&self) -> ffi::ustore_executor_t {
        self.handles.executor
    }

    /// What every read through this view sees, null at the head.
    pub(crate) fn view(&self) -> ffi::ustore_view_t {
        self.handles.view
    }

    /// The transaction every write through this view joins, null at the head.
    pub(crate) fn transaction(&self) -> ffi::ustore_transaction_t {
        self.handles.transaction
    }

    /// Whether the transaction records what the writes through this view touch.
    pub(crate) fn watch(&self) -> Watch {
        self.handles.watch
    }
}

/// What a verb answers through `Receiver`: what the call produced, or a [`Deferred`].
pub(crate) type Deferrable<'view, Receiver, Verb> =
    <<Receiver as ViewVerbs<'view>>::Completion as sealed::Completion>::Deferrable<'view, Verb>;

/// The verbs every view serves, written once for every receiver: `&Database` blocks on the calling
/// thread at the head, `&Transaction` inside the transaction, watching the keys it touches,
/// `&Snapshot` at the snapshot, and an [`On`] on its executor, blocking or deferred. Each modality
/// extends it with its own verbs, as [`BlobsVerbs`] does.
///
/// [`BlobsVerbs`]: crate::BlobsVerbs
///
/// Rust-only.
pub trait ViewVerbs<'view>: Copy {
    /// The handle the view reads through: a [`Database`], a [`Transaction`] or a [`Snapshot`].
    type Parent: 'view;
    /// [`Blocking`] or [`Deferring`].
    type Completion: sealed::Completion + 'view;

    /// The view every verb of this receiver goes through.
    #[doc(hidden)]
    fn receiver(self) -> On<'view, Self::Parent, Self::Completion>;

    /// Every collection the database holds at this view's snapshot or at the head, exported into the arena.
    ///
    /// Calls `ustore_collection_list`.
    fn collection_list<'arena>(self, arena: &'arena mut Arena<'_>) -> Deferrable<'view, Self, CollectionList<'arena>> {
        let verb = CollectionList { arena, written: 0, collections: Address::default() };
        <Self::Completion as sealed::Completion>::answer(&self.receiver(), verb)
    }
}

impl<'view> ViewVerbs<'view> for &'view Database {
    type Parent = Database;
    type Completion = Blocking;

    fn receiver(self) -> On<'view> {
        self.head()
    }
}

impl<'view, 'db> ViewVerbs<'view> for &'view Transaction<'db> {
    type Parent = Transaction<'db>;
    type Completion = Blocking;

    fn receiver(self) -> On<'view, Transaction<'db>> {
        self.view(Watch::Keys)
    }
}

impl<'view, 'db> ViewVerbs<'view> for &'view Snapshot<'db> {
    type Parent = Snapshot<'db>;
    type Completion = Blocking;

    fn receiver(self) -> On<'view, Snapshot<'db>> {
        self.view()
    }
}

impl<'view, Parent, Completion: sealed::Completion + 'view> ViewVerbs<'view> for On<'view, Parent, Completion> {
    type Parent = Parent;
    type Completion = Completion;

    fn receiver(self) -> Self {
        self
    }
}

impl<'view, Completion: sealed::Completion> On<'view, Database, Completion> {
    /// Removes the contents of a collection, or the collection itself together with its name, which only the head
    /// does, since collections are created and dropped nowhere else.
    ///
    /// Calls `ustore_collection_drop`.
    pub fn collection_drop(
        &self,
        collection: CollectionID,
        mode: DropMode,
    ) -> Completion::Deferrable<'view, CollectionDrop> {
        Completion::answer(self, CollectionDrop { collection, mode })
    }

    /// Empties every collection at once, as [`On::collection_drop`] empties one: every pair,
    /// keeping the collections and their names; every collection with its name; or every value,
    /// keeping the keys where the engine can.
    ///
    /// The RAM, RocksDB and NVMe engines refuse to drop the collections while a snapshot is open,
    /// and NVMe also while a transaction is, with [`Status::Contended`], since the snapshot belongs
    /// to its holder.
    ///
    /// Calls `ustore_database_clear`.
    pub fn clear(&self, mode: DropMode) -> Completion::Deferrable<'view, Clear> {
        Completion::answer(self, Clear { mode })
    }

    /// Reclaims the space overwritten and removed data still takes: RocksDB and LevelDB flush and
    /// compact their trees, the NVMe engine flushes its memory runs and merges its levels, and the
    /// RAM engine frees the versions no reader needs and rewrites its image.
    ///
    /// The work runs in [`Phase`]s, each engine running the ones it has, and the merge runs one
    /// unit at a time: a collection on RAM and LevelDB, a column family on RocksDB, a pass on NVMe.
    /// `progress` counts the bytes of the units where the engine measures them, as RocksDB does,
    /// and one per unit elsewhere. A cancel stops between units, keeping what it compacted. Without
    /// a plan the call runs to its end; a fresh [`CompactPlan`] opens one that a cancel leaves
    /// live, and the next call naming it continues from the unit it stopped at, on the same
    /// database. A database admits one live plan at a time, answering [`Status::Contended`] to a
    /// second until the first is dropped.
    ///
    /// Calls `ustore_database_compact`.
    pub fn compact<'config, 'database, Plan: BorrowMut<CompactPlan<'database>>, Phase: BorrowMut<PhaseProgress>>(
        &self,
        config: impl Into<CompactConfig<'config, Plan, Phase>>,
    ) -> Completion::Deferrable<'view, Compact<'config, Plan, Phase>>
    where
        Completion: sealed::Accepts<CompactConfig<'config, Plan, Phase>>,
    {
        Completion::answer(self, Compact { config: config.into(), answer: Ok(()) })
    }

    /// Makes every commit that returned before this call durable, as if each had asked for
    /// [`Durability::Flushed`]. LevelDB syncs only its current log, so a commit in a log it already
    /// rotated stays unsynced until its compaction lands.
    ///
    /// Calls `ustore_database_flush`.
    pub fn flush(&self) -> Completion::Deferrable<'view, Flush> {
        Completion::answer(self, Flush)
    }
}

/// A listing of the collections a view sees; see [`ViewVerbs::collection_list`].
#[derive(Debug)]
pub struct CollectionList<'arena> {
    arena: &'arena Arena<'arena>,
    written: ffi::ustore_size_t,
    collections: Address<CollectionID>,
}

impl<'arena> sealed::Calling for CollectionList<'arena> {
    type Arguments = ffi::ustore_collection_list_t;
    type Output = &'arena [CollectionID];
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_collection_list_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            snapshot: handles.snapshot(),
            collections: &mut self.collections.0,
            modalities: ptr::null_mut(),
            names: ptr::null_mut(),
            written: &mut self.written,
            arena: self.arena.handle,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_collection_list(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<&'arena [CollectionID]>, ()) {
        let output = status.and_then(|()| {
            self.arena.host()?;
            // SAFETY: a successful listing writes `written` identifiers into the arena, which stays
            // held for as long as the slice does.
            Ok(unsafe { exported_slice(self.collections.0, self.written as usize) })
        });
        (output, ())
    }
}

/// A removal of the contents of a collection, or of the collection with its name; see
/// [`On::collection_drop`].
#[derive(Debug)]
pub struct CollectionDrop {
    collection: CollectionID,
    mode: DropMode,
}

impl sealed::Calling for CollectionDrop {
    type Arguments = ffi::ustore_collection_drop_t;
    type Output = ();
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_collection_drop_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            collection: self.collection,
            mode: self.mode as ffi::ustore_enum_t,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_collection_drop(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, ()) {
        (status, ())
    }
}

/// An emptying of every collection at once; see [`On::clear`].
#[derive(Debug)]
pub struct Clear {
    mode: DropMode,
}

impl sealed::Calling for Clear {
    type Arguments = ffi::ustore_database_clear_t;
    type Output = ();
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_database_clear_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            mode: self.mode as ffi::ustore_enum_t,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_database_clear(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, ()) {
        (status, ())
    }
}

/// How a compaction reports, and the plan it opens or continues; see [`On::compact`].
///
/// A blocking call views its plan and phase; a deferred one owns them, and
/// [`Deferred::with_inputs`] hands them back.
#[derive(Debug)]
pub struct CompactConfig<'config, Plan = &'config mut CompactPlan<'config>, Phase = &'config mut PhaseProgress> {
    /// Reports the units done and stops between units wherever it says to.
    pub progress: Option<Progress<'config>>,
    /// A plan a cancel leaves live and the next call continues, opened when fresh; `None` runs to
    /// the end.
    pub plan: Option<Plan>,
    /// Where the call stopped, [`Phase::Done`] once the compaction ended.
    pub phase: Option<Phase>,
}

impl Default for CompactConfig<'_> {
    fn default() -> Self {
        CompactConfig { progress: None, plan: None, phase: None }
    }
}

impl<'config> From<Option<Progress<'config>>> for CompactConfig<'config> {
    fn from(progress: Option<Progress<'config>>) -> Self {
        CompactConfig { progress, ..CompactConfig::default() }
    }
}

impl<'database> From<CompactPlan<'database>> for CompactConfig<'_, CompactPlan<'database>, PhaseProgress> {
    /// A deferred call owning `plan` and the phase it writes.
    fn from(plan: CompactPlan<'database>) -> Self {
        CompactConfig { progress: None, plan: Some(plan), phase: Some(PhaseProgress::default()) }
    }
}

/// A compaction in flight between calls, which its drop frees, opening the database to another.
///
/// [`Database::compact_plan`] makes a fresh one, opened by the first call holding it, and every
/// call naming it runs on the database it was opened with, on any host executor. A plan never
/// outlives its database, which `'database` names:
///
/// ```compile_fail,E0505
/// use ustore::{Database, RAMOptions};
///
/// let database = Database::init_ram(&RAMOptions::default())?;
/// let plan = database.compact_plan();
/// drop(database);
/// assert!(!plan.is_open());
/// # Ok::<(), ustore::Error>(())
/// ```
///
/// Mirrors `ustore_database_compact_plan_t`.
#[derive(Debug)]
pub struct CompactPlan<'database> {
    handle: ffi::ustore_database_compact_plan_t,
    // The database that made the plan, whose calls alone take it, as the library trusts its caller
    // with that.
    opened_on: ffi::ustore_database_t,
    database: PhantomData<&'database Database>,
}

impl CompactPlan<'_> {
    /// Whether a call opened the plan.
    pub fn is_open(&self) -> bool {
        !self.handle.is_null()
    }
}

impl Drop for CompactPlan<'_> {
    /// Calls `ustore_database_compact_plan_free`.
    fn drop(&mut self) {
        // SAFETY: a call borrows or owns the plan until it is final, so none names it here, and its
        // database outlives it.
        unsafe { ffi::ustore_database_compact_plan_free(self.handle) }
    }
}

// SAFETY: a plan is driven by one call at a time, which the `&mut` or the ownership holding it
// enforces.
unsafe impl Send for CompactPlan<'_> {}

/// A compaction of every collection; see [`On::compact`].
#[derive(Debug)]
pub struct Compact<'config, Plan, Phase> {
    config: CompactConfig<'config, Plan, Phase>,
    /// The refusal of a plan of another database, answered once the call is final, so a deferred
    /// one still hands the plan back.
    answer: Result<()>,
}

impl<'config, 'database, Plan: BorrowMut<CompactPlan<'database>>, Phase: BorrowMut<PhaseProgress>> sealed::Calling
    for Compact<'config, Plan, Phase>
{
    type Arguments = ffi::ustore_database_compact_t;
    type Output = ();
    type Inputs = CompactConfig<'config, Plan, Phase>;

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        let config = &mut self.config;
        let mut database = handles.database();
        if config.plan.as_mut().is_some_and(|plan| plan.borrow_mut().opened_on != database) {
            self.answer = Err(fail(Status::InvalidArgument, "the plan belongs to another database"));
            // The library refuses a null database before it reads the plan
            database = ptr::null_mut();
        }
        Ok(ffi::ustore_database_compact_t {
            database,
            executor: handles.executor(),
            outcome,
            completion,
            progress: lowered_progress(&config.progress, 0),
            plan: config.plan.as_mut().map_or(ptr::null_mut(), |plan| &mut plan.borrow_mut().handle),
            phase: config.phase.as_mut().map_or(ptr::null_mut(), |phase| phase.borrow_mut()),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_database_compact(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, Self::Inputs) {
        (self.answer.and(status), self.config)
    }
}

/// A flush of every commit that returned; see [`On::flush`].
#[derive(Debug)]
pub struct Flush;

impl sealed::Calling for Flush {
    type Arguments = ffi::ustore_database_flush_t;
    type Output = ();
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_database_flush_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_database_flush(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, ()) {
        (status, ())
    }
}

// endregion: Receivers

// region: Calls

/// The traits only this crate implements.
pub(crate) mod sealed {
    use super::{On, Result, ffi};

    /// The handles every call through a view names, which a deferred call keeps until it submits.
    #[derive(Clone, Copy, Debug)]
    pub struct Handles {
        pub(crate) database: ffi::ustore_database_t,
        pub(crate) view: ffi::ustore_view_t,
        pub(crate) transaction: ffi::ustore_transaction_t,
        pub(crate) snapshot: ffi::ustore_snapshot_t,
        pub(crate) executor: ffi::ustore_executor_t,
        pub(crate) watch: super::Watch,
    }

    // SAFETY: `db.h` shares a database across threads, and a transaction or snapshot goes with the
    // calls naming it.
    unsafe impl Send for Handles {}

    impl Handles {
        /// The database every call through this view reaches.
        pub fn database(&self) -> ffi::ustore_database_t {
            self.database
        }

        /// The executor every call through this view runs on, null for the calling thread.
        pub fn executor(&self) -> ffi::ustore_executor_t {
            self.executor
        }

        /// What every read through this view sees, null at the head.
        pub fn view(&self) -> ffi::ustore_view_t {
            self.view
        }

        /// The transaction every write through this view joins, null at the head.
        pub fn transaction(&self) -> ffi::ustore_transaction_t {
            self.transaction
        }

        /// Whether the transaction records what the writes through this view touch.
        pub fn watch(&self) -> super::Watch {
            self.watch
        }

        /// The snapshot a listing through this view reads, null at the head and inside a
        /// transaction, whose listings read the head as well.
        pub fn snapshot(&self) -> ffi::ustore_snapshot_t {
            self.snapshot
        }
    }

    /// One verb over one `#[repr(C)]` argument struct: where the arguments point, which C entry point takes them,
    /// and what a successful call hands back.
    pub trait Calling: Sized {
        /// The argument struct of the verb's C entry point.
        type Arguments;
        /// What a successful call hands back.
        type Output;
        /// The inputs the verb took, in argument order, handed back once the call is final.
        type Inputs;

        /// The arguments over the inputs and outputs this verb holds.
        ///
        /// The arguments point into `self`, so the verb stays in place until the call they feed is final.
        fn arguments(
            &mut self,
            handles: &Handles,
            outcome: *mut ffi::ustore_outcome_t,
            completion: ffi::ustore_completion_t,
        ) -> Result<Self::Arguments>;

        /// Passes `arguments` to the verb's C entry point.
        ///
        /// # Safety
        /// Everything `arguments` points to stays alive and in place until the outcome is final.
        unsafe fn call(arguments: *mut Self::Arguments);

        /// What the verb hands back once its outcome is `status`, beside the inputs it took.
        fn finish(self, status: Result<()>) -> (Result<Self::Output>, Self::Inputs);
    }

    /// How the verbs of a view complete, which decides what each of them answers.
    pub trait Completion: Sized {
        /// A verb's answer: `Result<Output>` blocking, `Result<Deferred<'view, Verb>>` deferred.
        type Deferrable<'view, Verb: Calling>;

        /// Runs `verb` through `view`, or readies it there.
        fn answer<'view, Parent, Verb: Calling>(
            view: &On<'view, Parent, Self>,
            verb: Verb,
        ) -> Self::Deferrable<'view, Verb>;
    }

    /// The inputs a completion takes: a blocking view takes references and owned values alike,
    /// while a deferring one takes only what it owns outright, since the library reads its inputs
    /// after the verb returns. Both hold the arena, which no call reads as an input, and whose free
    /// waits for the calls writing into it.
    #[diagnostic::on_unimplemented(
        message = "a deferred view needs owned inputs",
        label = "the library would still read this reference after the verb returns",
        note = "pass keys or edges in an array or a `Vec`, keys beside a `BytesTape` or a `CharsTape`, paths in a \
                `CharsTape`, columns in a `Vec<Column<'static>>`, names as a `String`, and `'static` collections, \
                roles, fields, names, predicates and progress handlers"
    )]
    pub trait Accepts<Input> {}

    /// The parents whose views write: the head of a database and a transaction, while a snapshot only reads.
    pub trait Writable {}

    /// The offsets of a tape the library reads as it stands: 32-bit or 64-bit.
    pub trait TapeOffset: stringtape::OffsetType {
        /// The view of the tape whose `offsets` split `bytes`, one more offset than strings.
        fn tape(bytes: &[u8], offsets: &[Self]) -> ffi::ustore_strings_view_t;
    }
}

/// The completion of an [`On`], whose verbs return once their call is final and answer what it
/// produced.
#[derive(Clone, Copy, Debug)]
pub struct Blocking;

/// The completion of a [`DeferredOn`], whose verbs answer a [`Deferred`] that submits its call when
/// first awaited or waited on.
#[derive(Clone, Copy, Debug)]
pub struct Deferring;

impl sealed::Completion for Blocking {
    type Deferrable<'view, Verb: sealed::Calling> = Result<Verb::Output>;

    fn answer<'view, Parent, Verb: sealed::Calling>(
        view: &On<'view, Parent, Blocking>,
        mut verb: Verb,
    ) -> Result<Verb::Output> {
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = verb.arguments(&view.handles, &mut outcome, ffi::ustore_completion_t::Blocking)?;
        // SAFETY: the arguments point into `verb` and `outcome`, which stay in place until the
        // call returns, and a blocking call is final on return.
        unsafe { Verb::call(&mut arguments) };
        verb.finish(check(outcome)).0
    }
}

impl sealed::Completion for Deferring {
    type Deferrable<'view, Verb: sealed::Calling> = Result<Deferred<'view, Verb>>;

    fn answer<'view, Parent, Verb: sealed::Calling>(
        view: &On<'view, Parent, Deferring>,
        mut verb: Verb,
    ) -> Result<Deferred<'view, Verb>> {
        // The refusals the binding catches surface here, while the arguments taken at this address
        // are dropped unused.
        let mut outcome = ffi::ustore_outcome_t::default();
        verb.arguments(&view.handles, &mut outcome, ffi::ustore_completion_t::Deferred)?;
        Ok(Deferred {
            call: UnsafeCell::new(Call {
                outcome,
                arguments: MaybeUninit::uninit(),
                view: view.handles,
                verb: ManuallyDrop::new(verb),
            }),
            stage: CallStage::Unsubmitted,
            view: PhantomData,
            pinned: PhantomPinned,
        })
    }
}

impl<Input> sealed::Accepts<Input> for Blocking {}

// Owned inputs alone, so a forgotten `Deferred` leaks them rather than leaving the library memory
// freed under it
impl sealed::Accepts<Vec<Key>> for Deferring {}
impl<const COUNT: usize> sealed::Accepts<[Key; COUNT]> for Deferring {}
impl<Keys, Offset: stringtape::OffsetType> sealed::Accepts<(Keys, BytesTape<Offset>)> for Deferring where
    Deferring: sealed::Accepts<Keys>
{
}
impl<Keys, Offset: stringtape::OffsetType> sealed::Accepts<(Keys, CharsTape<Offset>)> for Deferring where
    Deferring: sealed::Accepts<Keys>
{
}
impl<Keys, Paths, Values> sealed::Accepts<(Keys, Paths, Values)> for Deferring where
    Deferring: sealed::Accepts<Keys> + sealed::Accepts<Paths> + sealed::Accepts<Values>
{
}
impl<Field, Texts> sealed::Accepts<KeyedBy<Field, Texts>> for Deferring where
    Deferring: sealed::Accepts<Field> + sealed::Accepts<Texts>
{
}
impl<Offset: stringtape::OffsetType> sealed::Accepts<CharsTape<Offset>> for Deferring {}
impl sealed::Accepts<Vec<Column<'static>>> for Deferring {}
impl<const COUNT: usize> sealed::Accepts<[Column<'static>; COUNT]> for Deferring {}
impl sealed::Accepts<String> for Deferring {}
impl sealed::Accepts<&'static str> for Deferring {}
impl sealed::Accepts<Vec<Edge>> for Deferring {}
impl<const COUNT: usize> sealed::Accepts<[Edge; COUNT]> for Deferring {}
impl sealed::Accepts<Collections<'static>> for Deferring {}
impl sealed::Accepts<Roles<'static>> for Deferring {}
impl<Plan, Phase: 'static> sealed::Accepts<CompactConfig<'static, Plan, Phase>> for Deferring where
    Deferring: sealed::Accepts<Plan>
{
}
impl sealed::Accepts<CompactPlan<'_>> for Deferring {}
impl sealed::Accepts<&'static mut CompactPlan<'static>> for Deferring {}
impl<Path> sealed::Accepts<SaveConfig<'static, Path>> for Deferring where Deferring: sealed::Accepts<Path> {}
impl sealed::Accepts<Matching<'static>> for Deferring {}
impl sealed::Accepts<crate::strings::TextRange<'static>> for Deferring {}
impl sealed::Accepts<Range<&'static str>> for Deferring {}

impl sealed::Writable for Database {}
impl sealed::Writable for Transaction<'_> {}

/// How far a [`Deferred`] got.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum CallStage {
    Unsubmitted,
    Submitted,
    Answered,
}

/// What the library reads and writes while a call is in flight, reached only through raw pointers.
struct Call<Verb: sealed::Calling> {
    outcome: ffi::ustore_outcome_t,
    /// Written at submission.
    arguments: MaybeUninit<Verb::Arguments>,
    view: Handles,
    /// The owned inputs, the output slots and the arena reference.
    verb: ManuallyDrop<Verb>,
}

/// A call submitted on its first poll or on [`Deferred::wait`], at the address it is pinned at, so
/// its outcome, arguments, inputs and output slots live inline and need no allocation.
///
/// It is the `Future` of its call: `.await` submits it and polls `ustore_outcome_status` until the
/// call is final, asking to be polled again in between, while [`Deferred::wait`] submits it and
/// blocks in `ustore_outcome_wait`.
/// Dropping a submitted one waits for it, and dropping one never awaited submits nothing. `'view`
/// is the lifetime of the [`DeferredOn`] that made it.
///
/// An arena serves one call at a time, so a second call into the arena of a pending one fails to
/// compile:
///
/// ```compile_fail,E0499
/// use ustore::{Arena, BlobsVerbs, Database, Executor, ExecutorForRAMConfig, Key, Modality, RAMOptions, Residency};
///
/// let database = Database::init_ram(&RAMOptions::default())?;
/// let executor = Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() })?;
/// let mut arena = Arena::new_in(&executor, Residency::RAM)?;
/// let people = database.collection_create("people", Modality::Blobs)?;
/// let first = database.head().deferred(&executor).read(people, vec![Key::from(1u64)], &mut arena)?;
/// let second = database.head().deferred(&executor).read(people, vec![Key::from(2u64)], &mut arena)?;
/// first.wait()?;
/// second.wait()?;
/// # Ok::<(), ustore::Error>(())
/// ```
///
/// Rust-only; polling calls `ustore_outcome_status`, and waiting and dropping call `ustore_outcome_wait`.
#[must_use = "a deferred call runs only once awaited or waited on"]
pub struct Deferred<'view, Verb: sealed::Calling> {
    /// The library writes here while `stage` is `Submitted`.
    call: UnsafeCell<Call<Verb>>,
    stage: CallStage,
    view: PhantomData<&'view ()>,
    #[allow(dead_code, reason = "a marker, which makes the call `!Unpin`")]
    pinned: PhantomPinned,
}

// SAFETY: until submission it is plain data, and once submitted it is pinned and only the
// library reaches it.
unsafe impl<Verb: sealed::Calling + Send> Send for Deferred<'_, Verb> {}

impl<'view, Verb: sealed::Calling> Deferred<'view, Verb> {
    /// The outcome the library finishes, reached without a reference to the call.
    fn outcome(&self) -> *mut ffi::ustore_outcome_t {
        // SAFETY: the call lives as long as `self`, and only a raw pointer to it is taken.
        unsafe { ptr::addr_of_mut!((*self.call.get()).outcome) }
    }

    /// Hands the call to the library at the address it is pinned at.
    fn submit(self: Pin<&mut Self>) {
        // SAFETY: nothing is moved out, and the pointers taken here live while the call is pinned.
        let this = unsafe { self.get_unchecked_mut() };
        let call = this.call.get();
        this.stage = CallStage::Submitted;
        unsafe {
            let outcome = ptr::addr_of_mut!((*call).outcome);
            let view = (*call).view;
            match (*call).verb.arguments(&view, outcome, ffi::ustore_completion_t::Deferred) {
                Ok(arguments) => Verb::call((*call).arguments.write(arguments)),
                // The same arguments were taken once already, when the call was made.
                Err(_) => (*outcome).status = ffi::ustore_status_t(Status::Internal as _),
            }
        }
    }

    /// Hands back the output of a final call, which the library touches no more, beside its inputs.
    fn finish(self: Pin<&mut Self>) -> (Result<Verb::Output>, Verb::Inputs) {
        // Safety: the call is final, so nothing reads the verb once it moves out.
        let this = unsafe { self.get_unchecked_mut() };
        this.stage = CallStage::Answered;
        let status = check(unsafe { ptr::read(this.outcome()) });
        unsafe { ManuallyDrop::take(&mut (*this.call.get()).verb) }.finish(status)
    }

    /// Submits the call on the first poll, then reads its status word; a call not yet final asks to
    /// be polled again, since the library has no wake-up.
    fn answer(mut self: Pin<&mut Self>, context: &mut Context<'_>) -> Poll<(Result<Verb::Output>, Verb::Inputs)> {
        assert!(self.stage != CallStage::Answered, "the call already handed its inputs back");
        if self.stage == CallStage::Unsubmitted {
            self.as_mut().submit();
        }
        // Safety: the outcome lives in the pinned call.
        if unsafe { ffi::ustore_outcome_status(self.outcome()) } == ffi::ustore_status_t::DEFERRED {
            context.waker().wake_by_ref();
            return Poll::Pending;
        }
        Poll::Ready(self.finish())
    }

    /// Submits the call, then blocks until it is final and hands back what it produced.
    pub fn wait(self) -> Result<Verb::Output> {
        self.with_inputs().wait().0
    }

    /// Hands the inputs the call owns back beside its answer, whether it succeeds or is refused.
    pub fn with_inputs(self) -> WithInputs<'view, Verb> {
        WithInputs(self)
    }
}

impl<Verb: sealed::Calling> Future for Deferred<'_, Verb> {
    type Output = Result<Verb::Output>;

    fn poll(self: Pin<&mut Self>, context: &mut Context<'_>) -> Poll<Self::Output> {
        if self.stage == CallStage::Answered {
            return Poll::Ready(Err(fail(Status::InvalidArgument, "the call was already awaited")));
        }
        self.answer(context).map(|(output, _)| output)
    }
}

impl<Verb: sealed::Calling> Drop for Deferred<'_, Verb> {
    fn drop(&mut self) {
        match self.stage {
            CallStage::Answered => return,
            // SAFETY: a submitted call is pinned, so its outcome is where the library writes it.
            CallStage::Submitted => unsafe {
                ffi::ustore_outcome_wait(self.outcome());
            },
            CallStage::Unsubmitted => {}
        }
        // SAFETY: the call is final or was never submitted, and the verb was not taken.
        unsafe { ManuallyDrop::drop(&mut (*self.call.get()).verb) };
    }
}

impl<Verb: sealed::Calling> fmt::Debug for Deferred<'_, Verb> {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(formatter, "Deferred({:?})", self.stage)
    }
}

/// A [`Deferred`] that answers its output beside the inputs it owned, in argument order, so a
/// refused call loses no buffer and an accepted one frees its own for the next.
///
/// It is the [`Future`] of that pair, and [`WithInputs::wait`] blocks for it instead. Polling it
/// again once it answered panics, as the inputs are gone.
///
/// Rust-only.
#[must_use = "a deferred call runs only once awaited or waited on"]
pub struct WithInputs<'view, Verb: sealed::Calling>(Deferred<'view, Verb>);

impl<Verb: sealed::Calling> WithInputs<'_, Verb> {
    /// Submits the call, then blocks until it is final and hands back what it produced beside the
    /// inputs it owned.
    pub fn wait(self) -> (Result<Verb::Output>, Verb::Inputs) {
        let mut this = pin!(self.0);
        this.as_mut().submit();
        // Safety: the outcome lives in the pinned call.
        unsafe { ffi::ustore_outcome_wait(this.outcome()) };
        this.finish()
    }
}

impl<Verb: sealed::Calling> Future for WithInputs<'_, Verb> {
    type Output = (Result<Verb::Output>, Verb::Inputs);

    fn poll(self: Pin<&mut Self>, context: &mut Context<'_>) -> Poll<Self::Output> {
        // Safety: the call is pinned wherever its one owner is, and never moves out of it.
        unsafe { self.map_unchecked_mut(|this| &mut this.0) }.answer(context)
    }
}

impl<Verb: sealed::Calling> fmt::Debug for WithInputs<'_, Verb> {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(formatter, "WithInputs({:?})", self.0.stage)
    }
}

// endregion: Calls

// region: Transactions

/// An optimistic transaction grouping reads and writes across collections and modalities.
///
/// It serves one call at a time, so a call on a transaction that serves an unfinished deferred one
/// finishes with [`Status::Contended`]. It is freed before its database closes, which its reference
/// to the database holds, and dropping it waits for every deferred call naming it to finish.
#[derive(Debug)]
pub struct Transaction<'db> {
    database: &'db Database,
    handle: ffi::ustore_transaction_t,
}

impl<'db> Transaction<'db> {
    /// The view every call inside this transaction addresses, watching the keys it touches or not.
    pub fn view(&self, watch: Watch) -> On<'_, Transaction<'db>> {
        On::of(Handles {
            database: self.database.handle(),
            // SAFETY: the transaction is open, and its view tags the handle without allocating.
            view: unsafe { ffi::ustore_transaction_view(self.handle, watch) },
            transaction: self.handle,
            snapshot: ptr::null_mut(),
            executor: ptr::null_mut(),
            watch,
        })
    }

    /// The view of this transaction watching the keys it touches, with every call through it running on `executor`.
    pub fn on<'with>(&'with self, executor: &'with Executor) -> On<'with, Transaction<'db>> {
        self.view(Watch::Keys).on(executor)
    }

    /// The view of this transaction watching the keys it touches, with every verb deferred on `executor`.
    pub fn deferred<'with>(&'with self, executor: &'with Executor) -> DeferredOn<'with, Transaction<'db>> {
        self.view(Watch::Keys).deferred(executor)
    }

    /// Stages the writes as the first phase of a two-phase commit, reporting the stamp the transaction reads at.
    ///
    /// On NVMe it answers [`Status::CapacityExhausted`] once other staged transactions hold every
    /// record of a collection this one wrote.
    pub fn stage(&mut self) -> Result<ReadStamp> {
        self.view(Watch::Keys).stage()
    }

    /// Commits the writes, reporting the commit's position in commit order.
    ///
    /// A conflict is reported rather than retried, and the transaction keeps its contents either way, so a caller
    /// may stage them again after [`Transaction::rollback`] or start over after [`Transaction::reset`].
    /// On NVMe a flushed commit answers [`Status::Contended`] while an ingest is open, changing
    /// nothing.
    pub fn commit(&mut self, durability: Durability) -> Result<CommitStamp> {
        self.view(Watch::Keys).commit(durability)
    }

    /// Withdraws a stage, releasing whatever it claimed, while keeping the reads and writes to stage again.
    pub fn rollback(&mut self) -> Result<()> {
        self.view(Watch::Keys).rollback()
    }

    /// Discards the reads and writes and reopens the transaction on the newest state, ready for another try.
    pub fn reset(&mut self) -> Result<()> {
        self.view(Watch::Keys).reset()
    }
}

impl Drop for Transaction<'_> {
    fn drop(&mut self) {
        // SAFETY: the handle came from a successful begin and is freed once, after every view,
        // which borrows this transaction, while the library waits for the deferred calls naming
        // it, forgotten ones included.
        unsafe { ffi::ustore_transaction_free(self.handle) };
    }
}

// SAFETY: a transaction may move to another thread with its database reference; it stays `!Sync`,
// and the library refuses a second call while one is unfinished, which is all the C interface
// asks of it.
unsafe impl Send for Transaction<'_> {}

impl<'view, Completion: sealed::Completion> On<'view, Transaction<'_>, Completion> {
    /// Stages the writes of this view's transaction as the first phase of a two-phase commit, reporting the stamp the
    /// transaction reads at.
    pub fn stage(&self) -> Completion::Deferrable<'view, Stage> {
        let verb = Stage { stamp: ReadStamp::default() };
        Completion::answer(self, verb)
    }

    /// Commits the writes of this view's transaction, reporting the commit's position in commit order.
    pub fn commit(&self, durability: Durability) -> Completion::Deferrable<'view, Commit> {
        let verb = Commit { durability, stamp: CommitStamp::default() };
        Completion::answer(self, verb)
    }

    /// Withdraws a stage of this view's transaction, releasing whatever it claimed, while keeping the reads and
    /// writes to stage again.
    pub fn rollback(&self) -> Completion::Deferrable<'view, Rollback> {
        Completion::answer(self, Rollback)
    }

    /// Discards the reads and writes of this view's transaction and reopens it on the newest state, keeping its
    /// handle.
    pub fn reset(&self) -> Completion::Deferrable<'view, Reset> {
        let verb = Reset { transaction: Address::default() };
        Completion::answer(self, verb)
    }
}

/// The first phase of a two-phase commit; see [`On::stage`].
#[derive(Debug)]
pub struct Stage {
    stamp: ReadStamp,
}

impl sealed::Calling for Stage {
    type Arguments = ffi::ustore_transaction_stage_t;
    type Output = ReadStamp;
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_transaction_stage_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            transaction: handles.transaction(),
            read_stamp: &mut self.stamp.0,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_transaction_stage(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<ReadStamp>, ()) {
        (status.map(|()| self.stamp), ())
    }
}

/// A commit of a transaction; see [`On::commit`].
#[derive(Debug)]
pub struct Commit {
    durability: Durability,
    stamp: CommitStamp,
}

impl sealed::Calling for Commit {
    type Arguments = ffi::ustore_transaction_commit_t;
    type Output = CommitStamp;
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_transaction_commit_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            transaction: handles.transaction(),
            commit_stamp: &mut self.stamp.0,
            durability: self.durability,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_transaction_commit(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<CommitStamp>, ()) {
        (status.map(|()| self.stamp), ())
    }
}

/// A withdrawal of a stage; see [`On::rollback`].
#[derive(Debug)]
pub struct Rollback;

impl sealed::Calling for Rollback {
    type Arguments = ffi::ustore_transaction_rollback_t;
    type Output = ();
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_transaction_rollback_t {
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
            transaction: handles.transaction(),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_transaction_rollback(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, ()) {
        (status, ())
    }
}

/// A reset of a transaction for another try; see [`On::reset`].
#[derive(Debug)]
pub struct Reset {
    /// The handle the library resets in place, which the arguments point at.
    transaction: Address<ffi::ustore_transaction_handle_t>,
}

impl sealed::Calling for Reset {
    type Arguments = ffi::ustore_transaction_init_t;
    type Output = ();
    type Inputs = ();

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        self.transaction.0 = handles.transaction();
        Ok(ffi::ustore_transaction_init_t {
            transaction: ptr::from_mut(&mut self.transaction.0).cast(),
            database: handles.database(),
            executor: handles.executor(),
            outcome,
            completion,
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_transaction_init(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, ()) {
        (status, ())
    }
}

// endregion: Transactions

// region: Snapshots

/// A point-in-time view of the whole database, which pins the versions its reads need until it is
/// dropped.
///
/// Every view at a snapshot holds it, so the snapshot outlives them, and the snapshot holds its
/// database, which it is freed before. Dropping it waits for every deferred call naming it to finish.
#[derive(Debug)]
pub struct Snapshot<'db> {
    database: &'db Database,
    handle: ffi::ustore_snapshot_t,
    read_stamp: ReadStamp,
}

impl<'db> Snapshot<'db> {
    /// The view every call at this snapshot addresses, which no write may go through.
    pub fn view(&self) -> On<'_, Snapshot<'db>> {
        On::of(Handles {
            database: self.database.handle(),
            // SAFETY: the snapshot is pinned, and its view tags the handle without allocating.
            view: unsafe { ffi::ustore_snapshot_view(self.handle) },
            transaction: ptr::null_mut(),
            snapshot: self.handle,
            executor: ptr::null_mut(),
            watch: Watch::None,
        })
    }

    /// The view of this snapshot with every call through it running on `executor`.
    pub fn on<'with>(&'with self, executor: &'with Executor) -> On<'with, Snapshot<'db>> {
        self.view().on(executor)
    }

    /// The view of this snapshot with every verb deferred on `executor`.
    pub fn deferred<'with>(&'with self, executor: &'with Executor) -> DeferredOn<'with, Snapshot<'db>> {
        self.view().deferred(executor)
    }

    /// The stamp this snapshot reads at, at or above the commit stamp of every commit it sees.
    pub fn read_stamp(&self) -> ReadStamp {
        self.read_stamp
    }

    /// Writes this snapshot out as a new database of the same engine; see [`On::save`].
    pub fn save<'config, Path: AsRef<str>>(&self, config: impl Into<SaveConfig<'config, Path>>) -> Result<()> {
        self.view().save(config)
    }
}

impl Drop for Snapshot<'_> {
    fn drop(&mut self) {
        // SAFETY: the handle came from a successful init and is freed once, after every view, which
        // borrows this snapshot, while the library waits for the deferred calls naming it,
        // forgotten ones included.
        unsafe { ffi::ustore_snapshot_free(self.handle) };
    }
}

// SAFETY: a snapshot may move to another thread with its database reference; it stays `!Sync`,
// since the C interface promises concurrent calls only through a database.
unsafe impl Send for Snapshot<'_> {}

impl<'view, Completion: sealed::Completion> On<'view, Snapshot<'_>, Completion> {
    /// Writes the snapshot this view reads out as a new database of the same engine, which that engine's open then
    /// serves, holding exactly the collections and names the snapshot records, whatever changed since.
    ///
    /// RocksDB and LevelDB create `path`, while the RAM engine writes its image into the existing directory `path`
    /// names. `progress` counts the bytes of the keys and values saved, and a save it cancels removes what it wrote,
    /// as a failed one does.
    ///
    /// Calls `ustore_snapshot_save`.
    pub fn save<'config, Path: AsRef<str>>(
        &self,
        config: impl Into<SaveConfig<'config, Path>>,
    ) -> Completion::Deferrable<'view, Save<'config, Path>>
    where
        Completion: sealed::Accepts<SaveConfig<'config, Path>>,
    {
        Completion::answer(self, Save(config.into()))
    }
}

/// Where a save writes and how it reports; see [`On::save`].
#[derive(Debug)]
pub struct SaveConfig<'config, Path> {
    /// The directory of the new database.
    pub path: Path,
    /// Reports the bytes saved and stops wherever it says to, removing what the save wrote.
    pub progress: Option<Progress<'config>>,
}

impl<Path: AsRef<str>> From<Path> for SaveConfig<'_, Path> {
    fn from(path: Path) -> Self {
        SaveConfig { path, progress: None }
    }
}

/// A save of a snapshot as a database of its own; see [`On::save`].
#[derive(Debug)]
pub struct Save<'config, Path>(SaveConfig<'config, Path>);

impl<'config, Path: AsRef<str>> sealed::Calling for Save<'config, Path> {
    type Arguments = ffi::ustore_snapshot_save_t;
    type Output = ();
    type Inputs = SaveConfig<'config, Path>;

    fn arguments(
        &mut self,
        handles: &Handles,
        outcome: *mut ffi::ustore_outcome_t,
        completion: ffi::ustore_completion_t,
    ) -> Result<Self::Arguments> {
        Ok(ffi::ustore_snapshot_save_t {
            snapshot: handles.snapshot(),
            executor: handles.executor(),
            outcome,
            completion,
            path: self.0.path.as_ref().as_bytes().into(),
            progress: lowered_progress(&self.0.progress, 0),
        })
    }

    unsafe fn call(arguments: *mut Self::Arguments) {
        unsafe { ffi::ustore_snapshot_save(arguments) }
    }

    fn finish(self, status: Result<()>) -> (Result<()>, Self::Inputs) {
        (status, self.0)
    }
}

// endregion: Snapshots

// region: Change Feeds

/// What one committed change did to its key.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum ChangeKind {
    /// Wrote the whole value.
    Write = 0,
    /// Removed the key.
    Removal = 1,
    /// Changed part of the value, as a document patch or a page edit does.
    Change = 2,
}

impl ChangeKind {
    fn from_raw(raw: ffi::ustore_enum_t) -> Option<Self> {
        match raw {
            0 => Some(ChangeKind::Write),
            1 => Some(ChangeKind::Removal),
            2 => Some(ChangeKind::Change),
            _ => None,
        }
    }
}

impl fmt::Display for ChangeKind {
    /// Spells the kind as "write", "removal" or "change".
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(spelling(ffi::ustore_change_kind_name, *self as ffi::ustore_enum_t))
    }
}

impl FromStr for ChangeKind {
    type Err = Error;

    /// Reads "write", "removal" or "change" back.
    fn from_str(text: &str) -> Result<Self> {
        read_spelling(text, ffi::ustore_change_kind_from_name, ChangeKind::from_raw)
    }
}

impl Database {
    /// Opens a feed of the changes committed to `collection` after `since`, oldest first, reading
    /// nothing until its first pull.
    ///
    /// A feed whose history is already gone is refused with [`Status::WriteConflict`], and an
    /// engine that keeps no stamps, as LevelDB does, refuses it with [`Status::Unsupported`].
    pub fn changes_cursor(
        &self,
        collection: CollectionID,
        config: impl Into<ChangesCursorConfig>,
    ) -> Result<ChangesCursor<'_>> {
        let since = config.into().since;
        let mut cursor = ChangesCursor { handle: ptr::null_mut(), database: PhantomData };
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_changes_cursor_init_t {
            database: self.handle,
            executor: ptr::null_mut(),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            collection,
            since_stamp: since.0,
            cursor: &mut cursor.handle,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_changes_cursor_init(&mut arguments) };
        check(outcome).map(|()| cursor)
    }
}

/// Where a feed of changes starts; see [`Database::changes_cursor`].
#[derive(Clone, Copy, Debug, Default)]
pub struct ChangesCursorConfig {
    /// The feed hands out the changes committed after this stamp.
    pub since: CommitStamp,
}

impl From<CommitStamp> for ChangesCursorConfig {
    fn from(since: CommitStamp) -> Self {
        ChangesCursorConfig { since }
    }
}

/// A cursor whose pulls block on an executor, which every pull names again, since a cursor keeps
/// none; a cursor's own pulls run on the calling thread.
///
/// Rust-only.
#[derive(Debug)]
pub struct CursorOn<'cursor, Cursor> {
    pub(crate) cursor: &'cursor mut Cursor,
    pub(crate) executor: Option<&'cursor Executor>,
}

impl<'cursor, Cursor> CursorOn<'cursor, Cursor> {
    /// The receiver whose pulls through `cursor` block on `executor`, or on the calling thread for
    /// none.
    pub(crate) fn new(cursor: &'cursor mut Cursor, executor: Option<&'cursor Executor>) -> Self {
        CursorOn { cursor, executor }
    }
}

/// A feed of the changes committed to one collection after a stamp, oldest first, which every pull
/// resumes past the last change the pull before it handed out; see [`Database::changes_cursor`].
///
/// It pins the stamp it reads from, as a snapshot does, and is freed before its database closes.
/// A pull that fails leaves it where it was.
#[derive(Debug)]
pub struct ChangesCursor<'database> {
    handle: ffi::ustore_changes_cursor_t,
    database: PhantomData<&'database Database>,
}

impl ChangesCursor<'_> {
    /// The receiver whose pulls block on `executor`.
    pub fn on<'cursor>(&'cursor mut self, executor: &'cursor Executor) -> CursorOn<'cursor, Self> {
        CursorOn::new(self, Some(executor))
    }

    /// Pulls up to `wanted` next changes into `arena` on the calling thread, none once the feed is
    /// at its newest commit.
    pub fn next<'arena>(&mut self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<Changes<'arena>> {
        CursorOn::new(self, None).next(wanted, arena)
    }

    /// Pulls up to `wanted` next changes with the bytes every one holds, copied into `arena` in one
    /// call on the calling thread.
    pub fn next_pairs<'arena>(&mut self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<Changes<'arena>> {
        CursorOn::new(self, None).next_pairs(wanted, arena)
    }
}

impl CursorOn<'_, ChangesCursor<'_>> {
    /// Pulls a page of changes into `arena`, with their values into `values` unless it is null.
    fn pull<'arena>(
        self,
        wanted: usize,
        arena: &'arena mut Arena<'_>,
        values: *mut ffi::ustore_strings_view_t,
    ) -> Result<Changes<'arena>> {
        let mut count: ffi::ustore_size_t = 0;
        let mut keys: *const Key = ptr::null();
        let mut stamps: *const ffi::ustore_stamp_t = ptr::null();
        let mut kinds: *const ffi::ustore_enum_t = ptr::null();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut arguments = ffi::ustore_changes_cursor_next_t {
            cursor: self.cursor.handle,
            executor: executor_handle(self.executor),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            wanted: wanted as ffi::ustore_size_t,
            count: &mut count,
            keys: &mut keys,
            stamps: &mut stamps,
            kinds: &mut kinds,
            values,
            arena: arena.handle,
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_changes_cursor_next(&mut arguments) };
        check(outcome)?;
        arena.host()?;
        let count = count as usize;
        // SAFETY: a successful pull wrote `count` of each output to the arena held for the
        // result
        let raw_kinds = unsafe { exported_slice(kinds, count) };
        if raw_kinds.iter().any(|&kind| ChangeKind::from_raw(kind).is_none()) {
            return Err(fail(Status::Malformed, "the library wrote an unknown change kind"));
        }
        // SAFETY: every kind was just checked to be a `ChangeKind`, which has the layout of the C
        // enum, and a `CommitStamp` is a transparent stamp.
        unsafe {
            Ok(Changes {
                keys: exported_slice(keys, count),
                stamps: exported_slice(stamps.cast::<CommitStamp>(), count),
                kinds: exported_slice(kinds.cast::<ChangeKind>(), count),
                values: Strings::empty(),
            })
        }
    }

    /// Pulls up to `wanted` next changes into `arena` on this receiver's executor.
    pub fn next<'arena>(self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<Changes<'arena>> {
        self.pull(wanted, arena, ptr::null_mut())
    }

    /// Pulls up to `wanted` next changes with the bytes every one holds, copied into `arena` in one
    /// call on this receiver's executor.
    pub fn next_pairs<'arena>(self, wanted: usize, arena: &'arena mut Arena<'_>) -> Result<Changes<'arena>> {
        let mut values = ffi::ustore_strings_view_t::default();
        let mut changes = self.pull(wanted, arena, &mut values)?;
        // SAFETY: the pull succeeded, writing each value onto a tape in the result's arena.
        changes.values = unsafe { Strings::exported(values, changes.keys.len())? };
        Ok(changes)
    }
}

impl Drop for ChangesCursor<'_> {
    fn drop(&mut self) {
        // SAFETY: a successful init made the handle, or a failed one left null, which free ignores.
        unsafe { ffi::ustore_changes_cursor_free(self.handle) };
    }
}

/// The changes one pull of a [`ChangesCursor`] handed out, oldest first, in the arena it filled.
#[derive(Clone, Copy, Debug)]
pub struct Changes<'arena> {
    keys: &'arena [Key],
    stamps: &'arena [CommitStamp],
    kinds: &'arena [ChangeKind],
    values: Strings<'arena>,
}

impl<'arena> Changes<'arena> {
    /// How many changes the pull handed out.
    pub fn len(&self) -> usize {
        self.keys.len()
    }

    /// Whether the feed reached the newest commit.
    pub fn is_empty(&self) -> bool {
        self.keys.is_empty()
    }

    /// The key of every change.
    pub fn keys(&self) -> &'arena [Key] {
        self.keys
    }

    /// The stamp every change was committed at.
    pub fn stamps(&self) -> &'arena [CommitStamp] {
        self.stamps
    }

    /// What every change did.
    pub fn kinds(&self) -> &'arena [ChangeKind] {
        self.kinds
    }

    /// The bytes the change at `index` holds, empty for a removal, or `None` past the end or when
    /// the pull read no values.
    pub fn value(&self, index: usize) -> Option<&'arena [u8]> {
        self.values.get(index)
    }
}

// endregion: Change Feeds

// region: Introspection

/// The version of the library the program runs against, pre-release suffix included, like
/// "1.0.0-rc.1".
///
/// Calls `ustore_version_name`.
pub fn version() -> &'static str {
    // SAFETY: the library answers a static null-terminated string.
    unsafe { static_string(ffi::ustore_version_name()) }
}

/// The list that `read` writes, in a buffer grown until it fits.
fn read_names(read: unsafe extern "C" fn(*mut c_char, ffi::ustore_size_t) -> ffi::ustore_size_t) -> String {
    let mut names = vec![0u8; 64];
    loop {
        // SAFETY: the buffer outlives the call, which writes at most its length.
        let length = unsafe { read(names.as_mut_ptr().cast(), names.len() as ffi::ustore_size_t) } as usize;
        if length + 1 < names.len() {
            names.truncate(length);
            return String::from_utf8(names).expect("capability names are ASCII");
        }
        names.resize(names.len() * 2, 0);
    }
}

/// The hardware capabilities the linked library was compiled with, comma separated.
///
/// Calls `ustore_capabilities_compiled`.
pub fn capabilities_compiled() -> String {
    read_names(ffi::ustore_capabilities_compiled)
}

/// The hardware capabilities the current machine offers at runtime, comma separated.
///
/// Calls `ustore_capabilities_available`.
pub fn capabilities_available() -> String {
    read_names(ffi::ustore_capabilities_available)
}

// endregion: Introspection

// region: Tests

#[cfg(test)]
mod tests {
    use super::*;
    use crate::db::Modality;
    use crate::testing::{self, ScratchDirectory, block_on, created, key, keys, skipped};
    use crate::{BlobsVerbs, DocsVerbs, StringsVerbs};

    #[test]
    fn enums_spell_and_parse_as_the_library_names_them() {
        use crate::arrow::IngestOrder;
        use crate::docs::{FieldType, Modification};
        use crate::graph::Role;

        assert_eq!(Isolation::StrictSerializable.to_string(), "strict-serializable");
        assert_eq!(NVMEClass::LinuxUring.to_string(), "linux-uring");
        assert_eq!("linux-spdk".parse::<NVMEClass>(), Ok(NVMEClass::LinuxSPDK));
        assert_eq!("rocksdb".parse::<Engine>(), Ok(Engine::RocksDB));
        assert_eq!("pairs".parse::<DropMode>(), Ok(DropMode::Pairs));
        assert_eq!("graph".parse::<Modality>(), Ok(Modality::Graph));
        assert_eq!("spinning".parse::<Mood>(), Ok(Mood::Spinning));
        assert_eq!("flushed".parse::<Durability>(), Ok(Durability::Flushed));
        assert_eq!("none".parse::<Watch>(), Ok(Watch::None));
        assert_eq!("target".parse::<Role>(), Ok(Role::Target));
        assert_eq!("merge".parse::<Modification>(), Ok(Modification::Merge));
        assert_eq!(Engine::NVME.to_string().parse::<Engine>(), Ok(Engine::NVME));
        assert_eq!(GPUVendor::Apple.to_string(), "apple");
        assert_eq!(Residency::VRAM.to_string(), "vram");
        assert_eq!(GPUClass::AppleMetal10.to_string(), "apple-metal10");
        assert_eq!("apple-metal7".parse::<GPUClass>(), Ok(GPUClass::AppleMetal7));
        assert_eq!(ScanMode::Unordered.to_string().parse::<ScanMode>(), Ok(ScanMode::Unordered));
        assert_eq!("unsorted".parse::<IngestOrder>(), Ok(IngestOrder::Unsorted));
        assert_eq!(FieldType::F16.to_string(), "f16");
        assert_eq!("uuid".parse::<FieldType>(), Ok(FieldType::UUID));

        // Every inverse answers its zero for a name it does not know, which
        // the spelling check refuses.
        for unknown in ["levitating", "unrecognized", "Pairs", ""] {
            assert_eq!(unknown.parse::<DropMode>().unwrap_err().status, Status::InvalidArgument, "{unknown}");
        }
        assert!("unknown".parse::<Role>().is_err(), "a role the binding never passes is refused");
    }

    #[test]
    fn statuses_map_spell_and_tolerate_newer_libraries() {
        let written = ffi::ustore_outcome_t {
            status: ffi::ustore_status_t(Status::NotFound as ffi::ustore_enum_t),
            message: c"No such collection".as_ptr(),
        };
        let failure = check(written).unwrap_err();
        assert_eq!(failure.status, Status::NotFound);
        assert_eq!(failure.status.to_string(), "not-found");
        assert_eq!(failure.to_string(), "not-found: No such collection");

        let contended = ffi::ustore_outcome_t {
            status: ffi::ustore_status_t(Status::Contended as ffi::ustore_enum_t),
            message: c"The arena serves another call".as_ptr(),
        };
        assert_eq!(check(contended).unwrap_err().status, Status::Contended);
        assert_eq!("cancelled".parse::<Status>(), Ok(Status::Cancelled));
        assert_eq!("read-only".parse::<Status>(), Ok(Status::ReadOnly));
        assert_eq!("config-mismatch".parse::<Status>(), Ok(Status::ConfigMismatch));
        assert_eq!("overflow".parse::<Status>(), Ok(Status::Overflow));
        assert_eq!("deferred".parse::<Status>(), Ok(Status::Deferred));

        // Success is left to `Result`, so it parses as no failure, and a status a newer library
        // added reads as an internal one.
        for unspelled in ["success", "levitating", "Not-Found"] {
            let refusal = unspelled.parse::<Status>().unwrap_err();
            assert_eq!(refusal.status, Status::InvalidArgument, "{unspelled}");
        }
        let newer = ffi::ustore_outcome_t { status: ffi::ustore_status_t(4242), message: ptr::null() };
        assert_eq!(check(newer).unwrap_err().to_string(), "internal");
        let early = ffi::ustore_outcome_t { status: ffi::ustore_status_t::DEFERRED, message: ptr::null() };
        assert_eq!(check(early).unwrap_err().status, Status::Internal, "no error is a call still running");
        assert!(check(ffi::ustore_outcome_t::default()).is_ok());
        assert_eq!(Status::from_raw(ffi::ustore_status_t::DEFERRED), Err(Status::Deferred));
    }

    #[test]
    fn change_feeds_hand_out_writes_and_removals_oldest_first() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let head = CommitStamp(database.snapshot().unwrap().read_stamp().0);
        let mut feed = database.changes_cursor(blobs, head).unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"a")];
        database.head().write(blobs, &entries, Durability::Buffered).unwrap();
        database.head().remove(blobs, [key(1)], Durability::Buffered).unwrap();
        let mut arena = Arena::new().unwrap();
        let changes = feed.next_pairs(8, &mut arena).unwrap();
        assert_eq!(changes.keys(), &keys([1, 1]));
        assert_eq!(changes.kinds(), &[ChangeKind::Write, ChangeKind::Removal]);
        assert_eq!(changes.value(0), Some(b"a".as_slice()));
        assert!(changes.stamps().is_sorted_by(|earlier, later| earlier < later));
        assert!(feed.next(8, &mut arena).unwrap().is_empty());
    }

    #[test]
    fn databases_describe_their_engine_and_what_they_hold() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let description = database.describe().unwrap();
        assert!(description.supports_transactions());
        assert!(description.supports_snapshots());
        assert!(description.saves_snapshots());
        assert_eq!((description.engine, description.keys), (Engine::RAM, 0));

        let people = database.collection_create("people", Modality::Blobs).unwrap();
        let places = database.collection_create("places", Modality::Blobs).unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
        database.head().write(people, &entries, Durability::Buffered).unwrap();
        database.head().write(places, &entries, Durability::Buffered).unwrap();
        assert_eq!(database.describe().unwrap().keys, 2, "every collection counts");
    }

    #[test]
    fn databases_open_at_a_directory_and_keep_what_they_held() {
        let directory = ScratchDirectory::new("database_reopens");
        let path = directory.path().to_str().unwrap();
        let mut arena = Arena::new().unwrap();

        let database = Database::open_ram(path, &RAMOpenOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let entries = [crate::blobs::Entry::new(key(7), b"alpha")];
        database.head().write(blobs, &entries, Durability::Flushed).unwrap();
        drop(database);

        let reopened = Database::open_ram(path, &RAMOpenOptions::default()).unwrap();
        let values = reopened.head().read(blobs, keys([7]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"alpha".as_slice()));
    }

    #[test]
    fn databases_refuse_a_directory_that_is_not_there() {
        let missing = Database::open_ram("/nonexistent/ustore/directory", &RAMOpenOptions::default()).unwrap_err();
        assert_eq!(missing.status, Status::NotFound);
        let empty = Database::open_ram("", &RAMOpenOptions::default()).unwrap_err();
        assert_eq!(empty.status, Status::InvalidArgument);
    }

    #[test]
    fn databases_start_at_either_isolation() {
        for isolation in [Isolation::StrictSerializable, Isolation::Snapshot] {
            let options = RAMOptions { isolation, ..RAMOptions::default() };
            let description = Database::init_ram(&options).unwrap().describe().unwrap();
            assert_eq!(description.isolation, isolation);
        }
    }

    /// Writes a key into a new collection of the database `open` answers on the calling thread,
    /// then reopens it on an executor, which finds the collection by its name and the key under it.
    fn reopens_on_an_executor(open: impl Fn(Option<&Executor>) -> Result<Database>) {
        let mut arena = Arena::new().unwrap();
        let database = open(None).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let entries = [crate::blobs::Entry::new(key(7), b"alpha")];
        database.head().write(blobs, &entries, Durability::Flushed).unwrap();
        let values = database.head().read(blobs, keys([7]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"alpha".as_slice()));
        drop(database);

        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() }).unwrap();
        let reopened = open(Some(&executor)).unwrap();
        let (blobs, modality) = reopened.head().collection_find("blobs", &mut arena).unwrap();
        assert_eq!(modality, Modality::Blobs, "a reopened name keeps its modality");
        let values = reopened.head().read(blobs, keys([7]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"alpha".as_slice()));
    }

    #[test]
    fn ram_databases_reopen_on_an_executor() {
        let directory = ScratchDirectory::new("database_ram");
        let path = directory.path().to_str().unwrap();
        reopens_on_an_executor(|executor| {
            Database::open_ram(path, &RAMOpenOptions { executor, ..RAMOpenOptions::default() })
        });
    }

    #[test]
    #[cfg(feature = "rocksdb")]
    fn rocksdb_databases_reopen_or_report_the_engine_missing() {
        let directory = ScratchDirectory::new("database_rocksdb");
        let path = directory.path().to_str().unwrap();
        reopens_on_an_executor(|executor| {
            Database::open_rocksdb(&RocksDBOptions { executor, ..RocksDBOptions::at(path) })
        });
    }

    #[test]
    #[cfg(not(feature = "rocksdb"))]
    fn rocksdb_databases_reopen_or_report_the_engine_missing() {
        let directory = ScratchDirectory::new("database_rocksdb");
        let missing = Database::open_rocksdb(&RocksDBOptions::at(directory.path().to_str().unwrap())).unwrap_err();
        assert_eq!(missing.status, Status::Unsupported);
    }

    #[test]
    #[cfg(feature = "leveldb")]
    fn leveldb_databases_reopen_or_report_the_engine_missing() {
        let directory = ScratchDirectory::new("database_leveldb");
        let path = directory.path().to_str().unwrap();
        reopens_on_an_executor(|executor| {
            Database::open_leveldb(&LevelDBOptions { executor, ..LevelDBOptions::at(path) })
        });
    }

    #[test]
    #[cfg(not(feature = "leveldb"))]
    fn leveldb_databases_reopen_or_report_the_engine_missing() {
        let directory = ScratchDirectory::new("database_leveldb");
        let missing = Database::open_leveldb(&LevelDBOptions::at(directory.path().to_str().unwrap())).unwrap_err();
        assert_eq!(missing.status, Status::Unsupported);
    }

    #[test]
    #[cfg(feature = "nvme")]
    fn nvme_databases_open_or_report_the_engine_missing() {
        let directory = ScratchDirectory::new("database_nvme");
        let manifest = directory.path().join("ustore.ustore.json");
        let database = Database::open_nvme(&NVMEOptions::at(manifest.to_str().unwrap())).unwrap();
        let mut arena = Arena::new().unwrap();
        let blobs = created(&database, Modality::Blobs);
        let entries = [crate::blobs::Entry::new(key(7), b"alpha")];
        database.head().write(blobs, &entries, Durability::Flushed).unwrap();
        let values = database.head().read(blobs, keys([7]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"alpha".as_slice()));
    }

    #[test]
    #[cfg(not(feature = "nvme"))]
    fn nvme_databases_open_or_report_the_engine_missing() {
        let directory = ScratchDirectory::new("database_nvme");
        let manifest = directory.path().join("ustore.ustore.json");
        let missing = Database::open_nvme(&NVMEOptions::at(manifest.to_str().unwrap())).unwrap_err();
        assert_eq!(missing.status, Status::Unsupported);
    }

    #[test]
    #[cfg(feature = "rocksdb")]
    fn a_viewed_rocksdb_database_reads_and_refuses_changes() {
        let directory = ScratchDirectory::new("database_viewed");
        let path = directory.path().to_str().unwrap();
        let mut arena = Arena::new().unwrap();
        let entries = [crate::blobs::Entry::new(key(7), b"alpha")];
        let written = Database::open_rocksdb(&RocksDBOptions::at(path)).unwrap();
        let blobs = created(&written, Modality::Blobs);
        written.head().write(blobs, &entries, Durability::Flushed).unwrap();
        drop(written);

        let viewed = Database::view_rocksdb(&RocksDBOptions::at(path)).unwrap();
        assert_eq!(viewed.describe().unwrap().engine, Engine::RocksDB);
        let values = viewed.head().read(blobs, keys([7]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"alpha".as_slice()));
        let write = viewed.head().write(blobs, &entries, Durability::Buffered).unwrap_err();
        let clear = viewed.clear(DropMode::Pairs).unwrap_err();
        let compact = viewed.compact(None).unwrap_err();
        let flush = viewed.flush().unwrap_err();
        for refusal in [write, clear, compact, flush] {
            assert_eq!(refusal.status, Status::ReadOnly);
        }
    }

    #[test]
    fn databases_clear_values_pairs_or_collections() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        let people = database.collection_create("people", Modality::Blobs).unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
        database.head().write(people, &entries, Durability::Buffered).unwrap();

        database.clear(DropMode::Values).unwrap();
        let emptied = database.head().read(people, keys([1]), &mut arena).unwrap();
        assert_eq!(emptied.get(0), Some(b"".as_slice()), "the key stays without its value");

        database.clear(DropMode::Pairs).unwrap();
        assert_eq!(database.head().read(people, keys([1]), &mut arena).unwrap().get(0), None);
        assert_eq!(database.head().collection_list(&mut arena).unwrap(), &[people]);

        // A snapshot belongs to its holder, so the collections stay while one is open.
        let snapshot = database.snapshot().unwrap();
        let refused = database.clear(DropMode::Collection).unwrap_err();
        assert_eq!(refused.status, Status::Contended);
        drop(snapshot);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        database.head().deferred(&executor).clear(DropMode::Collection).unwrap().wait().unwrap();
        assert!(database.head().collection_list(&mut arena).unwrap().is_empty());
    }

    #[test]
    fn progress_reports_and_cancels() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
        for name in ["people", "places"] {
            let collection = database.collection_create(name, Modality::Blobs).unwrap();
            database.head().write(collection, &entries, Durability::Buffered).unwrap();
        }
        let mut reports = Vec::new();
        let mut counting = |finished: usize, total: usize| {
            reports.push((finished, total));
            ControlFlow::Continue(())
        };
        database.compact(Some(Progress::new(&mut counting))).unwrap();
        assert!(!reports.is_empty() && reports.iter().all(|(finished, total)| finished <= total));

        let mut stopping = |_: usize, _: usize| -> ControlFlow<()> { ControlFlow::Break(()) };
        let cancelled = database.compact(Some(Progress::new(&mut stopping))).unwrap_err();
        assert_eq!(cancelled.status, Status::Cancelled);

        // A deferred call passes a `'static` handler, as the library calls it after submission.
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let leaked = Box::leak(Box::new(|_: usize, _: usize| -> ControlFlow<()> { ControlFlow::Break(()) }));
        let compaction = database.head().deferred(&executor).compact(Some(Progress::new(leaked))).unwrap();
        assert_eq!(compaction.wait().unwrap_err().status, Status::Cancelled);
    }

    #[test]
    fn compact_plans_stay_live_until_freed() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
        for name in ["people", "places", "things"] {
            let collection = database.collection_create(name, Modality::Blobs).unwrap();
            database.head().write(collection, &entries, Durability::Buffered).unwrap();
        }
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let (mut plan, mut phase) = (database.compact_plan(), PhaseProgress::default());
        let mut stopping = |_: usize, _: usize| -> ControlFlow<()> { ControlFlow::Break(()) };
        let stopped = database.head().on(&executor).compact(CompactConfig {
            progress: Some(Progress::new(&mut stopping)),
            plan: Some(&mut plan),
            phase: Some(&mut phase),
        });
        assert_eq!(stopped.unwrap_err().status, Status::Cancelled);
        assert!(plan.is_open(), "a cancel leaves the plan live");
        assert_ne!(phase.phase, Phase::Done);

        // The library trusts its caller with the plan's database, so the binding refuses another
        let other = Database::init_ram(&RAMOptions::default()).unwrap();
        let foreign = other.head().on(&executor).compact(CompactConfig {
            progress: None,
            plan: Some(&mut plan),
            phase: Some(&mut phase),
        });
        assert_eq!(foreign.unwrap_err().status, Status::InvalidArgument, "the plan belongs to its database");
        let fresh = other.head().on(&executor).compact(CompactConfig::from(database.compact_plan()));
        assert_eq!(fresh.unwrap_err().status, Status::InvalidArgument, "even before a call opens it");

        let second = database.head().on(&executor).compact(CompactConfig::from(database.compact_plan()));
        assert_eq!(second.unwrap_err().status, Status::Contended, "one live plan per database");

        let continued = database.head().deferred(&executor).compact(CompactConfig::from(plan)).unwrap();
        let (finished, config) = continued.with_inputs().wait();
        finished.unwrap();
        assert_eq!(config.phase.unwrap().phase, Phase::Done);
        let held = database.compact(CompactConfig::default());
        assert_eq!(held.unwrap_err().status, Status::Contended, "a plan at its end still holds its database");
        drop(config.plan);
        database.compact(CompactConfig::default()).unwrap();
    }

    #[test]
    fn deferred_compactions_free_the_plan_they_own() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        for name in ["people", "places"] {
            let collection = database.collection_create(name, Modality::Blobs).unwrap();
            let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
            database.head().write(collection, &entries, Durability::Buffered).unwrap();
        }
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let continued = || {
            let (mut plan, mut stopping) = (database.compact_plan(), |_: usize, _: usize| ControlFlow::Break(()));
            let stopped = database.head().on(&executor).compact(CompactConfig {
                progress: Some(Progress::new(&mut stopping)),
                plan: Some(&mut plan),
                phase: None::<PhaseProgress>,
            });
            assert_eq!(stopped.unwrap_err().status, Status::Cancelled);
            database.head().deferred(&executor).compact(plan).unwrap()
        };
        // Each way to end the call drops the plan it owns, so the database takes another compaction
        continued().wait().unwrap();
        database.compact(CompactConfig::default()).unwrap();
        block_on(async { continued().await }).unwrap();
        database.compact(CompactConfig::default()).unwrap();
        drop(continued());
        database.compact(CompactConfig::default()).unwrap();
    }

    #[test]
    fn refused_deferred_compactions_hand_their_plan_back() {
        let (database, other) =
            (Database::init_ram(&RAMOptions::default()).unwrap(), Database::init_ram(&RAMOptions::default()).unwrap());
        for name in ["people", "places"] {
            let collection = database.collection_create(name, Modality::Blobs).unwrap();
            let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
            database.head().write(collection, &entries, Durability::Buffered).unwrap();
        }
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let (mut plan, mut stopping) = (database.compact_plan(), |_: usize, _: usize| ControlFlow::Break(()));
        let stopped = database.head().on(&executor).compact(CompactConfig {
            progress: Some(Progress::new(&mut stopping)),
            plan: Some(&mut plan),
            phase: None::<PhaseProgress>,
        });
        assert_eq!(stopped.unwrap_err().status, Status::Cancelled);

        let refused = other.head().deferred(&executor).compact(plan).unwrap();
        let (answer, config) = refused.with_inputs().wait();
        assert_eq!(answer.unwrap_err().status, Status::InvalidArgument);
        database.head().on(&executor).compact(config.plan.unwrap()).unwrap();
        database.compact(CompactConfig::default()).unwrap();
    }

    #[test]
    fn phases_spell_through_the_library() {
        for phase in [Phase::None, Phase::Flush, Phase::Merge, Phase::Reclaim, Phase::Done] {
            assert_eq!(phase.to_string().parse::<Phase>().unwrap(), phase);
        }
        assert_eq!("merge".parse::<Phase>().unwrap(), Phase::Merge);
        assert!("stage".parse::<Phase>().is_err());
    }

    #[test]
    fn a_device_of_a_class_this_binding_does_not_name_still_reads() {
        let mut device = GPUDevice::default();
        device.0.vendor = GPUVendor::NVIDIA as ffi::ustore_enum_t;
        device.0.gpu_class = 1 << 20;
        assert_eq!((device.vendor(), device.gpu_class()), (Some(GPUVendor::NVIDIA), None));
    }

    #[test]
    fn flushes_run_blocking_or_deferred() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        database.flush().unwrap();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        database.head().deferred(&executor).flush().unwrap().wait().unwrap();
    }

    #[test]
    fn executors_take_memory_domains_or_refuse_them() {
        let unknown = [1 << 20];
        assert_eq!(
            Executor::for_ram(ExecutorForRAMConfig {
                memory_domains: &unknown,
                threads: 1,
                ..ExecutorForRAMConfig::default()
            })
            .unwrap_err()
            .status,
            Status::InvalidArgument
        );
        let blocking = ExecutorForNVMEConfig { nvme_class: NVMEClass::POSIX, threads: 1, ..Default::default() };
        drop(Executor::for_nvme(blocking).unwrap());
        assert_eq!(
            Executor::for_nvme(ExecutorForNVMEConfig { memory_domains: &unknown, ..blocking }).unwrap_err().status,
            Status::InvalidArgument
        );
        // The media's disk places the threads and counts them; a path no disk backs adds nothing.
        let directory = std::env::temp_dir();
        drop(
            Executor::for_nvme(ExecutorForNVMEConfig {
                paths: &[directory.to_str().unwrap(), "/no/such/directory"],
                threads: 0,
                ..blocking
            })
            .unwrap(),
        );
        // A build without CUDA refuses every device, and one with CUDA refuses a position no device
        // holds.
        let devices =
            Executor::for_vram(ExecutorForVRAMConfig { devices: &unknown, ..ExecutorForVRAMConfig::default() })
                .unwrap_err()
                .status;
        assert!(devices == Status::Unsupported || devices == Status::Device);
        let refused = |name: &str| device_from_name(name).unwrap_err().status;
        assert_eq!((refused("cuda"), refused("cuda:4096")), (Status::InvalidArgument, Status::Device));
        let mut listed = vec![GPUDevice::default(); gpu_devices(&mut []).unwrap()];
        gpu_devices(&mut listed).unwrap();
        for (position, device) in (0..).zip(&listed) {
            let runtime = match device.vendor() {
                Some(GPUVendor::AMD) => "rocm",
                Some(GPUVendor::Apple) => "metal",
                _ => "cuda",
            };
            let name = format!("{runtime}:{}", device.vendor_ordinal());
            assert_eq!(device_from_name(&name), Ok(position));
        }
        // Streams pair with the devices named beside them, so none are adopted for every device.
        // SAFETY: the stream is refused before anything reads it.
        let mut stream = 0_u8;
        let streams = [(&raw mut stream).cast::<c_void>()];
        let unnamed = unsafe { Executor::for_vram_adopting(ExecutorForVRAMConfig::default(), &streams) };
        assert_eq!(unnamed.unwrap_err().status, Status::InvalidArgument);
        if gpu_devices(&mut []).unwrap() == 0 {
            assert_eq!(Executor::for_vram(ExecutorForVRAMConfig::default()).unwrap_err().status, Status::Device);
        }

        // Zero threads derive their count from the cores of every domain.
        let derived = Executor::for_ram(ExecutorForRAMConfig::default()).unwrap();
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
        database.head().on(&derived).write(blobs, &entries, Durability::Buffered).unwrap();

        // The default executor is the calling thread, which arenas and deferred calls take as well.
        let local = Executor::default();
        assert_eq!(local.residency(), Residency::RAM);
        let mut arena = Arena::new_in(&local, Residency::RAM).unwrap();
        let read = database.head().deferred(&local).read(blobs, keys([1]), &mut arena).unwrap();
        assert_eq!(read.wait().unwrap().get(0), Some(b"Ada".as_slice()));
        local.drain(Mood::Parked).unwrap();
    }

    #[test]
    fn a_cpu_class_ceiling_the_machine_lacks_narrows_the_pick() {
        let picked_under = |cpu_class_ceiling| {
            let options = RAMOptions { cpu_class_ceiling, ..RAMOptions::default() };
            Database::init_ram(&options).unwrap().describe().unwrap().cpu_class
        };
        let machine = picked_under(None).unwrap();
        // A monoversioned build compiles no class under any other, so it refuses a lower ceiling.
        if machine == CPUClass::Monoversioned {
            return skipped("built without USTORE_MULTIVERSIONED");
        }
        assert_eq!(picked_under(Some(machine)), Some(machine));
        // Power10 and AWS G5 share no architecture, so one of them is foreign to every machine.
        let foreign = if machine == CPUClass::IBMPower10 { CPUClass::AWSG5 } else { CPUClass::IBMPower10 };
        let narrowed = picked_under(Some(foreign)).unwrap();
        assert_ne!(narrowed, foreign);
    }

    #[test]
    fn collections_are_created_found_listed_and_dropped() {
        if !Modality::Graph.compiled() {
            return skipped("built without the graph modality");
        }
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        assert!(
            database.head().collection_list(&mut arena).unwrap().is_empty(),
            "a database holds no collection until one is created"
        );

        let people = database.collection_create("people", Modality::Blobs).unwrap();
        let places = database.collection_create("places", Modality::Graph).unwrap();
        assert_ne!(people, places);
        let head = database.head();
        assert_eq!(head.collection_find("people", &mut arena).unwrap(), (people, Modality::Blobs));
        assert_eq!(
            head.collection_find("places", &mut arena).unwrap(),
            (places, Modality::Graph),
            "a name resolves to the modality it was created with"
        );

        let listed = head.collection_list(&mut arena).unwrap();
        assert_eq!(listed.len(), 2, "the system collections are never listed");
        assert!(listed.contains(&people) && listed.contains(&places));

        // A name is bound once, and a name nobody bound addresses nothing.
        assert_eq!(database.collection_create("people", Modality::Blobs).unwrap_err().status, Status::AlreadyExists);
        assert_eq!(head.collection_find("nowhere", &mut arena).unwrap_err().status, Status::NotFound);

        database.collection_drop(people, DropMode::Collection).unwrap();
        assert_eq!(head.collection_find("people", &mut arena).unwrap_err().status, Status::NotFound);
        assert_eq!(head.collection_list(&mut arena).unwrap().len(), 1);
    }

    #[test]
    fn collections_clear_their_pairs_or_drop_whole() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut arena = Arena::new().unwrap();
        let people = database.collection_create("people", Modality::Blobs).unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"alpha")];
        database.head().write(people, &entries, Durability::Buffered).unwrap();

        database.collection_drop(people, DropMode::Pairs).unwrap();
        let values = database.head().read(people, &keys([1]), &mut arena).unwrap();
        assert_eq!(values.get(0), None);
        assert_eq!(
            database.head().collection_list(&mut arena).unwrap(),
            &[people],
            "clearing the pairs keeps the collection"
        );

        // A deferred view of the head drops the collection whole.
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        database.head().write(people, &entries, Durability::Buffered).unwrap();
        database.head().deferred(&executor).collection_drop(people, DropMode::Collection).unwrap().wait().unwrap();
        assert_eq!(database.head().collection_list(&mut arena).unwrap().len(), 0);
    }

    #[test]
    fn transactions_commit_what_they_wrote() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut arena = Arena::new().unwrap();
        let mut transaction = database.transaction().unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"alpha")];
        transaction.view(Watch::Keys).write(blobs, &entries, Durability::Buffered).unwrap();

        // Nothing is visible at the head until the commit lands.
        let before = database.head().read(blobs, keys([1]), &mut arena).unwrap();
        assert_eq!(before.get(0), None);

        let staged = transaction.stage().unwrap();
        let committed = transaction.commit(Durability::Buffered).unwrap();
        assert!(committed.0 >= staged.0);

        let after = database.head().read(blobs, keys([1]), &mut arena).unwrap();
        assert_eq!(after.get(0), Some(b"alpha".as_slice()));
    }

    #[test]
    fn transactions_reset_and_run_again() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut arena = Arena::new().unwrap();
        let mut transaction = database.transaction().unwrap();
        let abandoned = [crate::blobs::Entry::new(key(2), b"abandoned")];
        let other = [crate::blobs::Entry::new(key(3), b"abandoned")];
        transaction.view(Watch::Keys).write(blobs, &abandoned, Durability::Buffered).unwrap();
        transaction.view(Watch::Keys).write(blobs, &other, Durability::Buffered).unwrap();
        transaction.reset().unwrap();

        let kept = [crate::blobs::Entry::new(key(2), b"kept")];
        transaction.view(Watch::Keys).write(blobs, &kept, Durability::Buffered).unwrap();
        transaction.commit(Durability::Buffered).unwrap();

        let values = database.head().read(blobs, keys([2, 3]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"kept".as_slice()));
        assert_eq!(values.get(1), None, "a reset forgets every write before it");
    }

    #[test]
    fn transactions_roll_back_a_stage_and_keep_their_writes() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut arena = Arena::new().unwrap();
        let mut transaction = database.transaction().unwrap();
        let kept = [crate::blobs::Entry::new(key(2), b"kept")];
        transaction.view(Watch::Keys).write(blobs, &kept, Durability::Buffered).unwrap();
        transaction.stage().unwrap();
        transaction.rollback().unwrap();
        transaction.commit(Durability::Buffered).unwrap();

        let values = database.head().read(blobs, keys([2]), &mut arena).unwrap();
        assert_eq!(values.get(0), Some(b"kept".as_slice()));
    }

    #[test]
    fn transactions_refuse_a_flush_of_their_own() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let transaction = database.transaction().unwrap();
        let entries = [crate::blobs::Entry::new(key(3), b"alpha")];
        let failure = transaction.view(Watch::Keys).write(blobs, &entries, Durability::Flushed).unwrap_err();
        assert_eq!(failure.status, Status::InvalidArgument);
    }

    #[test]
    fn transactions_conflict_rather_than_block() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut first = database.transaction().unwrap();
        let mut second = database.transaction().unwrap();

        let mine = [crate::blobs::Entry::new(key(4), b"mine")];
        let yours = [crate::blobs::Entry::new(key(4), b"yours")];
        first.view(Watch::Keys).write(blobs, &mine, Durability::Buffered).unwrap();
        second.view(Watch::Keys).write(blobs, &yours, Durability::Buffered).unwrap();
        first.commit(Durability::Buffered).unwrap();

        let failure = second.commit(Durability::Buffered).unwrap_err();
        assert!(
            matches!(failure.status, Status::WriteConflict | Status::ReadConflict | Status::PhantomConflict),
            "{failure:?}"
        );
    }

    #[test]
    fn an_unwatched_view_records_nothing_to_conflict_over() {
        // Only snapshot isolation adds a watch of its own; a strictly serializable read is ordered anyway.
        let database =
            Database::init_ram(&RAMOptions { isolation: Isolation::Snapshot, ..RAMOptions::default() }).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut arena = Arena::new().unwrap();
        let seed = [crate::blobs::Entry::new(key(8), b"seed")];
        database.head().write(blobs, &seed, Durability::Buffered).unwrap();

        // A watched read is part of the serial order, so a writer that lands under it conflicts.
        let mut watched = database.transaction().unwrap();
        let read = watched.view(Watch::Keys).read(blobs, keys([8]), &mut arena).unwrap();
        assert_eq!(read.get(0), Some(b"seed".as_slice()));
        let overwritten = [crate::blobs::Entry::new(key(8), b"overwritten")];
        database.head().write(blobs, &overwritten, Durability::Buffered).unwrap();
        let failure = watched.commit(Durability::Buffered).unwrap_err();
        assert!(matches!(failure.status, Status::ReadConflict | Status::WriteConflict), "{failure:?}");

        // The same run through an unwatched view records nothing, so the commit stands.
        let mut unwatched = database.transaction().unwrap();
        let read = unwatched.view(Watch::None).read(blobs, keys([8]), &mut arena).unwrap();
        assert_eq!(read.get(0), Some(b"overwritten".as_slice()));
        let again = [crate::blobs::Entry::new(key(8), b"again")];
        database.head().write(blobs, &again, Durability::Buffered).unwrap();
        unwatched.commit(Durability::Buffered).unwrap();
    }

    #[test]
    fn snapshots_hold_the_state_they_were_taken_at() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut arena = Arena::new().unwrap();
        let before = [crate::blobs::Entry::new(key(5), b"before")];
        database.head().write(blobs, &before, Durability::Buffered).unwrap();

        let snapshot = database.snapshot().unwrap();
        let after = [crate::blobs::Entry::new(key(5), b"after")];
        database.head().write(blobs, &after, Durability::Buffered).unwrap();

        let pinned = snapshot.view().read(blobs, keys([5]), &mut arena).unwrap();
        assert_eq!(pinned.get(0), Some(b"before".as_slice()));
        let pinned = snapshot.on(&executor).read(blobs, keys([5]), &mut arena).unwrap();
        assert_eq!(pinned.get(0), Some(b"before".as_slice()), "a snapshot reads the same on an executor");
        let latest = database.head().read(blobs, keys([5]), &mut arena).unwrap();
        assert_eq!(latest.get(0), Some(b"after".as_slice()));
    }

    #[test]
    fn snapshots_save_a_database_of_their_own() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut arena = Arena::new().unwrap();
        let entries = [crate::blobs::Entry::new(key(6), b"saved")];
        database.head().write(blobs, &entries, Durability::Buffered).unwrap();

        let directory = ScratchDirectory::new("snapshot_saves");
        let deferred_directory = ScratchDirectory::new("snapshot_saves_deferred");
        let paths = [directory.path().to_str().unwrap(), deferred_directory.path().to_str().unwrap()];
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let snapshot = database.snapshot().unwrap();
        snapshot.save(paths[0]).unwrap();
        snapshot.deferred(&executor).save(paths[1].to_owned()).unwrap().wait().unwrap();
        assert_eq!(snapshot.save("/nonexistent/ustore/directory").unwrap_err().status, Status::NotFound);

        for path in paths {
            let saved = Database::open_ram(path, &RAMOpenOptions::default()).unwrap();
            let values = saved.head().read(blobs, &keys([6]), &mut arena).unwrap();
            assert_eq!(values.get(0), Some(b"saved".as_slice()));
        }
    }

    #[test]
    fn transaction_verbs_block_or_defer_on_an_executor() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut arena = Arena::new().unwrap();

        // A blocking view on the executor answers the stamps directly.
        let transaction = database.transaction().unwrap();
        let blocked = [crate::blobs::Entry::new(key(1), b"blocked")];
        let on_executor = transaction.on(&executor);
        on_executor.write(blobs, &blocked, Durability::Buffered).unwrap();
        let staged = on_executor.stage().unwrap();
        let first = on_executor.commit(Durability::Buffered).unwrap();
        assert!(staged.0 <= first.0);

        // A deferred view answers a `Deferred` per verb, which hands the same back.
        let transaction = database.transaction().unwrap();
        let kept = [crate::blobs::Entry::new(key(2), b"kept")];
        transaction.view(Watch::Keys).write(blobs, &kept, Durability::Buffered).unwrap();
        let deferred = transaction.deferred(&executor);
        let staged = deferred.stage().unwrap().wait().unwrap();
        deferred.rollback().unwrap().wait().unwrap();
        let second = deferred.commit(Durability::Buffered).unwrap().wait().unwrap();
        assert!(first < second && staged.0 <= second.0);

        let transaction = database.transaction().unwrap();
        let abandoned = [crate::blobs::Entry::new(key(3), b"abandoned")];
        transaction.view(Watch::Keys).write(blobs, &abandoned, Durability::Buffered).unwrap();
        transaction.deferred(&executor).reset().unwrap().wait().unwrap();
        transaction.deferred(&executor).commit(Durability::Buffered).unwrap().wait().unwrap();

        let values = database.head().read(blobs, &keys([1, 2, 3]), &mut arena).unwrap();
        let read: Vec<Option<&[u8]>> = values.iter().collect();
        assert_eq!(read, [Some(b"blocked".as_slice()), Some(b"kept"), None]);
    }

    #[test]
    fn collections_list_through_a_deferred_view() {
        if !Modality::Graph.compiled() {
            return skipped("built without the graph modality");
        }
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut arena = Arena::new_in(&executor, Residency::RAM).unwrap();
        let people = database.collection_create("people", Modality::Blobs).unwrap();
        let snapshot = database.snapshot().unwrap();
        let places = database.collection_create("places", Modality::Graph).unwrap();

        let listing = database.head().deferred(&executor).collection_list(&mut arena).unwrap();
        let mut found = listing.wait().unwrap().to_vec();
        found.sort_unstable();
        let mut expected = [people, places];
        expected.sort_unstable();
        assert_eq!(found, expected);

        let pinned = snapshot.deferred(&executor).collection_list(&mut arena).unwrap().wait().unwrap();
        assert_eq!(pinned, &[people], "a snapshot lists what it was taken at");
    }

    /// One arena serves every verb in turn, whether an executor made it or it serves the calling thread.
    #[test]
    fn arenas_of_host_executors_live_in_host_pages() {
        assert_eq!(Arena::new().unwrap().residency(), Residency::RAM);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() }).unwrap();
        assert_eq!(executor.residency(), Residency::RAM);
        assert_eq!(Arena::new_in(&executor, Residency::RAM).unwrap().residency(), Residency::RAM);
        assert_eq!(Arena::new_in(&executor, Residency::VRAM).unwrap_err().status, Status::Device);
    }

    /// A GPU's calls land in either residency: page-locked memory reads in place, others refuse.
    #[test]
    fn arenas_of_a_gpu_land_in_either_residency() {
        let mut devices = [GPUDevice::default(); 1];
        if gpu_devices(&mut devices).unwrap() == 0 {
            return skipped("no GPU this build compiled kernels for");
        }
        let executor =
            Executor::for_vram(ExecutorForVRAMConfig { devices: &[0], ..ExecutorForVRAMConfig::default() }).unwrap();
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let names = created(&database, Modality::Blobs);
        database.head().write(names, &[crate::blobs::Entry::new(key(1), b"Ada")], Durability::Buffered).unwrap();
        for residency in [Residency::RAM, Residency::VRAM] {
            let mut arena = Arena::new_in(&executor, residency).unwrap();
            assert_eq!(arena.residency(), residency);
            let refused = residency == Residency::VRAM && devices[0].vendor() != Some(GPUVendor::Apple);
            match database.head().on(&executor).read(names, keys([1]), &mut arena) {
                Ok(read) => assert_eq!((read.get(0), refused), (Some(&b"Ada"[..]), false)),
                Err(error) => assert_eq!((error.status, refused), (Status::Device, true)),
            }
        }
    }

    #[test]
    fn one_arena_serves_every_verb_in_turn() {
        if !Modality::Docs.compiled() {
            return skipped("built without the docs modality");
        }
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() }).unwrap();
        let people = database.collection_create("people", Modality::Docs).unwrap();
        let names = created(&database, Modality::Blobs);
        let entries = [crate::blobs::Entry::new(key(1), b"Ada")];
        database.head().write(names, &entries, Durability::Buffered).unwrap();
        let documents = [crate::docs::DocumentEntry::<crate::docs::JSON>::new(key(1), r#"{"name":"Ada"}"#)];
        let upsert = crate::docs::Modification::Upsert;
        database.head().docs_write(people, &documents, upsert, Durability::Buffered).unwrap();

        for mut arena in [Arena::new().unwrap(), Arena::new_in(&executor, Residency::RAM).unwrap()] {
            let head = database.head().on(&executor);
            assert_eq!(head.read(names, keys([1, 2]), &mut arena).unwrap().get(1), None);
            assert_eq!(head.scan(names, key(0), 10, &mut arena).unwrap().keys, &keys([1]));
            assert_eq!(head.docs_gist(people, keys([1]), &mut arena).unwrap().len(), 1);
            let listed = head.collection_list(&mut arena).unwrap();
            assert!(listed.len() == 2 && listed.contains(&people) && listed.contains(&names));
            assert_eq!(head.collection_find("people", &mut arena).unwrap(), (people, Modality::Docs));
        }
    }

    #[test]
    fn a_call_without_an_arena_is_refused() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let mut outcome = ffi::ustore_outcome_t::default();
        let mut collections: *const CollectionID = ptr::null();
        let mut written: ffi::ustore_size_t = 42;
        let mut arguments = ffi::ustore_collection_list_t {
            database: database.handle,
            executor: ptr::null_mut(),
            outcome: &mut outcome,
            completion: ffi::ustore_completion_t::Blocking,
            snapshot: ptr::null_mut(),
            collections: &mut collections,
            modalities: ptr::null_mut(),
            names: ptr::null_mut(),
            written: &mut written,
            arena: ptr::null_mut(),
        };
        // SAFETY: every pointer in `arguments` outlives the call, which is final on return.
        unsafe { ffi::ustore_collection_list(&mut arguments) };
        assert_eq!(check(outcome).unwrap_err().status, Status::Uninitialized);
        assert!(collections.is_null() && written == 0, "a refused call leaves its outputs null");
    }

    /// A database whose blobs collection holds `count` keys from zero, so a call over all of them
    /// is still deferred when the next call is submitted.
    fn crowded(count: u64) -> (Database, CollectionID) {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let keys: Vec<Key> = (0..count).map(Key::from).collect();
        let values: stringtape::BytesTape<u64> = keys.iter().map(|_| b"value".as_slice()).collect();
        database.head().write(blobs, (keys, values), Durability::Buffered).unwrap();
        (database, blobs)
    }

    #[test]
    fn deferred_calls_resolve_through_await() {
        let (database, blobs) = crowded(1_000);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut arena = Arena::new_in(&executor, Residency::RAM).unwrap();
        let deferred = database.head().deferred(&executor);

        let values = block_on(async {
            let fresh: stringtape::BytesTape<u64> = [b"fresh".as_slice()].into_iter().collect();
            deferred.write(blobs, (keys([7]), fresh), Durability::Buffered)?.await?;
            deferred.read(blobs, keys([7, 8, 9_999]), &mut arena)?.await
        })
        .unwrap();
        let read: Vec<Option<&[u8]>> = values.iter().collect();
        assert_eq!(read, [Some(b"fresh".as_slice()), Some(b"value"), None]);

        // A failure reaches the awaiting task as it reaches `wait`.
        let unknown = CollectionID::from(4242u64);
        let missing = block_on(async { deferred.read(unknown, keys([1]), &mut arena)?.await });
        assert_eq!(missing.unwrap_err().status, Status::NotFound);
    }

    #[test]
    fn stamps_order_reads_before_commits_before_later_snapshots() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let mut arena = Arena::new().unwrap();
        let earlier = database.snapshot().unwrap();

        let mut transaction = database.transaction().unwrap();
        let entries = [crate::blobs::Entry::new(key(1), b"alpha")];
        transaction.view(Watch::Keys).write(blobs, &entries, Durability::Buffered).unwrap();
        let read = transaction.stage().unwrap();
        let commit = transaction.commit(Durability::Buffered).unwrap();
        let later = database.snapshot().unwrap();

        assert!(earlier.read_stamp() <= read);
        assert!(read.0 <= commit.0, "a stage reads below the commit it precedes");
        assert!(commit.0 <= later.read_stamp().0, "a later snapshot reads at or above the commit");
        let seen = later.view().read(blobs, &keys([1]), &mut arena).unwrap();
        assert_eq!(seen.get(0), Some(b"alpha".as_slice()));
        let unseen = earlier.view().read(blobs, &keys([1]), &mut arena).unwrap();
        assert_eq!(unseen.get(0), None);
    }

    #[test]
    fn a_forgotten_deferred_call_holds_its_database_open() {
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut arena = Arena::new_in(&executor, Residency::RAM).unwrap();
        let (database, blobs) = crowded(100_000);
        let mut scan = Box::pin(database.head().deferred(&executor).scan(blobs, key(0), 100_000, &mut arena).unwrap());
        let _ = testing::poll_once(scan.as_mut());
        std::mem::forget(scan);

        // The free waits in the library for the call naming the database, which the leaked call
        // still holds, so the arena it wrote into serves the next call at once.
        drop(database);
        let (database, blobs) = crowded(1);
        assert_eq!(database.head().scan(blobs, key(0), 1, &mut arena).unwrap().keys, &keys([0]));
    }

    #[test]
    fn a_dropped_deferred_call_waits_until_it_is_final() {
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut arena = Arena::new_in(&executor, Residency::RAM).unwrap();
        let (database, blobs) = crowded(100_000);
        {
            let mut scan = pin!(database.head().deferred(&executor).scan(blobs, key(0), 100_000, &mut arena).unwrap());
            let _ = testing::poll_once(scan.as_mut());
        }

        // The drop waited for the scan to release the arena, so the next call through it is not contended.
        assert_eq!(database.head().scan(blobs, key(0), 1, &mut arena).unwrap().keys, &keys([0]));
    }

    #[test]
    fn a_held_executor_refuses_the_next_call() {
        let (database, blobs) = crowded(100_000);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let mut scanned = Arena::new_in(&executor, Residency::RAM).unwrap();
        let mut measured = Arena::new_in(&executor, Residency::RAM).unwrap();
        let head = database.head().deferred(&executor);

        let mut scan = pin!(head.scan(blobs, key(0), 100_000, &mut scanned).unwrap());
        if testing::poll_once(scan.as_mut()).is_ready() {
            return skipped("the executor finished the call within the poll that submitted it");
        }
        let refused = head.measure(blobs, key(0)..key(9), &mut measured).unwrap();
        assert_eq!(refused.wait().unwrap_err().status, Status::Contended);
        assert_eq!(block_on(scan).unwrap().keys.len(), 100_000);
        head.measure(blobs, key(0)..key(9), &mut measured).unwrap().wait().unwrap();
    }

    #[test]
    fn a_transaction_serving_a_deferred_call_answers_contended() {
        let (database, blobs) = crowded(100_000);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 1, ..ExecutorForRAMConfig::default() }).unwrap();
        let transaction = database.transaction().unwrap();
        let mut arena = Arena::new().unwrap();
        let mut deferred_arena = Arena::new_in(&executor, Residency::RAM).unwrap();

        let every: Vec<Key> = (0..100_000u64).map(Key::from).collect();
        let mut read = pin!(transaction.deferred(&executor).read(blobs, every, &mut deferred_arena).unwrap());
        if testing::poll_once(read.as_mut()).is_ready() {
            return skipped("the executor finished the call within the poll that submitted it");
        }
        let refused = transaction.view(Watch::Keys).read(blobs, &keys([1]), &mut arena).unwrap_err();
        assert_eq!(refused.status, Status::Contended);

        assert_eq!(block_on(read).unwrap().len(), 100_000);
        let after = transaction.view(Watch::Keys).read(blobs, &keys([1]), &mut arena).unwrap();
        assert_eq!(after.get(0), Some(b"value".as_slice()));
    }

    #[test]
    fn a_drain_returns_once_the_holding_call_is_final() {
        let database = Database::init_ram(&RAMOptions::default()).unwrap();
        let blobs = created(&database, Modality::Blobs);
        let executor =
            Executor::for_ram(ExecutorForRAMConfig { threads: 2, ..ExecutorForRAMConfig::default() }).unwrap();
        let head = database.head().deferred(&executor);
        for (index, mood) in [Mood::Spinning, Mood::Parked, Mood::Spinning].into_iter().enumerate() {
            let value: stringtape::BytesTape<u64> = [b"value".as_slice()].into_iter().collect();
            let mut write = pin!(head.write(blobs, ([key(index as u64)], value), Durability::Buffered).unwrap());
            let submitted = testing::poll_once(write.as_mut());
            executor.drain(mood).unwrap();
            let finished = match submitted {
                Poll::Ready(written) => written,
                Poll::Pending => match testing::poll_once(write.as_mut()) {
                    Poll::Ready(written) => written,
                    Poll::Pending => panic!("the drain left the call deferred"),
                },
            };
            finished.unwrap();
        }
    }
}

// endregion: Tests
