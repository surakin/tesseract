use std::path::PathBuf;

#[cfg(not(test))]
use matrix_sdk::ruma::{events::room::message::RoomMessageEventContent, OwnedRoomId};
use matrix_sdk::Client;
use tokio::runtime::Runtime;
use tokio::sync::watch;

use crate::ffi::{BackupProgress, OAuthBegin, OpResult};
use crate::oauth;

/// Whether a member state counts as a live DM counterpart for `m.direct`
/// selection: only Join/Invite qualify (a left/banned ghost left behind by a
/// bridge does not), and never us or a functional (bridge-bot) member. Pure so
/// it is unit-testable; `dm_other_user` needs a live `Room`.
pub(super) fn accept_direct_target(
    membership: Option<&matrix_sdk::ruma::events::room::member::MembershipState>,
    is_me: bool,
    is_functional: bool,
) -> bool {
    use matrix_sdk::ruma::events::room::member::MembershipState;
    !is_me
        && !is_functional
        && matches!(
            membership,
            Some(MembershipState::Join | MembershipState::Invite)
        )
}

mod account;
pub(crate) mod activity;
mod backfill;
mod bot_commands;
mod coalesce;
mod crypto_reset;
pub(crate) mod gif;
pub(crate) mod hash;
mod history_export;
pub(crate) mod identity;
mod image_packs;
mod knock;
pub(crate) mod legacy_login_ffi;
pub mod login_abort;
mod maps;
pub(crate) mod media;
mod media_gate;
mod media_gate_registry;
mod media_origin;
mod media_queue;
mod member_cache;
mod mutual_rooms;
mod notifications;
mod pinned_cache;
mod pins;
mod polls;
mod profile_fields;
mod qr_grant;
mod recovery;
mod room_directory;
mod room_list;
mod room_media_store;
pub(crate) mod rtc;
pub(crate) mod rtc_ffi;
pub(crate) mod search;
mod send;
mod session;
pub(crate) mod state_epoch;
pub(crate) mod state_events;
mod strip_av;
mod strip_meta;
#[cfg(any(feature = "world", test))]
pub(crate) mod world_event;
#[cfg(not(any(feature = "world", test)))]
mod world_off;

/// True when the image bytes can be confidently stripped of metadata (see
/// `strip_meta::is_strippable`). Used by the C++ send policy.
pub fn image_metadata_strippable(bytes: &[u8], mime_type: &str) -> bool {
    strip_meta::is_strippable(bytes, mime_type)
}
#[cfg(not(test))]
mod sync;
mod tags;
#[cfg(test)]
pub(crate) mod test_server;
pub(crate) mod text_code;
pub(crate) use text_code::{text_code, text_code_arg, user_text};
#[cfg(feature = "server_browser")]
mod server_list;
// The cxx bridge always declares `load_server_list` (cxxbridge can't see Cargo
// features), so builds without the feature keep a failing stub.
#[cfg(all(not(feature = "server_browser"), not(test)))]
mod server_list {
    impl super::ClientFfi {
        pub fn fetch_server_icon(&self, _homepage: &str) -> Vec<u8> {
            Vec::new()
        }

        pub fn load_server_list(&self, _cache_dir: &str) -> crate::ffi::ServerListFfi {
            crate::ffi::ServerListFfi {
                entries: Vec::new(),
                ok: false,
                from_cache: false,
                source_name: String::new(),
                source_url: String::new(),
            }
        }
    }
}
mod thread;
mod timeline;
mod timeline_convert;
mod uia;
mod update;
mod url_preview_gen;
mod verification;

#[cfg(not(test))]
use session::SessionEnvelope;

#[cfg(test)]
pub(super) use gif::GifMedia;
#[cfg(test)]
pub(super) use send::{
    build_animated_image_content, build_thread_message_content, derive_mentions,
    pick_thread_receipt_target,
};

#[cfg(test)]
pub(super) use timeline_convert::{parse_geo_uri, utd_message_for_cause};

#[cfg(test)]
pub(super) use timeline::{visible_index_of, visible_len};

#[cfg(not(test))]
use backfill::{
    apply_backfill_previews, load_backfill_ts_conn, load_thread_read_markers_conn,
    open_app_cache_db, open_search_db, open_thread_read_db, BackfillPreview,
};

/// RAII guard that increments `counter` on creation and decrements it on drop,
/// firing `on_inflight_changed` through `handler` both times so the UI dot
/// tracks the exact number of concurrent extra-sync HTTP operations.
#[cfg(not(test))]
pub(crate) struct InFlightGuard {
    counter: Arc<std::sync::atomic::AtomicU32>,
    handler: Option<Arc<Mutex<SendHandler>>>,
    /// Human-readable label for this operation (e.g. the URL being fetched).
    /// Shared with `ClientFfi::in_flight_urls` so the debug tooltip can list
    /// which operations are currently in flight.
    #[cfg(debug_assertions)]
    urls: Arc<Mutex<Vec<String>>>,
    #[cfg(debug_assertions)]
    label: String,
}

#[cfg(not(test))]
impl InFlightGuard {
    pub(crate) fn new(
        counter: &Arc<std::sync::atomic::AtomicU32>,
        handler: &Option<Arc<Mutex<SendHandler>>>,
        #[cfg(debug_assertions)] urls: &Arc<Mutex<Vec<String>>>,
        #[cfg(debug_assertions)] label: String,
    ) -> Self {
        let prev = counter.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let new_count = prev + 1;
        #[cfg(debug_assertions)]
        {
            let mut list = urls.lock();
            list.push(label.clone());
            Self::notify(handler, new_count, &list);
        }
        #[cfg(not(debug_assertions))]
        Self::notify(handler, new_count);
        InFlightGuard {
            counter: counter.clone(),
            handler: handler.clone(),
            #[cfg(debug_assertions)]
            urls: urls.clone(),
            #[cfg(debug_assertions)]
            label,
        }
    }

    /// Release build: notify the UI with just the count.
    #[cfg(not(debug_assertions))]
    fn notify(handler: &Option<Arc<Mutex<SendHandler>>>, count: u32) {
        if let Some(h) = handler {
            let g = h.lock();
            g.on_inflight_changed(count);
        }
    }

    /// Debug build: notify the UI with the count and the newline-joined list of
    /// in-flight operation labels.
    #[cfg(debug_assertions)]
    fn notify(handler: &Option<Arc<Mutex<SendHandler>>>, count: u32, urls: &[String]) {
        if let Some(h) = handler {
            let g = h.lock();
            g.on_inflight_changed_debug(count, &urls.join("\n"));
        }
    }
}

#[cfg(not(test))]
impl Drop for InFlightGuard {
    fn drop(&mut self) {
        #[cfg(debug_assertions)]
        {
            let mut list = self.urls.lock();
            if let Some(pos) = list.iter().position(|l| l == &self.label) {
                list.swap_remove(pos);
            }
            let prev = self
                .counter
                .fetch_sub(1, std::sync::atomic::Ordering::Relaxed);
            Self::notify(&self.handler, prev.saturating_sub(1), &list);
        }
        #[cfg(not(debug_assertions))]
        {
            let prev = self
                .counter
                .fetch_sub(1, std::sync::atomic::Ordering::Relaxed);
            Self::notify(&self.handler, prev.saturating_sub(1));
        }
    }
}

/// Cloneable handle that mints [`InFlightGuard`]s from inside spawned tasks
/// and free functions that cannot borrow the `ClientFfi`.
#[cfg(not(test))]
#[derive(Clone)]
pub(crate) struct InFlightCtx {
    counter: Arc<std::sync::atomic::AtomicU32>,
    handler: Option<Arc<Mutex<SendHandler>>>,
    #[cfg(debug_assertions)]
    urls: Arc<Mutex<Vec<String>>>,
}

#[cfg(not(test))]
impl InFlightCtx {
    /// Count one in-flight operation until the returned guard drops. `label`
    /// is only shown by the debug-build tooltip.
    pub(crate) fn guard(&self, label: impl Into<String>) -> InFlightGuard {
        let label = label.into();
        #[cfg(not(debug_assertions))]
        let _ = &label;
        InFlightGuard::new(
            &self.counter,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.urls,
            #[cfg(debug_assertions)]
            label,
        )
    }
}

#[cfg(not(test))]
impl ClientFfi {
    pub(super) fn in_flight_ctx(&self) -> InFlightCtx {
        InFlightCtx {
            counter: Arc::clone(&self.in_flight),
            handler: self.handler.clone(),
            #[cfg(debug_assertions)]
            urls: Arc::clone(&self.in_flight_urls),
        }
    }

    pub(super) fn in_flight_guard(&self, label: impl Into<String>) -> InFlightGuard {
        self.in_flight_ctx().guard(label)
    }
}

/// Concurrent timeline warm-ups (`/messages` pagination) shared by the
/// visible-rooms backfill and the unread/favourite prefetch.
#[cfg(not(test))]
const WARM_CONCURRENCY: usize = 16;

/// AIMD upper bound for interactive media downloads (avatars + thumbnails),
/// applied per origin (see `media_gate_registry`) — the gate for a given
/// homeserver starts here and walks downward under stall pressure, recovering
/// upward on clean releases. HTTP/2 multiplexing means this doesn't create
/// extra TCP connections — all streams to one origin share one connection.
#[cfg(not(test))]
pub(super) const MEDIA_FG_PERMITS: usize = 32;
/// AIMD upper bound for bulk media downloads (full-size source, URL previews,
/// tiles, audio prefetch), applied per origin.
#[cfg(not(test))]
pub(super) const MEDIA_BULK_PERMITS: usize = 24;
/// Lane-wide aggregate cap across *all* origins combined, for the fg lane. A
/// small multiple of `MEDIA_FG_PERMITS` — the common case of one or a couple
/// of active homeservers never contends this; it only bounds a pathological
/// burst of many simultaneously-busy origins from accumulating unbounded
/// connections/memory.
#[cfg(not(test))]
pub(super) const MEDIA_GLOBAL_FG_PERMITS: usize = MEDIA_FG_PERMITS * 4;
/// Lane-wide aggregate cap across all origins for the bulk lane. Lower
/// multiplier than fg's: bulk items can be much larger (up to
/// `MAX_MEDIA_BYTES`, 64 MiB), so each permit carries more memory risk.
#[cfg(not(test))]
pub(super) const MEDIA_GLOBAL_BULK_PERMITS: usize = MEDIA_BULK_PERMITS * 3;

#[cfg(not(test))]
use crate::ffi::EventHandlerBridge;
#[cfg(not(test))]
use cxx::UniquePtr;
#[cfg(not(test))]
use matrix_sdk::{ruma::UserId, Room};
#[cfg(not(test))]
use matrix_sdk_ui::sync_service::SyncService;
#[cfg(not(test))]
use parking_lot::Mutex;
#[cfg(not(test))]
use std::collections::HashMap;
#[cfg(not(test))]
use std::sync::Arc;

// ---------------------------------------------------------------------------

pub(super) fn ok(msg: impl Into<String>) -> OpResult {
    OpResult {
        ok: true,
        message: msg.into(),
    }
}

pub(super) fn err(msg: impl Into<String>) -> OpResult {
    OpResult {
        ok: false,
        message: msg.into(),
    }
}

/// Early-return an `OpResult` error from a `Result<_, OpResult>` expression.
/// Usage: `let value = try_op!(some_fn_returning_result());`
#[cfg(not(test))]
macro_rules! try_op {
    ($e:expr) => {
        match $e {
            Ok(v) => v,
            Err(e) => return e,
        }
    };
}
#[cfg(not(test))]
pub(super) use try_op;

#[cfg(not(test))]
pub(super) fn parse_room_id(id: &str) -> Result<OwnedRoomId, OpResult> {
    id.parse::<OwnedRoomId>()
        .map_err(|e| err(format!("invalid room id: {e}")))
}

/// The room's event cache, or `None` when the client has no event cache or
/// the room's cache can't be opened.
pub(super) async fn room_event_cache(
    room: &matrix_sdk::Room,
) -> Option<(
    matrix_sdk::event_cache::RoomEventCache,
    std::sync::Arc<matrix_sdk::event_cache::EventCacheDropHandles>,
)> {
    room.client().event_cache()?.room(room.room_id()).await.ok()
}

#[cfg(not(test))]
pub(super) fn require_room(
    client: &Client,
    room_id: &str,
) -> Result<(OwnedRoomId, Room), OpResult> {
    let id = parse_room_id(room_id)?;
    let room = client.get_room(&id).ok_or_else(|| err("room not found"))?;
    Ok((id, room))
}

/// Returns true when `kind` is the `M_FORBIDDEN` variant. Used by the
/// presence-polling task to recognise homeservers that refuse to disclose a
/// user's presence (typical for bridge puppet accounts with privacy
/// enabled) and stop polling them. Other error kinds — `NotFound`, `Unknown`,
/// transport errors — are considered retriable and not handled here.
pub(super) fn is_presence_forbidden(
    kind: Option<&matrix_sdk::ruma::api::error::ErrorKind>,
) -> bool {
    use matrix_sdk::ruma::api::error::ErrorKind;
    matches!(kind, Some(ErrorKind::Forbidden))
}

/// Look up a room member's display name, falling back to their full Matrix ID.
#[cfg(not(test))]
pub(super) async fn member_display_name(
    room: &matrix_sdk::Room,
    uid: &matrix_sdk::ruma::UserId,
) -> String {
    match room.get_member_no_sync(uid).await {
        Ok(Some(m)) => m
            .display_name()
            .map(crate::text_utils::strip_bidi_overrides)
            .unwrap_or_else(|| uid.to_string()),
        _ => uid.to_string(),
    }
}

/// Look up a room member's display name, falling back to their localpart.
#[cfg(not(test))]
pub(super) async fn member_display_name_local(
    room: &matrix_sdk::Room,
    uid: &matrix_sdk::ruma::UserId,
) -> String {
    match room.get_member_no_sync(uid).await {
        // An empty name counts as none: callers read "" as "this is you".
        Ok(Some(m)) => m
            .display_name()
            .filter(|n| !n.is_empty())
            .map(crate::text_utils::strip_bidi_overrides)
            .unwrap_or_else(|| uid.localpart().to_string()),
        _ => uid.localpart().to_string(),
    }
}

/// Message codes the UI maps to translated text (the SDK has no catalog).
pub(crate) const DEVICE_STILL_SIGNED_IN: &str = "device_still_signed_in";
pub(crate) const NO_ACCOUNT_MANAGEMENT_PAGE: &str = "no_account_management_page";

/// Build the spec'd UIAA fallback URL for `stage` and `session`. The
/// homeserver base may or may not end with `/`; the spec path is
/// `_matrix/client/v3/auth/<stage>/fallback/web?session=<session>`.
pub(super) fn build_uia_fallback_url(homeserver: &str, stage: &str, session: &str) -> String {
    let base = homeserver.trim_end_matches('/');
    let stage_enc = urlencoding_encode_segment(stage);
    let session_enc = urlencoding_encode_segment(session);
    format!("{base}/_matrix/client/v3/auth/{stage_enc}/fallback/web?session={session_enc}",)
}

/// Minimal percent-encoder for a single path segment / query value. Encodes
/// every byte that isn't unreserved per RFC 3986. Used only for the UIAA
/// fallback URL; pulling in a full URL crate just for this would be overkill.
fn urlencoding_encode_segment(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for b in input.bytes() {
        let unreserved = matches!(b,
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~');
        if unreserved {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{:02X}", b));
        }
    }
    out
}

pub(super) fn oauth_err(msg: impl Into<String>) -> OAuthBegin {
    OAuthBegin {
        ok: false,
        message: msg.into(),
        auth_url: String::new(),
        redirect_uri: String::new(),
    }
}

// `BackupProgress.state` encoding — kept in sync with the docs on the cxx
// shared struct in `bridge.rs` and the `BackupState` enum in
// `client/include/tesseract/types.h`.
const BACKUP_STATE_UNKNOWN: u8 = 0;
const BACKUP_STATE_DISABLED: u8 = 1;
const BACKUP_STATE_ENABLED: u8 = 2;
const BACKUP_STATE_DOWNLOADING: u8 = 3;
const BACKUP_STATE_CREATING: u8 = 4;

#[cfg(not(test))]
pub(super) fn backup_state_code(s: matrix_sdk::encryption::backups::BackupState) -> u8 {
    use matrix_sdk::encryption::backups::BackupState as B;
    match s {
        B::Unknown => BACKUP_STATE_UNKNOWN,
        B::Disabling => BACKUP_STATE_DISABLED,
        B::Enabled => BACKUP_STATE_ENABLED,
        B::Downloading | B::Enabling | B::Resuming => BACKUP_STATE_DOWNLOADING,
        B::Creating => BACKUP_STATE_CREATING,
    }
}

// `on_room_list_state` payload encoding — kept in sync with the
// `RoomListState` enum in `client/include/tesseract/types.h`. Mirrors
// `matrix_sdk_ui::room_list_service::State`.
pub(crate) const ROOM_LIST_STATE_INIT: u8 = 0;
pub(crate) const ROOM_LIST_STATE_SETTING_UP: u8 = 1;
pub(crate) const ROOM_LIST_STATE_RECOVERING: u8 = 2;
pub(crate) const ROOM_LIST_STATE_RUNNING: u8 = 3;
pub(crate) const ROOM_LIST_STATE_ERROR: u8 = 4;
pub(crate) const ROOM_LIST_STATE_TERMINATED: u8 = 5;

pub(super) fn room_list_state_code(s: &matrix_sdk_ui::room_list_service::State) -> u8 {
    use matrix_sdk_ui::room_list_service::State as S;
    match s {
        S::Init => ROOM_LIST_STATE_INIT,
        S::SettingUp => ROOM_LIST_STATE_SETTING_UP,
        S::Recovering => ROOM_LIST_STATE_RECOVERING,
        S::Running => ROOM_LIST_STATE_RUNNING,
        S::Error { .. } => ROOM_LIST_STATE_ERROR,
        S::Terminated { .. } => ROOM_LIST_STATE_TERMINATED,
    }
}

#[cfg(test)]
pub(super) fn backup_progress_default() -> BackupProgress {
    BackupProgress {
        state: BACKUP_STATE_UNKNOWN,
        imported_keys: 0,
        total_keys: 0,
    }
}

/// Default per-platform location for the matrix-sdk SQLite store. Used as the
/// initial value of `ClientFfi::data_dir`; callers can override it via
/// `ClientFfi::set_data_dir` (e.g. to scope the store under a specific
/// account directory in the multi-account layout).
fn default_data_dir() -> PathBuf {
    let base = match dirs_like_home() {
        Some(home) => home,
        None => fallback_data_base(),
    };
    let dir = base.join("tesseract").join("matrix-store");
    let _ = std::fs::create_dir_all(&dir);
    dir
}

/// Where the store goes when there is no home directory. The temp directory is
/// shared, so the base is per user and owner-only; a fixed name there would let
/// another local account read the E2EE store. On Unix an existing directory is
/// only reused when it is a real directory (not a symlink) that this user owns
/// and nobody else can enter; otherwise a fresh private one is made.
fn fallback_data_base() -> PathBuf {
    // The name comes from the environment, so keep it to plain characters: it
    // must stay one path component.
    let user: String = std::env::var("USER")
        .or_else(|_| std::env::var("USERNAME"))
        .unwrap_or_else(|_| "user".to_owned())
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || c == '-' || c == '_' {
                c
            } else {
                '_'
            }
        })
        .take(32)
        .collect();
    let temp = std::env::temp_dir();
    let base = temp.join(format!("tesseract-{user}"));
    #[cfg(unix)]
    {
        use std::os::unix::fs::{DirBuilderExt, MetadataExt};
        let private = |p: &std::path::Path| -> bool {
            let Ok(meta) = std::fs::symlink_metadata(p) else {
                return false;
            };
            // Our uid, read from a file this process just created.
            let probe = temp.join(format!(".tesseract-uid-{}", std::process::id()));
            let uid = std::fs::OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&probe)
                .and_then(|f| f.metadata())
                .map(|m| m.uid());
            let _ = std::fs::remove_file(&probe);
            meta.is_dir() && meta.mode() & 0o077 == 0 && uid.is_ok_and(|u| u == meta.uid())
        };
        // `mode` applies at creation, so there is no window where it is open.
        let created = std::fs::DirBuilder::new().mode(0o700).create(&base).is_ok();
        if created || private(&base) {
            return base;
        }
        // Taken by someone else: use a name nobody could have planted.
        let fresh = temp.join(format!(
            "tesseract-{user}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_nanos())
                .unwrap_or(0)
        ));
        let _ = std::fs::DirBuilder::new().mode(0o700).create(&fresh);
        return fresh;
    }
    #[cfg(not(unix))]
    {
        let _ = std::fs::create_dir_all(&base);
        base
    }
}

fn dirs_like_home() -> Option<PathBuf> {
    #[cfg(target_os = "windows")]
    {
        std::env::var_os("APPDATA").map(PathBuf::from)
    }
    #[cfg(target_os = "macos")]
    {
        std::env::var_os("HOME")
            .map(PathBuf::from)
            .map(|h| h.join("Library").join("Application Support"))
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        std::env::var_os("XDG_DATA_HOME")
            .map(PathBuf::from)
            .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local/share")))
    }
}

// ---------------------------------------------------------------------------

use std::sync::atomic::AtomicU64;
#[cfg(not(test))]
use std::sync::atomic::{AtomicBool, Ordering};

/// A running encryption-only sliding sync; see `ClientFfi::start_encryption_sync`.
#[cfg(not(test))]
pub(super) struct EncryptionPresync {
    pub(super) sliding_sync: matrix_sdk::SlidingSync,
    pub(super) stopping: Arc<std::sync::atomic::AtomicBool>,
    pub(super) task: tokio::task::JoinHandle<()>,
}

#[cfg(not(test))]
pub(super) struct SendHandler(pub(super) UniquePtr<EventHandlerBridge>);
#[cfg(not(test))]
unsafe impl Send for SendHandler {}
#[cfg(not(test))]
impl std::ops::Deref for SendHandler {
    type Target = UniquePtr<EventHandlerBridge>;
    fn deref(&self) -> &Self::Target {
        &self.0
    }
}

#[cfg(not(test))]
pub(super) struct TimelineHandle {
    pub(super) timeline: Arc<matrix_sdk_ui::Timeline>,
    pub(super) abort_tasks: Vec<tokio::task::AbortHandle>,
    /// `true` when this timeline was built via `subscribe_room_at` (focused on
    /// a specific event); `false` for the live timeline built by
    /// `subscribe_room`. `paginate_forward` requires `is_focused == true`.
    pub(super) is_focused: bool,
    /// Set to `true` before aborting the tasks so any in-flight emission that
    /// slips past the cooperative-cancellation window is silently dropped.
    pub(super) cancelled: Arc<AtomicBool>,
    /// `ClientFfi::unhandled_generation` at build time. A live timeline built
    /// under an older generation filtered events by a stale "show unhandled
    /// events" value, so `subscribe_room` rebuilds it instead of reusing it.
    pub(super) unhandled_generation: u64,
}

#[cfg(not(test))]
pub(super) struct ThreadListHandle {
    pub(super) service: std::sync::Arc<matrix_sdk_ui::timeline::ThreadListService>,
    pub(super) abort: tokio::task::AbortHandle,
}

/// One active per-room knock-request watcher (MSC2403), keyed by room_id.
/// `requests` is a shared cell the watcher task writes into on every stream
/// tick and `list_knock_requests` reads from — `Arc`-wrapped so the
/// `'static` watcher task can update it without borrowing `ClientFfi`.
/// `abort` cancels our own stream-consuming watcher task;
/// `clear_seen_ids_abort` cancels the internal cleanup task
/// `subscribe_to_knock_requests` itself spawns and hands back — both must be
/// aborted on unsubscribe/replace, or the cleanup task would otherwise run
/// until the room is left.
#[cfg(not(test))]
pub(super) struct KnockRequestsHandle {
    pub(super) requests: std::sync::Arc<parking_lot::RwLock<Vec<crate::ffi::KnockRequestInfo>>>,
    pub(super) abort: tokio::task::AbortHandle,
    pub(super) clear_seen_ids_abort: tokio::task::AbortHandle,
}

/// Numbers the saves of the application prefs document. Each `save_prefs`
/// takes the next number, and a queued write whose number is no longer the
/// newest is skipped. Every save carries the whole document, and the writes
/// run as spawned tasks, so they can start in any order.
#[derive(Default)]
pub(super) struct PrefsSaveOrder(
    std::sync::atomic::AtomicU64,
    /// Set while saves are failing, so the user hears about a streak once.
    std::sync::atomic::AtomicBool,
);

impl PrefsSaveOrder {
    /// Records a save's outcome; true when this failure starts a streak and
    /// should be reported.
    pub(super) fn note_result(&self, failed: bool) -> bool {
        self.1.swap(failed, std::sync::atomic::Ordering::SeqCst) != failed && failed
    }

    pub(super) fn next(&self) -> u64 {
        self.0.fetch_add(1, std::sync::atomic::Ordering::SeqCst) + 1
    }

    pub(super) fn is_newest(&self, seq: u64) -> bool {
        self.0.load(std::sync::atomic::Ordering::SeqCst) == seq
    }
}

pub struct ClientFfi {
    pub(super) client: Option<Client>,
    pub(super) stop_tx: Option<watch::Sender<bool>>,
    /// Persistent receiver clone used by `paginate_back_with_status` to race
    /// the network call against shutdown. Set in `start_sync`; survives until
    /// the `ClientFfi` is dropped so the cancel arm fires even if the call
    /// starts just before `stop_sync` takes `stop_tx`.
    pub(super) stop_rx: Option<watch::Receiver<bool>>,
    /// Guards `request_stop`'s session flush + stop-signal against running
    /// twice (once explicitly from C++, once more from `Drop`'s `stop_sync`
    /// call) — a second flush would call back into a possibly-destroyed C++
    /// handler. `&self`-compatible unlike `Option::take`, so `request_stop`
    /// itself can stay a shared-borrow method. See `sync.rs::request_stop`.
    pub(super) stop_requested: std::sync::atomic::AtomicBool,
    /// Set while the account is being torn down, the only time a user's send is
    /// cancelled. A stopped sync (soft logout, restart after an error) is not
    /// that: see `block_on_send`.
    pub(super) teardown: watch::Sender<bool>,
    pub(super) oauth_flow: Option<oauth::PendingFlow>,
    pub(super) login_abort: watch::Sender<bool>,
    qr_grant: Option<qr_grant::QrGrantHandle>,
    #[cfg(not(test))]
    pub(super) handler: Option<Arc<Mutex<SendHandler>>>,
    #[cfg(not(test))]
    pub(super) sync_service: Option<Arc<SyncService>>,
    #[cfg(not(test))]
    pub(super) timelines: parking_lot::RwLock<HashMap<OwnedRoomId, TimelineHandle>>,
    /// Active thread-focused timelines keyed by (room_id, thread_root_event_id).
    /// Each entry holds the same `TimelineHandle` structure used by `timelines`.
    /// Behind a `RwLock` (like `timelines`) so the thread FFI methods can take
    /// `&self` and run concurrently under the C++ shared lock — see the locking
    /// note in `client/src/client.cpp`.
    #[cfg(not(test))]
    pub(super) thread_timelines:
        parking_lot::RwLock<HashMap<(OwnedRoomId, matrix_sdk::ruma::OwnedEventId), TimelineHandle>>,
    /// Active thread-list subscriptions keyed by room_id. Each entry holds a
    /// `ThreadListService` and an abort handle for the items-watcher task.
    /// `RwLock`-wrapped for the same `&self` reason as `thread_timelines`.
    #[cfg(not(test))]
    pub(super) thread_lists: parking_lot::RwLock<HashMap<OwnedRoomId, ThreadListHandle>>,
    /// Optimistic "user just read this thread" markers, keyed by
    /// (room_id, thread_root_event_id), value = the acked reply's timestamp
    /// (ms). Written by `send_thread_read_receipt` so the unread dot clears
    /// before the server receipt echo comes back through sync; read by
    /// `list_room_threads` and cleared once the real threaded receipt catches
    /// up. Same `&self` / `RwLock` rationale as `thread_lists`.
    #[cfg(not(test))]
    pub(super) thread_read_markers:
        parking_lot::RwLock<HashMap<(OwnedRoomId, matrix_sdk::ruma::OwnedEventId), u64>>,
    /// Per-thread-root cache of the last threaded read-receipt lookup, so
    /// `list_room_threads` (called on every `on_threads_updated` tick, from
    /// the UI thread) only hits the receipt store for threads whose latest
    /// reply changed since last time. Value: (latest reply event_id we
    /// probed against, receipt target event_id, receipt send ts). Mirrors the
    /// `ChipCount` cache in `thread.rs`.
    #[cfg(not(test))]
    pub(super) thread_receipt_cache: parking_lot::RwLock<
        HashMap<
            (OwnedRoomId, matrix_sdk::ruma::OwnedEventId),
            (Option<String>, Option<String>, u64),
        >,
    >,
    /// Thread-list preview + server reply count per thread root, written by
    /// `apply_thread_chips` and read by every room timeline stream so any
    /// re-emission of a root row keeps the preview. See
    /// `thread::ThreadChipOverrides`.
    #[cfg(not(test))]
    pub(super) thread_chip_overrides: thread::ThreadChipOverrides,
    /// Active knock-request (MSC2403) watchers keyed by room_id — one per
    /// room whose admin-side "Requests to join" panel is currently open.
    /// `RwLock`-wrapped for the same `&self` reason as `thread_lists`.
    #[cfg(not(test))]
    pub(super) knock_requests: parking_lot::RwLock<HashMap<OwnedRoomId, KnockRequestsHandle>>,
    /// Background backfill orchestrator handle. Aborting it tears down both
    /// the orchestrator and every per-room silent backfill it spawned (the
    /// children live inside a `JoinSet` owned by the orchestrator future).
    /// `Mutex`-wrapped (like `thread_timelines`/`thread_lists` above) so the
    /// FFI methods that touch it can take `&self` and run concurrently under
    /// the C++ shared lock — see the locking note in `client/src/client.cpp`.
    #[cfg(not(test))]
    pub(super) backfill_task: parking_lot::Mutex<Option<tokio::task::AbortHandle>>,
    /// One-off DM presence-poll kick (`poll_presence_now`, fired on window
    /// re-focus). Spawned from a `&self` method so it never blocks the C++
    /// shared FFI lock behind a writer; `Mutex`-wrapped for the same `&self`
    /// reason as `backfill_task`. Holds a cloned `Arc<SendHandler>` and so is
    /// aborted by `stop_sync` (the same UAF class as `sync_tasks`). Only the
    /// latest kick is tracked — a superseded one is left to finish on its own
    /// (bounded: one presence fan-out).
    #[cfg(not(test))]
    pub(super) presence_now_task: parking_lot::Mutex<Option<tokio::task::AbortHandle>>,
    /// Background bridge-status check task (start_bridge_status_check).
    /// Separate handle so it never interferes with backfill or prefetch.
    /// `Mutex`-wrapped for the same `&self` reason as `backfill_task`.
    #[cfg(not(test))]
    pub(super) bridge_check: Arc<coalesce::Coalescer<Vec<OwnedRoomId>>>,
    /// Orchestrator of the all-rooms (inactive-grouping) timestamp backfill.
    /// Separate from `backfill_task` so the visible-rooms backfill's
    /// stop-and-restart on every scroll never aborts it, and it never blocks
    /// that one through the shared idempotency guard.
    #[cfg(not(test))]
    pub(super) uncached_backfill_task: parking_lot::Mutex<Option<tokio::task::AbortHandle>>,

    /// One-shot unread-prefetch orchestrator handle. Kept separate from
    /// `backfill_task` so the inactive-grouping backfill and the unread
    /// prefetch never abort one another (they share neither handle nor
    /// idempotency guard). Aborting tears down the orchestrator and every
    /// per-room silent prefetch it spawned (children live in a `JoinSet`
    /// owned by the orchestrator future). `Mutex`-wrapped for the same
    /// `&self` reason as `backfill_task`.
    #[cfg(not(test))]
    pub(super) prefetch: Arc<coalesce::Coalescer<Vec<OwnedRoomId>>>,
    /// Shared concurrency limiter for all silent room warm-up pagination — the
    /// inactive-grouping backfill and the unread prefetch both acquire from it,
    /// so their *combined* in-flight `backfill_room_silent` count is bounded
    /// (rather than each having its own lane that sum to a larger total).
    #[cfg(not(test))]
    pub(super) warm_semaphore: Arc<tokio::sync::Semaphore>,
    /// In-progress cross-signing reset handle (from `reset_cross_signing`),
    /// held between `begin_reset_crypto_identity` and the background poll /
    /// `cancel_reset_crypto_identity`. `None` when no reset is pending.
    #[cfg(not(test))]
    pub(super) crypto_reset_handle: Option<Arc<matrix_sdk::encryption::CrossSigningResetHandle>>,
    /// Count of in-flight extra HTTP operations (media downloads, /messages
    /// back-pagination). Does not include the sync long-poll (always 1 when
    /// Running). Wrapped in Arc so it can be cloned into spawned tasks.
    #[cfg(not(test))]
    pub(super) in_flight: Arc<std::sync::atomic::AtomicU32>,
    /// Active in-flight operation labels for debug builds. Shared with every
    /// `InFlightGuard` so the tooltip shows which operations are running.
    #[cfg(not(test))]
    #[cfg(debug_assertions)]
    pub(super) in_flight_urls: Arc<Mutex<Vec<String>>>,
    /// Room-list previews derived from back-pagination, keyed by room ID.
    /// `room.latest_event()` is only updated by the live sync loop; for rooms
    /// whose latest event arrived only through back-pagination the sync-backed
    /// field stays `None`. This cache is applied after every `build_room_infos`
    /// call so previews persist even when a notable update overwrites the list.
    #[cfg(not(test))]
    pub(super) backfill_previews: Arc<Mutex<HashMap<String, BackfillPreview>>>,
    /// Rooms whose last backfill attempt failed, with the failure count and the
    /// earliest time the next attempt may run. Kept apart from `backfill_previews`
    /// so a failure is retried later rather than cached as "no timestamp".
    #[cfg(not(test))]
    backfill_retry: Arc<Mutex<HashMap<String, backfill::BackfillRetry>>>,
    /// Rooms the visible-rooms backfill has already tried to build a preview
    /// for this session, so a room whose newest events have no preview is not
    /// fetched again on every scroll.
    #[cfg(not(test))]
    backfill_previewed: Arc<Mutex<std::collections::HashSet<String>>>,
    /// Per-account SQLite database for backfill state (`backfill_ts` table).
    /// Open for the lifetime of the sync session; `None` before first
    /// `start_sync` or after account switch.
    #[cfg(not(test))]
    pub(super) app_cache_db: Arc<Mutex<Option<rusqlite::Connection>>>,
    /// Per-account SQLite database for the full-text search index
    /// (`message_index`, `message_fts`, `search_state`). Opened alongside
    /// `app_cache_db` in `start_sync`; `None` before first login or after
    /// account switch.
    #[cfg(not(test))]
    pub(super) search_db: Arc<Mutex<Option<rusqlite::Connection>>>,
    /// Per-account SQLite database (`thread_read_state.db`) persisting the
    /// optimistic per-thread read markers (`thread_read_marker` table), so the
    /// thread-unread dot survives a restart. Kept separate from `app_cache_db`
    /// on purpose: it is user read-state, not cache, and must survive
    /// "Clear all caches" (`wipe_local_stores` deletes `app_cache.db` but not
    /// this file). Only `logout` / account removal clears it, via
    /// `remove_dir_all(data_dir)`. Needed because the homeserver's MSC3960
    /// sliding-sync receipts extension does not reliably echo our own threaded
    /// read receipts back into the SDK state store (see element-hq/synapse#17247).
    #[cfg(not(test))]
    pub(super) thread_read_db: Arc<Mutex<Option<rusqlite::Connection>>>,
    /// Opt-in full-text search indexing gate. When false (the default), the
    /// timeline/pagination/backfill paths skip writing decrypted bodies to the
    /// `message_index` FTS5 table in `search_index.db`. Flipped by
    /// `set_search_indexing_enabled` from the Settings toggle. `Arc` so it can
    /// be cloned into spawned indexing tasks.
    #[cfg(not(test))]
    pub(super) search_indexing_enabled: Arc<std::sync::atomic::AtomicBool>,
    /// Bumped on every toggle of search indexing, and the index clear one started.
    #[cfg(not(test))]
    pub(super) search_generation: std::sync::Arc<std::sync::atomic::AtomicU64>,
    #[cfg(not(test))]
    pub(super) search_clear_task:
        std::sync::Arc<parking_lot::Mutex<Option<tokio::task::JoinHandle<()>>>>,
    /// Set once `start_sync` registers this client's RTC event sink, so
    /// `logout` only drops a sink it owns. A second client for the same user
    /// (an abandoned or duplicate login) never registered one and must not
    /// remove the live account's.
    pub(super) rtc_sink_registered: std::sync::atomic::AtomicBool,
    /// Abort handles for every long-lived task spawned by `start_sync`
    /// (session-refresh watcher, room/pack watcher, backup watchers, sync
    /// monitor, …). These outlive `self.handler.take()`, so without explicit
    /// aborts they keep calling back through their own `Arc<SendHandler>`
    /// clone into a C++ shell that may already be torn down (use-after-free).
    /// Drained, aborted, AND awaited by `stop_sync` — a bare AbortHandle only
    /// requests cancellation; without awaiting the JoinHandle there is no
    /// guarantee a task has actually unwound (and released whatever SQLite
    /// connection it may hold checked out) before stop_sync returns.
    #[cfg(not(test))]
    pub(super) sync_tasks: Vec<tokio::task::JoinHandle<()>>,
    /// Handles for the `client.add_event_handler` registrations made by
    /// `start_sync` (notification + typing handlers). Removed in `stop_sync`
    /// so they stop firing into a destroyed handler.
    #[cfg(not(test))]
    pub(super) event_handler_handles: Vec<matrix_sdk::event_handler::EventHandlerHandle>,
    /// Notifications being put together. The SDK awaits event handlers while
    /// it processes a sync response, so their downloads must not run in one.
    #[cfg(not(test))]
    pub(super) notification_tasks: Arc<parking_lot::Mutex<tokio::task::JoinSet<()>>>,
    /// Whether the to-device `m.key.verification.request` handler is in
    /// `event_handler_handles` already. Registered by whichever of
    /// `start_encryption_sync` / `start_sync` runs first (never twice, or every
    /// incoming request would be reported twice); reset by `stop_sync`.
    #[cfg(not(test))]
    pub(super) verification_request_handler_registered: bool,
    /// The encryption-only sliding sync (`start_encryption_sync`) that runs
    /// while a fresh login's full sync is withheld behind the encryption
    /// dialog. `start_sync` / `stop_sync` stop it (it shares the "encryption"
    /// sliding-sync connection with SyncService's own encryption sync).
    #[cfg(not(test))]
    pub(super) encryption_presync: Option<EncryptionPresync>,
    /// Latest known backup state code (see BACKUP_STATE_* constants).
    /// Updated by the backup watcher task and read by `backup_state()`.
    #[cfg(not(test))]
    pub(super) backup_state_code: Arc<std::sync::atomic::AtomicU8>,
    /// Running counter of room keys imported from the backup since this
    /// process started. Reset to 0 only on logout.
    #[cfg(not(test))]
    pub(super) imported_keys: Arc<AtomicU64>,
    /// Cached homeserver media upload limit in bytes. 0 = unknown / unfetched.
    /// Fetched in the background when sync starts.
    pub(super) media_upload_limit: std::sync::Arc<AtomicU64>,
    /// Rooms whose backed-up keys a jump-to-event has already asked for.
    #[cfg(not(test))]
    pub(super) room_keys_fetched: Arc<parking_lot::Mutex<std::collections::HashSet<OwnedRoomId>>>,
    /// Cached MSC2545 image packs (user pack + every enabled room pack).
    /// Rebuilt by `refresh_image_packs_async` whenever sync delivers a
    /// relevant event; read by the FFI list/* accessors without blocking.
    #[cfg(not(test))]
    pub(super) image_packs: Arc<Mutex<Vec<crate::image_packs::ImagePack>>>,
    /// Set to `true` immediately after a successful `set_account_data_raw` for
    /// the user pack. Cleared by the sync watcher the first time `rebuild_image_packs`
    /// returns a user pack (confirming the server echo arrived in the state store).
    /// Guards the preserve logic: only hold the cached user pack across a stale
    /// rebuild while our own write is still in flight — not after an external
    /// deletion of the pack.
    #[cfg(not(test))]
    pub(super) user_pack_write_pending: Arc<std::sync::atomic::AtomicBool>,
    /// Set to `true` by the `AnyGlobalAccountDataEvent` handler whenever an
    /// image-pack account-data event arrives (user pack or emote-rooms list).
    /// Cleared atomically by the sync watcher after each `rebuild_image_packs`
    /// call.  Allows the notable-update loop to skip the O(all-rooms) SQLite
    /// sweep on pure read-receipt / recency-stamp bursts while still catching
    /// remote pack edits that arrive with the catch-all `NONE` reason.
    /// Initialized to `true` so the first sync loop always rebuilds the pack
    /// cache after login.
    #[cfg(not(test))]
    pub(super) packs_dirty: Arc<std::sync::atomic::AtomicBool>,
    /// Small most-recently-active-room LRU (capped at 8, see
    /// `image_packs::push_active_room`) — rooms the UI has recently shown
    /// (main-window tab switches, pop-out windows), so `rebuild_image_packs`
    /// knows which rooms' own MSC2545 packs to keep fetched over the
    /// network even without an explicit `im.ponies.emote_rooms` subscription.
    /// Set via `set_active_room` (called from the C++ shell on every room
    /// switch / pop-out open).
    #[cfg(not(test))]
    pub(super) active_rooms: Arc<Mutex<Vec<String>>>,
    /// Per-room cache of the full `GET /rooms/{roomId}/state` response,
    /// shared by every consumer that needs to filter a room's live state
    /// for some event type (MSC2545 image-pack discovery,
    /// `fetch_room_security_state_async`'s security fields) so they issue
    /// one network fetch per room-visit instead of each doing their own —
    /// see `RoomStateCache`/`fetch_room_state_cached`/
    /// `invalidate_room_state_cache`. Invalidated by `set_active_room`
    /// whenever a room genuinely becomes newly active.
    #[cfg(not(test))]
    pub(super) room_state_cache: RoomStateCache,
    /// Per-room cache of MSC4391 bot command descriptions, keyed by room_id.
    /// Populated by `set_active_room`'s newly-active-room fetch (mirrors the
    /// image-pack cache immediately above — same "fetch on first visit,
    /// don't re-fetch on every revisit" tradeoff) via
    /// `super::fetch_room_bot_commands`. Read by `list_room_bot_commands`
    /// without blocking; empty for a room never visited this session.
    #[cfg(not(test))]
    pub(super) bot_commands:
        Arc<Mutex<HashMap<OwnedRoomId, Vec<crate::bot_commands::CommandDescription>>>>,
    /// Serializes every account-data read-modify-write (`recent_emoji_bump`,
    /// `save_sticker_to_user_pack`, `toggle_favorite_sticker`). Matrix
    /// account-data is last-write-wins with no server-side merge, so two
    /// concurrent GET→modify→PUT cycles would drop one side's change. Held
    /// across the whole cycle so writes apply on top of each other.
    #[cfg(not(test))]
    pub(super) account_data_lock: Arc<tokio::sync::Mutex<()>>,
    /// Orders `save_prefs` writes. See `PrefsSaveOrder`.
    pub(super) prefs_saves: std::sync::Arc<PrefsSaveOrder>,
    /// Directory holding the matrix-sdk SQLite store for this client. Set via
    /// `set_data_dir` before `oauth_begin` / `restore_session`. Defaults to
    /// `default_data_dir()` for legacy single-account callers.
    pub(super) data_dir: PathBuf,
    /// Key encrypting the matrix-sdk SQLite store, if any. For a restored
    /// session, set via `set_store_key` (looked up by the C++ caller) before
    /// `restore_session` — `None` means this session predates store
    /// encryption and stays unencrypted permanently. For a fresh login,
    /// `oauth_begin` / `login_password` generate one lazily via
    /// `get_or_insert_with` and the caller retrieves it afterwards via
    /// `store_key()` to persist alongside the new session.
    pub(super) store_key: Option<[u8; 32]>,
    /// Shared HTTP client for generic URL fetches (OSM tile images, etc.).
    /// Created once so TLS root certificates are loaded only on startup and
    /// connection pools are reused across calls.
    pub(super) http_client: reqwest::Client,
    /// When `false`, the background presence polling loop skips every tick.
    /// Controlled by `set_presence_polling_enabled`; stored as an `AtomicBool`
    /// so it can be updated from the UI thread while the polling task runs on
    /// a worker thread without requiring a lock or a full stop/restart.
    pub(super) presence_polling_enabled: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// When `false` (the default), room membership-change rows
    /// (join/leave/kick/ban/invite/knock and their accept/reject/revoke
    /// variants) are filtered out at the same point pinned-events/etc.
    /// visibility is decided (see `filter_visibility` in `client::timeline`).
    /// Controlled by `set_show_membership_events`.
    pub(super) show_membership_events: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// Developer setting: surface events the timeline does not render as
    /// single-line `dev.unhandled` rows. Controlled by
    /// `set_show_unhandled_events`.
    pub(super) show_unhandled_events: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// "Show state events in the timeline": server-ACL rows and the rows of
    /// state events Tesseract reads. Controlled by `set_show_state_events`.
    pub(super) show_state_events: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// Bumped whenever `show_unhandled_events` changes value; see
    /// `TimelineHandle::unhandled_generation`.
    pub(super) unhandled_generation: std::sync::atomic::AtomicU64,
    /// When `true` (the default), redacted (deleted) events render as an
    /// `m.redacted` tombstone; when `false` they are filtered out of room and
    /// thread timelines. Controlled by `set_show_redacted_events`.
    pub(super) show_redacted_events: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// Sender-side MSC4095 bundled URL previews opt-in (via the homeserver's
    /// `/preview_url`). Set by `set_bundled_url_previews`; see
    /// `client::url_preview_gen`.
    pub(super) bundled_url_previews: std::sync::atomic::AtomicBool,
    /// Second opt-in: fetch previewed pages directly from Tesseract (SSRF-
    /// guarded), falling back to the homeserver. Only ever `true` while
    /// `bundled_url_previews` is.
    pub(super) bundled_url_previews_direct: std::sync::atomic::AtomicBool,
    /// MSC4452: whether the homeserver's `/preview_url` is available to this
    /// user (`m.preview_url.enabled` capability, unstable
    /// `io.element.msc4452.preview_url`). Populated by `get_server_info`;
    /// `true` until the capabilities response says otherwise.
    pub(super) homeserver_preview_url_enabled: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// When `true`, "low power mode" is active: the per-room warm-check
    /// auto-pagination task, the search-index backfill crawl and proactive
    /// image-pack rebuilds bail out / pause. Controlled by
    /// `set_low_power_mode`; `Arc` so the spawned tasks can hold a clone.
    pub(super) low_power_mode: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// When `false`, MSC2545 image-pack code reads/writes only the stable
    /// event-type names for room packs and the emote-rooms subscription
    /// list, and the personal pack (`im.ponies.user_emotes`, which has no
    /// stable name) is not loaded. Default `true` (today's behavior:
    /// unconditional dual stable+unstable reads, personal pack always
    /// loaded). Controlled by `set_msc2545_legacy_compat`.
    pub(super) msc2545_legacy_compat: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// Last set of room IDs pushed to `RoomListService::set_room_subscriptions`.
    /// Used by `sync_room_subscriptions` to skip the re-push (and the SQL
    /// fan-out it triggers inside matrix-sdk) when the subscribed set is
    /// unchanged — e.g. re-selecting the same room, or toggling a thread that
    /// belongs to an already-subscribed room.
    #[cfg(not(test))]
    pub(super) last_sync_room_subscriptions:
        Arc<parking_lot::Mutex<std::collections::HashSet<OwnedRoomId>>>,
    /// Cached set of DM counterpart user IDs (as Matrix user-id strings).
    /// Repopulated after every `build_room_infos` sweep — `RoomInfo` already
    /// carries `dm_counterpart_user_id` — so the presence polling loop does
    /// not have to walk every joined room (with the per-room
    /// `dm_other_user` member-list lookup that goes with it) on every tick.
    #[cfg(not(test))]
    pub(super) dm_counterparts: Arc<parking_lot::RwLock<std::collections::HashSet<String>>>,
    /// When the last DM presence pass started (the 60 s loop or a
    /// `poll_presence_now` kick). A kick within `PRESENCE_FRESH` of it is
    /// skipped, so opening DMs or refocusing the window in quick succession
    /// does not re-poll every counterpart each time.
    #[cfg(not(test))]
    pub(super) presence_last_poll: Arc<parking_lot::Mutex<Option<std::time::Instant>>>,
    /// Users that returned 403 Forbidden on the presence endpoint —
    /// typically bridge puppet accounts with presence privacy enabled.
    /// They never recover mid-session so we record them and skip future
    /// polls. Shared between the long-running 60s polling loop and
    /// one-off `poll_presence_now` kicks (e.g. on window re-focus).
    /// Lives for the lifetime of this ClientFfi; a re-login starts fresh.
    #[cfg(not(test))]
    pub(super) forbidden_presence:
        Arc<Mutex<std::collections::HashSet<matrix_sdk::ruma::OwnedUserId>>>,
    /// Maps verification `flow_id` → `user_id` for in-flight verification
    /// requests (both incoming and outgoing). Allows `accept_verification`,
    /// `start_sas`, etc. to look up the VerificationRequest via the
    /// SDK's internal map using (user_id, flow_id).
    #[cfg(not(test))]
    pub(super) verification_flow_users: Arc<Mutex<HashMap<String, String>>>,
    /// Most-recently-computed SAS codes per `flow_id`. Populated by the SAS
    /// watcher task when `KeysExchanged` fires; read synchronously by
    /// `get_sas()`.
    #[cfg(not(test))]
    pub(super) sas_cache: verification::SasCache,
    /// Abort handles for every verification/SAS watcher task. These spawns
    /// outlive their initiating method, hold cloned `Arc<SendHandler>`
    /// references, and would otherwise call back into a destroyed C++
    /// handler on shutdown (the same UAF class as `sync_tasks`). Drained
    /// and aborted by `stop_sync`. Shared via `Arc` because nested watchers
    /// (`watch_verification_request` spawns a `watch_sas` on its own when
    /// the flow transitions) need to register from inside the running
    /// future where `&self` is unavailable.
    #[cfg(not(test))]
    pub(super) verification_tasks: Arc<Mutex<Vec<tokio::task::AbortHandle>>>,
    /// Per-origin priority gate registry for interactive media downloads
    /// (avatars + thumbnails). More slots per origin than the bulk lane so
    /// the small, visible fetches the user is waiting on are never crowded
    /// out by slow full-size downloads. Unlike a plain semaphore, a parked
    /// waiter can be re-prioritized (`prioritize_media`) so a fetch for a
    /// just-scrolled-to row jumps ahead of the off-screen backlog. Scoped per
    /// origin (the homeserver behind an `mxc://` URI) so one dead/flaky
    /// server's AIMD backoff can't throttle media from unrelated servers.
    /// Async slots, not OS threads — idle slots cost nothing.
    #[cfg(not(test))]
    pub(super) media_gate_fg: Arc<media_gate_registry::GateRegistry>,
    /// Per-origin priority gate registry for bulk media downloads (full-size
    /// source, URL previews, map tiles, audio prefetch). Few slots per origin
    /// so a stalled large download can occupy at most a handful.
    #[cfg(not(test))]
    pub(super) media_gate_bulk: Arc<media_gate_registry::GateRegistry>,
    /// Abort handles for in-flight `fetch_media_async` / `get_url_preview_async`
    /// tasks, keyed by `group_id` (a hash of the originating room id; 0 =
    /// ungrouped). `cancel_media_group` drains and aborts a group's tasks on
    /// room switch. Each task removes its own `(request_id, handle)` on
    /// completion. Interior-mutable so the `&self` media methods can register
    /// without `&self`. Also drained wholesale in `stop_sync`.
    #[cfg(not(test))]
    pub(super) media_tasks: Arc<Mutex<HashMap<u64, Vec<(u64, tokio::task::AbortHandle)>>>>,
    /// Abort handles for in-flight `get_space_child_summary_async` tasks, keyed
    /// by `space_id` (unlike `media_tasks` this needs no hash — a space's room
    /// id is already a unique, stable key). `cancel_space_summaries` drains and
    /// aborts a space's tasks when the user navigates away from it. Each task
    /// removes its own `(request_id, handle)` on completion. Also drained
    /// wholesale in `stop_sync`.
    #[cfg(not(test))]
    pub(super) space_summary_tasks:
        Arc<Mutex<HashMap<String, Vec<(u64, tokio::task::AbortHandle)>>>>,
    /// Abort handle for an in-flight `paginate_back_async` task, keyed by its
    /// `request_id`. Only one backward pagination can be in flight per room at
    /// a time (enforced C++-side by `PaginationState::in_flight`), so unlike
    /// `media_tasks` this needs no grouping — a flat map is enough.
    /// `cancel_paginate_back` removes and aborts an entry; finished entries are
    /// opportunistically pruned on each new registration (tasks don't remove
    /// themselves — avoids a register/remove race), mirroring `media_tasks`.
    #[cfg(not(test))]
    pub(super) paginate_tasks: Arc<Mutex<HashMap<u64, tokio::task::AbortHandle>>>,
    /// In-flight room-history exports, keyed by `request_id`. At most one
    /// entry ever exists at a time — `start_room_export_async` refuses a
    /// second export (for this room or any other) while one is running —
    /// but this stays a map rather than a single `Option` for the same
    /// opportunistic-prune-on-register idiom as `paginate_tasks`.
    #[cfg(not(test))]
    pub(super) export_tasks: Arc<Mutex<HashMap<u64, history_export::ExportHandle>>>,
    /// Stateful `RoomDirectorySearch` objects, keyed by the `request_id` the
    /// UI chose when starting the search. Unlike `paginate_tasks`/
    /// `export_tasks` this stores actual paginator state (not just a task
    /// handle) — matrix-sdk's `RoomDirectorySearch` accumulates a `since`
    /// token and result vector across `search()`/`next_page()` calls, and
    /// Tesseract's FFI convention is to keep such state inside `ClientFfi`
    /// rather than hand C++ a second opaque handle. Entries are removed
    /// explicitly by `cancel_room_directory_search` (called when the UI
    /// starts a fresh search or closes the Browse tab) rather than
    /// opportunistically pruned, since there is no task handle to check
    /// `is_finished()` on.
    pub(super) guarded_clients: std::sync::Arc<crate::net_guard::GuardedClients>,
    /// Room image-pack fetches started by `set_active_room`, aborted and awaited
    /// by `stop_sync` so none still holds the stores.
    #[cfg(not(test))]
    pub(super) room_pack_tasks: parking_lot::Mutex<Vec<tokio::task::JoinHandle<()>>>,
    #[cfg(not(test))]
    pub(super) room_directory_searches:
        Arc<Mutex<HashMap<u64, matrix_sdk::room_directory_search::RoomDirectorySearch>>>,
    /// Ids cancelled while one of their pages was still being fetched. That fetch
    /// returns its search to the map only when its id is not in here.
    #[cfg(not(test))]
    pub(super) room_directory_cancelled: Arc<Mutex<std::collections::HashSet<u64>>>,
    /// Set of `"kind:source"` cache keys for media that matrix-sdk's internal
    /// SQLite store already holds. `fetch_media_async` uses this to skip the
    /// priority gate for locally-cached media: a SQLite hit takes < 1 ms, so a
    /// 10 ms probe always resolves before any real network round-trip. Cleared
    /// on `start_sync` (account switch) so stale keys from a different session
    /// never bypass a legitimate download. Bounded (see `media::MediaFetchedCache`)
    /// so a long-lived session without a re-login doesn't grow this unboundedly.
    #[cfg(not(test))]
    pub(super) sdk_media_fetched: Arc<Mutex<media::MediaFetchedCache>>,
    /// Endpoint prefix for MSC4133 profile field writes, populated by
    /// `get_server_info` when the server advertises
    /// `unstable_features["uk.tcpip.msc4133"] == true`.
    /// `None` = server does not support MSC4133 (writes disabled).
    pub(super) profile_fields_prefix: std::sync::Arc<std::sync::RwLock<Option<String>>>,
    /// Whether the server advertises MSC4491 (invite reasons attached
    /// atomically during room creation — experimental as of Synapse 1.156),
    /// populated by `get_server_info` from
    /// `unstable_features["uk.timedout.msc4491.create_room_invite_reasons"]`.
    /// `false` = fall back to create-then-follow-up-invite (room_list.rs /
    /// account.rs).
    pub(super) supports_invite_reason: std::sync::Arc<std::sync::RwLock<bool>>,
    /// MSC2666 mutual-rooms support, populated by `get_server_info`:
    /// `MUTUAL_ROOMS_NONE` / `_UNSTABLE` / `_STABLE`. Picks the request type
    /// `get_mutual_rooms_async` sends.
    pub(super) mutual_rooms_mode: std::sync::Arc<std::sync::atomic::AtomicU8>,
    /// The MatrixRTC call: none, being set up on the runtime, or active. Owned
    /// here so `rtc_push_video_frame_i420` can reach it without a separate
    /// handle; shared with the setup, which installs the session when it is up.
    pub(super) rtc_call: rtc_ffi::SharedCall,
    /// The teardown of the call last hung up with `rtc_end_call`, still running
    /// on the runtime. The next call, a blocking hang-up and the drop of this
    /// client wait for it, so an old call's leave never lands after a new one's.
    pub(super) rtc_teardown: rtc_ffi::PendingTeardown,
    // Declared last so it drops after all SDK resources; deadpool/SQLite cleanup
    // uses tokio primitives and requires the runtime to still be alive.
    pub(super) rt: Runtime,
}

impl Drop for ClientFfi {
    fn drop(&mut self) {
        self.stop_sync();
        #[cfg(not(test))]
        if let Some(h) = self.backfill_task.lock().take() {
            h.abort();
        }
        #[cfg(not(test))]
        if let Some(h) = self.uncached_backfill_task.lock().take() {
            h.abort();
        }
        #[cfg(not(test))]
        self.bridge_check.stop();
        #[cfg(not(test))]
        self.prefetch.stop();
        // A hang-up still withdrawing the call's announcements, or a call still
        // being set up (which then takes itself down), gets to finish (bounded)
        // before the runtime that carries it goes away.
        if let Some(setup) = self.rtc_call.lock().take_starting() {
            let handle = self.rt.handle().clone();
            self.rtc_teardown
                .spawn(&handle, async move { rtc_ffi::wait_for(Some(setup)).await });
        }
        self.rt
            .block_on(self.rtc_teardown.finish(std::time::Duration::from_secs(10)));
        // Drop SDK objects that call Handle::current() in their Drop impls
        // (SqliteStateStore via matrix_sdk::Client, Timeline) with the runtime
        // handle in TLS.  Without enter() here, dropping pending_login_client_
        // from C++ (Qt event loop, no tokio context) causes a panic_in_cleanup
        // abort — the same hazard oauth_await_slice / restore_session guard
        // against with their own `let _guard = self.rt.enter()` blocks.
        {
            let _guard = self.rt.enter();
            #[cfg(not(test))]
            for (_, th) in self.timelines.write().drain() {
                th.cancelled.store(true, Ordering::Release);
                for h in th.abort_tasks {
                    h.abort();
                }
            }
            #[cfg(not(test))]
            for (_, th) in self.thread_timelines.write().drain() {
                th.cancelled.store(true, Ordering::Release);
                for h in th.abort_tasks {
                    h.abort();
                }
            }
            #[cfg(not(test))]
            for (_, h) in self.thread_lists.write().drain() {
                h.abort.abort();
            }
            #[cfg(not(test))]
            for (_, h) in self.knock_requests.write().drain() {
                h.abort.abort();
                h.clear_seen_ids_abort.abort();
            }
            // Explicit take: matrix_sdk::Client drops here (runtime in TLS)
            // rather than in the implicit field-drop pass after this fn returns.
            if let Some(client) = self.client.take() {
                // client.pause() — a stock matrix-sdk 0.18.0 API meant for
                // iOS background suspension — disables the send queue and
                // then closes all four SQLite-backed stores (state,
                // event-cache, media, AND crypto) via
                // BaseClient::close_stores(), the same awaited, deterministic
                // connection::close_connections path for each. Without this,
                // the -wal/-shm file handles stay open for the life of the
                // process even after every AccountSession reference (and
                // this Client) is gone — confirmed via Resource Monitor
                // showing open handles on a logged-out account's store files
                // that a plain drop never released. Bounded here as a
                // backstop, same reasoning as logout()'s call to it: each
                // individual close() is already bounded inside
                // matrix-sdk-sqlite, so a stuck store shouldn't stall this
                // whole Drop (and thus `rt`'s teardown) for long.
                self.rt.block_on(async {
                    match tokio::time::timeout(std::time::Duration::from_secs(15), client.pause())
                        .await
                    {
                        Ok(Err(e)) => tracing::warn!("closing stores: {e}"),
                        Err(_) => tracing::warn!("closing stores: timed out"),
                        Ok(Ok(())) => {}
                    }
                    drop(client);
                });
            }
            // Explicit take, same reasoning as self.client above: a login
            // cancelled before oauth_await_slice's browser wait ever
            // finishes leaves self.client None but self.oauth_flow holding
            // the half-built Client(s) (PendingFlowState::client /
            // PendingFlow::finished) — those drop here (runtime in TLS)
            // rather than in the implicit field-drop pass after this fn
            // returns, which crashed with a Handle::current() panic-during-
            // drop abort when cancelling a fresh login before the browser
            // ever opened.
            if let Some(flow) = self.oauth_flow.take() {
                oauth::cancel(&flow);
                drop(flow);
            }
        }
        // Remaining fields are all None/empty; rt drops last (declared last).
    }
}

/// Lock a `Mutex` without ever panicking. `parking_lot` mutexes do not poison,
/// so `.lock()` returns the guard directly even if a prior holder panicked.
/// This matters on synchronous FFI entry points, where a panic unwinding across
/// the C++ boundary is undefined behavior.
#[cfg(not(test))]
pub(super) fn lock_or_recover<T>(m: &Mutex<T>) -> parking_lot::MutexGuard<'_, T> {
    m.lock()
}

/// Send public (`m.read`) and private (`m.read.private`) receipts for
/// `event_id` in a single request, plus the fully-read (`m.fully_read`)
/// marker when `include_fully_read` is set.
///
/// `m.read.private` advances the user's own read position across devices
/// without broadcasting it to other room members (MSC2285). `m.fully_read`
/// sets the account-data marker that matrix-sdk-ui uses to position the
/// `VirtualTimelineItem::ReadMarker` ("New messages" divider) in the timeline.
/// For an open room the shell defers `m.fully_read` (see `send_fully_read`)
/// so the divider lingers a few seconds after the user has read past it.
#[cfg(not(test))]
async fn send_both_receipts(
    room: &matrix_sdk::Room,
    event_id: matrix_sdk::ruma::OwnedEventId,
    include_fully_read: bool,
) -> matrix_sdk::Result<()> {
    use matrix_sdk::room::Receipts;
    let mut receipts = Receipts::new()
        .public_read_receipt(event_id.clone())
        .private_read_receipt(event_id.clone());
    if include_fully_read {
        receipts = receipts.fully_read_marker(event_id);
    }
    room.send_multiple_receipts(receipts).await
}

/// Move only the `m.fully_read` marker to `event_id`.
#[cfg(not(test))]
async fn send_fully_read(
    room: &matrix_sdk::Room,
    event_id: matrix_sdk::ruma::OwnedEventId,
) -> matrix_sdk::Result<()> {
    use matrix_sdk::room::Receipts;
    room.send_multiple_receipts(Receipts::new().fully_read_marker(event_id))
        .await
}

/// Encode raw 16-bit mono PCM samples (48 kHz) into an Ogg/Opus byte stream.
/// `_waveform` and `_duration_ms` are stored by the caller for the MSC1767
/// waveform content but are not embedded into the Opus stream itself (Opus
/// has no waveform sidecar; the data goes into the Matrix event content).
///
/// Returns `Err` when `samples` is empty or the Opus encoder fails.
pub(crate) fn encode_voice_ogg(
    samples: &[i16],
    _waveform: &[u16],
    _duration_ms: u64,
) -> Result<Vec<u8>, String> {
    use audiopus::coder::Encoder;
    use audiopus::{Application, Channels, SampleRate};
    use ogg::PacketWriter;

    if samples.is_empty() {
        return Err("empty PCM".to_owned());
    }

    let enc = Encoder::new(SampleRate::Hz48000, Channels::Mono, Application::Voip)
        .map_err(|e| e.to_string())?;

    const FRAME: usize = 960;
    let mut opus_packets: Vec<Vec<u8>> = Vec::new();
    let mut out_buf = vec![0u8; 4000];

    let mut pos = 0usize;
    while pos + FRAME <= samples.len() {
        let n = enc
            .encode(&samples[pos..pos + FRAME], &mut out_buf)
            .map_err(|e| e.to_string())?;
        opus_packets.push(out_buf[..n].to_vec());
        pos += FRAME;
    }

    let mut ogg_bytes: Vec<u8> = Vec::new();
    let mut pw = PacketWriter::new(&mut ogg_bytes);

    // OpusHead identification header.
    let mut opus_head = Vec::with_capacity(19);
    opus_head.extend_from_slice(b"OpusHead");
    opus_head.push(1); // version
    opus_head.push(1); // channel count (mono)
    opus_head.extend_from_slice(&312u16.to_le_bytes()); // pre-skip
    opus_head.extend_from_slice(&48000u32.to_le_bytes()); // input sample rate
    opus_head.extend_from_slice(&0i16.to_le_bytes()); // output gain
    opus_head.push(0); // channel mapping family
                       // RFC 7845 §3: each header MUST begin on its own page.
    pw.write_packet(opus_head, 0x1234_5678, ogg::PacketWriteEndInfo::EndPage, 0)
        .map_err(|e| e.to_string())?;

    // OpusTags comment header.
    let vendor = b"tesseract";
    let mut tags = Vec::new();
    tags.extend_from_slice(b"OpusTags");
    tags.extend_from_slice(&(vendor.len() as u32).to_le_bytes());
    tags.extend_from_slice(vendor);
    tags.extend_from_slice(&0u32.to_le_bytes()); // zero user comments
    pw.write_packet(tags, 0x1234_5678, ogg::PacketWriteEndInfo::EndPage, 0)
        .map_err(|e| e.to_string())?;

    // Audio pages.
    let mut granule: u64 = 0;
    let total = opus_packets.len();
    for (i, pkt) in opus_packets.into_iter().enumerate() {
        granule += FRAME as u64;
        let end_info = if i + 1 == total {
            ogg::PacketWriteEndInfo::EndStream
        } else {
            ogg::PacketWriteEndInfo::NormalPacket
        };
        pw.write_packet(pkt, 0x1234_5678, end_info, granule)
            .map_err(|e| e.to_string())?;
    }

    Ok(ogg_bytes)
}

impl ClientFfi {
    #[cfg(not(test))]
    pub fn new(log_level: &str, filter_override: &str) -> Self {
        // Precedence: a command-line override (`--log-level` / `--verbose`)
        // first, then RUST_LOG (used verbatim so it fully overrides the
        // programmatic defaults), then the caller-supplied persisted level
        // for matrix_sdk (defaulting to "warn"). A bare level is applied to
        // matrix_sdk the same way the persisted setting is; anything else is
        // taken as a full EnvFilter directive string.
        const LEVELS: [&str; 5] = ["error", "warn", "info", "debug", "trace"];
        let level_filter = |level: &str| format!("matrix_sdk={level},matrix_sdk::http_client=off");
        let level = if LEVELS.contains(&log_level) {
            log_level
        } else {
            "warn"
        };
        let filter_str = if LEVELS.contains(&filter_override) {
            level_filter(filter_override)
        } else if !filter_override.is_empty() {
            filter_override.to_owned()
        } else {
            std::env::var("RUST_LOG").unwrap_or_else(|_| level_filter(level))
        };
        #[cfg(feature = "request_log")]
        {
            use tracing_subscriber::filter::{LevelFilter, Targets};
            use tracing_subscriber::prelude::*;
            // The matrix-sdk request spans are switched off for the text log
            // (`matrix_sdk::http_client=off`) but still feed the request
            // timing log, which has its own filter and is only installed
            // when TESSERACT_REQUEST_LOG is set.
            let log_dir = default_data_dir()
                .parent()
                .map(std::path::Path::to_path_buf)
                .unwrap_or_else(default_data_dir);
            let request_layer = crate::request_log::init(&log_dir).map(|l| {
                l.with_filter(
                    Targets::new().with_target(crate::request_log::SPAN_TARGET, LevelFilter::INFO),
                )
            });
            let _ = tracing_subscriber::registry()
                .with(
                    tracing_subscriber::fmt::layer().with_filter(crate::log_rate_limit::limited(
                        tracing_subscriber::EnvFilter::new(filter_str),
                    )),
                )
                .with(request_layer)
                .try_init();
        }
        #[cfg(not(feature = "request_log"))]
        {
            use tracing_subscriber::prelude::*;
            let _ = tracing_subscriber::registry()
                .with(
                    tracing_subscriber::fmt::layer().with_filter(crate::log_rate_limit::limited(
                        tracing_subscriber::EnvFilter::new(filter_str),
                    )),
                )
                .try_init();
        }

        Self {
            client: None,
            stop_tx: None,
            stop_rx: None,
            stop_requested: std::sync::atomic::AtomicBool::new(false),
            teardown: watch::Sender::new(false),
            oauth_flow: None,
            login_abort: watch::Sender::new(false),
            qr_grant: None,
            #[cfg(not(test))]
            handler: None,
            #[cfg(not(test))]
            sync_service: None,
            #[cfg(not(test))]
            timelines: parking_lot::RwLock::new(HashMap::new()),
            #[cfg(not(test))]
            thread_timelines: parking_lot::RwLock::new(HashMap::new()),
            #[cfg(not(test))]
            thread_lists: parking_lot::RwLock::new(HashMap::new()),
            #[cfg(not(test))]
            thread_read_markers: parking_lot::RwLock::new(HashMap::new()),
            #[cfg(not(test))]
            thread_receipt_cache: parking_lot::RwLock::new(HashMap::new()),
            #[cfg(not(test))]
            thread_chip_overrides: Default::default(),
            #[cfg(not(test))]
            knock_requests: parking_lot::RwLock::new(HashMap::new()),
            #[cfg(not(test))]
            backfill_task: parking_lot::Mutex::new(None),
            presence_now_task: parking_lot::Mutex::new(None),
            #[cfg(not(test))]
            bridge_check: Default::default(),
            #[cfg(not(test))]
            uncached_backfill_task: parking_lot::Mutex::new(None),
            #[cfg(not(test))]
            #[cfg(not(test))]
            prefetch: Default::default(),
            #[cfg(not(test))]
            #[cfg(not(test))]
            warm_semaphore: Arc::new(tokio::sync::Semaphore::new(WARM_CONCURRENCY)),
            #[cfg(not(test))]
            crypto_reset_handle: None,
            #[cfg(not(test))]
            in_flight: Arc::new(std::sync::atomic::AtomicU32::new(0)),
            #[cfg(not(test))]
            #[cfg(debug_assertions)]
            in_flight_urls: Arc::new(Mutex::new(Vec::new())),
            #[cfg(not(test))]
            backfill_previews: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            backfill_retry: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            backfill_previewed: Arc::new(Mutex::new(std::collections::HashSet::new())),
            #[cfg(not(test))]
            app_cache_db: Arc::new(Mutex::new(None)),
            #[cfg(not(test))]
            search_db: Arc::new(Mutex::new(None)),
            #[cfg(not(test))]
            thread_read_db: Arc::new(Mutex::new(None)),
            #[cfg(not(test))]
            search_indexing_enabled: Arc::new(std::sync::atomic::AtomicBool::new(false)),
            #[cfg(not(test))]
            search_generation: Default::default(),
            #[cfg(not(test))]
            search_clear_task: Default::default(),
            rtc_sink_registered: std::sync::atomic::AtomicBool::new(false),
            #[cfg(not(test))]
            sync_tasks: Vec::new(),
            #[cfg(not(test))]
            event_handler_handles: Vec::new(),
            #[cfg(not(test))]
            notification_tasks: Default::default(),
            #[cfg(not(test))]
            verification_request_handler_registered: false,
            #[cfg(not(test))]
            encryption_presync: None,
            #[cfg(not(test))]
            backup_state_code: Arc::new(std::sync::atomic::AtomicU8::new(BACKUP_STATE_UNKNOWN)),
            #[cfg(not(test))]
            imported_keys: Arc::new(AtomicU64::new(0)),
            media_upload_limit: Default::default(),
            #[cfg(not(test))]
            room_keys_fetched: Default::default(),
            #[cfg(not(test))]
            image_packs: Arc::new(Mutex::new(Vec::new())),
            #[cfg(not(test))]
            user_pack_write_pending: Arc::new(std::sync::atomic::AtomicBool::new(false)),
            #[cfg(not(test))]
            packs_dirty: Arc::new(std::sync::atomic::AtomicBool::new(true)),
            #[cfg(not(test))]
            active_rooms: Arc::new(Mutex::new(Vec::new())),
            #[cfg(not(test))]
            room_state_cache: Arc::new(Mutex::new(std::collections::HashMap::new())),
            #[cfg(not(test))]
            bot_commands: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            account_data_lock: Arc::new(tokio::sync::Mutex::new(())),
            prefs_saves: Arc::new(PrefsSaveOrder::default()),
            data_dir: default_data_dir(),
            store_key: None,
            http_client: crate::net_proxy::apply(reqwest::Client::builder())
                .user_agent(oauth::build_user_agent())
                .connect_timeout(std::time::Duration::from_secs(10))
                .timeout(std::time::Duration::from_secs(60))
                .http2_adaptive_window(true)
                .http2_initial_stream_window_size(4 * 1024 * 1024)
                .http2_initial_connection_window_size(16 * 1024 * 1024)
                .build()
                .unwrap_or_else(|_| reqwest::Client::new()),
            presence_polling_enabled: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true)),
            show_membership_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            show_unhandled_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            show_state_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            unhandled_generation: std::sync::atomic::AtomicU64::new(0),
            show_redacted_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true)),
            bundled_url_previews: std::sync::atomic::AtomicBool::new(false),
            bundled_url_previews_direct: std::sync::atomic::AtomicBool::new(false),
            homeserver_preview_url_enabled: std::sync::Arc::new(
                std::sync::atomic::AtomicBool::new(true),
            ),
            low_power_mode: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            msc2545_legacy_compat: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true)),
            #[cfg(not(test))]
            last_sync_room_subscriptions: Arc::new(parking_lot::Mutex::new(
                std::collections::HashSet::new(),
            )),
            #[cfg(not(test))]
            dm_counterparts: Arc::new(parking_lot::RwLock::new(std::collections::HashSet::new())),
            presence_last_poll: Arc::new(parking_lot::Mutex::new(None)),
            #[cfg(not(test))]
            forbidden_presence: Arc::new(Mutex::new(std::collections::HashSet::new())),
            #[cfg(not(test))]
            verification_flow_users: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            sas_cache: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            verification_tasks: Arc::new(Mutex::new(Vec::new())),
            // Per-origin ceiling = 2× per-origin base: lets one origin's queue
            // keep flowing past a few of its own stuck downloads (which stop
            // counting after the stall deadline) while bounding how many hung
            // connections a mass stall on that origin can accumulate. The
            // global permit count is the separate aggregate cap across all
            // origins in the lane.
            #[cfg(not(test))]
            media_gate_fg: media_gate_registry::GateRegistry::new(
                MEDIA_FG_PERMITS,
                MEDIA_FG_PERMITS * 2,
                MEDIA_GLOBAL_FG_PERMITS,
            ),
            #[cfg(not(test))]
            media_gate_bulk: media_gate_registry::GateRegistry::new(
                MEDIA_BULK_PERMITS,
                MEDIA_BULK_PERMITS * 2,
                MEDIA_GLOBAL_BULK_PERMITS,
            ),
            #[cfg(not(test))]
            media_tasks: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            space_summary_tasks: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            paginate_tasks: Arc::new(Mutex::new(HashMap::new())),
            guarded_clients: Default::default(),
            #[cfg(not(test))]
            room_pack_tasks: Default::default(),
            #[cfg(not(test))]
            export_tasks: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            room_directory_searches: Arc::new(Mutex::new(HashMap::new())),
            #[cfg(not(test))]
            room_directory_cancelled: Arc::new(Mutex::new(std::collections::HashSet::new())),
            #[cfg(not(test))]
            sdk_media_fetched: Arc::new(Mutex::new(media::MediaFetchedCache::new(
                media::MEDIA_FETCHED_CAP,
            ))),
            profile_fields_prefix: std::sync::Arc::new(std::sync::RwLock::new(None)),
            supports_invite_reason: std::sync::Arc::new(std::sync::RwLock::new(false)),
            mutual_rooms_mode: std::sync::Arc::new(std::sync::atomic::AtomicU8::new(0)),
            rtc_call: Default::default(),
            rtc_teardown: Default::default(),
            rt: tokio::runtime::Builder::new_multi_thread()
                .enable_all()
                // Timeline construction collects cached events into an
                // `imbl::Vector`; chunk promotion for large `TimelineEvent`s
                // recurses deeply.  The 2 MB tokio default is tight.
                .thread_stack_size(8 * 1024 * 1024)
                // Every account gets its own runtime (see the `rt` field
                // doc), so the default worker_threads == num_cpus (32 on a
                // 32-core box) means opening even one account eagerly spawns
                // 32 OS threads the instant this Builder::build() runs —
                // measured to freeze the UI thread's Qt/Wayland event
                // processing for multiple seconds while the kernel schedules
                // that burst of new threads. This client's workload is
                // I/O-bound (network, SQLite, crypto), not CPU-parallel, so
                // a small fixed pool is plenty; multiple concurrent accounts
                // each get their own small pool instead of multiplying a
                // huge one.
                .worker_threads(2)
                .build()
                .expect("tokio runtime"),
        }
    }

    /// Runs `fut` on the client runtime, racing it against the shutdown
    /// signal so a Ctrl+C/quit that lands mid-send returns immediately
    /// instead of riding out the full network timeout. Returns `None` if
    /// shutdown won the race (either already requested, or requested while
    /// `fut` was still in flight); callers should treat that as a cancelled
    /// operation, not a network error.
    pub(super) fn block_on_cancellable<F: std::future::Future>(&self, fut: F) -> Option<F::Output> {
        let stop_rx = self.stop_rx.clone();
        self.rt.block_on(async move {
            match stop_rx {
                Some(rx) if *rx.borrow() => None,
                Some(mut rx) => tokio::select! {
                    _ = rx.changed() => None,
                    v = fut => Some(v),
                },
                None => Some(fut.await),
            }
        })
    }

    /// `block_on` for something the user asked to send: cancelled only by
    /// teardown, because the composer is already cleared and nothing would
    /// report or restore a message dropped for any other reason.
    pub(super) fn block_on_send<F: std::future::Future>(&self, fut: F) -> Option<F::Output> {
        let mut teardown = self.teardown.subscribe();
        self.rt.block_on(async move {
            if *teardown.borrow() {
                return None;
            }
            tokio::select! {
                _ = teardown.changed() => None,
                v = fut => Some(v),
            }
        })
    }

    pub(super) fn cancel_sends(&self) {
        self.teardown.send_replace(true);
    }

    pub(super) fn resume_sends(&self) {
        self.teardown.send_replace(false);
    }

    #[cfg(test)]
    pub fn new() -> Self {
        Self {
            guarded_clients: Default::default(),
            prefs_saves: std::sync::Arc::new(PrefsSaveOrder::default()),
            rtc_sink_registered: std::sync::atomic::AtomicBool::new(false),
            client: None,
            stop_tx: None,
            stop_rx: None,
            stop_requested: std::sync::atomic::AtomicBool::new(false),
            teardown: watch::Sender::new(false),
            oauth_flow: None,
            login_abort: watch::Sender::new(false),
            qr_grant: None,
            media_upload_limit: Default::default(),
            #[cfg(not(test))]
            room_keys_fetched: Default::default(),
            data_dir: default_data_dir(),
            store_key: None,
            http_client: reqwest::Client::new(),
            presence_polling_enabled: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true)),
            show_membership_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            show_unhandled_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            show_state_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            unhandled_generation: std::sync::atomic::AtomicU64::new(0),
            show_redacted_events: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true)),
            bundled_url_previews: std::sync::atomic::AtomicBool::new(false),
            bundled_url_previews_direct: std::sync::atomic::AtomicBool::new(false),
            homeserver_preview_url_enabled: std::sync::Arc::new(
                std::sync::atomic::AtomicBool::new(true),
            ),
            low_power_mode: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)),
            msc2545_legacy_compat: std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true)),
            profile_fields_prefix: std::sync::Arc::new(std::sync::RwLock::new(None)),
            supports_invite_reason: std::sync::Arc::new(std::sync::RwLock::new(false)),
            mutual_rooms_mode: std::sync::Arc::new(std::sync::atomic::AtomicU8::new(0)),
            rtc_call: Default::default(),
            rtc_teardown: Default::default(),
            rt: tokio::runtime::Builder::new_multi_thread()
                .enable_all()
                .build()
                .expect("tokio runtime"),
        }
    }

    /// Override the per-instance data directory. Callers should invoke this
    /// immediately after `new()` and before `oauth_begin` / `restore_session`
    /// so the matrix-sdk SQLite store is opened at the right path. Creates
    /// the directory if it does not exist; silently ignores empty input so
    /// FFI callers that pass through an empty string keep the default.
    pub fn set_data_dir(&mut self, path: &str) {
        if path.is_empty() {
            return;
        }
        let p = PathBuf::from(path);
        let _ = std::fs::create_dir_all(&p);
        self.data_dir = p;
    }

    /// Set the key that encrypts the matrix-sdk SQLite store for a restored
    /// session. Callers should invoke this (when the C++ secret store has a
    /// key on file for the account) before `restore_session`. An empty slice
    /// or any length other than 32 bytes is ignored — the store then opens
    /// unencrypted, same as if this were never called.
    pub fn set_store_key(&mut self, key: &[u8]) {
        let Ok(key): Result<[u8; 32], _> = key.try_into() else {
            return;
        };
        self.store_key = Some(key);
    }

    /// Retrieve the store-encryption key, if one is set — either passed in
    /// via `set_store_key`, or freshly generated by `oauth_begin` /
    /// `login_password` for a brand-new login. Callers persist this
    /// alongside the session immediately after a successful new login.
    /// Returns an empty `Vec` when no key is set.
    pub fn store_key(&self) -> Vec<u8> {
        self.store_key.map(|k| k.to_vec()).unwrap_or_default()
    }

    // -----------------------------------------------------------------------
    // Sync loop (Step 2: SyncService + RoomListService)
    //
    // The production impls of `start_sync` and `stop_sync` live in
    // `client::sync`. The test-only stubs below let unit tests instantiate a
    // `ClientFfi` and exercise the trivial no-op paths without dragging in
    // the SyncService / EventHandlerBridge machinery.
    // -----------------------------------------------------------------------

    #[cfg(test)]
    pub fn stop_sync(&mut self) {
        if let Some(tx) = self.stop_tx.take() {
            let _ = tx.send(true);
        }
        // Cancel any in-flight unread prefetch — it's a pure UX warm-up with no
        // persistence obligation, so logout/account-teardown should stop it
        // rather than waste bandwidth fetching into a cache we're discarding.
        #[cfg(not(test))]
        if let Some(h) = self.prefetch_task.lock().take() {
            h.abort();
        }
    }

    // Sync the full set of currently open rooms to the server's sliding-sync
    // subscription. Must be called after every subscribe_room/unsubscribe_room
    // so the server always sees the union of all open timeline rooms.
    // RoomListService::set_room_subscriptions makes the subscriptions exactly
    // the given rooms (anything else is forgotten), so we always pass the
    // complete set — never just the delta. Unlike `reset_and_add_room_
    // subscriptions` it does not mark members as missing, so re-subscribing an
    // already-subscribed room does not refetch its members.
    //
    // Diff-aware: skips the re-push when the set is identical to the last one
    // pushed. matrix-sdk's `set_room_subscriptions` walks the state store for
    // every subscribed room, which triggers `chunk_large_query_over` calls;
    // re-pushing an unchanged set during routine UI churn (selecting the
    // already-active room, opening a thread in an already-subscribed room)
    // burned CPU on low-power machines for no observable benefit.
    #[cfg(not(test))]
    pub(super) fn sync_room_subscriptions(&self) {
        self.push_room_subscriptions(None);
    }

    /// Subscribes to every room with an open timeline or thread, plus `extra`.
    #[cfg(not(test))]
    pub(super) fn push_room_subscriptions(&self, extra: Option<OwnedRoomId>) {
        let Some(svc) = self.sync_service.clone() else {
            return;
        };
        let mut new_set: std::collections::HashSet<OwnedRoomId> =
            self.timelines.read().keys().cloned().collect();
        for (rid, _root) in self.thread_timelines.read().keys() {
            new_set.insert(rid.clone());
        }
        new_set.extend(extra);
        // Compare-and-swap against the last-pushed set. If identical, skip
        // the spawn entirely. The lock window is short (set comparison +
        // assignment) and only contended by sync_room_subscriptions itself.
        {
            let mut guard = self.last_sync_room_subscriptions.lock();
            if *guard == new_set {
                return;
            }
            *guard = new_set.clone();
        }
        let ids: Vec<OwnedRoomId> = new_set.into_iter().collect();
        self.rt.spawn(async move {
            let refs: Vec<&matrix_sdk::ruma::RoomId> =
                ids.iter().map(OwnedRoomId::as_ref).collect();
            svc.room_list_service().set_room_subscriptions(&refs).await;
        });
    }

    // -----------------------------------------------------------------------
    // Presence polling toggle
    // -----------------------------------------------------------------------

    /// Enable or disable background presence polling. Thread-safe — may be
    /// called from the UI thread while the polling task runs on a worker.
    /// (Production impl lives alongside `start_sync` in `client::sync`; this
    /// test stub mirrors that behaviour without pulling in the watcher task.)
    #[cfg(test)]
    pub fn set_presence_polling_enabled(&self, enabled: bool) {
        self.presence_polling_enabled
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    /// Test-only no-op stub mirroring the production `poll_presence_now`
    /// (which lives in `client::sync` and needs the watcher task to exist).
    #[cfg(test)]
    pub fn poll_presence_now(&self) {}

    /// Enable or disable membership-change timeline rows. Thread-safe.
    /// (Production impl lives alongside `set_presence_polling_enabled` in
    /// `client::sync`; this test stub mirrors that behaviour.)
    #[cfg(test)]
    pub fn set_show_membership_events(&self, enabled: bool) {
        self.show_membership_events
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    /// Test stub mirroring the production `set_show_unhandled_events`.
    #[cfg(test)]
    pub fn set_show_unhandled_events(&self, enabled: bool) {
        if self
            .show_unhandled_events
            .swap(enabled, std::sync::atomic::Ordering::Relaxed)
            != enabled
        {
            self.unhandled_generation
                .fetch_add(1, std::sync::atomic::Ordering::AcqRel);
        }
    }

    /// Enable or disable redacted (deleted) event rows. Thread-safe.
    /// (Production impl lives in `client::sync`; this test stub mirrors it.)
    #[cfg(test)]
    pub fn set_show_redacted_events(&self, enabled: bool) {
        self.show_redacted_events
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    /// Handles to the live row-visibility settings, for timeline tasks.
    pub(super) fn visibility_flags(&self) -> timeline_convert::VisibilityFlags {
        timeline_convert::VisibilityFlags {
            membership: std::sync::Arc::clone(&self.show_membership_events),
            redacted: std::sync::Arc::clone(&self.show_redacted_events),
            unhandled: std::sync::Arc::clone(&self.show_unhandled_events),
            state_events: std::sync::Arc::clone(&self.show_state_events),
        }
    }

    /// Enter or leave low power mode. Thread-safe. (Production impl lives
    /// alongside `set_presence_polling_enabled` in `client::sync`; this test
    /// stub mirrors that behaviour.)
    #[cfg(test)]
    pub fn set_low_power_mode(&self, active: bool) {
        self.low_power_mode
            .store(active, std::sync::atomic::Ordering::Relaxed);
    }

    /// Test-only no-op stub — the production impl lives in `client::sync`
    /// and needs `active_rooms`/`packs_dirty`, which don't exist on the
    /// test build's `ClientFfi` (there is no pack-rebuild machinery to
    /// notify in test mode).
    #[cfg(test)]
    pub fn set_active_room(&self, _room_id: &str) {}
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

/// Resolves once the stop watch channel fires `true` or the sender is dropped.
/// When `stop_rx` is `None` (sync not yet started) the future never resolves,
/// so `tokio::select!` callers will just wait for the other branch.
pub(super) async fn stop_fut(stop_rx: Option<watch::Receiver<bool>>) {
    let Some(mut rx) = stop_rx else {
        std::future::pending::<()>().await;
        return;
    };
    loop {
        match rx.changed().await {
            Ok(()) => {
                if *rx.borrow() {
                    return;
                }
            }
            Err(_) => return,
        }
    }
}

/// Rooms whose full state `fetch_room_state_cached` keeps at once.
#[cfg(not(test))]
const ROOM_STATE_CACHE_ROOMS: usize = 8;

/// Per-room cache of the full `GET /rooms/{roomId}/state` response, shared
/// by every consumer that needs to filter a room's live state for some
/// event type — see `fetch_room_state_cached`.
#[cfg(not(test))]
pub(super) type RoomStateCache = Arc<
    Mutex<
        std::collections::HashMap<
            OwnedRoomId,
            Arc<Vec<matrix_sdk::ruma::serde::Raw<matrix_sdk::ruma::events::AnyStateEvent>>>,
        >,
    >,
>;

/// One full `GET /rooms/{roomId}/state` per room, shared by every consumer
/// that needs to filter a room's live state for some event type (MSC2545
/// image-pack discovery, `fetch_room_security_state_async`'s security
/// fields, …) instead of each issuing its own request. Cached until
/// `invalidate_room_state_cache` clears the entry — callers must keep this
/// scoped to a small set of rooms (active/subscribed/currently-open), never
/// a joined-rooms sweep.
#[cfg(not(test))]
///
/// Returns `None` when the request fails. A failure is never cached: an empty
/// list would read as "the room has no state" and drive writes. Callers that
/// only display state use the empty default; callers that choose a key to
/// write must stop instead.
async fn fetch_room_state_cached(
    client: &Client,
    cache: &RoomStateCache,
    room_id: &OwnedRoomId,
) -> Option<Arc<Vec<matrix_sdk::ruma::serde::Raw<matrix_sdk::ruma::events::AnyStateEvent>>>> {
    if let Some(existing) = cache.lock().get(room_id) {
        return Some(Arc::clone(existing));
    }
    // An invalidation while the request is out makes its answer stale: it goes to this caller
    // only, never into the cache.
    let epoch = state_epoch::current(room_id.as_str());
    use matrix_sdk::ruma::api::client::state::get_state_events::v3 as state_api;
    let room_state = match client.send(state_api::Request::new(room_id.clone())).await {
        Ok(r) => Arc::new(r.room_state),
        Err(e) => {
            tracing::warn!("fetch room state for {room_id} failed (not cached): {e}");
            return None;
        }
    };
    {
        let mut cache = cache.lock();
        if !state_epoch::still_current(room_id.as_str(), epoch) {
            return Some(room_state);
        }
        // Whole-room state is megabytes for a big room: keep only a few.
        if cache.len() >= ROOM_STATE_CACHE_ROOMS {
            if let Some(evict) = cache.keys().find(|k| *k != room_id).cloned() {
                cache.remove(&evict);
            }
        }
        cache.insert(room_id.clone(), Arc::clone(&room_state));
    }
    Some(room_state)
}

/// Drop a room's cached full state so the next `fetch_room_state_cached`
/// call re-fetches. Called by `Client::set_active_room` whenever a room
/// genuinely becomes newly active, so revisiting a room picks up
/// server-side changes.
#[cfg(not(test))]
pub(super) fn invalidate_room_state_cache(cache: &RoomStateCache, room_id: &OwnedRoomId) {
    state_epoch::bump(room_id.as_str());
    cache.lock().remove(room_id);
}

/// Discover every MSC2545 pack a room defines, across *all* state_keys —
/// not just a single already-known one. MSC2545 does not require the empty
/// state key; rooms with multiple named packs use distinct non-empty ones.
/// There is no per-type "list all state keys" endpoint, so this filters the
/// shared full-state cache client-side, combining stable/unstable dupes per
/// key via the existing `merge_pack_contents`. Returns raw merged content
/// (not parsed `ImagePack`s) — callers parse.
#[cfg(not(test))]
async fn fetch_all_room_pack_contents(
    client: &Client,
    cache: &RoomStateCache,
    room_id: &OwnedRoomId,
    legacy_compat: bool,
) -> Option<Vec<(String, serde_json::Value, u8)>> {
    let state = fetch_room_state_cached(client, cache, room_id).await?;

    // state_key -> (merged content, SRC_* bits of the types that fed it)
    let mut by_state_key: std::collections::BTreeMap<String, (serde_json::Value, u8)> =
        std::collections::BTreeMap::new();
    for raw in state.iter() {
        let Ok(Some(ty)) = raw.get_field::<String>("type") else {
            continue;
        };
        if !crate::image_packs::room_pack_types(legacy_compat).contains(&ty.as_str()) {
            continue;
        }
        let Ok(Some(state_key)) = raw.get_field::<String>("state_key") else {
            continue;
        };
        let Ok(Some(content)) = raw.get_field::<serde_json::Value>("content") else {
            continue;
        };
        let (prev, prev_bits) = match by_state_key.remove(&state_key) {
            Some((v, b)) => (Some(v), b),
            None => (None, 0),
        };
        let merged = crate::image_packs::merge_pack_contents(prev, Some(content));
        if let Some(m) = merged {
            let bits = prev_bits | crate::image_packs::room_pack_type_bits(&ty);
            by_state_key.insert(state_key, (m, bits));
        }
    }
    Some(
        by_state_key
            .into_iter()
            .map(|(k, (v, b))| (k, v, b))
            .collect(),
    )
}

/// Discover every MSC4391 `m.bot.command_description` state event in a room
/// (across both the stable and unstable event types), from senders currently
/// joined to the room. Reuses `fetch_room_state_cached` for the same reason
/// `fetch_all_room_pack_contents` does: custom state event types are not
/// included in sliding sync's `required_state`, so the local SSS store
/// cannot be relied on to have them — the room's full state must be fetched
/// via `GET /rooms/{id}/state` instead. Returns merged (stable-preferred on
/// a `(command, sender)` collision) and joined-sender-filtered descriptions,
/// ready to cache and hand to C++ via `list_room_bot_commands`.
#[cfg(not(test))]
pub(super) async fn fetch_room_bot_commands(
    client: &Client,
    cache: &RoomStateCache,
    room_id: &OwnedRoomId,
    room_id_str: &str,
) -> Vec<crate::bot_commands::CommandDescription> {
    let Some(state) = fetch_room_state_cached(client, cache, room_id).await else {
        return Vec::new();
    };

    let mut stable = Vec::new();
    let mut unstable = Vec::new();
    for raw in state.iter() {
        let Ok(Some(ty)) = raw.get_field::<String>("type") else {
            continue;
        };
        if !crate::bot_commands::COMMAND_DESCRIPTION_TYPES.contains(&ty.as_str()) {
            continue;
        }
        let is_stable = ty == crate::bot_commands::TYPE_COMMAND_DESCRIPTION_STABLE;
        let Ok(Some(sender)) = raw.get_field::<String>("sender") else {
            continue;
        };
        let Ok(Some(state_key)) = raw.get_field::<String>("state_key") else {
            continue;
        };
        let Ok(Some(content)) = raw.get_field::<serde_json::Value>("content") else {
            continue;
        };
        let Some(desc) = crate::bot_commands::parse_command_description(
            &sender,
            &state_key,
            room_id_str,
            &content,
        ) else {
            continue;
        };
        if is_stable {
            stable.push(desc);
        } else {
            unstable.push(desc);
        }
    }
    let merged = crate::bot_commands::merge_command_descriptions(stable, unstable);

    let joined_display_names: std::collections::HashMap<String, String> =
        match client.get_room(room_id) {
            Some(room) => room
                .members(matrix_sdk::RoomMemberships::JOIN)
                .await
                .map(|members| {
                    members
                        .into_iter()
                        .map(|m| {
                            let name = m
                                .display_name()
                                .map(crate::text_utils::strip_bidi_overrides)
                                .unwrap_or_else(|| m.user_id().to_string());
                            (m.user_id().to_string(), name)
                        })
                        .collect()
                })
                .unwrap_or_default(),
            None => std::collections::HashMap::new(),
        };
    crate::bot_commands::filter_joined_senders(merged, &joined_display_names)
}

/// Every state_key currently in use by any of `ROOM_PACK_TYPES` in this
/// room — used by `save_room_pack` to pick a collision-free key for a
/// brand-new pack.
#[cfg(not(test))]
pub(super) async fn room_pack_state_keys(
    client: &Client,
    cache: &RoomStateCache,
    room_id: &OwnedRoomId,
    legacy_compat: bool,
) -> Option<std::collections::BTreeSet<String>> {
    fetch_all_room_pack_contents(client, cache, room_id, legacy_compat)
        .await
        .map(|pairs| {
            pairs
                .into_iter()
                .map(|(state_key, _, _)| state_key)
                .collect()
        })
}

/// Which of `ROOM_PACK_TYPES` currently have content for `state_key` in
/// this room's cached full state — used by `save_room_pack`/
/// `remove_room_pack` to write back to exactly the type(s) an existing
/// pack already uses, never introducing a duplicate copy under a type the
/// room didn't already have.
#[cfg(not(test))]
pub(super) async fn room_pack_event_types_for_key(
    client: &Client,
    cache: &RoomStateCache,
    room_id: &OwnedRoomId,
    state_key: &str,
    legacy_compat: bool,
) -> Option<Vec<&'static str>> {
    let state = fetch_room_state_cached(client, cache, room_id).await?;
    let mut types = Vec::new();
    for &ev_type_str in crate::image_packs::room_pack_types(legacy_compat) {
        let has_content = state.iter().any(|raw| {
            raw.get_field::<String>("type").ok().flatten().as_deref() == Some(ev_type_str)
                && raw
                    .get_field::<String>("state_key")
                    .ok()
                    .flatten()
                    .as_deref()
                    == Some(state_key)
        });
        if has_content {
            types.push(ev_type_str);
        }
    }
    Some(types)
}

/// Discover and parse every pack a room defines (see
/// `fetch_all_room_pack_contents`), applying the same display-name
/// fallback and `is_subscribed` computation `fetch_room_pack` uses for a
/// single known key. Used by both the switch-triggered `refresh_room_packs`
/// and `rebuild_image_packs`'s active-room handling.
#[cfg(not(test))]
async fn discover_and_parse_room_packs(
    client: &Client,
    cache: &RoomStateCache,
    room_id: &OwnedRoomId,
    room_id_str: &str,
    subscribed_set: &std::collections::BTreeSet<(String, String)>,
    legacy_compat: bool,
) -> Option<Vec<crate::image_packs::ImagePack>> {
    let mut room_name: Option<String> = None;
    let mut packs = Vec::new();
    for (state_key, content, bits) in
        fetch_all_room_pack_contents(client, cache, room_id, legacy_compat).await?
    {
        let source = crate::image_packs::PackSource::Room {
            room_id: room_id_str.to_owned(),
            state_key: state_key.clone(),
        };
        let id = crate::image_packs::pack_id_for(&source);
        let Some(mut pack) = crate::image_packs::parse_pack_content(id, source, &content) else {
            continue;
        };
        pack.set_source_bits(bits);
        // A room pack that's been "removed" (see remove_room_pack) still
        // exists as a state event — Matrix has no true delete — but with
        // an empty images map and no display_name, so without this it
        // would keep resurfacing everywhere packs are listed, falling back
        // to the room's own name below and looking like a confusing
        // leftover rather than a pack the user actually deleted.
        if pack.images.is_empty() {
            continue;
        }
        if pack.display_name.is_empty() {
            if room_name.is_none() {
                room_name = Some(match client.get_room(room_id) {
                    Some(r) => r
                        .display_name()
                        .await
                        .map(|n| crate::text_utils::strip_bidi_overrides(&n.to_string()))
                        .unwrap_or_default(),
                    None => String::new(),
                });
            }
            pack.display_name = room_name.clone().unwrap_or_default();
        }
        pack.is_subscribed = subscribed_set.contains(&(room_id_str.to_owned(), state_key));
        packs.push(pack);
    }
    Some(packs)
}

/// Collect every `(room_id, state_key)` pair the user has explicitly
/// enabled via `m.image_pack.rooms`/`im.ponies.emote_rooms` account data.
/// Reads both the stable and unstable copies and unions them — either copy
/// may list rooms the other doesn't if the account data was only partially
/// migrated.
#[cfg(not(test))]
async fn collect_subscribed_room_refs(
    client: &Client,
    legacy_compat: bool,
) -> std::collections::BTreeSet<(String, String)> {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    use serde_json::Value;

    let mut room_refs_set: std::collections::BTreeSet<(String, String)> =
        std::collections::BTreeSet::new();
    for &ev_type_str in crate::image_packs::emote_rooms_types(legacy_compat) {
        let et = GlobalAccountDataEventType::from(ev_type_str);
        let Ok(Some(raw)) = client.account().account_data_raw(et).await else {
            continue;
        };
        let Ok(content) = serde_json::from_str::<Value>(raw.json().get()) else {
            continue;
        };
        room_refs_set.extend(crate::image_packs::iter_emote_rooms(&content));
    }
    room_refs_set
}

/// Per-sync-session HTTP fetch cache for single-key room packs: the merged
/// pack content (or `None` when the room had none) plus the
/// `image_packs::SRC_*` bits of the event types it came from.
#[cfg(not(test))]
pub(super) type PackFetchCache =
    std::collections::HashMap<(OwnedRoomId, String), Option<(serde_json::Value, u8)>>;

/// Fetch one room's MSC2545 pack (`(room_id, state_key)`), local-cache
/// first then HTTP fallback. Called from `rebuild_image_packs` (subscribed +
/// recently-active rooms, kept warm for the picker) — the only caller now
/// that the Known Packs settings page reads a persisted cache instead of
/// sweeping rooms directly (see `ClientFfi::list_known_room_packs`). Does
/// not set `is_subscribed` — callers know their own subscription context.
#[cfg(not(test))]
async fn fetch_room_pack(
    client: &Client,
    http_cache: &mut PackFetchCache,
    room_id: &OwnedRoomId,
    room_id_str: &str,
    state_key: &str,
    legacy_compat: bool,
) -> Result<Option<crate::image_packs::ImagePack>, ()> {
    use matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState;
    use matrix_sdk::ruma::events::StateEventType;
    use serde_json::Value;

    // Helper: extract content Value from a state event envelope.
    let extract_content = |raw_state: &RawAnySyncOrStrippedState| -> Option<Value> {
        match raw_state {
            RawAnySyncOrStrippedState::Sync(raw) => raw.get_field("content").ok().flatten(),
            RawAnySyncOrStrippedState::Stripped(raw) => raw.get_field("content").ok().flatten(),
        }
    };

    // Fast path: local SSS cache. Try both event types and combine — either
    // may be the one present in the local cache, or both may be present
    // with different images.
    if let Some(room) = client.get_room(room_id) {
        let mut merged: Option<Value> = None;
        let mut bits = 0u8;
        for &ev_type_str in crate::image_packs::room_pack_types(legacy_compat) {
            let et = StateEventType::from(ev_type_str);
            // `RawAnySyncOrStrippedState` is an untagged enum wrapping a
            // `Raw<AnySyncStateEvent>` or `Raw<AnyStrippedStateEvent>`. Both
            // variants carry `{type, content, state_key,...}`.
            let Ok(Some(raw_state)) = room.get_state_event(et, state_key).await else {
                continue;
            };
            let Some(content) = extract_content(&raw_state) else {
                continue;
            };
            merged = crate::image_packs::merge_pack_contents(merged, Some(content));
            bits |= crate::image_packs::room_pack_type_bits(ev_type_str);
        }
        if let Some(content) = merged {
            let source = crate::image_packs::PackSource::Room {
                room_id: room_id_str.to_owned(),
                state_key: state_key.to_owned(),
            };
            let id = crate::image_packs::pack_id_for(&source);
            if let Some(mut pack) = crate::image_packs::parse_pack_content(id, source, &content) {
                pack.set_source_bits(bits);
                // A "removed" pack (see remove_room_pack) still exists as a
                // state event with an empty images map — treat it as absent
                // rather than resurfacing it with a room-name fallback.
                if pack.images.is_empty() {
                    return Ok(None);
                }
                if pack.display_name.is_empty() {
                    pack.display_name = room
                        .display_name()
                        .await
                        .map(|n| crate::text_utils::strip_bidi_overrides(&n.to_string()))
                        .unwrap_or_default();
                }
                return Ok(Some(pack));
            }
        }
    }

    // HTTP fallback: SSS required_state does not include custom event types
    // (im.ponies.room_emotes / m.room.image_pack), so they are absent from
    // the local cache on first subscription. We fetch once per (room_id,
    // state_key) per session and cache the result — subsequent rebuilds
    // reuse it without hitting the server again. Guard: only attempt when
    // the user is currently joined — a stale subscription entry for a room
    // the user has left produces a 403.
    let is_joined = client
        .get_room(room_id)
        .map(|r| r.state() == matrix_sdk::RoomState::Joined)
        .unwrap_or(false);
    if !is_joined {
        return Ok(None);
    }
    let cache_key = (room_id.clone(), state_key.to_owned());
    let cached = http_cache.get(&cache_key).cloned();
    let content_opt: Option<(Value, u8)> = match cached {
        Some(v) => v, // already fetched this session (may be None = not found)
        None => {
            use matrix_sdk::ruma::api::client::state::get_state_event_for_key;
            // Fetch both event types (instead of stopping at the first
            // success) and combine — a room may carry both with different
            // images.
            let mut fetched: Option<Value> = None;
            let mut bits = 0u8;
            let mut failed = false;
            for &ev_type_str in crate::image_packs::room_pack_types(legacy_compat) {
                let et = StateEventType::from(ev_type_str);
                let req = get_state_event_for_key::v3::Request::new(
                    room_id.clone(),
                    et,
                    state_key.to_owned(),
                );
                match client.send(req).await {
                    Ok(response) => {
                        if let Ok(content) =
                            serde_json::from_str::<Value>(response.event_or_content.get())
                        {
                            fetched =
                                crate::image_packs::merge_pack_contents(fetched, Some(content));
                            bits |= crate::image_packs::room_pack_type_bits(ev_type_str);
                        }
                    }
                    // Only "there is no such event" (or no right to see it)
                    // means the room has no pack.
                    Err(e) => {
                        let status = e.as_client_api_error().map(|e| e.status_code.as_u16());
                        failed |= !matches!(status, Some(403 | 404));
                    }
                }
            }
            let fetched = fetched.map(|v| (v, bits));
            if failed {
                if fetched.is_none() {
                    return Err(());
                }
            } else {
                http_cache.insert(cache_key, fetched.clone());
            }
            fetched
        }
    };
    let Some((content, bits)) = content_opt else {
        return Ok(None);
    };
    let source = crate::image_packs::PackSource::Room {
        room_id: room_id_str.to_owned(),
        state_key: state_key.to_owned(),
    };
    let id = crate::image_packs::pack_id_for(&source);
    let Some(mut pack) = crate::image_packs::parse_pack_content(id, source, &content) else {
        return Ok(None);
    };
    pack.set_source_bits(bits);
    if pack.images.is_empty() {
        return Ok(None);
    }
    if pack.display_name.is_empty() {
        pack.display_name = match client.get_room(room_id) {
            Some(r) => r
                .display_name()
                .await
                .map(|n| crate::text_utils::strip_bidi_overrides(&n.to_string()))
                .unwrap_or_default(),
            None => String::new(),
        };
    }
    Ok(Some(pack))
}

/// Rebuild the aggregated image-pack cache kept warm for the emoji/sticker
/// pickers: the personal pack, every room explicitly enabled via
/// `m.image_pack.rooms`/`im.ponies.emote_rooms`, and every recently-active
/// room (`active_rooms` — see its field doc). Deliberately does *not*
/// include every joined room — an always-on background sweep of every
/// joined room's custom state would mean one HTTP request per room per
/// rebuild for accounts with many rooms. As a side effect, every room
/// processed here (found or not) is upserted/deleted in the persisted
/// `room_image_pack_cache` table via `app_cache_db`, which is what backs
/// the "Known Packs" settings page's lazy, on-visit discovery (see
/// `ClientFfi::list_known_room_packs`). Returns an empty Vec when not
/// logged in.
#[cfg(not(test))]
pub(super) async fn rebuild_image_packs(
    client: &Client,
    http_cache: &mut PackFetchCache,
    active_rooms: &[String],
    app_cache_db: &std::sync::Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
    room_state_cache: &RoomStateCache,
    legacy_compat: bool,
    // The packs as last built: kept for any room that can't be read now.
    previous: &[crate::image_packs::ImagePack],
) -> Vec<crate::image_packs::ImagePack> {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    use serde_json::Value;

    let mut packs: Vec<crate::image_packs::ImagePack> = Vec::new();

    // -- User pack (account_data) --
    // MSC2545 defines no personal pack, so there is only the de-facto
    // `im.ponies.user_emotes` — no stable name to prefer. Only loaded when
    // legacy_compat is on; it has no stable-name alternative to fall back to.
    if legacy_compat {
        let et = GlobalAccountDataEventType::from(crate::image_packs::TYPE_USER_PACK);
        if let Ok(Some(raw)) = client.account().account_data_raw(et).await {
            if let Ok(content) = serde_json::from_str::<Value>(raw.json().get()) {
                if let Some(mut pack) = crate::image_packs::parse_pack_content(
                    "user".to_owned(),
                    crate::image_packs::PackSource::User,
                    &content,
                ) {
                    if pack.display_name.is_empty() {
                        pack.display_name = "Saved Stickers".to_owned();
                    }
                    packs.push(pack);
                }
            }
        }
    }

    let subscribed_set = collect_subscribed_room_refs(client, legacy_compat).await;
    let active_set: std::collections::BTreeSet<String> = active_rooms.iter().cloned().collect();

    // -- Recently-active rooms: full discovery, every state_key --
    // Not just a guessed empty state key — MSC2545 rooms with multiple
    // named packs use distinct non-empty ones. The shared room_state_cache
    // memoizes the network fetch per room until set_active_room invalidates
    // it on a genuine new visit, so this doesn't hit the network on every
    // periodic rebuild pass. Bounded-concurrent (`buffered` keeps the
    // result order, so the pack list stays deterministic): this runs inside
    // the room-list watcher, so serial round trips would stall its updates.
    use futures_util::StreamExt;
    const PACK_FETCH_CONCURRENCY: usize = 16;
    // Futures are collected into a Vec first: a `filter_map` closure
    // returning an async block trips a higher-ranked-lifetime error once
    // this future has to be `Send` inside `spawn_tracked`.
    let mut active_futs = Vec::new();
    for room_id_str in &active_set {
        let Ok(room_id) = room_id_str.parse::<OwnedRoomId>() else {
            continue;
        };
        let subscribed_set = &subscribed_set;
        active_futs.push(async move {
            let discovered = discover_and_parse_room_packs(
                client,
                room_state_cache,
                &room_id,
                room_id_str,
                subscribed_set,
                legacy_compat,
            )
            .await;
            (room_id_str.clone(), discovered)
        });
    }
    let active_results: Vec<(String, Option<Vec<crate::image_packs::ImagePack>>)> =
        futures_util::stream::iter(active_futs)
            .buffered(PACK_FETCH_CONCURRENCY)
            .collect()
            .await;
    for (room_id_str, discovered) in active_results {
        let Some(discovered) = discovered else {
            packs.extend(
                previous
                    .iter()
                    .filter(|p| p.source_room() == room_id_str)
                    .cloned(),
            );
            continue;
        };
        // The room was just read afresh: what the per-session cache holds for
        // it may predate an edit.
        http_cache.retain(|(room, _), _| room.as_str() != room_id_str);
        {
            let db = app_cache_db.lock();
            if let Some(conn) = db.as_ref() {
                let checked_at = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);
                backfill::replace_known_room_packs(conn, &room_id_str, &discovered, checked_at);
            }
        }
        packs.extend(discovered);
    }

    // -- Subscribed rooms not also active (already fully covered above) --
    // Exact (room_id, state_key) from account data — a single-key fetch is
    // correct here since the state_key is already known precisely, no
    // discovery needed. Each future gets a private one-entry copy of the
    // fetch cache (the shared map is `&mut`); new entries merge back after.
    type PackCache = PackFetchCache;
    let mut subscribed_futs = Vec::new();
    for (room_id_str, state_key) in &subscribed_set {
        if active_set.contains(room_id_str) {
            continue;
        }
        let Ok(room_id) = room_id_str.parse::<OwnedRoomId>() else {
            continue;
        };
        let key = (room_id.clone(), state_key.clone());
        let mut local: PackCache = PackCache::new();
        if let Some(v) = http_cache.get(&key) {
            local.insert(key, v.clone());
        }
        subscribed_futs.push(async move {
            let fetched = fetch_room_pack(
                client,
                &mut local,
                &room_id,
                room_id_str,
                state_key,
                legacy_compat,
            )
            .await;
            (room_id_str.clone(), state_key.clone(), fetched, local)
        });
    }
    let subscribed_results: Vec<(
        String,
        String,
        Result<Option<crate::image_packs::ImagePack>, ()>,
        PackCache,
    )> = futures_util::stream::iter(subscribed_futs)
        .buffered(PACK_FETCH_CONCURRENCY)
        .collect()
        .await;
    for (room_id_str, state_key, fetched, local) in subscribed_results {
        http_cache.extend(local);
        let (room_id_str, state_key) = (room_id_str.as_str(), state_key.as_str());
        let Ok(fetched) = fetched else {
            packs.extend(
                previous
                    .iter()
                    .find(|p| p.source_room() == room_id_str && p.source_state_key() == state_key)
                    .cloned(),
            );
            continue;
        };

        // Keep the persisted "Known Packs" cache in sync with what we just
        // learned: found a pack -> upsert (also covers display_name
        // changes), no pack -> delete any stale row (covers pack removal).
        {
            let db = app_cache_db.lock();
            if let Some(conn) = db.as_ref() {
                match &fetched {
                    Some(pack) => {
                        let checked_at = std::time::SystemTime::now()
                            .duration_since(std::time::UNIX_EPOCH)
                            .map(|d| d.as_secs() as i64)
                            .unwrap_or(0);
                        backfill::upsert_known_room_pack(
                            conn,
                            room_id_str,
                            state_key,
                            &pack.display_name,
                            checked_at,
                        );
                    }
                    None => {
                        backfill::delete_known_room_pack(conn, room_id_str, state_key);
                    }
                }
            }
        }

        if let Some(mut pack) = fetched {
            pack.is_subscribed = true;
            packs.push(pack);
        }
    }

    crate::image_packs::mark_unstable_duplicates(&mut packs);
    packs
}

/// Fetch and cache every pack a single room defines, immediately — not
/// waiting for the next notable-sync-driven `rebuild_image_packs` pass.
/// Spawned as a background task by `Client::set_active_room` (see its doc
/// comment) so a room the user just switched into doesn't sit undiscovered
/// until some unrelated sync event happens to arrive. Deliberately not a
/// full `rebuild_image_packs` call, which would re-fetch every entry in
/// `active_rooms` (up to 8 rooms) on every single switch — this is scoped
/// to the one room, reusing whatever `discover_and_parse_room_packs`'s
/// shared `room_state_cache` fetch produces. Replaces (not merges) every
/// persisted cache row for this room, so packs that were removed since the
/// last visit are correctly dropped too.
#[cfg(not(test))]
pub(super) async fn refresh_room_packs(
    client: &Client,
    app_cache_db: &std::sync::Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
    room_state_cache: &RoomStateCache,
    room_id_str: &str,
    legacy_compat: bool,
) -> Option<Vec<crate::image_packs::ImagePack>> {
    let Ok(room_id) = room_id_str.parse::<OwnedRoomId>() else {
        return None;
    };
    let subscribed_set = collect_subscribed_room_refs(client, legacy_compat).await;
    let packs = discover_and_parse_room_packs(
        client,
        room_state_cache,
        &room_id,
        room_id_str,
        &subscribed_set,
        legacy_compat,
    )
    .await?;

    {
        let db = app_cache_db.lock();
        if let Some(conn) = db.as_ref() {
            let checked_at = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_secs() as i64)
                .unwrap_or(0);
            backfill::replace_known_room_packs(conn, room_id_str, &packs, checked_at);
        }
    }

    Some(packs)
}

/// Preview of a room's latest event for the room-list sidebar.
/// `kind`: "text" | "image" | "video" | "file" | "audio" | "sticker" | ""
/// (empty = nothing to preview). `text` is the first plain line (text-like
/// kinds only). `sticker_url` is the mxc URI for "sticker".
/// `thumbnail_url` is the mxc URI used for the room-list thumbnail chip:
/// populated for "image" (the image's own mxc) and "sticker" (same as sticker_url).
#[derive(Debug, Default, PartialEq)]
pub(super) struct LatestPreview {
    pub(super) kind: String,
    pub(super) text: String,
    pub(super) sticker_url: String,
    pub(super) thumbnail_url: String,
}

/// First non-empty line of `s`, trimmed. Splits on the first '\n'.
const PREVIEW_MAX_CHARS: usize = 300;

pub(super) fn first_line(s: &str) -> String {
    // Previews are decoded for codes; the sender's text must not be able to spell one.
    let s = user_text(s);
    let line = s
        .lines()
        .map(str::trim)
        .find(|l| !l.is_empty())
        .unwrap_or("");
    // A preview shows a fraction of this, and every row shapes all of it.
    line.chars().take(PREVIEW_MAX_CHARS).collect()
}

/// True when the start-tag text `tag` (what lies between `<` and `>`) carries
/// the attribute `name`, whether bare or with a value. Names are matched
/// case-insensitively, and text inside a quoted value is never taken for one.
fn has_attribute(tag: &str, name: &str) -> bool {
    let mut chars = tag.chars().peekable();
    // The element name comes first.
    while chars.next_if(|c| !c.is_whitespace()).is_some() {}
    loop {
        while chars.next_if(|c| c.is_whitespace() || *c == '/').is_some() {}
        let mut attr = String::new();
        while let Some(c) = chars.next_if(|c| !c.is_whitespace() && *c != '=' && *c != '/') {
            attr.push(c);
        }
        if attr.is_empty() {
            return false;
        }
        if attr.eq_ignore_ascii_case(name) {
            return true;
        }
        while chars.next_if(|c| c.is_whitespace()).is_some() {}
        if chars.next_if(|c| *c == '=').is_some() {
            while chars.next_if(|c| c.is_whitespace()).is_some() {}
            match chars.next() {
                Some(q @ ('"' | '\'')) => {
                    for c in chars.by_ref() {
                        if c == q {
                            break;
                        }
                    }
                }
                Some(_) => while chars.next_if(|c| !c.is_whitespace()).is_some() {},
                None => return false,
            }
        }
    }
}

/// Strip a Matrix `formatted_body` (HTML subset) to its first plain-text
/// line. Block/break tags become newlines; all other tags are dropped;
/// the handful of entities Matrix uses are decoded. Char-safe (UTF-8).
/// No external deps.
///
/// Text that is not preview content is skipped: the `<mx-reply>` fallback a
/// client quotes above a reply, `<script>` and `<style>` bodies, and the text
/// of a `data-mx-spoiler` span. A `>` inside a quoted attribute value does
/// not end the tag.
pub(super) fn html_first_line(html: &str) -> String {
    let mut out = String::with_capacity(html.len());
    let mut in_tag = false;
    let mut quote: Option<char> = None;
    let mut tag = String::new();
    // The element whose content is being skipped, and how many of it are open.
    let mut hidden: Option<String> = None;
    let mut hidden_depth = 0usize;
    for c in html.chars() {
        if in_tag {
            if let Some(q) = quote {
                tag.push(c);
                if c == q {
                    quote = None;
                }
                continue;
            }
            match c {
                '"' | '\'' => {
                    // A quote opens a value only straight after `=`; an
                    // apostrophe elsewhere in a tag (`title=it's`) is text.
                    if tag.trim_end().ends_with('=') {
                        quote = Some(c);
                    }
                    tag.push(c);
                }
                '>' => {
                    in_tag = false;
                    let closing = tag.trim_start().starts_with('/');
                    let self_closing = tag.trim_end().ends_with('/');
                    let lower = tag.to_ascii_lowercase();
                    let name: String = lower
                        .trim_start()
                        .trim_start_matches('/')
                        .chars()
                        .take_while(|c| c.is_ascii_alphanumeric() || *c == '-')
                        .collect();
                    if let Some(h) = hidden.as_deref() {
                        if name == h {
                            if closing {
                                hidden_depth -= 1;
                                if hidden_depth == 0 {
                                    hidden = None;
                                }
                            } else if !self_closing {
                                hidden_depth += 1;
                            }
                        }
                    } else if !closing && !self_closing {
                        let spoiler = name == "span" && has_attribute(&tag, "data-mx-spoiler");
                        if matches!(name.as_str(), "mx-reply" | "script" | "style") || spoiler {
                            hidden = Some(name.clone());
                            hidden_depth = 1;
                        }
                    }
                    if hidden.is_none() {
                        let breaks = matches!(
                            name.as_str(),
                            "br" | "p"
                                | "div"
                                | "li"
                                | "tr"
                                | "blockquote"
                                | "h1"
                                | "h2"
                                | "h3"
                                | "h4"
                                | "h5"
                                | "h6"
                        );
                        if breaks {
                            out.push('\n');
                        }
                    }
                    tag.clear();
                }
                _ => tag.push(c),
            }
        } else if c == '<' {
            in_tag = true;
        } else if hidden.is_none() {
            out.push(c);
        }
    }
    let decoded = out
        .replace("&lt;", "<")
        .replace("&gt;", ">")
        .replace("&quot;", "\"")
        .replace("&#39;", "'")
        .replace("&nbsp;", " ")
        .replace("&amp;", "&");
    first_line(&decoded)
}

/// Drop the `> <@user> …` reply fallback that a plain `body` can start with:
/// the quoted lines, then the blank line that ends them. A body without the
/// fallback is returned unchanged.
pub(super) fn strip_plain_reply_fallback(body: &str) -> &str {
    // The fallback's first line is `> <@user:server> …`; a user's own
    // blockquote is not one.
    if !body.starts_with("> <@") {
        return body;
    }
    let mut rest = body;
    let mut past_quote = false;
    while let Some(i) = rest.find('\n') {
        let line = &rest[..i];
        rest = &rest[i + 1..];
        if line.trim().is_empty() {
            past_quote = true;
            break;
        }
        if !line.starts_with('>') {
            return body;
        }
    }
    if past_quote {
        rest
    } else {
        body
    }
}

/// The event a room-list preview describes. A forward (MSC4553) previews the
/// content it carries, not its "Forwarded from ..." fallback text.
fn preview_event(
    raw: &matrix_sdk::ruma::serde::Raw<matrix_sdk::ruma::events::AnySyncTimelineEvent>,
) -> Option<matrix_sdk::ruma::events::AnySyncTimelineEvent> {
    let json = raw.json().get();
    if crate::msc::msc4553::might_be_forward(json) {
        let shown = serde_json::from_str::<serde_json::Value>(json)
            .ok()
            .and_then(|v| crate::msc::msc4553::display_event(&v))
            .and_then(|v| serde_json::from_value(v).ok());
        if shown.is_some() {
            return shown;
        }
    }
    raw.deserialize().ok()
}

fn latest_event_preview(value: &matrix_sdk::latest_events::LatestEventValue) -> LatestPreview {
    use matrix_sdk::latest_events::LatestEventValue;
    use matrix_sdk::ruma::events::{
        room::message::MessageType, room::MediaSource, sticker::StickerMediaSource,
        AnySyncMessageLikeEvent, AnySyncTimelineEvent,
    };

    let text_kind = |body: &str, formatted: Option<&str>| -> LatestPreview {
        // A formatted body that sanitises to nothing (a message that is all
        // spoiler) must not fall back to the plain body, which has the text.
        let line = match formatted {
            Some(html) if !html.trim().is_empty() => html_first_line(html),
            _ => first_line(strip_plain_reply_fallback(body)),
        };
        if line.is_empty() {
            LatestPreview::default()
        } else {
            LatestPreview {
                kind: "text".to_owned(),
                text: line,
                sticker_url: String::new(),
                thumbnail_url: String::new(),
            }
        }
    };
    let media_kind = |k: &str| LatestPreview {
        kind: k.to_owned(),
        text: String::new(),
        sticker_url: String::new(),
        thumbnail_url: String::new(),
    };

    match value {
        LatestEventValue::Remote(timeline_event) => {
            let Some(event) = preview_event(timeline_event.raw()) else {
                return LatestPreview::default();
            };
            match event {
                AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomMessage(ev)) => {
                    let Some(orig) = ev.as_original() else {
                        return LatestPreview::default();
                    };
                    // Edit events (m.replace) carry the real content in m.new_content;
                    // the top-level body is a fallback that starts with "* " and must
                    // not be used as the room-list preview.
                    use matrix_sdk::ruma::events::room::message::Relation;
                    let (msgtype, gif_flag_path) = match &orig.content.relates_to {
                        Some(Relation::Replacement(repl)) => (
                            &repl.new_content.msgtype,
                            "/content/m.new_content/info/fi.mau.gif",
                        ),
                        _ => (&orig.content.msgtype, "/content/info/fi.mau.gif"),
                    };
                    match msgtype {
                        MessageType::Text(t) => {
                            text_kind(&t.body, t.formatted.as_ref().map(|f| f.body.as_str()))
                        }
                        MessageType::Notice(n) => {
                            text_kind(&n.body, n.formatted.as_ref().map(|f| f.body.as_str()))
                        }
                        MessageType::Emote(e) => {
                            text_kind(&e.body, e.formatted.as_ref().map(|f| f.body.as_str()))
                        }
                        MessageType::Image(img) => {
                            // For encrypted images, serialise the full
                            // MediaSource so fetch_source_bytes can re-parse
                            // the EncryptedFile and decrypt — matches the
                            // timeline path. Extracting just `f.url` would
                            // ship the ciphertext URL with no key and the
                            // C++ side would loop refetching undecryptable
                            // bytes.
                            let url = match &img.source {
                                MediaSource::Plain(uri) => uri.to_string(),
                                MediaSource::Encrypted(_) => {
                                    serde_json::to_string(&img.source).unwrap_or_default()
                                }
                            };
                            LatestPreview {
                                kind: "image".to_owned(),
                                text: String::new(),
                                sticker_url: String::new(),
                                thumbnail_url: url,
                            }
                        }
                        MessageType::Video(_) => {
                            let is_gif = serde_json::from_str::<serde_json::Value>(
                                timeline_event.raw().json().get(),
                            )
                            .ok()
                            .and_then(|v| v.pointer(gif_flag_path).and_then(|v| v.as_bool()))
                            .unwrap_or(false);
                            media_kind(if is_gif { "gif" } else { "video" })
                        }
                        MessageType::File(_) => media_kind("file"),
                        MessageType::Audio(_) => media_kind("audio"),
                        MessageType::Gallery(_) => media_kind("gallery"),
                        _ => LatestPreview::default(),
                    }
                }
                AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::Sticker(ev)) => {
                    let Some(orig) = ev.as_original() else {
                        return LatestPreview::default();
                    };
                    // For encrypted stickers, serialise the full MediaSource
                    // so fetch_source_bytes can re-parse the EncryptedFile
                    // and decrypt — matches the timeline path's source_json.
                    // Extracting just `f.url` shipped the encrypted-ciphertext
                    // URL with no key, causing the C++ side to refetch in a
                    // loop because the bytes never decoded.
                    let url = match &orig.content.source {
                        StickerMediaSource::Plain(uri) => uri.to_string(),
                        StickerMediaSource::Encrypted(f) => {
                            let ms = MediaSource::Encrypted(f.clone());
                            serde_json::to_string(&ms).unwrap_or_default()
                        }
                        _ => String::new(),
                    };
                    LatestPreview {
                        kind: "sticker".to_owned(),
                        text: String::new(),
                        sticker_url: url.clone(),
                        thumbnail_url: url,
                    }
                }
                AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::UnstablePollStart(
                    ev,
                )) => {
                    use matrix_sdk::ruma::events::poll::unstable_start::UnstablePollStartEventContent;
                    let Some(orig) = ev.as_original() else {
                        return LatestPreview::default();
                    };
                    match &orig.content {
                        UnstablePollStartEventContent::New(c) => LatestPreview {
                            kind: "poll".to_owned(),
                            text: c.poll_start.question.text.clone(),
                            ..Default::default()
                        },
                        // An edit of a poll is not a new "latest message".
                        _ => LatestPreview::default(),
                    }
                }
                _ => LatestPreview::default(),
            }
        }
        LatestEventValue::LocalIsSending(local) | LatestEventValue::LocalCannotBeSent(local) => {
            extract_local_preview(&local.content)
        }
        LatestEventValue::LocalHasBeenSent { value: local, .. } => {
            extract_local_preview(&local.content)
        }
        LatestEventValue::None | LatestEventValue::RemoteInvite { .. } => LatestPreview::default(),
    }
}

fn latest_event_sender(
    value: &matrix_sdk::latest_events::LatestEventValue,
) -> Option<matrix_sdk::ruma::OwnedUserId> {
    use matrix_sdk::latest_events::LatestEventValue;
    use matrix_sdk::ruma::events::{AnySyncMessageLikeEvent, AnySyncTimelineEvent};

    match value {
        LatestEventValue::Remote(timeline_event) => {
            let event = timeline_event.raw().deserialize().ok()?;
            match event {
                AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomMessage(ev)) => {
                    ev.as_original().map(|e| e.sender.clone())
                }
                AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::Sticker(ev)) => {
                    ev.as_original().map(|e| e.sender.clone())
                }
                AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::UnstablePollStart(
                    ev,
                )) => ev.as_original().map(|e| e.sender.clone()),
                _ => None,
            }
        }
        _ => None,
    }
}

/// Permalink-preview body for a poll start; an edit event carries no question.
fn poll_permalink_preview(question: &str) -> String {
    if question.is_empty() {
        text_code("poll")
    } else {
        text_code_arg("poll", user_text(question))
    }
}

/// The message type a local echo of a forward (MSC4553) carries, so the
/// preview shows the forwarded content instead of the "Forwarded from ..."
/// fallback. `None` for any other message.
fn forwarded_local_msgtype(
    content: &matrix_sdk::store::SerializableEventContent,
) -> Option<matrix_sdk::ruma::events::room::message::MessageType> {
    use crate::msc::msc4553;
    use matrix_sdk::ruma::events::room::message::RoomMessageEventContent;
    let json = content.raw().0.json().get();
    if !msc4553::might_be_forward(json) {
        return None;
    }
    let value: serde_json::Value = serde_json::from_str(json).ok()?;
    let shown = msc4553::parse(&value, "m.room.message")?.content?;
    serde_json::from_value::<RoomMessageEventContent>(msc4553::without_relations(shown))
        .ok()
        .map(|c| c.msgtype)
}

fn extract_local_preview(content: &matrix_sdk::store::SerializableEventContent) -> LatestPreview {
    use matrix_sdk::ruma::events::{room::message::MessageType, AnyMessageLikeEventContent};
    let Some(c) = content.deserialize().ok() else {
        return LatestPreview::default();
    };
    let msgtype = match c {
        AnyMessageLikeEventContent::RoomMessage(c) => {
            forwarded_local_msgtype(content).unwrap_or(c.msgtype)
        }
        // Your own poll while it is still sending (mirrors latest_event_preview).
        AnyMessageLikeEventContent::UnstablePollStart(
            matrix_sdk::ruma::events::poll::unstable_start::UnstablePollStartEventContent::New(c),
        ) => {
            return LatestPreview {
                kind: "poll".to_owned(),
                text: c.poll_start.question.text.clone(),
                ..Default::default()
            }
        }
        _ => return LatestPreview::default(),
    };
    let text_kind = |body: &str, formatted: Option<&str>| -> LatestPreview {
        // A formatted body that sanitises to nothing (a message that is all
        // spoiler) must not fall back to the plain body, which has the text.
        let line = match formatted {
            Some(html) if !html.trim().is_empty() => html_first_line(html),
            _ => first_line(strip_plain_reply_fallback(body)),
        };
        if line.is_empty() {
            LatestPreview::default()
        } else {
            LatestPreview {
                kind: "text".to_owned(),
                text: line,
                sticker_url: String::new(),
                thumbnail_url: String::new(),
            }
        }
    };
    let media_kind = |k: &str| LatestPreview {
        kind: k.to_owned(),
        text: String::new(),
        sticker_url: String::new(),
        thumbnail_url: String::new(),
    };
    match msgtype {
        MessageType::Text(t) => text_kind(&t.body, t.formatted.as_ref().map(|f| f.body.as_str())),
        MessageType::Notice(n) => text_kind(&n.body, n.formatted.as_ref().map(|f| f.body.as_str())),
        MessageType::Emote(e) => text_kind(&e.body, e.formatted.as_ref().map(|f| f.body.as_str())),
        MessageType::Image(_) => media_kind("image"),
        MessageType::Video(_) => {
            let is_gif = serde_json::to_value(content)
                .ok()
                .and_then(|v| {
                    v.pointer("/event/info/fi.mau.gif")
                        .and_then(|v| v.as_bool())
                })
                .unwrap_or(false);
            media_kind(if is_gif { "gif" } else { "video" })
        }
        MessageType::File(_) => media_kind("file"),
        MessageType::Audio(_) => media_kind("audio"),
        MessageType::Gallery(_) => media_kind("gallery"),
        _ => LatestPreview::default(),
    }
}

/// MSC2346 bridge-information state event types, stable name first. Bridges
/// publish one or both, so every lookup tries them in this order.
pub(crate) const BRIDGE_INFO_EVENT_TYPES: [&str; 2] = ["m.bridge", "uk.half-shot.bridge"];

/// Pick the "other user" of a DM room, skipping the current user and any
/// functional members (bridge bots, per MSC4171). Returns None when no real
/// counterpart can be identified.
///
/// Performance: relies on matrix-sdk's in-memory `service_members()` and
/// `active_members_count()` accessors to avoid the expensive
/// `room.members(JOIN).await` for any room that obviously isn't a 1:1.
#[cfg(test)]
pub(super) async fn dm_other_user(
    _room: &matrix_sdk::Room,
    _me: &matrix_sdk::ruma::UserId,
) -> Option<crate::ffi::RoomMember> {
    None
}

#[cfg(not(test))]
pub(super) async fn dm_other_user(room: &Room, me: &UserId) -> Option<crate::ffi::RoomMember> {
    let functional = room.service_members().unwrap_or_default();

    let to_bridge = |m: &matrix_sdk::room::RoomMember| -> crate::ffi::RoomMember {
        use matrix_sdk::ruma::events::room::power_levels::UserPowerLevel;
        let uid = m.user_id();
        let display_name = m
            .display_name()
            .map(crate::text_utils::strip_bidi_overrides)
            .unwrap_or_else(|| uid.localpart().to_string());
        let avatar_url = m.avatar_url().map(|u| u.to_string()).unwrap_or_default();
        let power_level = match m.power_level() {
            UserPowerLevel::Infinite => i64::MAX,
            UserPowerLevel::Int(v) => i64::from(v),
            _ => i64::MAX,
        };
        crate::ffi::RoomMember {
            user_id: uid.to_string(),
            display_name,
            avatar_url,
            power_level,
            is_service_member: false,
        }
    };

    // 1) Prefer m.direct: the puppet user is here, the bridge bot is not.
    //    This path is cheap (in-memory) and works for properly-marked DMs.
    for target in room.direct_targets() {
        let Some(uid) = target.as_user_id() else {
            continue; // 3PID / email / phone target — skip.
        };
        if let Ok(Some(m)) = room.get_member_no_sync(uid).await {
            if accept_direct_target(Some(m.membership()), uid == me, functional.contains(uid)) {
                return Some(to_bridge(&m));
            }
        }
    }

    // 2) Fallback for rooms that aren't tagged in m.direct: look at the
    //    member list, but only after a cheap precheck that there are
    //    exactly 2 real members (= me + counterpart). Skips the expensive
    //    members() fetch on group rooms.
    let active = room.active_members_count();
    let service = room.active_service_members_count().unwrap_or(0);
    if active.saturating_sub(service) != 2 {
        return None;
    }
    if let Ok(ids) = room
        .human_member_ids(matrix_sdk::RoomMemberships::JOIN)
        .await
    {
        let mut real = ids.iter().filter(|id| **id != *me);
        if let Some(first) = real.next() {
            if real.next().is_none() {
                if let Ok(Some(m)) = room.get_member_no_sync(first).await {
                    return Some(to_bridge(&m));
                }
            }
        }
    }
    None
}

/// Render an `m.room.message` `msgtype` as the one-line preview text used by
/// both the pinned-banner (original content, and — via
/// `latest_valid_edit_body` — replacement content) and, historically,
/// `resolve_pinned_event`'s inline match. Split out so both call sites stay
/// in sync and so it's unit-testable without constructing a `Room`.
fn message_type_preview(msgtype: &matrix_sdk::ruma::events::room::message::MessageType) -> String {
    use matrix_sdk::ruma::events::room::message::MessageType;
    match msgtype {
        MessageType::Text(t) => first_line(strip_plain_reply_fallback(&t.body)),
        MessageType::Notice(n) => first_line(strip_plain_reply_fallback(&n.body)),
        MessageType::Emote(e) => first_line(strip_plain_reply_fallback(&e.body)),
        MessageType::Image(_) => text_code("image"),
        MessageType::File(_) => text_code("file"),
        MessageType::Audio(a) => {
            if a.voice.is_some() {
                text_code("voice")
            } else {
                text_code("audio")
            }
        }
        MessageType::Video(_) => text_code("video"),
        MessageType::Gallery(_) => text_code("gallery"),
        _ => text_code("message"),
    }
}

/// Among the raw JSON of a pinned event's `m.replace` relations (as returned
/// by `Room::load_or_fetch_event_with_relations`), find the preview text of
/// the most recent *valid* edit of `target_event_id`. An edit is valid only
/// when it was sent by `target_sender` — matches how edits are authorized
/// everywhere else in the client (an edit from anyone else is ignored, the
/// same as the main timeline treats untrusted edits). When several valid
/// edits exist, the one with the highest `origin_server_ts` wins. Returns
/// `None` when there is no valid edit, so the caller falls back to the
/// original event's own content.
///
/// Takes raw JSON rather than typed `TimelineEvent`s so it can be unit
/// tested without constructing real ruma/matrix-sdk event values — mirrors
/// `resanitized_formatted_body_from_json`, split out from
/// `resanitized_formatted_body` for the same reason.
fn latest_valid_edit_body(
    relations_json: &[serde_json::Value],
    target_event_id: &str,
    target_sender: &str,
) -> Option<String> {
    use matrix_sdk::ruma::events::room::message::MessageType;

    relations_json
        .iter()
        .filter(|json| {
            json.pointer("/content/m.relates_to/rel_type")
                .and_then(|v| v.as_str())
                == Some("m.replace")
                && json
                    .pointer("/content/m.relates_to/event_id")
                    .and_then(|v| v.as_str())
                    == Some(target_event_id)
                && json.pointer("/sender").and_then(|v| v.as_str()) == Some(target_sender)
        })
        .max_by_key(|json| {
            json.pointer("/origin_server_ts")
                .and_then(|v| v.as_u64())
                .unwrap_or(0)
        })
        .and_then(|json| json.pointer("/content/m.new_content"))
        .and_then(|new_content| serde_json::from_value::<MessageType>(new_content.clone()).ok())
        .map(|msgtype| message_type_preview(&msgtype))
}

/// Resolve a single pinned event id against the local event cache (cheap;
/// no network round-trip) and produce the `PinnedEvent` snapshot rendered by
/// the banner UI. Falls back to `(unavailable)` when the id can't be
/// resolved from cache — click-to-jump still works for events visible in
/// loaded history. If the event has since been edited, the preview reflects
/// the latest edit rather than the original content (see
/// `latest_valid_edit_body`).
#[cfg(not(test))]
async fn resolve_pinned_event(
    room: &Room,
    event_id: &matrix_sdk::ruma::OwnedEventId,
) -> crate::ffi::PinnedEvent {
    let account = room.own_user_id().as_str();
    let preview = match pinned_cache::get(account, event_id.as_str()) {
        Some(p) => p,
        None => {
            let out = fetch_pinned_event(room, event_id).await;
            let p = pinned_cache::Preview {
                sender_name: out.sender_name,
                body: out.body_preview,
                timestamp: out.timestamp,
            };
            pinned_cache::put(account, event_id.as_str(), p.clone());
            p
        }
    };
    crate::ffi::PinnedEvent {
        event_id: event_id.to_string(),
        sender_name: preview.sender_name,
        body_preview: preview.body,
        timestamp: preview.timestamp,
    }
}

#[cfg(not(test))]
async fn fetch_pinned_event(
    room: &Room,
    event_id: &matrix_sdk::ruma::OwnedEventId,
) -> crate::ffi::PinnedEvent {
    use matrix_sdk::ruma::events::relation::RelationType;
    use matrix_sdk::ruma::events::{AnySyncMessageLikeEvent, AnySyncTimelineEvent};

    let mut out = crate::ffi::PinnedEvent {
        event_id: event_id.to_string(),
        sender_name: String::new(),
        body_preview: String::new(),
        timestamp: 0,
    };

    // Cache → disk → network, with the event's `m.replace` relations so an
    // edit is reflected. Fetched events are not saved by the SDK, hence
    // `pinned_cache` above.
    let (ev, relations) = match room
        .load_or_fetch_event_with_relations(event_id, Some(vec![RelationType::Replacement]), None)
        .await
    {
        Ok(pair) => pair,
        Err(_) => {
            out.body_preview = text_code("unavailable");
            return out;
        }
    };

    // Body / kind preview — mirrors `msglike_snippet` in timeline_convert.rs.
    // A forward previews the content it carries, as in the room list.
    let Some(any) = preview_event(ev.raw()) else {
        out.body_preview = text_code("unavailable");
        return out;
    };

    let (sender, ts_ms, mut body) = match any {
        AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomMessage(m)) => {
            let Some(orig) = m.as_original() else {
                out.body_preview = text_code("deleted");
                return out;
            };
            (
                Some(orig.sender.clone()),
                u64::from(orig.origin_server_ts.0),
                message_type_preview(&orig.content.msgtype),
            )
        }
        AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::Sticker(s)) => {
            let Some(orig) = s.as_original() else {
                out.body_preview = text_code("deleted");
                return out;
            };
            (
                Some(orig.sender.clone()),
                u64::from(orig.origin_server_ts.0),
                text_code("sticker"),
            )
        }
        AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::UnstablePollStart(p)) => {
            use matrix_sdk::ruma::events::poll::unstable_start::UnstablePollStartEventContent;
            let Some(orig) = p.as_original() else {
                out.body_preview = text_code("deleted");
                return out;
            };
            let question = match &orig.content {
                UnstablePollStartEventContent::New(c) => c.poll_start.question.text.clone(),
                _ => String::new(),
            };
            (
                Some(orig.sender.clone()),
                u64::from(orig.origin_server_ts.0),
                poll_permalink_preview(&question),
            )
        }
        _ => {
            out.body_preview = text_code("message");
            return out;
        }
    };

    if let Some(sender_id) = sender.as_ref() {
        let relations_json: Vec<serde_json::Value> = relations
            .iter()
            .filter_map(|r| serde_json::from_str(r.raw().json().get()).ok())
            .collect();
        if let Some(edited) =
            latest_valid_edit_body(&relations_json, event_id.as_str(), sender_id.as_str())
        {
            body = edited;
        }
    }

    out.timestamp = ts_ms;
    out.body_preview = body;
    if let Some(uid) = sender {
        out.sender_name = member_display_name_local(room, &uid).await;
    }
    out
}

/// Extract the MSC2346 bridge-info network name and avatar (`mxc://` URI)
/// from a `uk.half-shot.bridge` state event's `content` JSON, preferring the
/// `network` object over `protocol` (the MSC uses `protocol` for the bridge
/// software itself and `network` for the specific network/instance it's
/// connected to, e.g. a particular IRC network, which is the more useful
/// label to show). Takes the already-extracted `content` value (rather than
/// the raw event envelope) since the local-store fast path here and the
/// HTTP-fetch path in `backfill::start_bridge_status_check` each get there
/// through differently-typed envelopes (`RawAnySyncOrStrippedState` vs.
/// `Raw<AnyStateEvent>`).
pub(super) fn parse_bridge_network_info(
    content: &serde_json::Value,
) -> (Option<String>, Option<String>) {
    #[derive(serde::Deserialize, Default)]
    struct NetworkOrProtocol {
        displayname: Option<String>,
        avatar_url: Option<String>,
    }
    #[derive(serde::Deserialize, Default)]
    struct BridgeContent {
        network: Option<NetworkOrProtocol>,
        protocol: Option<NetworkOrProtocol>,
    }
    let content: BridgeContent = serde_json::from_value(content.clone()).unwrap_or_default();
    let name = content
        .network
        .as_ref()
        .and_then(|n| n.displayname.clone())
        .or_else(|| {
            content
                .protocol
                .as_ref()
                .and_then(|p| p.displayname.clone())
        });
    let avatar = content
        .network
        .as_ref()
        .and_then(|n| n.avatar_url.clone())
        .or_else(|| content.protocol.as_ref().and_then(|p| p.avatar_url.clone()));
    (name, avatar)
}

/// Parse the bridge's advertised capabilities from the `content` of a
/// `com.beeper.room_features` state event (undocumented; emitted by
/// mautrix-go bridgev2). `thread` is a support level: -2 rejected, -1 dropped,
/// 0 unsupported, 1 partial, 2 full; >= 1 means threads work. Lenient:
/// missing or malformed content yields all-false.
pub(super) fn parse_bridge_capabilities(
    room_features: &serde_json::Value,
) -> crate::ffi::BridgeCapabilities {
    #[derive(serde::Deserialize, Default)]
    struct Features {
        thread: Option<i64>,
    }
    let features: Features = serde_json::from_value(room_features.clone()).unwrap_or_default();
    crate::ffi::BridgeCapabilities {
        threads: features.thread.is_some_and(|t| t >= 1),
    }
}

/// Whether the room list hides a room. A tombstoned (upgraded) room stays
/// listed — flagged as replaced — until the user has joined its successor, so
/// the upgrade can be followed; once they have, only the new room is shown. A
/// tombstone without a usable replacement id can't be followed, so it's hidden.
pub(super) fn tombstone_hidden(
    is_tombstoned: bool,
    has_successor: bool,
    successor_joined: bool,
) -> bool {
    is_tombstoned && (!has_successor || successor_joined)
}

/// Server name of a Matrix identifier (`!room:server`, `@user:server`): the
/// part after the first `:`. `None` for room v12 ids, which carry no server.
pub(super) fn id_server_part(id: &str) -> Option<&str> {
    let (_, server) = id.split_once(':')?;
    (!server.is_empty()).then_some(server)
}

/// Dedup candidate join-via servers, preserving order and dropping empties.
pub(super) fn merge_via<I: IntoIterator<Item = String>>(candidates: I) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for c in candidates {
        if !c.is_empty() && !out.contains(&c) {
            out.push(c);
        }
    }
    out
}

/// Build a single `RoomInfo` snapshot from a `Room`. Returns `None` for
/// tombstoned rooms whose successor is already joined (see `tombstone_hidden`).
/// Called both during the initial `joined_rooms()` walk in `build_room_infos`
/// and per-room from the incremental room-info-update watcher in `sync.rs` so
/// we don't pay the O(N) SQLite fan-out cost when only one room changed.
#[cfg(not(test))]
pub(super) async fn build_room_info(
    client: &Client,
    room: &Room,
    app_cache_db: &Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
) -> Option<crate::ffi::RoomInfo> {
    let info = build_room_info_unfiltered(client, room, app_cache_db).await?;
    if tombstone_hidden(
        room.is_tombstoned(),
        !info.successor_room_id.is_empty(),
        info.successor_joined,
    ) {
        return None;
    }
    Some(info)
}

/// `build_room_info` without the tombstone-hiding filter: used to open an
/// upgraded room's history even though it isn't in the room list.
#[cfg(not(test))]
pub(super) async fn build_room_info_unfiltered(
    client: &Client,
    room: &Room,
    app_cache_db: &Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
) -> Option<crate::ffi::RoomInfo> {
    let name = room
        .display_name()
        .await
        .map(|n| crate::text_utils::strip_bidi_overrides(&n.to_string()))
        .unwrap_or_else(|_| room.room_id().to_string());
    let is_space = room.is_space();
    // Prefer the client-side computed counts over the server-reported
    // `unread_notification_counts()` because the latter is empty for
    // encrypted rooms (the server can't apply push rules to ciphertext),
    // which on E2EE-heavy accounts means every room reports 0 unreads.
    // See matrix-sdk-base 0.17 docs on `Room::num_unread_notifications`.
    let notification_count = room.num_unread_notifications();
    let highlight_count = room.num_unread_mentions();
    // Total unread (regardless of push rules) drives the room-list quiet-unread
    // dot; muted rooms are excluded from it. Same client-side read-receipt
    // source as the counts above (reliable for encrypted rooms).
    let unread_count = room.num_unread_messages();
    let (notification_count, highlight_count) =
        clamp_notification_counts(notification_count, highlight_count, unread_count);
    let muted = matches!(
        room.cached_user_defined_notification_mode(),
        Some(matrix_sdk::notification_settings::RoomNotificationMode::Mute)
    );
    let last_activity_ts = room
        .latest_event_timestamp()
        .map(|t| u64::from(t.0))
        .unwrap_or(0);
    let tags = room.tags().await.ok().flatten();
    let is_favorite = tags
        .as_ref()
        .map(|t| t.contains_key(&matrix_sdk::ruma::events::tag::TagName::Favorite))
        .unwrap_or(false);
    let is_low_priority = tags
        .as_ref()
        .map(|t| t.contains_key(&matrix_sdk::ruma::events::tag::TagName::LowPriority))
        .unwrap_or(false);
    // MSC3765: extract HTML body from the m.topic content block when present.
    let topic_html = {
        use matrix_sdk::deserialized_responses::SyncOrStrippedState;
        use matrix_sdk::ruma::events::{room::topic::RoomTopicEventContent, SyncStateEvent};
        room.get_state_event_static::<RoomTopicEventContent>()
            .await
            .ok()
            .flatten()
            .and_then(|raw| raw.deserialize().ok())
            .and_then(|ev| {
                let SyncOrStrippedState::Sync(SyncStateEvent::Original(o)) = ev else {
                    return None;
                };
                o.content.topic_block.text.find_html().map(str::to_owned)
            })
            .unwrap_or_default()
    };
    // MSC4334: BCP 47 tag from the room-language state event.
    let language = {
        use matrix_sdk::deserialized_responses::SyncOrStrippedState;
        use matrix_sdk::ruma::events::{room::language::RoomLanguageEventContent, SyncStateEvent};
        room.get_state_event_static::<RoomLanguageEventContent>()
            .await
            .ok()
            .flatten()
            .and_then(|raw| raw.deserialize().ok())
            .and_then(|ev| {
                let SyncOrStrippedState::Sync(SyncStateEvent::Original(o)) = ev else {
                    return None;
                };
                Some(o.content.language.to_string())
            })
            .unwrap_or_default()
    };
    // MSC3417: creation_content.type == "org.matrix.msc3417.call" marks
    // this as a dedicated call room.
    let is_call_room = rtc::signaling::is_call_room(room).await;

    // See the field's own doc comment (sdk/src/lib.rs) for why this exists:
    // adding/removing a space child is a state change on the space's own
    // room (this one, when is_space), not the child's, so the fingerprint
    // needs a stable summary of it here to ever notice the change.
    let space_children_summary = if is_space {
        use matrix_sdk::deserialized_responses::SyncOrStrippedState;
        use matrix_sdk::ruma::events::{space::child::SpaceChildEventContent, SyncStateEvent};
        let mut children: Vec<String> = room
            .get_state_events_static::<SpaceChildEventContent>()
            .await
            .unwrap_or_default()
            .into_iter()
            .filter_map(|raw| match raw.deserialize().ok()? {
                SyncOrStrippedState::Sync(SyncStateEvent::Original(e))
                    if !e.content.via.is_empty() =>
                {
                    Some(e.state_key.to_string())
                }
                SyncOrStrippedState::Stripped(e)
                    if e.content.via.as_ref().is_some_and(|v| !v.is_empty()) =>
                {
                    Some(e.state_key.to_string())
                }
                _ => None,
            })
            .collect();
        children.sort_unstable();
        children.join("\u{1}")
    } else {
        String::new()
    };

    // Deref to base Room to avoid matrix-sdk-ui RoomExt shadowing latest_event()
    // with an async version (same trick as mark_room_as_read, line 2148).
    let lev = std::ops::Deref::deref(room).latest_event();
    let LatestPreview {
        kind: last_message_kind,
        text: last_message_body,
        sticker_url: last_message_sticker_url,
        thumbnail_url: last_message_thumbnail_url,
    } = latest_event_preview(&lev);
    let last_message_sender_name = if last_message_kind.is_empty() {
        String::new()
    } else {
        match latest_event_sender(&lev) {
            Some(sender) if client.user_id().is_some_and(|me| me != &*sender) => {
                member_display_name_local(room, &sender).await
            }
            _ => String::new(),
        }
    };
    let is_encrypted = room.encryption_state().is_encrypted();
    let (has_active_call, call_members, call_intent) = {
        let own_user = client.user_id();
        let own_device = client.device_id();
        // Every live legacy membership, ours included, read from the raw
        // events (ruma's typed model drops those of newer clients).
        let all =
            rtc::members::read_call_members(room, None, rtc::members::JoinCheck::Cached).await;
        // Users the account ignores do not make a call show up. Read from the
        // store only when the room has a call member to judge.
        let mrtc = match (own_user, own_device) {
            (Some(u), Some(d)) => {
                rtc::slots::read_mrtc_members(room, u, d, rtc::members::JoinCheck::Cached).await
            }
            _ => Vec::new(),
        };
        let ignored = if all.is_empty() && mrtc.is_empty() {
            std::collections::HashSet::new()
        } else {
            rtc::sticky::ignored_users(client).await
        };
        let all = rtc::members::without_ignored(all, &ignored);
        let mrtc = rtc::members::without_ignored(mrtc, &ignored);
        let mut active = !all.is_empty();
        let others: Vec<rtc::members::CallMember> = all
            .into_iter()
            .filter(|m| match (own_user, own_device) {
                (Some(u), Some(d)) => !(m.user_id == u.as_str() && m.device_id == d.as_str()),
                _ => true,
            })
            .collect();
        let mut participants = rtc::slots::participants_from_members(&others);
        // Sticky MatrixRTC members (only those seen in timelines / history).
        if !mrtc.is_empty() {
            active = true;
            participants.extend(rtc::slots::participants_from_members(&mrtc));
        }
        let (members, intent) = rtc::members::summarize_participants(participants);
        (active, members, intent)
    };
    // MSC2346: presence of a uk.half-shot.bridge state event means the room is
    // bridged to another platform. Calls and threads are suppressed for such rooms.
    // HTTP fetching is deferred to start_bridge_status_check (called on demand
    // when visible rooms change); here we only read the fast local sources.
    let (is_bridged, bridge_network_name, bridge_network_avatar_url, bridge_capabilities) = {
        use matrix_sdk::deserialized_responses::RawAnySyncOrStrippedState;
        use matrix_sdk::ruma::events::StateEventType;
        let room_id_str = room.room_id().to_string();

        // Fast path: local SSS state store (populated if the server ever
        // delivers the event via required_state — currently always empty).
        let mut local_events = Vec::new();
        for event_type in BRIDGE_INFO_EVENT_TYPES {
            local_events = room
                .get_state_events(StateEventType::from(event_type))
                .await
                .unwrap_or_default();
            if !local_events.is_empty() {
                break;
            }
        }

        if let Some(raw_state) = local_events.first() {
            let content = match raw_state {
                RawAnySyncOrStrippedState::Sync(raw) => {
                    raw.get_field::<serde_json::Value>("content").ok().flatten()
                }
                RawAnySyncOrStrippedState::Stripped(raw) => {
                    raw.get_field::<serde_json::Value>("content").ok().flatten()
                }
            };
            let (name, avatar) = content
                .as_ref()
                .map(parse_bridge_network_info)
                .unwrap_or((None, None));
            let features = room
                .get_state_events(StateEventType::from("com.beeper.room_features"))
                .await
                .unwrap_or_default();
            let caps = features
                .first()
                .and_then(|raw_state| match raw_state {
                    RawAnySyncOrStrippedState::Sync(raw) => {
                        raw.get_field::<serde_json::Value>("content").ok().flatten()
                    }
                    RawAnySyncOrStrippedState::Stripped(raw) => {
                        raw.get_field::<serde_json::Value>("content").ok().flatten()
                    }
                })
                .map(|c| parse_bridge_capabilities(&c))
                .unwrap_or_default();
            (
                true,
                name.unwrap_or_default(),
                avatar.unwrap_or_default(),
                caps,
            )
        } else {
            // Persistent cache from SQLite — written by start_bridge_status_check.
            let guard = app_cache_db.lock();
            guard
                .as_ref()
                .and_then(|conn| {
                    conn.query_row(
                        "SELECT is_bridged, network_name, network_avatar_url, cap_threads \
                         FROM bridge_status WHERE room_id = ?1",
                        rusqlite::params![room_id_str],
                        |row| {
                            Ok((
                                row.get::<_, bool>(0)?,
                                row.get::<_, Option<String>>(1)?.unwrap_or_default(),
                                row.get::<_, Option<String>>(2)?.unwrap_or_default(),
                                crate::ffi::BridgeCapabilities {
                                    threads: row.get::<_, Option<bool>>(3)?.unwrap_or(false),
                                },
                            ))
                        },
                    )
                    .ok()
                })
                .unwrap_or((false, String::new(), String::new(), Default::default()))
        }
    };
    let history_visibility = {
        use matrix_sdk::ruma::events::room::history_visibility::HistoryVisibility;
        match room.history_visibility_or_default() {
            HistoryVisibility::WorldReadable => "world_readable".to_string(),
            HistoryVisibility::Shared => "shared".to_string(),
            HistoryVisibility::Invited => "invited".to_string(),
            HistoryVisibility::Joined => "joined".to_string(),
            _ => "shared".to_string(),
        }
    };
    let join_rule = room
        .join_rule()
        .map(|r| r.as_str().to_owned())
        .unwrap_or_default();
    let guest_access = matches!(
        room.guest_access(),
        matrix_sdk::ruma::events::room::guest_access::GuestAccess::CanJoin
    );
    let is_direct = room.is_direct().await.unwrap_or(false);
    let avatar_url = room.avatar_url().map(|u| u.to_string()).unwrap_or_default();
    // Fallback avatar when the room has no avatar of its own: the other
    // participant's mxc. Bridge bots (functional members) are excluded
    // so bridged 1:1s show the puppet's avatar, not the bot's.
    //
    // We deliberately do NOT gate on `is_direct` — many rooms users
    // treat as DMs aren't actually marked in m.direct account data, but
    // dm_other_user already protects against false positives by only
    // returning Some when there is exactly one real counterpart.
    // dm_other_user is called for all non-space rooms (cheap: in-memory path
    // for m.direct rooms; early-out on member-count for group rooms).
    // dm_avatar_url is only used as a fallback when the room has no avatar.
    // dm_counterpart_user_id is needed for presence lookups regardless of avatar.
    let dm_other = if !is_space {
        match client.user_id() {
            Some(me) => dm_other_user(room, me).await,
            None => None,
        }
    } else {
        None
    };
    let dm_avatar_url = if avatar_url.is_empty() {
        dm_other
            .as_ref()
            .map(|m| m.avatar_url.clone())
            .unwrap_or_default()
    } else {
        String::new()
    };
    let dm_counterpart_user_id = dm_other.map(|m| m.user_id).unwrap_or_default();

    // m.room.pinned_events: resolve each id against the local event cache so
    // the banner UI can render sender + body snippet without a separate
    // fetch round-trip. Sorted newest-first for the banner.
    // Resolved concurrently: each load_or_fetch_event may be a network call
    // on first access; join_all lets them overlap instead of serialising.
    let pinned_events: Vec<crate::ffi::PinnedEvent> = {
        use matrix_sdk::deserialized_responses::SyncOrStrippedState;
        use matrix_sdk::ruma::events::room::pinned_events::RoomPinnedEventsEventContent;
        use matrix_sdk::ruma::events::SyncStateEvent;
        let pinned_ids: Vec<matrix_sdk::ruma::OwnedEventId> = match room
            .get_state_event_static::<RoomPinnedEventsEventContent>()
            .await
        {
            Ok(Some(raw)) => match raw.deserialize() {
                Ok(SyncOrStrippedState::Sync(SyncStateEvent::Original(o))) => o.content.pinned,
                _ => Vec::new(),
            },
            _ => Vec::new(),
        };
        // Bounded: the list is room state, and can name thousands of events.
        use futures_util::StreamExt;
        let newest = pinned_ids.len().saturating_sub(pinned_cache::MAX_PINS);
        let lookups: Vec<_> = pinned_ids[newest..]
            .iter()
            .map(|id| resolve_pinned_event(room, id))
            .collect();
        let mut resolved: Vec<crate::ffi::PinnedEvent> = futures_util::stream::iter(lookups)
            .buffered(8)
            .collect()
            .await;
        resolved.sort_by(|a, b| b.timestamp.cmp(&a.timestamp));
        resolved
    };

    // Room upgrades: the predecessor comes from our `m.room.create`, the
    // successor from our `m.room.tombstone`. Room v12 ids carry no server part,
    // so join-via hints also come from the creators' servers and our own.
    let own_server = client.user_id().map(|u| u.server_name().to_string());
    let creator_servers: Vec<String> = room
        .creators()
        .unwrap_or_default()
        .iter()
        .map(|u| u.server_name().to_string())
        .collect();
    let (predecessor_room_id, predecessor_via) = match room.predecessor_room() {
        Some(p) => {
            let id = p.room_id.to_string();
            let via = merge_via(
                id_server_part(&id)
                    .map(str::to_owned)
                    .into_iter()
                    .chain(creator_servers.iter().cloned())
                    .chain(own_server.clone()),
            );
            (id, via)
        }
        None => (String::new(), Vec::new()),
    };
    let (successor_room_id, successor_reason, successor_via, successor_joined) =
        match room.successor_room() {
            Some(s) => {
                let id = s.room_id.to_string();
                let via = merge_via(
                    id_server_part(&id)
                        .map(str::to_owned)
                        .into_iter()
                        .chain(id_server_part(room.room_id().as_str()).map(str::to_owned))
                        .chain(creator_servers.iter().cloned())
                        .chain(own_server.clone()),
                );
                let joined = client
                    .get_room(&s.room_id)
                    .is_some_and(|r| r.state() == matrix_sdk::RoomState::Joined);
                (id, s.reason.unwrap_or_default(), via, joined)
            }
            None => (String::new(), String::new(), Vec::new(), false),
        };

    // A replaced room is dead history: it must not hold an unread badge (room
    // list, tray) the user can no longer clear by writing there.
    let (notification_count, highlight_count, unread_count) = if successor_room_id.is_empty() {
        (notification_count, highlight_count, unread_count)
    } else {
        (0, 0, 0)
    };

    Some(crate::ffi::RoomInfo {
        id: room.room_id().to_string(),
        name,
        topic: room.topic().unwrap_or_default(),
        topic_html,
        language,
        notification_count,
        highlight_count,
        unread_count,
        muted,
        is_direct,
        avatar_url,
        dm_avatar_url,
        dm_counterpart_user_id,
        last_message_body,
        last_message_sender_name,
        last_message_kind,
        last_message_sticker_url,
        last_message_thumbnail_url,
        last_activity_ts,
        is_space,
        space_children_summary,
        is_call_room,
        is_favorite,
        is_low_priority,
        is_encrypted,
        has_active_call,
        call_members,
        call_intent,
        is_bridged,
        bridge_network_name,
        bridge_network_avatar_url,
        bridge_capabilities,
        history_visibility,
        join_rule,
        guest_access,
        pinned_events,
        canonical_alias: room
            .canonical_alias()
            .map(|a| a.to_string())
            .unwrap_or_default(),
        predecessor_room_id,
        predecessor_via,
        successor_room_id,
        successor_reason,
        successor_via,
        successor_joined,
    })
}

/// matrix-sdk's client-side notification/mention counts aren't gated by the
/// same "is this a real message" filter as its unread-message count
/// (`marks_as_unread` in matrix-sdk's read-receipts module excludes state
/// events; the notification/mention tally does not). A room-wide "All
/// Messages" notification override installs a Matrix `room`-kind push rule
/// that matches every event in the room regardless of type, so a state
/// event (e.g. an avatar/topic/name change by another member) can bump the
/// notification count even though it never counts as an unread message —
/// and because such events never advance the read-receipt target
/// (`Room::latest_event()` skips state events), that stray count doesn't
/// clear when the room is opened either. A notification is only meaningful
/// if there's a corresponding real unread message, so cap both counts to
/// `unread_count`.
///
/// Not `#[cfg(not(test))]`: it is pure so it can be unit-tested without a
/// live client.
pub(super) fn clamp_notification_counts(
    notification_count: u64,
    highlight_count: u64,
    unread_count: u64,
) -> (u64, u64) {
    (
        notification_count.min(unread_count),
        highlight_count.min(unread_count),
    )
}

/// Sort a room-list snapshot in the order the UI expects: unread rooms first,
/// then by newest `last_activity_ts`. Per-shell space partitioning runs after
/// and preserves the order within each (non-space / space) bucket.
#[cfg(not(test))]
pub(super) fn sort_room_infos(rooms: &mut Vec<crate::ffi::RoomInfo>) {
    rooms.sort_by(|a, b| {
        let a_unread = a.notification_count > 0 || a.highlight_count > 0;
        let b_unread = b.notification_count > 0 || b.highlight_count > 0;
        b_unread
            .cmp(&a_unread)
            .then_with(|| b.last_activity_ts.cmp(&a.last_activity_ts))
            .then_with(|| a.id.cmp(&b.id))
    });
}

/// One room's slice of `room_list_fingerprint`'s change-detection key.
/// Plain named fields rather than a tuple: a 14-element tuple exceeds Rust's
/// built-in tuple trait-impl arity (12), so `PartialEq`/`Eq`/`Debug` would
/// no longer derive automatically past that point.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct RoomListFingerprintKey {
    unread: bool,
    quiet_unread: bool,
    is_favorite: bool,
    is_low_priority: bool,
    has_active_call: bool,
    call_members: Vec<String>,
    call_intent: String,
    last_activity_ts: u64,
    is_space: bool,
    space_children_summary: String,
    id: String,
    name: String,
    topic: String,
    topic_html: String,
    language: String,
    avatar_url: String,
    dm_avatar_url: String,
    dm_counterpart_user_id: String,
    is_encrypted: bool,
    join_rule: String,
    guest_access: bool,
    history_visibility: String,
    pinned_ids: String,
    successor_room_id: String,
    successor_joined: bool,
    canonical_alias: String,
    is_bridged: bool,
    bridge_network_name: String,
    bridge_network_avatar_url: String,
    bridge_threads: bool,
    // The badge, mute icon, DM section and preview all come from these.
    notification_count: u64,
    highlight_count: u64,
    muted: bool,
    is_direct: bool,
    last_message_body: String,
    last_message_sender_name: String,
    last_message_kind: String,
    last_message_sticker_url: String,
    last_message_thumbnail_url: String,
}

/// Change-detection fingerprint for the room-list snapshot. The sync watcher
/// re-emits the room list to the UI only when this fingerprint differs from the
/// previous notable update. It must therefore encode every field the UI orders
/// or *sections* by; a field left out here is silently dropped from live
/// updates until an unrelated change happens to perturb the fingerprint.
///
/// Not `#[cfg(not(test))]`: it is pure (operates on `RoomInfo` only) so it can
/// be unit-tested without a live client.
pub(super) fn room_list_fingerprint(rooms: &[crate::ffi::RoomInfo]) -> Vec<RoomListFingerprintKey> {
    let mut tmp: Vec<&crate::ffi::RoomInfo> = rooms.iter().collect();
    tmp.sort_by(|a, b| {
        let au = a.notification_count > 0 || a.highlight_count > 0;
        let bu = b.notification_count > 0 || b.highlight_count > 0;
        bu.cmp(&au)
            .then_with(|| b.last_activity_ts.cmp(&a.last_activity_ts))
            .then_with(|| a.id.cmp(&b.id))
    });
    tmp.iter()
        .map(|r| {
            let unread = r.notification_count > 0 || r.highlight_count > 0;
            // Quiet unread (room-list dot): unread messages with no notification,
            // not muted. Tracked separately from `unread` so that read-clearing a
            // quiet room (unread → 0 with no new event, so last_activity_ts is
            // unchanged) still changes the fingerprint and refreshes the dot.
            let quiet_unread = !unread && r.unread_count > 0 && !r.muted;
            // Include the favourite / low-priority tags: they change a room's
            // room-list section without affecting recency/unread ordering, so
            // omitting them here suppresses the live update for tag toggles.
            //
            // avatar_url / dm_avatar_url: a room (or DM-counterpart) avatar
            // change doesn't touch unread/name/recency, so without these the
            // fingerprint is unchanged and the live update is silently
            // dropped — the room list keeps painting the stale avatar until
            // some unrelated change happens to perturb the fingerprint.
            //
            // dm_counterpart_user_id: the DM partner, which the presence dot
            // and header line key on, can become known later (once the DM's
            // member list is loaded) with nothing else changing.
            //
            // is_encrypted / join_rule / guest_access / history_visibility:
            // Security & Privacy tab fields. None of these touch
            // unread/name/recency/avatar either, so without them here a
            // guest_access-or-join_rule-only change is silently dropped
            // from live updates (RoomSettingsView keeps showing the stale
            // value) until an unrelated field happens to perturb the
            // fingerprint — same failure mode already fixed once for
            // avatar_url/dm_avatar_url above.
            //
            // pinned_ids: pin_event/unpin_event (sdk/src/client/pins.rs) only
            // send the m.room.pinned_events state event and return — they
            // don't touch unread/name/recency/avatar/etc. either, so without
            // this the pinned-messages banner and the message action's
            // Pin/Unpin label stay stale until an unrelated field happens to
            // perturb the fingerprint (in practice: until app restart, whose
            // unconditional first emit isn't gated by this comparison at
            // all). Joined event-id string (not just a count) so reordering
            // or swapping one pin for another of the same count still
            // perturbs the fingerprint.
            //
            // body_preview is folded in alongside the id: resolve_pinned_event
            // (this module) can fail on first attempt (transient network
            // error, event not yet backfilled) and fall back to
            // "(unavailable)", then resolve correctly on a later
            // build_room_info pass triggered by an unrelated notable update.
            // The id set doesn't change across that transition, so without
            // the body text here the corrected banner text sits fixed in the
            // Rust-side room cache and never reaches the UI.
            //
            // topic / topic_html: RoomGeneralSection and RoomInfoPanel display
            // the room topic straight from this cached RoomInfo. Changing it
            // via set_room_topic() doesn't touch unread/name/recency/avatar/
            // etc. either, so without these fields here the same failure mode
            // as avatar_url/join_rule above applies: the settings/info panel
            // keeps showing the stale topic until an unrelated field happens
            // to perturb the fingerprint (in practice: until app restart).
            //
            // is_space: room-list section membership (Spaces vs. Rooms/
            // Favorites/etc.) depends on this flag. In practice a room's
            // space-ness is set once at creation and matrix-sdk should
            // already know it by the first notable update, so this is a
            // cheap defensive inclusion rather than a fix for an observed
            // bug — unlike space_children_summary just below, which fixes a
            // real, common one.
            //
            // space_children_summary: a room's *space-hierarchy* (which
            // space(s) it's a child of) is what actually changes in normal
            // use — via the room-management UI (SpaceRootView) or another
            // client — and it's a state change on the SPACE's own room
            // (m.space.child, state_key = child id), not the child's. None
            // of the child room's own fields change when that happens, and
            // neither does the space's — except this synthesized summary —
            // so without it here, adding/removing a space child would never
            // perturb ANY room's fingerprint, on_rooms_updated would never
            // fire, and ShellBase::update_space_children_cache_() (which
            // only ever runs from inside the on_rooms_updated handler) would
            // never re-fetch — leaving both the room list's space grouping
            // and SpaceChildRoomGrid/SpaceAddRoomList stale until an
            // unrelated notable update happened to perturb the fingerprint.
            RoomListFingerprintKey {
                unread,
                quiet_unread,
                is_favorite: r.is_favorite,
                is_low_priority: r.is_low_priority,
                has_active_call: r.has_active_call,
                call_members: r.call_members.clone(),
                call_intent: r.call_intent.clone(),
                last_activity_ts: r.last_activity_ts,
                is_space: r.is_space,
                space_children_summary: r.space_children_summary.clone(),
                id: r.id.clone(),
                name: r.name.clone(),
                topic: r.topic.clone(),
                topic_html: r.topic_html.clone(),
                language: r.language.clone(),
                avatar_url: r.avatar_url.clone(),
                dm_avatar_url: r.dm_avatar_url.clone(),
                dm_counterpart_user_id: r.dm_counterpart_user_id.clone(),
                is_encrypted: r.is_encrypted,
                join_rule: r.join_rule.clone(),
                guest_access: r.guest_access,
                history_visibility: r.history_visibility.clone(),
                pinned_ids: r
                    .pinned_events
                    .iter()
                    .map(|p| format!("{}\u{2}{}", p.event_id, p.body_preview))
                    .collect::<Vec<_>>()
                    .join("\u{1}"),
                // Room upgrade: a tombstoned room gains a "replaced" marker and
                // loses it from the list when its successor is joined; neither
                // touches unread/name/recency, so they must perturb the key.
                successor_room_id: r.successor_room_id.clone(),
                successor_joined: r.successor_joined,
                canonical_alias: r.canonical_alias.clone(),
                is_bridged: r.is_bridged,
                bridge_network_name: r.bridge_network_name.clone(),
                bridge_network_avatar_url: r.bridge_network_avatar_url.clone(),
                bridge_threads: r.bridge_capabilities.threads,
                notification_count: r.notification_count,
                highlight_count: r.highlight_count,
                muted: r.muted,
                is_direct: r.is_direct,
                last_message_body: r.last_message_body.clone(),
                last_message_sender_name: r.last_message_sender_name.clone(),
                last_message_kind: r.last_message_kind.clone(),
                last_message_sticker_url: r.last_message_sticker_url.clone(),
                last_message_thumbnail_url: r.last_message_thumbnail_url.clone(),
            }
        })
        .collect()
}

#[cfg(not(test))]
pub(super) async fn build_room_infos(
    client: &Client,
    app_cache_db: &Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
) -> Vec<crate::ffi::RoomInfo> {
    let mut result = Vec::new();
    for room in client.joined_rooms() {
        if let Some(info) = build_room_info(client, &room, app_cache_db).await {
            result.push(info);
        }
    }
    sort_room_infos(&mut result);
    result
}

/// Build a snapshot of all pending room invitations from the local SDK cache.
/// For each invited room, the sender of the local user's m.room.member
/// (Invited) stripped-state event is the inviter. `invited_at_ts` is 0
/// because stripped state events do not carry origin_server_ts unless the
/// homeserver implements MSC4319 (not in current ruma feature set).
#[cfg(not(test))]
pub(super) async fn build_invite_infos(client: &Client) -> Vec<crate::ffi::InviteInfo> {
    let mut result = Vec::new();
    for room in client.invited_rooms() {
        let room_id = room.room_id().to_string();
        let room_name = room
            .display_name()
            .await
            .map(|n| crate::text_utils::strip_bidi_overrides(&n.to_string()))
            .unwrap_or_else(|_| room_id.clone());
        let room_avatar_url = room.avatar_url().map(|u| u.to_string()).unwrap_or_default();
        let room_topic = room.topic().unwrap_or_default();
        let is_direct = room.is_direct().await.unwrap_or(false);

        let (inviter_user_id, inviter_display_name, inviter_avatar_url, invited_at_ts, reason) =
            match room.invite_details().await {
                Ok(details) => {
                    let uid = details.inviter_id.to_string();
                    // invited_at_ts: stripped-state events omit origin_server_ts;
                    // use the invitee event's ts when available (Sync path), else 0.
                    let ts = details
                        .invitee
                        .event()
                        .origin_server_ts()
                        .map(|t| u64::from(t.0))
                        .unwrap_or(0);
                    // The reason lives on the invitee's own m.room.member
                    // event content, unencrypted even in encrypted rooms.
                    let reason = details
                        .invitee
                        .event()
                        .reason()
                        .unwrap_or_default()
                        .to_owned();
                    match details.inviter {
                        Some(m) => {
                            let dn = m
                                .display_name()
                                .map(crate::text_utils::strip_bidi_overrides)
                                .unwrap_or_else(|| details.inviter_id.localpart().to_string());
                            let av = m.avatar_url().map(|u| u.to_string()).unwrap_or_default();
                            (uid, dn, av, ts, reason)
                        }
                        None => (
                            uid,
                            details.inviter_id.localpart().to_string(),
                            String::new(),
                            ts,
                            reason,
                        ),
                    }
                }
                Err(_) => (
                    String::new(),
                    String::new(),
                    String::new(),
                    0,
                    String::new(),
                ),
            };

        result.push(crate::ffi::InviteInfo {
            room_id,
            room_name,
            room_avatar_url,
            room_topic,
            is_direct,
            inviter_user_id,
            inviter_display_name,
            inviter_avatar_url,
            invited_at_ts,
            reason,
        });
    }
    result
}

/// Build a snapshot of every room the current user has knocked on (MSC2403)
/// and is still awaiting a decision for. `knocked_at_ts`/`reason` come from
/// the current user's own knock `m.room.member` event, mirroring how
/// `build_invite_infos` reads the invitee's own stripped-state event.
#[cfg(not(test))]
pub(super) async fn build_knocked_room_infos(client: &Client) -> Vec<crate::ffi::KnockedRoomInfo> {
    use matrix_sdk_base::RoomStateFilter;

    let mut result = Vec::new();
    for room in client.rooms_filtered(RoomStateFilter::KNOCKED) {
        let room_id = room.room_id().to_string();
        let room_name = room
            .display_name()
            .await
            .map(|n| crate::text_utils::strip_bidi_overrides(&n.to_string()))
            .unwrap_or_else(|_| room_id.clone());
        let room_avatar_url = room.avatar_url().map(|u| u.to_string()).unwrap_or_default();
        let room_topic = room.topic().unwrap_or_default();

        let (knocked_at_ts, reason) = match room.get_member(room.own_user_id()).await {
            Ok(Some(me)) => {
                let ts = me
                    .event()
                    .origin_server_ts()
                    .map(|t| u64::from(t.0))
                    .unwrap_or(0);
                let reason = me.event().reason().unwrap_or_default().to_owned();
                (ts, reason)
            }
            _ => (0, String::new()),
        };

        result.push(crate::ffi::KnockedRoomInfo {
            room_id,
            room_name,
            room_avatar_url,
            room_topic,
            knocked_at_ts,
            reason,
        });
    }
    result
}

// ---------------------------------------------------------------------------
// SAS verification helpers
// ---------------------------------------------------------------------------

/// Watch a `VerificationRequest`'s state stream. Fires `on_verification_request`
/// (incoming=false) when the request is accepted (Ready state), then spawns a
/// SAS watcher when the flow transitions to `Transitioned { SasV1 }`.
/// Also surfaces top-level Done / Cancelled transitions before SAS starts.
// (Verification watchers moved to client/verification.rs)

// ---------------------------------------------------------------------------
// Server pushers (Step 12)
// ---------------------------------------------------------------------------

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn accept_direct_target_requires_join_or_invite() {
        use matrix_sdk::ruma::events::room::member::MembershipState as M;
        assert!(accept_direct_target(Some(&M::Join), false, false));
        assert!(accept_direct_target(Some(&M::Invite), false, false));
        assert!(!accept_direct_target(Some(&M::Leave), false, false));
        assert!(!accept_direct_target(Some(&M::Ban), false, false));
        assert!(!accept_direct_target(Some(&M::Knock), false, false));
        assert!(!accept_direct_target(None, false, false));
        assert!(!accept_direct_target(Some(&M::Join), true, false));
        assert!(!accept_direct_target(Some(&M::Join), false, true));
    }

    #[test]
    fn prefs_save_order_skips_saves_that_have_been_superseded() {
        let order = PrefsSaveOrder::default();
        let first = order.next();
        let second = order.next();
        assert!(!order.is_newest(first));
        assert!(order.is_newest(second));
    }

    // Build a minimal RoomInfo for fingerprint tests.
    fn room(id: &str) -> crate::ffi::RoomInfo {
        crate::ffi::RoomInfo {
            id: id.to_owned(),
            ..Default::default()
        }
    }

    #[test]
    fn tombstone_hidden_truth_table() {
        // Not tombstoned: always listed.
        assert!(!tombstone_hidden(false, false, false));
        assert!(!tombstone_hidden(false, true, true));
        // Tombstoned, successor not joined yet: listed so the upgrade can be followed.
        assert!(!tombstone_hidden(true, true, false));
        // Tombstoned, successor joined: only the new room is shown.
        assert!(tombstone_hidden(true, true, true));
        // Tombstoned with no usable replacement: nothing to follow, hidden.
        assert!(tombstone_hidden(true, false, false));
    }

    #[test]
    fn id_server_part_handles_v11_and_v12_ids() {
        assert_eq!(id_server_part("!abc:example.org"), Some("example.org"));
        assert_eq!(id_server_part("@u:host:8448"), Some("host:8448"));
        // Room v12: no server part.
        assert_eq!(id_server_part("!Zm9vYmFy"), None);
        assert_eq!(id_server_part("!abc:"), None);
    }

    #[test]
    fn merge_via_dedups_in_order_and_drops_empties() {
        let v = merge_via(
            ["b.org", "", "a.org", "b.org"]
                .into_iter()
                .map(String::from),
        );
        assert_eq!(v, vec!["b.org".to_string(), "a.org".to_string()]);
    }

    #[test]
    fn bridge_capabilities_thread_levels() {
        let caps = |v: serde_json::Value| parse_bridge_capabilities(&v).threads;
        assert!(caps(serde_json::json!({"thread": 2})));
        assert!(caps(serde_json::json!({"thread": 1})));
        assert!(!caps(serde_json::json!({"thread": 0})));
        assert!(!caps(serde_json::json!({"thread": -1})));
        assert!(!caps(serde_json::json!({"thread": -2})));
    }

    #[test]
    fn bridge_capabilities_missing_or_garbage_is_false() {
        let caps = |v: serde_json::Value| parse_bridge_capabilities(&v).threads;
        assert!(!caps(serde_json::json!({})));
        assert!(!caps(serde_json::json!({"reply": 2})));
        assert!(!caps(serde_json::json!({"thread": "full"})));
        assert!(!caps(serde_json::json!("garbage")));
        assert!(!caps(serde_json::json!(null)));
        assert!(!caps(serde_json::json!([1, 2])));
    }

    #[test]
    fn fingerprint_changes_for_every_field_the_ui_shows() {
        // Each field the room list draws or sections by must perturb the key,
        // otherwise a change to it is dropped until something else changes.
        let fresh = || room("!a:example.org");
        let fp = |r: &crate::ffi::RoomInfo| room_list_fingerprint(std::slice::from_ref(r));
        let before = fp(&fresh());
        let mut changed: Vec<crate::ffi::RoomInfo> = Vec::new();
        let mut r = fresh();
        r.notification_count = 3;
        changed.push(r);
        let mut r = fresh();
        r.highlight_count = 1;
        changed.push(r);
        let mut r = fresh();
        r.muted = true;
        changed.push(r);
        let mut r = fresh();
        r.is_direct = true;
        changed.push(r);
        let mut r = fresh();
        r.last_message_body = "hi".into();
        changed.push(r);
        let mut r = fresh();
        r.last_message_sender_name = "Ann".into();
        changed.push(r);
        let mut r = fresh();
        r.last_message_kind = "m.image".into();
        changed.push(r);
        let mut r = fresh();
        r.last_message_sticker_url = "mxc://x/s".into();
        changed.push(r);
        let mut r = fresh();
        r.last_message_thumbnail_url = "mxc://x/t".into();
        changed.push(r);
        for (i, r) in changed.iter().enumerate() {
            assert_ne!(
                before,
                fp(r),
                "field change #{i} must change the fingerprint"
            );
        }
    }

    #[test]
    fn fingerprint_changes_when_favourite_toggles() {
        // A favourite toggle moves the room to a different room-list section, so
        // the snapshot fingerprint MUST change — otherwise the sync watcher
        // suppresses the emit and the UI doesn't update until restart.
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.is_favorite = true;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_low_priority_toggles() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.is_low_priority = true;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_stable_when_nothing_relevant_changes() {
        let r = room("!a:example.org");
        assert_eq!(
            room_list_fingerprint(std::slice::from_ref(&r)),
            room_list_fingerprint(std::slice::from_ref(&r))
        );
    }

    #[test]
    fn fingerprint_changes_when_quiet_unread_toggles() {
        // A non-notifying message (unread_count 0 → 1 with notification_count
        // still 0) must change the fingerprint so the room-list dot appears /
        // clears live — last_activity_ts can be unchanged on a read-clear.
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.unread_count = 1;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_ignores_quiet_unread_when_muted() {
        // A muted room shows no dot, so its unread count must not perturb the
        // fingerprint (otherwise busy muted rooms would spam UI refreshes).
        let mut r = room("!a:example.org");
        r.muted = true;
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.unread_count = 5;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_eq!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_name_changes() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.name = "New Name".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_topic_changes() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.topic = "New topic".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_topic_html_changes() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.topic_html = "<b>New topic</b>".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_avatar_url_changes() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.avatar_url = "mxc://example.org/new-avatar".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_space_children_summary_changes() {
        // Adding/removing a room from a space is a state change on the
        // SPACE's own room (m.space.child), not the child's — none of the
        // other fields change, so this synthesized summary is the only
        // thing that can perturb the fingerprint for that case. Without it,
        // ShellBase::update_space_children_cache_() (only re-triggered from
        // on_rooms_updated) would never re-fetch and the room list's space
        // grouping would go stale.
        let mut r = room("!space:example.org");
        r.is_space = true;
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.space_children_summary = "!child:example.org".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_is_space_toggles() {
        // is_space determines room-list section membership (Spaces vs.
        // Rooms/Favorites/etc.) same as the favourite/low-priority toggles
        // above — matrix-sdk can resolve m.room.create's type after this
        // room's first notable update already fired, so without this the
        // room would keep sitting in the wrong section until an unrelated
        // field happened to perturb the fingerprint.
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.is_space = true;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_dm_avatar_url_changes() {
        // DM-counterpart fallback avatar (room.effective_avatar_url()) is the
        // same render path as the room's own avatar_url, so it must also
        // perturb the fingerprint.
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.dm_avatar_url = "mxc://example.org/counterpart-avatar".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_active_call_toggles() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.has_active_call = true;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_alias_or_bridge_changes() {
        let mut r = room("!a:example.org");
        let mut last = room_list_fingerprint(std::slice::from_ref(&r));
        let mut changed = |r: &crate::ffi::RoomInfo| {
            let now = room_list_fingerprint(std::slice::from_ref(r));
            assert_ne!(last, now);
            last = now;
        };
        r.canonical_alias = "#a:example.org".to_owned();
        changed(&r);
        r.is_bridged = true;
        changed(&r);
        r.bridge_network_name = "IRC".to_owned();
        changed(&r);
        r.bridge_network_avatar_url = "mxc://x/y".to_owned();
        changed(&r);
        r.bridge_capabilities.threads = true;
        changed(&r);
    }

    #[test]
    fn fingerprint_changes_when_call_members_change() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.call_members = vec!["@b:example.org".to_owned()];
        let with_member = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, with_member);
        r.call_members.push("@c:example.org".to_owned());
        assert_ne!(with_member, room_list_fingerprint(std::slice::from_ref(&r)));
    }

    #[test]
    fn fingerprint_changes_when_is_encrypted_toggles() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.is_encrypted = true;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_join_rule_changes() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.join_rule = "public".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_guest_access_toggles() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.guest_access = true;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_history_visibility_changes() {
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.history_visibility = "world_readable".to_owned();
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_pinned_events_change() {
        // pin_event/unpin_event only send the m.room.pinned_events state
        // event and return — they don't touch unread/name/recency/avatar/
        // etc. either, so without pinned_ids in the fingerprint the pinned-
        // messages banner and the Pin/Unpin message action stay stale until
        // an unrelated field happens to perturb the fingerprint (in
        // practice: until app restart).
        let mut r = room("!a:example.org");
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.pinned_events.push(crate::ffi::PinnedEvent {
            event_id: "$pinned:example.org".to_owned(),
            sender_name: "Alice".to_owned(),
            body_preview: "hello".to_owned(),
            timestamp: 1,
        });
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn fingerprint_changes_when_pinned_event_resolves() {
        // resolve_pinned_event can fail on first attempt and fall back to
        // "(unavailable)", then resolve correctly on a later build_room_info
        // pass — same event id, corrected body_preview. Without body_preview
        // in the fingerprint, that transition wouldn't perturb it and the
        // corrected banner text would never reach the UI.
        let mut r = room("!a:example.org");
        r.pinned_events.push(crate::ffi::PinnedEvent {
            event_id: "$pinned:example.org".to_owned(),
            sender_name: String::new(),
            body_preview: text_code("unavailable"),
            timestamp: 0,
        });
        let before = room_list_fingerprint(std::slice::from_ref(&r));
        r.pinned_events[0].sender_name = "Alice".to_owned();
        r.pinned_events[0].body_preview = "hello".to_owned();
        r.pinned_events[0].timestamp = 1;
        let after = room_list_fingerprint(std::slice::from_ref(&r));
        assert_ne!(before, after);
    }

    #[test]
    fn clamp_notification_counts_zeroes_when_no_real_unread() {
        // A room-wide "All Messages" push rule matches state events too (e.g.
        // an avatar change by another member), so matrix-sdk can report a
        // nonzero notification/highlight count with zero real unread
        // messages. That's a false positive — clamp it away.
        assert_eq!(clamp_notification_counts(3, 1, 0), (0, 0));
    }

    #[test]
    fn clamp_notification_counts_passes_through_when_below_unread() {
        assert_eq!(clamp_notification_counts(2, 1, 5), (2, 1));
    }

    #[test]
    fn clamp_notification_counts_caps_to_real_unread_in_mixed_case() {
        // One real unread message plus a couple of state-event false
        // positives: cap to the true message count instead of dropping to
        // zero, so a genuine notification still shows.
        assert_eq!(clamp_notification_counts(3, 3, 1), (1, 1));
    }

    #[test]
    fn clamp_notification_counts_clamps_independently() {
        assert_eq!(clamp_notification_counts(1, 4, 2), (1, 2));
    }

    #[test]
    fn a_stopped_sync_does_not_cancel_sends() {
        let mut c = ClientFfi::new();
        let (tx, rx) = watch::channel(false);
        c.stop_tx = Some(tx);
        c.stop_rx = Some(rx);
        c.stop_sync();

        assert_eq!(c.block_on_cancellable(async { 1 }), None);
        assert_eq!(c.block_on_send(async { 1 }), Some(1));
        // Teardown does cancel them, until sync starts again.
        c.cancel_sends();
        assert_eq!(c.block_on_send(async { 1 }), None);
        c.resume_sends();
        assert_eq!(c.block_on_send(async { 1 }), Some(1));
    }

    #[test]
    fn client_ffi_new_starts_empty() {
        let c = ClientFfi::new();
        assert!(c.client.is_none());
        assert!(c.stop_tx.is_none());
        assert!(c.oauth_flow.is_none());
    }

    #[test]
    fn op_result_ok_sets_fields() {
        let r = ok("success");
        assert!(r.ok);
        assert_eq!(r.message, "success");
    }

    #[test]
    fn op_result_err_sets_fields() {
        let r = err("failure");
        assert!(!r.ok);
        assert_eq!(r.message, "failure");
    }

    // --- pick_thread_receipt_target ------------------------------------

    #[test]
    fn thread_receipt_target_prefers_the_acked_reply() {
        use matrix_sdk::ruma::event_id;
        let root = event_id!("$root:server");
        let acked = event_id!("$acked:server");
        let latest = event_id!("$latest:server");
        // Acked reply is used verbatim even when the thread list knows a
        // different (newer) latest reply.
        let (target, ts) = pick_thread_receipt_target(root, Some(acked), Some((latest, 999)));
        assert_eq!(target, acked);
        assert_eq!(ts, 0, "ts only carried when acked == list latest");
    }

    #[test]
    fn thread_receipt_target_takes_ts_when_acked_is_the_list_latest() {
        use matrix_sdk::ruma::event_id;
        let root = event_id!("$root:server");
        let latest = event_id!("$latest:server");
        let (target, ts) = pick_thread_receipt_target(root, Some(latest), Some((latest, 4242)));
        assert_eq!(target, latest);
        assert_eq!(ts, 4242);
    }

    #[test]
    fn thread_receipt_target_falls_back_to_list_latest_then_root() {
        use matrix_sdk::ruma::event_id;
        let root = event_id!("$root:server");
        let latest = event_id!("$latest:server");
        // No acked id, but the thread list has a latest reply.
        let (target, ts) = pick_thread_receipt_target(root, None, Some((latest, 7)));
        assert_eq!(target, latest);
        assert_eq!(ts, 7);
        // Nothing known at all → the root, as a last resort.
        let (target, ts) = pick_thread_receipt_target(root, None, None);
        assert_eq!(target, root);
        assert_eq!(ts, 0);
    }

    // --- derive_mentions -------------------------------------------------

    #[test]
    fn derive_mentions_none_for_plain_html() {
        let (m, html) = derive_mentions("<p>hello <strong>world</strong></p>");
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(html, "<p>hello <strong>world</strong></p>");
    }

    #[test]
    fn derive_mentions_single_user_link() {
        let src = r#"hi <a href="https://matrix.to/#/@alice:example.org">Alice</a>!"#;
        let (m, html) = derive_mentions(src);
        let m = m.expect("mentions");
        assert!(!m.room);
        assert_eq!(m.user_ids.len(), 1);
        assert!(m
            .user_ids
            .iter()
            .any(|u| u.as_str() == "@alice:example.org"));
        // User anchors are preserved verbatim.
        assert_eq!(html, src);
    }

    #[test]
    fn derive_mentions_multiple_users() {
        let src = concat!(
            r#"<a href="https://matrix.to/#/@alice:example.org">Alice</a> "#,
            r#"<a href="https://matrix.to/#/@bob:example.org">Bob</a>"#
        );
        let (m, _) = derive_mentions(src);
        let m = m.expect("mentions");
        assert_eq!(m.user_ids.len(), 2);
    }

    #[test]
    fn derive_mentions_room_sentinel_rewritten() {
        let src = r#"<a href="https://matrix.to/#/@room">@room</a> heads up"#;
        let (m, html) = derive_mentions(src);
        let m = m.expect("mentions");
        assert!(m.room);
        assert!(m.user_ids.is_empty());
        // The sentinel anchor is replaced with its plain inner text.
        assert_eq!(html, "@room heads up");
    }

    #[test]
    fn derive_mentions_mixed_user_and_room() {
        let src = concat!(
            r#"<a href="https://matrix.to/#/@room">@room</a> and "#,
            r#"<a href="https://matrix.to/#/@alice:example.org">Alice</a>"#
        );
        let (m, html) = derive_mentions(src);
        let m = m.expect("mentions");
        assert!(m.room);
        assert_eq!(m.user_ids.len(), 1);
        assert_eq!(
            html,
            r#"@room and <a href="https://matrix.to/#/@alice:example.org">Alice</a>"#
        );
    }

    #[test]
    fn derive_mentions_ignores_plain_links() {
        let src = r#"see <a href="https://example.com/foo">this</a>"#;
        let (m, html) = derive_mentions(src);
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(html, src);
    }

    #[test]
    fn derive_mentions_strips_via_params() {
        let src = r#"<a href="https://matrix.to/#/@alice:example.org?via=example.org">A</a>"#;
        let (m, _) = derive_mentions(src);
        let m = m.expect("mentions");
        assert!(m
            .user_ids
            .iter()
            .any(|u| u.as_str() == "@alice:example.org"));
    }

    #[test]
    fn derive_mentions_malformed_anchor_no_panic() {
        let (m, html) = derive_mentions(r#"<a href="https://matrix.to/#/@x:y">oops"#);
        // No closing tag: nothing is derived, input is preserved.
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert!(html.contains("oops"));
    }

    #[test]
    fn derive_mentions_does_not_match_abbr_tag() {
        let src = "<abbr>nope</abbr>";
        let (m, html) = derive_mentions(src);
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(html, src);
    }

    #[test]
    fn oauth_err_has_no_urls() {
        let r = oauth_err("bad server");
        assert!(!r.ok);
        assert_eq!(r.message, "bad server");
        assert!(r.auth_url.is_empty());
        assert!(r.redirect_uri.is_empty());
    }

    #[test]
    fn export_session_is_empty_when_not_logged_in() {
        let c = ClientFfi::new();
        assert!(c.export_session().is_empty());
    }

    #[test]
    fn list_invites_is_empty_when_not_logged_in() {
        let c = ClientFfi::new();
        assert!(c.list_invites().is_empty());
    }

    #[test]
    fn accept_invite_async_does_not_panic_when_not_logged_in() {
        let c = ClientFfi::new();
        c.accept_invite_async(0, "!room:example.com");
    }

    #[test]
    fn decline_invite_async_does_not_panic_when_not_logged_in() {
        let c = ClientFfi::new();
        c.decline_invite_async(1, "!room:example.com");
    }

    #[test]
    fn rtc_decline_invite_async_does_not_panic_when_not_logged_in() {
        let c = ClientFfi::new();
        c.rtc_decline_invite_async("!room:example.com", "$invite:example.com");
        c.rtc_decline_invite_async("not a room id", "");
    }

    #[test]
    fn send_message_fails_when_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_message("!room:example.com", "hello", "", "");
        assert!(!r.ok);
        assert_eq!(r.message, "not logged in");
    }

    #[test]
    fn restore_session_fails_on_invalid_json() {
        let mut c = ClientFfi::new();
        let r = c.restore_session("not json {{{");
        assert!(!r.ok);
        assert!(r.message.contains("parse session JSON"));
    }

    #[test]
    fn oauth_cancel_is_noop_without_flow() {
        let c = ClientFfi::new();
        c.oauth_cancel();
    }

    #[test]
    fn stop_sync_is_noop_without_start() {
        let mut c = ClientFfi::new();
        c.stop_sync();
    }

    #[test]
    fn needs_recovery_is_false_when_not_logged_in() {
        let c = ClientFfi::new();
        assert!(!c.needs_recovery());
    }

    #[test]
    fn recover_fails_when_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.recover("some-key");
        assert!(!r.ok);
        assert_eq!(r.message, "not logged in");
    }

    #[test]
    fn backup_state_starts_unknown() {
        let c = ClientFfi::new();
        let s = c.backup_state();
        assert_eq!(s.state, BACKUP_STATE_UNKNOWN);
        assert_eq!(s.imported_keys, 0);
        assert_eq!(s.total_keys, 0);
    }

    #[test]
    fn export_room_keys_fails_when_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.export_room_keys("/tmp/keys.txt", "pass");
        assert!(!r.ok);
        assert_eq!(r.message, "not logged in");
    }

    #[test]
    fn import_room_keys_fails_when_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.import_room_keys("/tmp/keys.txt", "pass");
        assert!(!r.ok);
        assert_eq!(r.message, "not logged in");
    }

    #[test]
    fn set_presence_polling_enabled_roundtrips() {
        let c = ClientFfi::new();
        assert!(c
            .presence_polling_enabled
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_presence_polling_enabled(false);
        assert!(!c
            .presence_polling_enabled
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_presence_polling_enabled(true);
        assert!(c
            .presence_polling_enabled
            .load(std::sync::atomic::Ordering::Relaxed));
    }

    #[test]
    fn set_show_unhandled_events_bumps_generation_on_change() {
        let c = ClientFfi::new();
        let generation = || {
            c.unhandled_generation
                .load(std::sync::atomic::Ordering::Acquire)
        };
        assert_eq!(generation(), 0);
        c.set_show_unhandled_events(false);
        assert_eq!(generation(), 0, "no change, no bump");
        c.set_show_unhandled_events(true);
        assert_eq!(generation(), 1);
        c.set_show_unhandled_events(true);
        assert_eq!(generation(), 1);
        c.set_show_unhandled_events(false);
        assert_eq!(generation(), 2);
    }

    #[test]
    fn set_show_membership_events_roundtrips() {
        let c = ClientFfi::new();
        assert!(!c
            .show_membership_events
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_show_membership_events(true);
        assert!(c
            .show_membership_events
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_show_membership_events(false);
        assert!(!c
            .show_membership_events
            .load(std::sync::atomic::Ordering::Relaxed));
    }

    #[test]
    fn set_show_redacted_events_roundtrips() {
        let c = ClientFfi::new();
        assert!(c
            .show_redacted_events
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_show_redacted_events(false);
        assert!(!c
            .show_redacted_events
            .load(std::sync::atomic::Ordering::Relaxed));
        assert!(!c.visibility_flags().snapshot().redacted);
        c.set_show_redacted_events(true);
        assert!(c
            .show_redacted_events
            .load(std::sync::atomic::Ordering::Relaxed));
    }

    #[test]
    fn visibility_flags_track_the_live_settings() {
        let c = ClientFfi::new();
        let flags = c.visibility_flags();
        // Deleted messages are shown by default; the other rows are hidden.
        let initial = flags.snapshot();
        assert!(!initial.membership && initial.redacted && !initial.unhandled);
        c.set_show_membership_events(true);
        c.set_show_unhandled_events(true);
        c.set_show_redacted_events(false);
        // The handles were taken before the toggles: they share the live values.
        let changed = flags.snapshot();
        assert!(changed.membership && !changed.redacted && changed.unhandled);
        c.set_show_redacted_events(true);
        assert!(flags.snapshot().redacted);
    }

    #[test]
    fn set_low_power_mode_roundtrips() {
        let c = ClientFfi::new();
        assert!(!c.low_power_mode.load(std::sync::atomic::Ordering::Relaxed));
        c.set_low_power_mode(true);
        assert!(c.low_power_mode.load(std::sync::atomic::Ordering::Relaxed));
        c.set_low_power_mode(false);
        assert!(!c.low_power_mode.load(std::sync::atomic::Ordering::Relaxed));
    }

    #[test]
    fn set_msc2545_legacy_compat_roundtrips() {
        let c = ClientFfi::new();
        // Default is on.
        assert!(c
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_msc2545_legacy_compat(false);
        assert!(!c
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed));
        c.set_msc2545_legacy_compat(true);
        assert!(c
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed));
    }

    #[test]
    fn current_user_display_name_empty_when_not_logged_in() {
        let c = ClientFfi::new();
        assert!(c.current_user_display_name().is_empty());
    }

    #[test]
    fn current_user_avatar_url_empty_when_not_logged_in() {
        let c = ClientFfi::new();
        assert!(c.current_user_avatar_url().is_empty());
    }

    #[test]
    #[cfg(all(unix, not(target_os = "macos")))]
    fn default_data_dir_ends_with_expected_suffix() {
        let d = default_data_dir();
        let s = d.to_string_lossy();
        assert!(
            s.ends_with("tesseract/matrix-store"),
            "unexpected default_data_dir: {s}"
        );
    }

    #[test]
    fn set_data_dir_overrides_default_and_ignores_empty() {
        let mut c = ClientFfi::new();
        let default = c.data_dir.clone();

        // Empty string keeps the default — useful for FFI callers that may
        // pass through an empty value.
        c.set_data_dir("");
        assert_eq!(c.data_dir, default);

        let tmp = std::env::temp_dir().join(format!(
            "tesseract-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        c.set_data_dir(tmp.to_str().unwrap());
        assert_eq!(c.data_dir, tmp);
        assert!(tmp.exists(), "set_data_dir should create the directory");
        let _ = std::fs::remove_dir_all(&tmp);
    }

    #[test]
    fn store_key_empty_by_default() {
        let c = ClientFfi::new();
        assert!(c.store_key().is_empty());
    }

    #[test]
    fn set_store_key_round_trips_32_bytes() {
        let mut c = ClientFfi::new();
        let key: Vec<u8> = (0u8..32).collect();
        c.set_store_key(&key);
        assert_eq!(c.store_key(), key);
    }

    #[test]
    fn set_store_key_ignores_wrong_length() {
        let mut c = ClientFfi::new();
        c.set_store_key(&[1, 2, 3]);
        assert!(c.store_key().is_empty(), "short key must be ignored");

        c.set_store_key(&[0u8; 32]);
        assert_eq!(c.store_key(), vec![0u8; 32]);

        // A subsequent wrong-length call leaves the previously-set key alone.
        c.set_store_key(&[9; 5]);
        assert_eq!(c.store_key(), vec![0u8; 32]);
    }

    #[test]
    fn set_store_key_ignores_empty_slice() {
        let mut c = ClientFfi::new();
        c.set_store_key(&[7u8; 32]);
        c.set_store_key(&[]);
        assert_eq!(c.store_key(), vec![7u8; 32], "empty slice must be a no-op");
    }

    // -- visibility-mirror translator (the heart of the index-aware FFI) --

    #[test]
    fn visible_index_of_skips_invisible_slots() {
        // raw:     [E, V, E, V, E]
        // visible: [0, _, 1, _, 2]
        let mirror = [true, false, true, false, true];
        assert_eq!(visible_index_of(&mirror, 0), 0);
        assert_eq!(visible_index_of(&mirror, 1), 1);
        assert_eq!(visible_index_of(&mirror, 2), 1);
        assert_eq!(visible_index_of(&mirror, 3), 2);
        assert_eq!(visible_index_of(&mirror, 4), 2);
        assert_eq!(visible_index_of(&mirror, 5), 3);
    }

    #[test]
    fn visible_index_of_empty() {
        let mirror: [bool; 0] = [];
        assert_eq!(visible_index_of(&mirror, 0), 0);
    }

    #[test]
    fn visible_index_of_all_virtual() {
        let mirror = [false, false, false];
        assert_eq!(visible_index_of(&mirror, 0), 0);
        assert_eq!(visible_index_of(&mirror, 1), 0);
        assert_eq!(visible_index_of(&mirror, 3), 0);
    }

    #[test]
    fn visible_index_of_all_events() {
        let mirror = [true, true, true, true];
        assert_eq!(visible_index_of(&mirror, 0), 0);
        assert_eq!(visible_index_of(&mirror, 2), 2);
        assert_eq!(visible_index_of(&mirror, 4), 4);
    }

    #[test]
    fn visible_len_counts_events_only() {
        assert_eq!(visible_len(&[]), 0);
        assert_eq!(visible_len(&[false, false]), 0);
        assert_eq!(visible_len(&[true, false, true, false, true]), 3);
        assert_eq!(visible_len(&[true, true, true]), 3);
    }

    // ---------------------------------------------------------------------
    // RoomListService state mapper — guards the u8 protocol encoding the
    // C++ side decodes into `tesseract::RoomListState`. If matrix-sdk-ui
    // adds a variant, the exhaustive match below stops compiling and we
    // get a clear signal to extend the C++ enum in lock-step.
    // ---------------------------------------------------------------------

    #[test]
    fn room_list_state_code_maps_every_variant() {
        use matrix_sdk_ui::room_list_service::State as S;
        assert_eq!(room_list_state_code(&S::Init), ROOM_LIST_STATE_INIT);
        assert_eq!(
            room_list_state_code(&S::SettingUp),
            ROOM_LIST_STATE_SETTING_UP
        );
        assert_eq!(
            room_list_state_code(&S::Recovering),
            ROOM_LIST_STATE_RECOVERING
        );
        assert_eq!(room_list_state_code(&S::Running), ROOM_LIST_STATE_RUNNING);
        assert_eq!(
            room_list_state_code(&S::Error {
                from: Box::new(S::Running)
            }),
            ROOM_LIST_STATE_ERROR,
        );
        assert_eq!(
            room_list_state_code(&S::Terminated {
                from: Box::new(S::Running)
            }),
            ROOM_LIST_STATE_TERMINATED,
        );
    }

    // ---------------------------------------------------------------------
    // MSC3245 — voice message parsing.
    //
    // These tests verify that the `unstable-msc3245-v1-compat` feature is
    // active on the linked ruma so the dispatcher in `timeline_item_to_ffi`
    // can read `audio.voice` / `audio.audio`. Regression guard: if a future
    // dep bump drops the feature, the `voice`/`audio` fields disappear and
    // these tests stop compiling.
    // ---------------------------------------------------------------------

    #[test]
    fn audio_event_with_voice_marker_parses_msc3245_fields() {
        use matrix_sdk::ruma::events::room::message::AudioMessageEventContent;
        let json = serde_json::json!({
            "body": "Voice message",
            "msgtype": "m.audio",
            "url": "mxc://example.org/abc123",
            "info": { "mimetype": "audio/ogg", "size": 12345, "duration": 4200 },
            "org.matrix.msc3245.voice": {},
            "org.matrix.msc1767.audio": {
                "duration": 4200,
                "waveform": [0, 256, 512, 1024, 512, 256, 0]
            }
        });
        let content: AudioMessageEventContent =
            serde_json::from_value(json).expect("AudioMessageEventContent deserialises");
        assert!(content.voice.is_some(), "voice marker must round-trip");
        let block = content.audio.as_ref().expect("audio details block present");
        assert_eq!(block.duration.as_millis() as u64, 4200);
        assert_eq!(block.waveform.len(), 7);
        let max = block
            .waveform
            .iter()
            .map(|a| u64::from(a.get()))
            .max()
            .unwrap_or(0);
        assert_eq!(max, 1024);
        assert_eq!(
            content
                .info
                .as_deref()
                .and_then(|i| i.mimetype.clone())
                .as_deref(),
            Some("audio/ogg")
        );
    }

    #[test]
    fn audio_event_without_voice_marker_has_no_voice() {
        use matrix_sdk::ruma::events::room::message::AudioMessageEventContent;
        let json = serde_json::json!({
            "body": "song.mp3",
            "msgtype": "m.audio",
            "url": "mxc://example.org/song",
            "info": { "mimetype": "audio/mpeg", "size": 4_400_000 }
        });
        let content: AudioMessageEventContent =
            serde_json::from_value(json).expect("AudioMessageEventContent deserialises");
        assert!(
            content.voice.is_none(),
            "plain audio must not carry the voice marker"
        );
        assert!(
            content.audio.is_none(),
            "plain audio carries no MSC1767 details"
        );
    }

    #[test]
    fn unstable_amplitude_saturates_above_max() {
        use matrix_sdk::ruma::events::room::message::UnstableAmplitude;
        // Sender out-of-spec value > 1024 must clamp to 1024 (the spec ceiling).
        let amp = UnstableAmplitude::new(9999);
        assert_eq!(u64::from(amp.get()), 1024);
    }

    #[test]
    fn send_reply_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_reply(
            "!room:example.com",
            "$event:example.com",
            "reply body",
            "",
            "",
        );
        assert!(!r.ok);
    }

    #[test]
    fn send_reply_invalid_room_id() {
        let c = ClientFfi::new();
        let r = c.send_reply("not-a-room-id", "$event:example.com", "reply body", "", "");
        assert!(!r.ok);
    }

    #[test]
    fn thread_relation_message_shape() {
        let root: matrix_sdk::ruma::OwnedEventId = "$root:server".parse().unwrap();
        let content = build_thread_message_content("body", "", root, None);
        let val = serde_json::to_value(&content).unwrap();
        assert_eq!(val["msgtype"], "m.text");
        assert_eq!(val["body"], "body");
        assert_eq!(val["m.relates_to"]["rel_type"], "m.thread");
        assert_eq!(val["m.relates_to"]["event_id"], "$root:server");
        // No explicit in-thread reply target: fall back to the root and flag it.
        assert_eq!(
            val["m.relates_to"]["m.in_reply_to"]["event_id"],
            "$root:server"
        );
        assert_eq!(val["m.relates_to"]["is_falling_back"], true);
    }

    #[test]
    fn thread_relation_reply_shape() {
        let root: matrix_sdk::ruma::OwnedEventId = "$root:server".parse().unwrap();
        let reply: matrix_sdk::ruma::OwnedEventId = "$reply:server".parse().unwrap();
        let content = build_thread_message_content("body", "", root, Some(reply));
        let val = serde_json::to_value(&content).unwrap();
        assert_eq!(val["m.relates_to"]["rel_type"], "m.thread");
        assert_eq!(val["m.relates_to"]["event_id"], "$root:server");
        assert_eq!(
            val["m.relates_to"]["m.in_reply_to"]["event_id"],
            "$reply:server"
        );
        // A real in-thread reply is not a fallback (ruma serializes the
        // default `false` as omission).
        assert!(val["m.relates_to"]["is_falling_back"].is_null());
    }

    #[test]
    fn send_thread_message_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_thread_message("!room:server", "$root:server", "hi", "", "");
        assert!(!r.ok);
    }

    #[test]
    fn send_thread_reply_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_thread_reply(
            "!room:server",
            "$root:server",
            "$reply:server",
            "hi",
            "",
            "",
        );
        assert!(!r.ok);
    }

    #[test]
    fn send_edit_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_edit(
            "!room:example.com",
            "$event:example.com",
            "new body",
            "",
            "",
        );
        assert!(!r.ok);
    }

    #[test]
    fn send_edit_invalid_room_id() {
        let c = ClientFfi::new();
        let r = c.send_edit("not-a-room-id", "$event:example.com", "new body", "", "");
        assert!(!r.ok);
    }

    #[test]
    fn send_caption_edit_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_caption_edit("!room:example.com", "$event:example.com", "new caption", "");
        assert!(!r.ok);
    }

    #[test]
    fn send_caption_edit_invalid_room_id() {
        let c = ClientFfi::new();
        let r = c.send_caption_edit("not-a-room-id", "$event:example.com", "new caption", "");
        assert!(!r.ok);
    }

    #[test]
    fn load_prefs_returns_empty_object_when_not_logged_in() {
        let c = ClientFfi::new();
        assert_eq!(c.load_prefs(), "{}");
    }

    #[test]
    fn prefs_save_failure_is_reported_once_per_streak() {
        let o = PrefsSaveOrder::default();
        assert!(o.note_result(true));
        assert!(!o.note_result(true));
        assert!(!o.note_result(false));
        assert!(o.note_result(true));
    }

    #[test]
    fn save_prefs_is_noop_when_not_logged_in() {
        let c = ClientFfi::new();
        c.save_prefs("{\"last_room\":\"!r:example.com\"}");
    }

    #[test]
    fn register_pusher_fails_when_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.register_pusher(
            "key",
            "im.gnomos.tesseract",
            "Tesseract",
            "My Device",
            "https://push.example.com/up",
            "en",
        );
        assert!(!r.ok);
        assert_eq!(r.message, "not logged in");
    }

    #[test]
    fn remove_pusher_fails_when_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.remove_pusher("key", "im.gnomos.tesseract");
        assert!(!r.ok);
        assert_eq!(r.message, "not logged in");
    }

    #[test]
    fn send_audio_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_audio("!room:server", &[], "audio/ogg", "voice.ogg", "", 0, "", "");
        assert!(!r.ok);
        assert!(r.message.contains("not logged in"), "got: {}", r.message);
    }

    #[test]
    fn send_video_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.send_video(
            "!room:server",
            &[],
            "video/mp4",
            "clip.mp4",
            "",
            0,
            0,
            &[],
            0,
            0,
            0,
            "",
            "",
        );
        assert!(!r.ok);
        assert!(r.message.contains("not logged in"), "got: {}", r.message);
    }

    #[test]
    fn animated_image_content_sets_flags() {
        let val = build_animated_image_content(
            GifMedia::Plain("mxc://server/abc123".into()),
            "anim.gif",
            "", // no caption
            "",
            "image/gif",
            320,
            240,
            2048,
            "", // no reply
            "", // no thread
        );
        assert_eq!(val["msgtype"], "m.image");
        assert_eq!(val["body"], "anim.gif");
        assert_eq!(val["url"], "mxc://server/abc123");
        assert_eq!(val["org.matrix.msc4230.is_animated"], true);
        assert_eq!(val["info"]["fi.mau.gif"], true);
        assert_eq!(val["info"]["mimetype"], "image/gif");
        assert!(
            val.get("filename").is_none(),
            "no MSC2530 filename when no caption"
        );
        assert!(val.get("m.relates_to").is_none());
    }

    #[test]
    fn animated_image_content_encrypted_uses_file_block() {
        let enc = serde_json::json!({
            "url": "mxc://server/enc",
            "key": { "kty": "oct" },
            "iv": "iv",
            "hashes": { "sha256": "h" },
            "v": "v2",
        });
        let val = build_animated_image_content(
            GifMedia::Encrypted(enc.clone()),
            "anim.webp",
            "",
            "",
            "image/webp",
            320,
            240,
            2048,
            "",
            "",
        );
        // Encrypted rooms carry a `file` block, never a plaintext `url`.
        assert_eq!(val["file"], enc);
        assert!(val.get("url").is_none(), "no plaintext url when encrypted");
        assert_eq!(val["org.matrix.msc4230.is_animated"], true);
        assert_eq!(val["info"]["fi.mau.gif"], true);
        assert_eq!(val["info"]["mimetype"], "image/webp");
    }

    #[test]
    fn animated_image_content_with_caption_and_reply() {
        let val = build_animated_image_content(
            GifMedia::Plain("mxc://server/xyz".into()),
            "cat.gif",
            "Look at this",
            "",
            "image/gif",
            0,
            0,
            512,
            "$reply:server",
            "", // no thread
        );
        assert_eq!(val["body"], "Look at this");
        assert_eq!(val["filename"], "cat.gif");
        assert_eq!(
            val["m.relates_to"]["m.in_reply_to"]["event_id"],
            "$reply:server"
        );
    }

    #[test]
    fn animated_image_content_with_html_caption_carries_format_and_mentions() {
        let html = r#"<a href="https://matrix.to/#/@alice:x.org">Alice</a> <em>hi</em>"#;
        let val = build_animated_image_content(
            GifMedia::Plain("mxc://server/xyz".into()),
            "cat.gif",
            "Alice *hi*",
            html,
            "image/gif",
            0,
            0,
            512,
            "",
            "",
        );
        assert_eq!(val["body"], "Alice *hi*");
        assert_eq!(val["filename"], "cat.gif");
        assert_eq!(val["format"], "org.matrix.custom.html");
        assert_eq!(val["formatted_body"], html);
        assert_eq!(val["m.mentions"]["user_ids"][0], "@alice:x.org");
    }

    #[test]
    fn animated_image_content_without_caption_ignores_html() {
        let val = build_animated_image_content(
            GifMedia::Plain("mxc://server/xyz".into()),
            "cat.gif",
            "",
            "<b>x</b>",
            "image/gif",
            0,
            0,
            512,
            "",
            "",
        );
        assert_eq!(val["body"], "cat.gif");
        assert!(val.get("formatted_body").is_none());
        assert!(val.get("format").is_none());
        assert!(val.get("m.mentions").is_none());
    }

    #[test]
    fn animated_image_content_threaded() {
        let val = build_animated_image_content(
            GifMedia::Plain("mxc://server/abc".into()),
            "a.gif",
            "",
            "",
            "image/gif",
            1,
            1,
            10,
            "",
            "$root:server",
        );
        assert_eq!(val["m.relates_to"]["rel_type"], "m.thread");
        assert_eq!(val["m.relates_to"]["event_id"], "$root:server");
        assert_eq!(
            val["m.relates_to"]["m.in_reply_to"]["event_id"],
            "$root:server"
        );
        assert_eq!(val["m.relates_to"]["is_falling_back"], true);
    }

    #[test]
    fn animated_image_content_threaded_reply() {
        let val = build_animated_image_content(
            GifMedia::Plain("mxc://server/abc".into()),
            "a.gif",
            "",
            "",
            "image/gif",
            1,
            1,
            10,
            "$reply:server",
            "$root:server",
        );
        assert_eq!(val["m.relates_to"]["rel_type"], "m.thread");
        assert_eq!(val["m.relates_to"]["event_id"], "$root:server");
        // Explicit in-thread reply target: point at it, not the root, and no fallback flag.
        assert_eq!(
            val["m.relates_to"]["m.in_reply_to"]["event_id"],
            "$reply:server"
        );
        assert!(val["m.relates_to"]["is_falling_back"].is_null());
    }

    #[test]
    fn send_voice_rejects_empty_pcm() {
        let result = encode_voice_ogg(&[], &[], 0);
        assert!(result.is_err(), "empty PCM must be rejected");
    }

    #[test]
    fn send_voice_encodes_valid_ogg() {
        let sample_count = 48000usize;
        let samples: Vec<i16> = (0..sample_count)
            .map(|i| {
                let t = i as f64 / 48000.0;
                (f64::sin(2.0 * std::f64::consts::PI * 440.0 * t) * 16000.0) as i16
            })
            .collect();

        let waveform: Vec<u16> = vec![500; 10];
        let result = encode_voice_ogg(&samples, &waveform, 1000);
        assert!(result.is_ok(), "encoding must succeed: {:?}", result.err());
        let ogg = result.unwrap();
        assert!(ogg.starts_with(b"OggS"), "output must start with OGG magic");
        assert!(ogg.len() > 100, "output must be non-trivial");
    }

    #[test]
    fn send_voice_waveform_clamped_to_256() {
        let samples: Vec<i16> = vec![1000i16; 960];
        let big_waveform: Vec<u16> = vec![500; 512];
        let result = encode_voice_ogg(&samples, &big_waveform, 20);
        assert!(result.is_ok());
    }

    #[test]
    fn timeline_event_has_thread_fields() {
        let ev = crate::ffi::TimelineEvent {
            thread_root_id: "$root:server".to_owned(),
            is_thread_root: true,
            thread_reply_count: 3,
            thread_latest_sender_name: "Alice".to_owned(),
            thread_latest_body: "hi".to_owned(),
            thread_latest_ts: 42,
            ..Default::default()
        };
        assert!(ev.is_thread_root);
        assert_eq!(ev.thread_reply_count, 3);
        assert_eq!(ev.thread_root_id, "$root:server");
        assert_eq!(ev.thread_latest_ts, 42);
    }
}

#[cfg(test)]
mod tests_latest_event_body {
    use super::{latest_event_preview, LatestPreview};
    use matrix_sdk::latest_events::{
        LatestEventValue, LocalLatestEventValue, RemoteLatestEventValue,
    };
    use matrix_sdk::ruma::events::{
        room::message::RoomMessageEventContent, AnyMessageLikeEventContent,
    };
    use matrix_sdk::ruma::{events::AnySyncTimelineEvent, serde::Raw, MilliSecondsSinceUnixEpoch};
    use matrix_sdk::store::SerializableEventContent;

    fn remote(json: serde_json::Value) -> LatestEventValue {
        let raw = Raw::<AnySyncTimelineEvent>::from_json_string(json.to_string()).unwrap();
        LatestEventValue::Remote(RemoteLatestEventValue::from_plaintext(raw))
    }
    fn text(t: &str) -> LatestPreview {
        LatestPreview {
            kind: "text".into(),
            text: t.into(),
            sticker_url: String::new(),
            thumbnail_url: String::new(),
        }
    }
    fn media(k: &str) -> LatestPreview {
        LatestPreview {
            kind: k.into(),
            text: String::new(),
            sticker_url: String::new(),
            thumbnail_url: String::new(),
        }
    }

    #[test]
    fn none_returns_default() {
        assert_eq!(
            latest_event_preview(&LatestEventValue::None),
            LatestPreview::default()
        );
    }

    #[test]
    fn remote_invite_returns_default() {
        let v = LatestEventValue::RemoteInvite {
            event_id: None,
            inviter: None,
        };
        assert_eq!(latest_event_preview(&v), LatestPreview::default());
    }

    #[test]
    fn remote_text_plain() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": { "msgtype": "m.text", "body": "hello world" }
        }));
        assert_eq!(latest_event_preview(&v), text("hello world"));
    }

    #[test]
    fn remote_text_prefers_formatted_first_line() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": {
                "msgtype": "m.text",
                "body": "plain line one\nplain line two",
                "format": "org.matrix.custom.html",
                "formatted_body": "<p><b>bold</b> first</p><p>second para</p>"
            }
        }));
        assert_eq!(latest_event_preview(&v), text("bold first"));
    }

    #[test]
    fn remote_text_html_entities_decoded() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": {
                "msgtype": "m.text", "body": "x",
                "format": "org.matrix.custom.html",
                "formatted_body": "a &amp; b &lt;c&gt;<br>next"
            }
        }));
        assert_eq!(latest_event_preview(&v), text("a & b <c>"));
    }

    #[test]
    fn remote_text_formatted_utf8_preserved() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": {
                "msgtype": "m.text", "body": "x",
                "format": "org.matrix.custom.html",
                "formatted_body": "<p>h\u{00e9}llo \u{1f31f} w\u{00f6}rld</p><p>2</p>"
            }
        }));
        assert_eq!(latest_event_preview(&v), text("héllo 🌟 wörld"));
    }

    #[test]
    fn remote_notice_and_emote_are_text() {
        for mt in ["m.notice", "m.emote"] {
            let v = remote(serde_json::json!({
                "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
                "sender": "@a:e.com", "origin_server_ts": 1,
                "content": { "msgtype": mt, "body": "notice/emote body" }
            }));
            assert_eq!(latest_event_preview(&v), text("notice/emote body"));
        }
    }

    #[test]
    fn remote_image_kind_carries_thumbnail_url() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": { "msgtype": "m.image", "body": "f.png", "url": "mxc://e.com/x" }
        }));
        assert_eq!(
            latest_event_preview(&v),
            LatestPreview {
                kind: "image".into(),
                text: String::new(),
                sticker_url: String::new(),
                thumbnail_url: "mxc://e.com/x".into(),
            }
        );
    }

    #[test]
    fn remote_video_file_audio_kinds() {
        for (mt, kind) in [
            ("m.video", "video"),
            ("m.file", "file"),
            ("m.audio", "audio"),
        ] {
            let v = remote(serde_json::json!({
                "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
                "sender": "@a:e.com", "origin_server_ts": 1,
                "content": { "msgtype": mt, "body": "f.bin", "url": "mxc://e.com/x" }
            }));
            assert_eq!(latest_event_preview(&v), media(kind));
        }
    }

    #[test]
    fn remote_video_with_fi_mau_gif_returns_gif() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": {
                "msgtype": "m.video", "body": "tenor.mp4",
                "url": "mxc://e.com/x",
                "info": { "mimetype": "video/mp4", "fi.mau.gif": true }
            }
        }));
        assert_eq!(latest_event_preview(&v), media("gif"));
    }

    #[test]
    fn remote_video_without_fi_mau_gif_stays_video() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": {
                "msgtype": "m.video", "body": "clip.mp4",
                "url": "mxc://e.com/x",
                "info": { "mimetype": "video/mp4" }
            }
        }));
        assert_eq!(latest_event_preview(&v), media("video"));
    }

    #[test]
    fn remote_sticker_kind_and_url() {
        let v = remote(serde_json::json!({
            "type": "m.sticker", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": {
                "body": "wave",
                "url": "mxc://e.com/stick1",
                "info": { "w": 128, "h": 128, "mimetype": "image/png" }
            }
        }));
        assert_eq!(
            latest_event_preview(&v),
            LatestPreview {
                kind: "sticker".into(),
                text: String::new(),
                sticker_url: "mxc://e.com/stick1".into(),
                thumbnail_url: "mxc://e.com/stick1".into(),
            }
        );
    }

    #[test]
    fn remote_state_event_returns_default() {
        let v = remote(serde_json::json!({
            "type": "m.room.member", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "state_key": "@a:e.com", "origin_server_ts": 1,
            "content": { "membership": "join" }
        }));
        assert_eq!(latest_event_preview(&v), LatestPreview::default());
    }

    #[test]
    fn remote_empty_body_returns_default() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 1,
            "content": { "msgtype": "m.text", "body": "   " }
        }));
        assert_eq!(latest_event_preview(&v), LatestPreview::default());
    }

    #[test]
    fn local_is_sending_poll_has_question_preview() {
        use matrix_sdk::ruma::events::poll::unstable_start::UnstablePollStartEventContent;
        let new = crate::client::polls::build_poll_start(
            "Lunch?",
            &["Pizza".to_owned(), "Sushi".to_owned()],
            1,
            true,
        )
        .unwrap();
        let content = SerializableEventContent::new(
            &AnyMessageLikeEventContent::UnstablePollStart(UnstablePollStartEventContent::New(new)),
        )
        .unwrap();
        let v = LatestEventValue::LocalIsSending(LocalLatestEventValue {
            timestamp: MilliSecondsSinceUnixEpoch(ruma::uint!(0)),
            content,
        });
        let p = latest_event_preview(&v);
        assert_eq!(p.kind, "poll");
        assert_eq!(p.text, "Lunch?");
    }

    #[test]
    fn poll_permalink_preview_falls_back_without_question() {
        assert_eq!(super::poll_permalink_preview(""), "\u{1}poll");
        assert_eq!(
            super::poll_permalink_preview("Lunch?"),
            "\u{1}poll\u{1}Lunch?"
        );
    }

    #[test]
    fn local_is_sending_text() {
        let content = SerializableEventContent::new(&AnyMessageLikeEventContent::RoomMessage(
            RoomMessageEventContent::text_plain("sending\u{2026}"),
        ))
        .unwrap();
        let v = LatestEventValue::LocalIsSending(LocalLatestEventValue {
            timestamp: MilliSecondsSinceUnixEpoch(ruma::uint!(0)),
            content,
        });
        assert_eq!(latest_event_preview(&v), text("sending\u{2026}"));
    }

    #[test]
    fn local_cannot_be_sent_text() {
        let content = SerializableEventContent::new(&AnyMessageLikeEventContent::RoomMessage(
            RoomMessageEventContent::text_plain("stuck message"),
        ))
        .unwrap();
        let v = LatestEventValue::LocalCannotBeSent(LocalLatestEventValue {
            timestamp: MilliSecondsSinceUnixEpoch(ruma::uint!(0)),
            content,
        });
        assert_eq!(latest_event_preview(&v), text("stuck message"));
    }

    #[test]
    fn local_has_been_sent_text() {
        use matrix_sdk::ruma::owned_event_id;
        let content = SerializableEventContent::new(&AnyMessageLikeEventContent::RoomMessage(
            RoomMessageEventContent::text_plain("sent!"),
        ))
        .unwrap();
        let v = LatestEventValue::LocalHasBeenSent {
            event_id: owned_event_id!("$ev_sent"),
            value: LocalLatestEventValue {
                timestamp: MilliSecondsSinceUnixEpoch(ruma::uint!(0)),
                content,
            },
        };
        assert_eq!(latest_event_preview(&v), text("sent!"));
    }

    #[test]
    fn edited_plain_uses_new_content() {
        // Edit event: fallback body starts with "* "; m.new_content has the real text.
        // Preview must show the new content, not the fallback.
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 2,
            "content": {
                "msgtype": "m.text",
                "body": "* edited body",
                "m.new_content": { "msgtype": "m.text", "body": "edited body" },
                "m.relates_to": { "rel_type": "m.replace", "event_id": "$orig" }
            }
        }));
        assert_eq!(latest_event_preview(&v), text("edited body"));
    }

    #[test]
    fn edited_formatted_uses_new_content() {
        // Edit event with a formatted fallback body "* <p>edited body</p>".
        // html_first_line converts <p> to \n, making "* " the first line → returns "*".
        // The fix must read m.new_content instead.
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 2,
            "content": {
                "msgtype": "m.text",
                "body": "* edited body",
                "format": "org.matrix.custom.html",
                "formatted_body": "* <p>edited body</p>",
                "m.new_content": {
                    "msgtype": "m.text",
                    "body": "edited body",
                    "format": "org.matrix.custom.html",
                    "formatted_body": "<p>edited body</p>"
                },
                "m.relates_to": { "rel_type": "m.replace", "event_id": "$orig" }
            }
        }));
        assert_eq!(latest_event_preview(&v), text("edited body"));
    }

    fn edit_of(new_content: serde_json::Value) -> LatestEventValue {
        // A real edit repeats the message's fields at the top level as the
        // fallback for clients that ignore edits, so the event parses as media.
        let mut content = new_content.clone();
        content["body"] = serde_json::json!("* edited");
        content["m.new_content"] = new_content;
        content["m.relates_to"] =
            serde_json::json!({ "rel_type": "m.replace", "event_id": "$orig" });
        remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 2,
            "content": content
        }))
    }

    #[test]
    fn edited_image_keeps_its_preview() {
        // A caption edit of a picture: the room-list preview used to go blank.
        let v = edit_of(serde_json::json!({
            "msgtype": "m.image", "body": "new caption", "url": "mxc://e.com/img"
        }));
        let p = latest_event_preview(&v);
        assert_eq!(p.kind, "image");
        assert_eq!(p.thumbnail_url, "mxc://e.com/img");
    }

    #[test]
    fn edited_file_audio_video_keep_their_preview() {
        for (msgtype, kind) in [
            ("m.file", "file"),
            ("m.audio", "audio"),
            ("m.video", "video"),
        ] {
            let v = edit_of(serde_json::json!({
                "msgtype": msgtype, "body": "caption", "url": "mxc://e.com/x"
            }));
            assert_eq!(latest_event_preview(&v), media(kind), "{msgtype}");
        }
    }

    #[test]
    fn edited_gif_reads_the_flag_from_new_content() {
        // Only m.new_content marks the video as a GIF; the top-level fallback does not.
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 2,
            "content": {
                "msgtype": "m.video", "body": "* caption", "url": "mxc://e.com/x",
                "m.new_content": {
                    "msgtype": "m.video", "body": "caption", "url": "mxc://e.com/x",
                    "info": { "fi.mau.gif": true }
                },
                "m.relates_to": { "rel_type": "m.replace", "event_id": "$orig" }
            }
        }));
        assert_eq!(latest_event_preview(&v), media("gif"));
    }

    #[test]
    fn edited_notice_uses_new_content() {
        let v = remote(serde_json::json!({
            "type": "m.room.message", "event_id": "$e", "room_id": "!r:e.com",
            "sender": "@a:e.com", "origin_server_ts": 2,
            "content": {
                "msgtype": "m.notice",
                "body": "* edited notice",
                "m.new_content": { "msgtype": "m.notice", "body": "edited notice" },
                "m.relates_to": { "rel_type": "m.replace", "event_id": "$orig" }
            }
        }));
        assert_eq!(latest_event_preview(&v), text("edited notice"));
    }
}

#[cfg(test)]
mod tests_pinned_event_edit_body {
    use super::latest_valid_edit_body;

    fn replacement(sender: &str, ts: u64, event_id: &str, new_body: &str) -> serde_json::Value {
        serde_json::json!({
            "type": "m.room.message", "event_id": event_id, "room_id": "!r:e.com",
            "sender": sender, "origin_server_ts": ts,
            "content": {
                "msgtype": "m.text",
                "body": format!("* {new_body}"),
                "m.new_content": { "msgtype": "m.text", "body": new_body },
                "m.relates_to": { "rel_type": "m.replace", "event_id": "$orig" }
            }
        })
    }

    #[test]
    fn no_relations_returns_none() {
        assert_eq!(latest_valid_edit_body(&[], "$orig", "@a:e.com"), None);
    }

    #[test]
    fn single_valid_edit_returns_new_body() {
        let relations = [replacement("@a:e.com", 2, "$e1", "edited body")];
        assert_eq!(
            latest_valid_edit_body(&relations, "$orig", "@a:e.com"),
            Some("edited body".to_owned())
        );
    }

    #[test]
    fn edit_from_different_sender_ignored() {
        let relations = [replacement("@mallory:e.com", 2, "$e1", "not my edit")];
        assert_eq!(
            latest_valid_edit_body(&relations, "$orig", "@a:e.com"),
            None
        );
    }

    #[test]
    fn edit_targeting_different_event_ignored() {
        let mut edit = replacement("@a:e.com", 2, "$e1", "wrong target");
        edit["content"]["m.relates_to"]["event_id"] = serde_json::json!("$other");
        let relations = [edit];
        assert_eq!(
            latest_valid_edit_body(&relations, "$orig", "@a:e.com"),
            None
        );
    }

    #[test]
    fn multiple_edits_latest_timestamp_wins() {
        let relations = [
            replacement("@a:e.com", 2, "$e1", "first edit"),
            replacement("@a:e.com", 5, "$e2", "second edit"),
            replacement("@a:e.com", 3, "$e3", "third edit"),
        ];
        assert_eq!(
            latest_valid_edit_body(&relations, "$orig", "@a:e.com"),
            Some("second edit".to_owned())
        );
    }

    #[test]
    fn non_replace_relation_ignored() {
        let mut edit = replacement("@a:e.com", 2, "$e1", "annotation");
        edit["content"]["m.relates_to"]["rel_type"] = serde_json::json!("m.annotation");
        let relations = [edit];
        assert_eq!(
            latest_valid_edit_body(&relations, "$orig", "@a:e.com"),
            None
        );
    }
}

#[cfg(test)]
mod location_tests {
    use super::parse_geo_uri;

    #[test]
    fn parse_geo_uri_standard() {
        let r = parse_geo_uri("geo:51.5,-0.1");
        assert_eq!(r, Some((51.5, -0.1)));
    }

    #[test]
    fn parse_geo_uri_with_altitude() {
        let r = parse_geo_uri("geo:51.5,-0.1,0");
        assert_eq!(r, Some((51.5, -0.1)));
    }

    #[test]
    fn parse_geo_uri_with_uncertainty() {
        let r = parse_geo_uri("geo:51.5,-0.1;u=35");
        assert_eq!(r, Some((51.5, -0.1)));
    }

    #[test]
    fn parse_geo_uri_malformed() {
        assert_eq!(parse_geo_uri("not-a-geo-uri"), None);
        assert_eq!(parse_geo_uri("geo:"), None);
        assert_eq!(parse_geo_uri("geo:abc,def"), None);
    }

    #[test]
    fn image_info_thumbnail_source_round_trips_plain_uri() {
        use matrix_sdk::ruma::events::room::message::ImageMessageEventContent;
        let json = serde_json::json!({
            "body": "photo.jpg",
            "msgtype": "m.image",
            "url": "mxc://example.org/full",
            "info": {
                "w": 1920, "h": 1080, "mimetype": "image/jpeg",
                "thumbnail_url": "mxc://example.org/thumb",
                "thumbnail_info": { "w": 320, "h": 200, "mimetype": "image/jpeg" }
            }
        });
        let content: ImageMessageEventContent = serde_json::from_value(json).expect("deserialises");
        let thumb_src = content
            .info
            .as_ref()
            .and_then(|info| info.thumbnail_source.as_ref());
        assert!(
            thumb_src.is_some(),
            "thumbnail_source must be populated from thumbnail_url"
        );
        match thumb_src.unwrap() {
            matrix_sdk::ruma::events::room::MediaSource::Plain(uri) => {
                assert_eq!(uri.to_string(), "mxc://example.org/thumb");
            }
            _ => panic!("expected Plain MediaSource"),
        }
    }

    #[test]
    fn image_info_without_thumbnail_has_none_thumbnail_source() {
        use matrix_sdk::ruma::events::room::message::ImageMessageEventContent;
        let json = serde_json::json!({
            "body": "photo.jpg",
            "msgtype": "m.image",
            "url": "mxc://example.org/full",
            "info": { "w": 800, "h": 600, "mimetype": "image/png" }
        });
        let content: ImageMessageEventContent = serde_json::from_value(json).expect("deserialises");
        let thumb_src = content
            .info
            .as_ref()
            .and_then(|info| info.thumbnail_source.as_ref());
        assert!(thumb_src.is_none(), "no thumbnail → None");
    }
}

#[cfg(test)]
mod server_info_tests {
    use super::*;

    #[test]
    fn get_server_info_no_client_returns_empty() {
        let ffi = ClientFfi::new();
        assert!(!ffi.get_server_info().ok);
    }
}

#[cfg(test)]
mod uia_fallback_url_tests {
    use super::{build_uia_fallback_url, urlencoding_encode_segment};

    #[test]
    fn builds_spec_compliant_url() {
        let url =
            build_uia_fallback_url("https://matrix-client.matrix.org", "m.login.sso", "abc123");
        assert_eq!(
            url,
            "https://matrix-client.matrix.org/_matrix/client/v3/auth/m.login.sso/fallback/web?session=abc123",
        );
    }

    #[test]
    fn trims_trailing_slash_on_homeserver() {
        let url = build_uia_fallback_url("https://matrix.example.org/", "m.login.password", "s");
        assert!(url.starts_with("https://matrix.example.org/_matrix/client/v3/auth/"));
        assert!(!url.contains("//_matrix"));
    }

    #[test]
    fn percent_encodes_session_special_chars() {
        let url = build_uia_fallback_url("https://h", "m.login.password", "with space&plus+slash/");
        assert!(url.ends_with("session=with%20space%26plus%2Bslash%2F"));
    }

    #[test]
    fn encode_segment_keeps_unreserved() {
        assert_eq!(urlencoding_encode_segment("AZaz09-_.~"), "AZaz09-_.~");
    }
}

#[cfg(test)]
mod set_presence_tests {
    use super::ClientFfi;

    #[test]
    fn valid_state_bytes_pass_validation() {
        // No client → "not logged in", but the state byte is accepted.
        let ffi = ClientFfi::new();
        for byte in [1u8, 2, 3] {
            let r = ffi.set_presence(byte);
            assert!(!r.ok, "no client → must fail");
            assert_eq!(
                r.message, "not logged in",
                "byte {byte} should pass validation"
            );
        }
    }

    #[test]
    fn unknown_state_byte_is_rejected() {
        let ffi = ClientFfi::new();
        for byte in [0u8, 4, 5, 255] {
            let r = ffi.set_presence(byte);
            assert!(!r.ok);
            assert!(
                r.message.starts_with("invalid presence state"),
                "byte {byte} message was {:?}",
                r.message
            );
        }
    }
}

#[cfg(test)]
mod thread_timeline_tests {
    use super::ClientFfi;

    #[test]
    fn subscribe_thread_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.subscribe_thread("!room:server", "$root:server");
        assert!(!r.ok);
    }

    #[test]
    fn paginate_thread_back_not_subscribed() {
        let c = ClientFfi::new();
        let r = c.paginate_thread_back("!room:server", "$root:server", 20);
        assert!(!r.ok);
    }
}

#[cfg(test)]
mod utd_message_tests {
    use super::utd_message_for_cause;
    use matrix_sdk_base::crypto::types::events::UtdCause;

    #[test]
    fn every_known_cause_has_a_padlock_message() {
        // Every UtdCause variant should map to a non-empty single-line
        // string that starts with the padlock glyph so the row is
        // visually recognisable as a crypto-failure.
        for cause in [
            UtdCause::Unknown,
            UtdCause::SentBeforeWeJoined,
            UtdCause::VerificationViolation,
            UtdCause::UnsignedDevice,
            UtdCause::UnknownDevice,
            UtdCause::HistoricalMessageAndBackupIsDisabled,
            UtdCause::WithheldForUnverifiedOrInsecureDevice,
            UtdCause::WithheldBySender,
            UtdCause::HistoricalMessageAndDeviceIsUnverified,
        ] {
            let m = utd_message_for_cause(cause);
            assert!(!m.is_empty(), "cause {cause:?} had empty message");
            assert!(
                m.starts_with("\u{1}utd_"),
                "cause {cause:?} message {m:?} should be a utd_ code"
            );
            assert!(
                !m.contains('\n'),
                "cause {cause:?} message {m:?} must be single line"
            );
        }
    }
}

#[cfg(test)]
mod presence_polling_tests {
    use super::is_presence_forbidden;
    use matrix_sdk::ruma::api::error::ErrorKind;

    #[test]
    fn forbidden_kind_is_detected() {
        assert!(is_presence_forbidden(Some(&ErrorKind::Forbidden)));
    }

    #[test]
    fn other_kinds_are_not_forbidden() {
        for k in [
            ErrorKind::NotFound,
            ErrorKind::Unknown,
            ErrorKind::Unrecognized,
        ] {
            assert!(!is_presence_forbidden(Some(&k)));
        }
    }

    #[test]
    fn none_is_not_forbidden() {
        // Network errors / non-matrix-API errors surface as None — must
        // not be treated as a permanent stop.
        assert!(!is_presence_forbidden(None));
    }
}

#[cfg(test)]
mod thread_list_tests {
    use super::ClientFfi;

    #[test]
    fn subscribe_room_threads_not_logged_in() {
        let c = ClientFfi::new();
        let r = c.subscribe_room_threads("!room:server");
        assert!(!r.ok);
    }

    #[test]
    fn list_room_threads_empty_when_not_subscribed() {
        let c = ClientFfi::new();
        assert!(c.list_room_threads("!room:server").is_empty());
    }

    #[test]
    fn thread_info_default_shape() {
        let ti = crate::ffi::ThreadInfo {
            root_event_id: "$root:server".to_owned(),
            num_replies: 4,
            ..Default::default()
        };
        assert_eq!(ti.root_event_id, "$root:server");
        assert_eq!(ti.num_replies, 4);
        assert!(ti.latest_event_id.is_empty());
    }
}

#[cfg(test)]
mod html_preview_tests {
    use super::{html_first_line, strip_plain_reply_fallback};

    #[test]
    fn reply_fallback_in_html_is_not_the_preview() {
        let html = "<mx-reply><blockquote>quoted text</blockquote></mx-reply>The answer";
        assert_eq!(html_first_line(html), "The answer");
    }

    #[test]
    fn script_and_style_bodies_are_dropped() {
        assert_eq!(html_first_line("<script>alert(1)</script>Hi"), "Hi");
        assert_eq!(html_first_line("<style>p{color:red}</style>Hi"), "Hi");
    }

    #[test]
    fn spoiler_text_is_hidden_including_nested_spans() {
        let html = r#"a <span data-mx-spoiler="">secret <span>deeper</span> more</span> b"#;
        assert_eq!(html_first_line(html), "a  b");
    }

    #[test]
    fn a_greater_than_inside_a_quoted_attribute_does_not_end_the_tag() {
        let html = r#"<a title="x>y" href="https://example.org">link</a>"#;
        assert_eq!(html_first_line(html), "link");
    }

    #[test]
    fn an_apostrophe_outside_a_value_does_not_swallow_the_message() {
        let html = "<a title=it's>link</a> and the rest";
        assert_eq!(html_first_line(html), "link and the rest");
    }

    #[test]
    fn only_a_real_spoiler_attribute_hides_text() {
        // The words inside another attribute's value are not the attribute.
        assert_eq!(
            html_first_line(r#"<span title="data-mx-spoiler">shown</span>"#),
            "shown"
        );
        // A bare attribute, with or without a value, hides the span.
        assert_eq!(
            html_first_line("a <span data-mx-spoiler>x</span> b"),
            "a  b"
        );
        assert_eq!(
            html_first_line(r#"a <SPAN DATA-MX-SPOILER="why">x</SPAN> b"#),
            "a  b"
        );
    }

    #[test]
    fn has_attribute_reads_attribute_names_only() {
        use super::has_attribute;
        assert!(has_attribute("span data-mx-spoiler", "data-mx-spoiler"));
        assert!(has_attribute(
            "span class=\"a b\" data-mx-spoiler=\"r\"",
            "data-mx-spoiler"
        ));
        assert!(has_attribute(
            "span class=a  data-mx-spoiler",
            "data-mx-spoiler"
        ));
        assert!(!has_attribute(
            "span title=\"x data-mx-spoiler y\"",
            "data-mx-spoiler"
        ));
        assert!(!has_attribute(
            "span title=data-mx-spoiler",
            "data-mx-spoiler"
        ));
        assert!(!has_attribute("span", "data-mx-spoiler"));
    }

    #[test]
    fn breaks_still_separate_lines() {
        assert_eq!(html_first_line("<p>one</p><p>two</p>"), "one");
    }

    #[test]
    fn plain_reply_fallback_is_removed_from_the_body() {
        let body = "> <@alice:x> quoted\n\nThe reply";
        assert_eq!(strip_plain_reply_fallback(body), "The reply");
        assert_eq!(strip_plain_reply_fallback("plain text"), "plain text");
        // A quote that is not a reply fallback (no blank line after it) stays.
        assert_eq!(
            strip_plain_reply_fallback("> quoted\nnext"),
            "> quoted\nnext"
        );
        // A user's own blockquote followed by a blank line is not a fallback.
        assert_eq!(
            strip_plain_reply_fallback("> some quote\n\nmy comment"),
            "> some quote\n\nmy comment"
        );
    }
}

#[cfg(test)]
mod forward_preview_tests {
    use super::{forwarded_local_msgtype, preview_event};
    use matrix_sdk::ruma::events::room::message::MessageType;
    use matrix_sdk::ruma::events::{
        AnyMessageLikeEventContent, AnySyncMessageLikeEvent, AnySyncTimelineEvent,
    };
    use matrix_sdk::ruma::serde::Raw;
    use matrix_sdk::store::SerializableEventContent;
    use serde_json::{json, Value};

    const KEY: &str = "org.matrix.msc4553.forwarded";

    fn forward_content() -> Value {
        json!({
            "msgtype": "m.text",
            "body": "Forwarded from Bob - view original message: https://matrix.to/#/x\nhello",
            KEY: { "content": { "msgtype": "m.emote", "body": "waves",
                                "m.relates_to": { "rel_type": "m.replace", "event_id": "$x" } },
                   "sender": "@bob:other.org" }
        })
    }

    fn body_of(event: AnySyncTimelineEvent) -> (String, bool) {
        let AnySyncTimelineEvent::MessageLike(AnySyncMessageLikeEvent::RoomMessage(ev)) = event
        else {
            panic!("not a message");
        };
        let orig = ev.as_original().unwrap();
        (
            orig.content.body().to_owned(),
            orig.content.relates_to.is_some(),
        )
    }

    #[test]
    fn a_pinned_preview_drops_the_quoted_reply() {
        use matrix_sdk::ruma::events::room::message::{MessageType, TextMessageEventContent};
        let msg = MessageType::Text(TextMessageEventContent::plain("> <@a:x> quoted\n\nanswer"));
        assert_eq!(super::message_type_preview(&msg), "answer");
    }

    #[test]
    fn a_forward_previews_the_forwarded_content() {
        let raw = Raw::<AnySyncTimelineEvent>::from_json_string(
            json!({ "type": "m.room.message", "event_id": "$e", "sender": "@alice:x",
                    "origin_server_ts": 1, "content": forward_content() })
            .to_string(),
        )
        .unwrap();
        let (body, has_relation) = body_of(preview_event(&raw).unwrap());
        assert_eq!(body, "waves");
        assert!(!has_relation);
    }

    #[test]
    fn an_ordinary_message_previews_as_before() {
        let raw = Raw::<AnySyncTimelineEvent>::from_json_string(
            json!({ "type": "m.room.message", "event_id": "$e", "sender": "@alice:x",
                    "origin_server_ts": 1, "content": { "msgtype": "m.text", "body": "hi" } })
            .to_string(),
        )
        .unwrap();
        assert_eq!(body_of(preview_event(&raw).unwrap()).0, "hi");
    }

    #[test]
    fn a_local_forward_uses_the_forwarded_message_type() {
        let raw =
            Raw::<AnyMessageLikeEventContent>::from_json_string(forward_content().to_string())
                .unwrap();
        let local = SerializableEventContent::from_raw(raw, "m.room.message".to_owned());
        let Some(MessageType::Emote(e)) = forwarded_local_msgtype(&local) else {
            panic!("expected the forwarded emote");
        };
        assert_eq!(e.body, "waves");

        let plain = Raw::<AnyMessageLikeEventContent>::from_json_string(
            json!({ "msgtype": "m.text", "body": "hi" }).to_string(),
        )
        .unwrap();
        let local = SerializableEventContent::from_raw(plain, "m.room.message".to_owned());
        assert!(forwarded_local_msgtype(&local).is_none());
    }
}
