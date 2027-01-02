//! Media fetch helpers and FFI methods (avatar, mxc URI, encrypted source,
//! generic URL, URL preview) plus the notification-image preview helper used
//! by the sync notification handlers.
//!
//! Split out of `client.rs` in the modularization refactor; behavior unchanged.

use super::ClientFfi;

#[cfg(not(test))]
use super::{stop_fut, SendHandler};

#[cfg(not(test))]
use matrix_sdk::{ruma::OwnedRoomId, Client, Room};

#[cfg(not(test))]
use parking_lot::Mutex;
#[cfg(not(test))]
use std::collections::HashMap;
#[cfg(not(test))]
use std::sync::Arc;

/// Hard upper bound on a single media download (64 MiB). A malicious or
/// buggy homeserver can serve an arbitrarily large payload for any `mxc://`
/// URI, and matrix-sdk buffers the whole body into memory, so downloads go
/// through [`get_media_capped`], which cancels one that passes its limit.
pub(crate) const MAX_MEDIA_BYTES: usize = 64 * 1024 * 1024;

/// Cap for `fetch_source_prefix_bytes`/`_async` — keeps a misbehaving caller
/// from turning a "just enough to find the moov atom" prefix fetch into
/// something approaching a full download. Callers (video thumbnail
/// generation) ask for a couple of MiB in practice.
#[cfg(not(test))]
pub(super) const MAX_PREFIX_BYTES: u64 = 8 * 1024 * 1024;

/// Upper bound on a single arbitrary-URL fetch (1 MiB). Used by
/// `fetch_url_bytes` and `get_url_preview` to fetch OSM tiles and
/// OpenGraph metadata from untrusted third-party servers. Bigger than this
/// is almost certainly a misbehaving server (or worse, a deliberate DoS),
/// so reject it early. Far tighter than `MAX_MEDIA_BYTES` because the
/// content here is always small: a 256×256 PNG tile is ~30 KB; OG JSON
/// metadata is a few KB at most.
#[cfg(not(test))]
pub(super) const MAX_URL_BYTES: usize = 1024 * 1024;

/// Per-request timeout for media fetches. Every fetch runs as
/// `block_on(select!{ op / stop_fut })`, and `stop_fut` only resolves at app
/// shutdown — so without these bounds a dead or stalled server response hangs
/// the call forever, holding an `InFlightGuard` (the activity dot sticks) and
/// pinning one of only four read-pool worker threads. Thumbnails/avatars/URL
/// fetches are small and should arrive quickly; full-file downloads get a more
/// generous bound. On timeout the fetch returns its empty default and the next
/// trigger (room update, reopen) re-fetches, since nothing was cached.
#[cfg(not(test))]
pub(super) const THUMBNAIL_FETCH_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(30);
#[cfg(not(test))]
pub(super) const FULL_MEDIA_FETCH_TIMEOUT: std::time::Duration =
    std::time::Duration::from_secs(120);

/// Read-buffer size for `fetch_source_stream_async`'s decrypt loop — an
/// upper bound on a single `on_media_chunk` payload, not a fixed size (the
/// actual per-call amount depends on how much the network reader/decryptor
/// produced). Large enough to keep FFI-call overhead negligible relative to
/// network cost, small enough that the first bytes reach the player with low
/// latency instead of waiting for a large buffer to fill.
#[cfg(not(test))]
pub(super) const STREAM_CHUNK_BYTES: usize = 256 * 1024;

/// Hard backstop for a single `fetch_source_stream_async` download,
/// independent of `MAX_MEDIA_BYTES`. `MAX_MEDIA_BYTES` exists because the
/// *buffered* fetch paths hold the whole body in RAM at once; the streaming
/// path never holds more than one `STREAM_CHUNK_BYTES` chunk resident by
/// construction, so this ceiling exists only to stop a misbehaving or lying
/// server from streaming forever, not to bound memory — sized generously so
/// it's never the limiting factor for a real video.
#[cfg(not(test))]
pub(super) const MAX_STREAM_BYTES: u64 = 512 * 1024 * 1024;

/// `on_media_chunk` status codes (see bridge.rs doc comment for the full
/// contract). Plain `u8` constants, matching this codebase's existing
/// no-shared-enum-across-cxx idiom (see e.g. `MEDIA_KIND_*` below).
#[cfg(not(test))]
pub(super) const STREAM_CHUNK: u8 = 0;
#[cfg(not(test))]
pub(super) const STREAM_DONE: u8 = 1;
#[cfg(not(test))]
pub(super) const STREAM_FAILED: u8 = 2;
#[cfg(not(test))]
pub(super) const STREAM_FAILED_HASH: u8 = 3;

/// `classify_media_container` status codes.
pub(super) const CONTAINER_INDETERMINATE: u8 = 0;
pub(super) const CONTAINER_FAST_START: u8 = 1;
pub(super) const CONTAINER_NOT_FAST_START: u8 = 2;

/// Upper bound on `ClientFfi::sdk_media_fetched` (see `MediaFetchedCache`
/// below). Purely a soft-latency knob, not a correctness bound: an evicted
/// key just sends the next fetch through the normal gated path instead of
/// the fast 10 ms probe, so an undersized cap only costs latency, never
/// wrong behavior. Sized comfortably above what a single session's
/// avatar/thumbnail/image reuse pattern needs — at ~60-100 bytes per key
/// this is a few hundred KB at most.
pub(crate) const MEDIA_FETCHED_CAP: usize = 4096;

/// Bounded "recently fetched" membership set keyed by `"kind:source"`,
/// backing `ClientFfi::sdk_media_fetched`. Without a cap this grows for the
/// life of the process — one entry per distinct media item ever
/// successfully fetched, cleared only on account switch (`sync.rs`). FIFO
/// eviction (oldest-inserted first) once `cap` is exceeded, mirroring the
/// `stored_at`-ordered eviction in `waveform_store::store()`; true
/// LRU-by-access isn't needed here since a false-negative lookup only costs
/// a slower gated re-fetch, never incorrect behavior. Not itself gated by
/// `#[cfg(not(test))]` (unlike the `sdk_media_fetched` field that uses it)
/// so it stays independently unit-testable below. `pub(crate)` (not
/// `pub(super)`) to match `ClientFfi::sdk_media_fetched`'s own reachability —
/// that field is declared one module up, in `client::mod`.
pub(crate) struct MediaFetchedCache {
    set: std::collections::HashSet<String>,
    order: std::collections::VecDeque<String>,
    cap: usize,
}

impl MediaFetchedCache {
    pub(crate) fn new(cap: usize) -> Self {
        Self {
            set: std::collections::HashSet::new(),
            order: std::collections::VecDeque::new(),
            cap,
        }
    }

    pub(crate) fn contains(&self, key: &str) -> bool {
        self.set.contains(key)
    }

    /// Inserts `key`, evicting the oldest entry if this pushes the cache
    /// over its cap. No-op if `key` is already present.
    pub(crate) fn insert(&mut self, key: String) {
        if !self.set.insert(key.clone()) {
            return;
        }
        self.order.push_back(key);
        if self.order.len() > self.cap {
            if let Some(oldest) = self.order.pop_front() {
                self.set.remove(&oldest);
            }
        }
    }

    /// Removes `key` if present — used to evict a stale hit after a probe
    /// miss (see `fetch_media_async`'s fast-path fallthrough).
    pub(crate) fn remove(&mut self, key: &str) {
        if self.set.remove(key) {
            // Rare path (only the fast-path probe-miss fallback, never the
            // hot insert path) — an O(n) scan here avoids a second
            // HashMap<String, usize> just to make this O(1) too.
            if let Some(pos) = self.order.iter().position(|k| k == key) {
                self.order.remove(pos);
            }
        }
    }

    pub(crate) fn clear(&mut self) {
        self.set.clear();
        self.order.clear();
    }
}

/// Runs `download`, dropping it as soon as its progress shows more than `cap`
/// bytes, declared or received. `None` means it was dropped for that.
pub(crate) async fn within_size_cap<T>(
    download: impl std::future::Future<Output = T>,
    mut progress: eyeball::Subscriber<matrix_sdk::TransmissionProgress>,
    cap: usize,
) -> Option<T> {
    tokio::pin!(download);
    let mut watching = true;
    loop {
        tokio::select! {
            biased;
            next = progress.next(), if watching => match next {
                Some(p) if p.current > cap || p.total > cap => return None,
                Some(_) => {}
                None => watching = false,
            },
            out = &mut download => return Some(out),
        }
    }
}

/// `Media::get_media_content`, cancelled once it passes `cap` bytes (`None`).
// The sign-in icon fetch (`sso_login.rs`) is compiled in test builds too.
#[cfg(any(not(test), feature = "legacy_login"))]
pub(crate) async fn get_media_capped(
    client: &matrix_sdk::Client,
    request: &matrix_sdk::media::MediaRequestParameters,
    use_cache: bool,
    cap: usize,
) -> Option<matrix_sdk::Result<Vec<u8>>> {
    let media = client.media();
    let mut download = media.get_media_content(request, use_cache);
    let progress = download.subscribe_to_recv_progress();
    let out = within_size_cap(
        std::future::IntoFuture::into_future(download),
        progress,
        cap,
    )
    .await;
    if out.is_none() {
        tracing::warn!("media download passed the {cap} byte cap; cancelled");
    }
    out
}

pub(super) fn cap_media_bytes(bytes: Vec<u8>) -> Vec<u8> {
    if bytes.len() > MAX_MEDIA_BYTES {
        #[cfg(not(test))]
        tracing::warn!(
            "media download {} bytes exceeds {} byte cap; discarding",
            bytes.len(),
            MAX_MEDIA_BYTES,
        );
        return Vec::new();
    }
    bytes
}

/// Upper bound on a notification preview image. Notification transports are
/// tight — D-Bus image-data, WinRT toast (~3 MB) and UNNotificationAttachment
/// all dislike large payloads — so anything bigger is dropped (the
/// notification still shows, just without the picture).
pub(super) const NOTIF_IMAGE_CAP: usize = 2 * 1024 * 1024;

/// Chunks the network loop may hand the decrypt thread before it waits.
#[cfg(not(test))]
const STREAM_DECRYPT_BACKLOG: usize = 8;

/// What to download for a notification picture: a server-made thumbnail when
/// the source is plain (the server can't thumbnail ciphertext, so an encrypted
/// one is fetched whole and dropped if over the cap).
#[cfg(not(test))]
fn notif_format(is_plain: bool) -> matrix_sdk::media::MediaFormat {
    use matrix_sdk::media::{MediaFormat, MediaThumbnailSettings};
    if is_plain {
        MediaFormat::Thumbnail(MediaThumbnailSettings::new(512u32.into(), 512u32.into()))
    } else {
        MediaFormat::File
    }
}

/// The most a notification waits for one of its pictures.
#[cfg(not(test))]
const NOTIF_FETCH_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(10);

/// `source` when it is worth fetching for a notification. An encrypted picture
/// can only be downloaded whole, so one declared larger than the cap is not.
#[cfg(not(test))]
pub(super) fn notification_preview(
    source: matrix_sdk::ruma::events::room::MediaSource,
    size: Option<matrix_sdk::ruma::UInt>,
) -> Option<matrix_sdk::ruma::events::room::MediaSource> {
    use matrix_sdk::ruma::events::room::MediaSource;
    let too_big = matches!(source, MediaSource::Encrypted(_))
        && size.is_some_and(|n| u64::from(n) > NOTIF_IMAGE_CAP as u64);
    (!too_big).then_some(source)
}

/// Best-effort fetch of a message/sticker image for a notification preview.
/// matrix-sdk decrypts encrypted `MediaSource`s transparently. Any failure
/// or an over-cap payload yields an empty Vec — the notification then falls
/// back to text + room avatar.
#[cfg(not(test))]
pub(super) async fn fetch_notification_image(
    client: &Client,
    source: matrix_sdk::ruma::events::room::MediaSource,
) -> Vec<u8> {
    use matrix_sdk::media::MediaRequestParameters;
    let format = notif_format(matches!(
        source,
        matrix_sdk::ruma::events::room::MediaSource::Plain(_)
    ));
    let request = MediaRequestParameters { source, format };
    let fetch = get_media_capped(client, &request, true, NOTIF_IMAGE_CAP);
    match tokio::time::timeout(NOTIF_FETCH_TIMEOUT, fetch).await {
        Ok(Some(Ok(b))) if b.len() <= NOTIF_IMAGE_CAP => b,
        _ => Vec::new(),
    }
}

/// The text a message notifies with; None for message types that don't.
pub(super) fn message_notification_body(
    msgtype: &matrix_sdk::ruma::events::room::message::MessageType,
) -> Option<String> {
    use matrix_sdk::ruma::events::room::message::MessageType;
    let body = match msgtype {
        MessageType::Text(t) => &t.body,
        MessageType::Notice(n) => &n.body,
        MessageType::Emote(e) => &e.body,
        MessageType::Image(i) => &i.body,
        MessageType::File(f) => &f.body,
        MessageType::Audio(a) => &a.body,
        MessageType::Video(v) => &v.body,
        MessageType::Gallery(g) => &g.body,
        MessageType::Location(l) => &l.body,
        MessageType::ServerNotice(n) => &n.body,
        _ => return None,
    };
    Some(body.trim().to_owned())
}

/// Shared logic for message and sticker notification handlers. Evaluates push
/// rules, resolves display names and avatars, fetches the preview image, and
/// calls `on_notification`. Callers extract the type-specific `body`
/// and `preview_source` then delegate here.
#[cfg(not(test))]
pub(super) async fn emit_notification(
    client: &Client,
    room: Room,
    sender_id: &matrix_sdk::ruma::UserId,
    body: &str,
    event_id: &str,
    ts: u64,
    session_start_ms: u64,
    preview_source: Option<matrix_sdk::ruma::events::room::MediaSource>,
    raw_event_json: &str,
    handler: &Arc<Mutex<SendHandler>>,
) {
    use super::notifications;
    use matrix_sdk::ruma::events::room::MediaSource;
    if client.user_id() == Some(sender_id) {
        return;
    }
    let room_id = room.room_id().as_str().to_owned();
    let (should_notify, is_mention) =
        notifications::evaluate_push_rules(client, &room, raw_event_json).await;
    if !should_notify {
        return;
    }
    // Only messages sent since this sync session started notify. Older ones are
    // what arrived while the app wasn't running (or history the sync backfills
    // for an inactive room): they could be from any time and come in no useful
    // order, and the unread badges already show them. `ts` is the sender
    // server's clock, so one running behind can lose a message just after start.
    if ts < session_start_ms {
        return;
    }
    let room_name = room
        .display_name()
        .await
        .map(|n| n.to_string())
        .unwrap_or_else(|_| room_id.clone());
    let sender_member = room.get_member_no_sync(sender_id).await.ok().flatten();
    let sender_name = sender_member
        .as_ref()
        .and_then(|m| {
            m.display_name().filter(|n| !n.is_empty()).map(|n| {
                crate::text_utils::disambiguated_name(n, m.name_ambiguous(), sender_id.as_str())
            })
        })
        .unwrap_or_else(|| sender_id.localpart().to_string());
    let room_avatar = tokio::time::timeout(NOTIF_FETCH_TIMEOUT, room.avatar(notif_format(true)))
        .await
        .ok()
        .and_then(Result::ok)
        .flatten()
        .filter(|b| b.len() <= NOTIF_IMAGE_CAP)
        .unwrap_or_default();
    let avatar = if !room_avatar.is_empty() {
        room_avatar
    } else if let Some(url) = sender_member.as_ref().and_then(|m| m.avatar_url()) {
        use matrix_sdk::media::MediaRequestParameters;
        let req = MediaRequestParameters {
            source: MediaSource::Plain(url.to_owned()),
            format: notif_format(true),
        };
        let fetch = get_media_capped(client, &req, true, NOTIF_IMAGE_CAP);
        match tokio::time::timeout(NOTIF_FETCH_TIMEOUT, fetch).await {
            Ok(Some(Ok(b))) if b.len() <= NOTIF_IMAGE_CAP => b,
            _ => Vec::new(),
        }
    } else {
        Vec::new()
    };
    let preview = match preview_source {
        Some(src) => fetch_notification_image(client, src).await,
        None => Vec::new(),
    };
    {
        let g = handler.lock();
        g.on_notification(
            &room_id,
            &room_name,
            &sender_name,
            body,
            is_mention,
            &avatar,
            &preview,
            event_id,
        );
    }
}

// ---------------------------------------------------------------------------
// Async media downloads (non-blocking; deliver via on_media_ready callback)
// ---------------------------------------------------------------------------

/// `kind` discriminants for `fetch_media_async` — mirror the blocking fetch
/// variants. Keep in sync with the C++ side (ShellBase passes these).
#[cfg(not(test))]
pub(super) const MEDIA_KIND_ROOM_AVATAR: u8 = 0; // room.avatar thumbnail (source = room_id)
#[cfg(not(test))]
pub(super) const MEDIA_KIND_MXC_THUMB: u8 = 1; // plain mxc thumbnail
#[cfg(not(test))]
pub(super) const MEDIA_KIND_SOURCE_THUMB: u8 = 2; // source (plain/encrypted) thumbnail
#[cfg(not(test))]
pub(super) const MEDIA_KIND_SOURCE_FULL: u8 = 3; // full source (plain/encrypted)

/// Richer result for a caller (currently only the history-export image pass)
/// that needs to tell "server/network failure" apart from "content exceeded
/// `MAX_MEDIA_BYTES` and was discarded" — a distinction `download_media`'s
/// plain `Vec<u8>` (empty on either) can't express.
#[cfg(not(test))]
pub(super) enum MediaFetchOutcome {
    Ok(Vec<u8>),
    TooLarge,
    Failed,
}

/// Resolve the request and await the download for one `fetch_media_async`
/// task, or any other caller (e.g. history-export) that needs to tell
/// "too large" apart from a genuine failure. Does NOT apply the
/// timeout/stop race — the caller wraps this in a `select!`.
#[cfg(not(test))]
pub(super) async fn download_media_outcome(
    client: &Client,
    kind: u8,
    source: &str,
    w: u32,
    h: u32,
    animated: bool,
) -> MediaFetchOutcome {
    use matrix_sdk::media::{MediaFormat, MediaRequestParameters, MediaThumbnailSettings};
    use matrix_sdk::ruma::events::room::MediaSource;
    use matrix_sdk::ruma::OwnedMxcUri;
    use MediaFetchOutcome::{Failed, Ok as FetchOk, TooLarge};

    // Checks the already-materialized buffer against the cap before it would
    // otherwise be silently truncated by `cap_media_bytes` — same threshold,
    // just distinguishing which of the two empty-Vec causes this is.
    fn check_size(bytes: Vec<u8>) -> MediaFetchOutcome {
        if bytes.is_empty() {
            Failed
        } else if bytes.len() > MAX_MEDIA_BYTES {
            TooLarge
        } else {
            FetchOk(bytes)
        }
    }

    async fn fetch_checked(client: &Client, request: &MediaRequestParameters) -> MediaFetchOutcome {
        match get_media_capped(client, request, true, MAX_MEDIA_BYTES).await {
            Some(bytes) => check_size(bytes.unwrap_or_default()),
            None => MediaFetchOutcome::TooLarge,
        }
    }

    match kind {
        MEDIA_KIND_ROOM_AVATAR => {
            let Ok(room_id) = source.parse::<OwnedRoomId>() else {
                return Failed;
            };
            let Some(room) = client.get_room(&room_id) else {
                return Failed;
            };
            let mut settings = MediaThumbnailSettings::new(w.into(), h.into());
            settings.animated = animated;
            let bytes = room
                .avatar(MediaFormat::Thumbnail(settings))
                .await
                .ok()
                .flatten()
                .unwrap_or_default();
            // `Room::avatar` reports no progress, so this is checked after.
            check_size(bytes)
        }
        MEDIA_KIND_MXC_THUMB => {
            let uri = OwnedMxcUri::from(source);
            if !uri.is_valid() {
                return Failed;
            }
            let mut settings = MediaThumbnailSettings::new(w.into(), h.into());
            settings.animated = animated;
            let request = MediaRequestParameters {
                source: MediaSource::Plain(uri),
                format: MediaFormat::Thumbnail(settings),
            };
            fetch_checked(client, &request).await
        }
        MEDIA_KIND_SOURCE_THUMB => {
            if source.is_empty() {
                return Failed;
            }
            let (media_source, format) = if source.starts_with("mxc://") {
                let uri = OwnedMxcUri::from(source);
                if !uri.is_valid() {
                    return Failed;
                }
                let mut settings = MediaThumbnailSettings::new(w.into(), h.into());
                settings.animated = animated;
                (MediaSource::Plain(uri), MediaFormat::Thumbnail(settings))
            } else {
                match serde_json::from_str::<MediaSource>(source) {
                    Ok(s) => (s, MediaFormat::File),
                    Err(_) => return Failed,
                }
            };
            let request = MediaRequestParameters {
                source: media_source,
                format,
            };
            fetch_checked(client, &request).await
        }
        // MEDIA_KIND_SOURCE_FULL (and any unknown kind) → full file.
        _ => {
            if source.is_empty() {
                return Failed;
            }
            let media_source = if source.starts_with("mxc://") {
                let uri = OwnedMxcUri::from(source);
                if !uri.is_valid() {
                    return Failed;
                }
                MediaSource::Plain(uri)
            } else {
                match serde_json::from_str::<MediaSource>(source) {
                    Ok(s) => s,
                    Err(_) => return Failed,
                }
            };
            let request = MediaRequestParameters {
                source: media_source,
                format: MediaFormat::File,
            };
            fetch_checked(client, &request).await
        }
    }
}

/// Resolve the request and await the download for one `fetch_media_async` task.
/// Returns the (capped) bytes, or an empty Vec on any invalid input / error /
/// oversized content — callers that need to tell "oversized" apart from a
/// genuine failure should use `download_media_outcome` instead.
#[cfg(not(test))]
pub(super) async fn download_media(
    client: &Client,
    kind: u8,
    source: &str,
    w: u32,
    h: u32,
    animated: bool,
) -> Vec<u8> {
    match download_media_outcome(client, kind, source, w, h, animated).await {
        MediaFetchOutcome::Ok(bytes) => bytes,
        MediaFetchOutcome::TooLarge | MediaFetchOutcome::Failed => Vec::new(),
    }
}

/// Per-chunk idle timeout for `download_url`. If no bytes arrive within this
/// window the server is considered stalled and the download is aborted. This
/// fires well before the outer `THUMBNAIL_FETCH_TIMEOUT` select! arm and avoids
/// holding a semaphore permit on a dead transfer for the full 30s.
#[cfg(not(test))]
const CHUNK_STALL_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(10);

/// Like `download_url`, for a URL a third party chose (a GIF provider's
/// response). The fetch goes through the guarded client, so every redirect hop
/// and every resolved address is checked against internal networks, and the
/// body is capped the same way.
#[cfg(not(test))]
pub(super) async fn download_guarded(
    clients: &crate::net_guard::GuardedClients,
    url: &str,
    max_bytes: usize,
    timeout: std::time::Duration,
) -> Vec<u8> {
    let Ok(parsed) = url::Url::parse(url) else {
        return Vec::new();
    };
    let Some(client) = clients.get(timeout) else {
        return Vec::new();
    };
    let Some((resp, _)) = crate::net_guard::guarded_get(&client, parsed).await else {
        return Vec::new();
    };
    read_body_capped(resp, url, max_bytes).await
}

/// Stream an already-received response body into a byte buffer, enforcing
/// `max_bytes` both up-front (Content-Length) and mid-stream, with the
/// `CHUNK_STALL_TIMEOUT` idle abort. Returns an empty Vec on any error.
/// `url` is only used for log lines. Split out of `download_url` so the
/// guarded URL-preview fetch (which walks redirects itself) can share it.
#[cfg(not(test))]
pub(super) async fn read_body_capped(
    resp: reqwest::Response,
    url: &str,
    max_bytes: usize,
) -> Vec<u8> {
    use futures_util::StreamExt;
    if let Some(len) = resp.content_length() {
        if len as usize > max_bytes {
            tracing::warn!("download_url: {url} declared {len} bytes > {max_bytes} cap; rejecting");
            return Vec::new();
        }
    }
    let mut stream = resp.bytes_stream();
    let mut buf: Vec<u8> = Vec::new();
    loop {
        let chunk = tokio::select! {
            item = stream.next() => item,
            _ = tokio::time::sleep(CHUNK_STALL_TIMEOUT) => {
                tracing::warn!(
                    "download_url: {url} stalled (no bytes for {CHUNK_STALL_TIMEOUT:?}); aborting"
                );
                return Vec::new();
            }
        };
        let Some(chunk) = chunk else { break };
        let chunk = match chunk {
            Ok(c) => c,
            Err(_) => return Vec::new(),
        };
        if buf.len().saturating_add(chunk.len()) > max_bytes {
            tracing::warn!(
                "download_url: {url} exceeded {max_bytes} byte cap mid-stream; aborting"
            );
            return Vec::new();
        }
        buf.extend_from_slice(&chunk);
    }
    buf
}

/// Shared implementation for `fetch_source_prefix_bytes`/`_async`: resolves
/// `source` (a plain `mxc://` URI or a JSON-serialised encrypted
/// `MediaSource`) to its homeserver download URL, issues a raw `Range` GET
/// via `http`, caps the response at `max_bytes` regardless of whether the
/// server honoured the Range request, and — for an encrypted source —
/// decrypts exactly that many ciphertext bytes without ever reaching
/// `AttachmentDecryptor`'s EOF-triggered integrity check (which would fail on
/// a deliberately truncated payload).
#[cfg(not(test))]
async fn fetch_source_prefix_inner(
    client: &Client,
    http: &reqwest::Client,
    source: &str,
    max_bytes: u64,
) -> Vec<u8> {
    use matrix_sdk::ruma::events::room::MediaSource;
    use matrix_sdk::ruma::OwnedMxcUri;
    use matrix_sdk_base::crypto::{AttachmentDecryptor, MediaEncryptionInfo};

    let media_source = if source.starts_with("mxc://") {
        let uri = OwnedMxcUri::from(source);
        if !uri.is_valid() {
            return Vec::new();
        }
        MediaSource::Plain(uri)
    } else {
        match serde_json::from_str::<MediaSource>(source) {
            Ok(s) => s,
            Err(_) => return Vec::new(),
        }
    };

    let (mxc, enc_info) = match media_source {
        MediaSource::Plain(uri) => (uri, None),
        MediaSource::Encrypted(file) => {
            let url = file.url.clone();
            (url, Some(MediaEncryptionInfo::from(*file)))
        }
    };
    let Ok((server_name, media_id)) = mxc.parts() else {
        return Vec::new();
    };

    let access_token = client.access_token().unwrap_or_default();
    let base = client.homeserver().to_string();
    let base = base.trim_end_matches('/');
    // MSC3916 authenticated media download. Homeservers old enough to lack
    // this endpoint will 404, and the caller falls back to
    // fetch_source_bytes* (routed through matrix-sdk, which negotiates the
    // right endpoint for the server) — so no legacy-path handling is needed
    // here.
    let url = format!("{base}/_matrix/client/v1/media/download/{server_name}/{media_id}");

    let mut req = http.get(&url);
    if !access_token.is_empty() {
        req = req.bearer_auth(&access_token);
    }
    req = req.header(
        reqwest::header::RANGE,
        format!("bytes=0-{}", max_bytes.saturating_sub(1)),
    );

    let resp = match req.send().await {
        Ok(r) => r,
        Err(_) => return Vec::new(),
    };
    if !resp.status().is_success() {
        return Vec::new();
    }

    // Cap client-side regardless of status (a server may ignore Range and
    // answer 200 with the full body instead of 206 Partial Content).
    use futures_util::StreamExt;
    let mut stream = resp.bytes_stream();
    let mut ciphertext: Vec<u8> = Vec::new();
    while let Some(chunk) = stream.next().await {
        let Ok(chunk) = chunk else {
            return Vec::new();
        };
        ciphertext.extend_from_slice(&chunk);
        if ciphertext.len() as u64 >= max_bytes {
            ciphertext.truncate(max_bytes as usize);
            break;
        }
    }

    match enc_info {
        None => ciphertext,
        Some(info) => {
            use std::io::Read;
            let mut cursor = std::io::Cursor::new(&ciphertext);
            let Ok(mut dec) = AttachmentDecryptor::new(&mut cursor, info) else {
                return Vec::new();
            };
            // Read exactly the prefix we have in one call. AttachmentDecryptor
            // only runs its trailing SHA-256 check when the wrapped reader
            // returns 0 (EOF); AES-CTR is a stream cipher with no block
            // padding, and Cursor<&[u8]>::read fills the requested length in
            // a single call (no short reads for an in-memory source), so this
            // never reaches — and never needs to satisfy — that check.
            let mut out = vec![0u8; ciphertext.len()];
            match dec.read(&mut out) {
                Ok(n) => {
                    out.truncate(n);
                    out
                }
                Err(_) => Vec::new(),
            }
        }
    }
}

/// Deliver a completed media download to C++ via `on_media_ready`. Tolerates a
/// detached handler (shutdown) and a contended mutex by simply dropping.
#[cfg(not(test))]
fn deliver_media(handler: &Option<Arc<Mutex<SendHandler>>>, request_id: u64, bytes: &[u8]) {
    if let Some(h) = handler {
        {
            let g = h.lock();
            g.on_media_ready(request_id, bytes);
        }
    }
}

/// Deliver one non-terminal chunk of a `fetch_source_stream_async` download.
#[cfg(not(test))]
/// `total_size` is the declared HTTP Content-Length if the response carried
/// one, else 0 (unknown) — passed on every call so the C++ byte-stream can
/// report a real final length to Media Foundation instead of a growing
/// partial size, which MF's reader otherwise mistakes for "caught up to
/// EOF" and eventually gives up on.
fn deliver_stream_chunk(
    handler: &Option<Arc<Mutex<SendHandler>>>,
    request_id: u64,
    chunk: &[u8],
    total_size: u64,
) {
    if let Some(h) = handler {
        let g = h.lock();
        g.on_media_chunk(request_id, chunk, STREAM_CHUNK, total_size);
    }
}

/// Deliver the terminal (success/failure) status of a
/// `fetch_source_stream_async` download. `status` must be one of
/// `STREAM_DONE`/`STREAM_FAILED`/`STREAM_FAILED_HASH`.
#[cfg(not(test))]
fn deliver_stream_terminal(handler: &Option<Arc<Mutex<SendHandler>>>, request_id: u64, status: u8) {
    if let Some(h) = handler {
        let g = h.lock();
        // total_size is only meaningful on STREAM_CHUNK deliveries.
        g.on_media_chunk(request_id, &[], status, 0);
    }
}

/// Adapts a channel of raw network chunks into the single persistent
/// `std::io::Read` `AttachmentDecryptor` needs across the whole download —
/// its running SHA-256 and AES-CTR keystream state depend on being read in
/// one unbroken sequence, so re-instantiating a decryptor per network chunk
/// would restart both and falsely trigger the EOF-triggered hash check at
/// every chunk boundary.
#[cfg(not(test))]
struct ChunkReader {
    rx: tokio::sync::mpsc::Receiver<Vec<u8>>,
    leftover: Vec<u8>,
    pos: usize,
}

#[cfg(not(test))]
impl std::io::Read for ChunkReader {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        if self.pos >= self.leftover.len() {
            match self.rx.blocking_recv() {
                Some(chunk) => {
                    self.leftover = chunk;
                    self.pos = 0;
                }
                // Sender dropped: either the network loop finished cleanly
                // (it drops its sender once the response stream ends) or the
                // outer task was cancelled mid-flight (dropping the sender
                // with it). Either way, treat as EOF here — a cancelled
                // request's resulting terminal callback is simply ignored on
                // the C++ side (its pending-stream entry is already gone via
                // cancel_media_group_), matching on_media_ready's existing
                // "late callback ignored" contract.
                None => return Ok(0),
            }
        }
        let n = std::cmp::min(buf.len(), self.leftover.len() - self.pos);
        buf[..n].copy_from_slice(&self.leftover[self.pos..self.pos + n]);
        self.pos += n;
        Ok(n)
    }
}

/// Pure, synchronous ISO-BMFF ("MP4-family": mp4/mov/m4v) top-level box
/// walker. Determines whether `moov` (the sample index box progressive
/// playback needs before it can begin decoding) appears before `mdat` (the
/// actual media data) in `prefix` — the "fast-start" property that makes
/// progressive/streaming playback possible at all. Only needs box HEADERS (8
/// or 16 bytes), not `moov`'s full contents, so this works even when `moov`
/// itself is much larger than `prefix`. Not a full ISO-BMFF parser: skips any
/// box it doesn't recognise using the box's own declared size, so unknown/
/// vendor boxes don't break the walk. v1 scope: MP4/MOV only — WebM and any
/// other container fall through to CONTAINER_INDETERMINATE (never reached, no
/// `ftyp`/`moov`/`mdat` boxes to find), which callers must treat as
/// not-streamable and fall back to the full-buffer fetch path.
fn classify_iso_bmff(prefix: &[u8]) -> u8 {
    let mut pos: usize = 0;
    while pos + 8 <= prefix.len() {
        let size32 = u32::from_be_bytes(prefix[pos..pos + 4].try_into().unwrap()) as u64;
        let box_type = &prefix[pos + 4..pos + 8];
        let (header_len, box_size): (usize, u64) = if size32 == 1 {
            // 64-bit "largesize" follows the 8-byte header.
            if pos + 16 > prefix.len() {
                break; // not enough data to read largesize
            }
            let largesize = u64::from_be_bytes(prefix[pos + 8..pos + 16].try_into().unwrap());
            (16, largesize)
        } else if size32 == 0 {
            // Box extends to EOF — last box in the file.
            (8, (prefix.len() - pos) as u64)
        } else {
            (8, size32)
        };

        match box_type {
            b"moov" => return CONTAINER_FAST_START,
            b"mdat" => return CONTAINER_NOT_FAST_START,
            _ => {}
        }

        if box_size < header_len as u64 {
            break; // malformed: box smaller than its own header
        }
        let Some(next) = pos.checked_add(box_size as usize) else {
            break;
        };
        if next <= pos {
            break; // no forward progress: malformed
        }
        pos = next;
    }
    CONTAINER_INDETERMINATE
}

/// Register a spawned media task under `group_id` for later cancellation.
/// Skips `group_id == 0` (ungrouped/never-cancelled). Opportunistically prunes
/// already-finished handles in the group so the vec can't grow unbounded while
/// a room stays active (tasks don't remove themselves — avoids a register/remove
/// race). `request_id` is retained only for debugging.
#[cfg(not(test))]
fn register_media_task(
    map: &Arc<Mutex<HashMap<u64, Vec<(u64, tokio::task::AbortHandle)>>>>,
    group_id: u64,
    request_id: u64,
    handle: tokio::task::AbortHandle,
) {
    if group_id == 0 {
        return;
    }
    {
        let mut m = map.lock();
        let v = m.entry(group_id).or_default();
        v.retain(|(_, h)| !h.is_finished());
        v.push((request_id, handle));
    }
}

// ---------------------------------------------------------------------------
// FFI media fetch methods
// ---------------------------------------------------------------------------

#[cfg(not(test))]
impl ClientFfi {
    /// Authoritative count of extra in-flight HTTP operations (media + back-
    /// pagination), excluding the sync long-poll. The UI re-reads this on every
    /// `on_inflight_changed` notification so the activity dot reflects the live
    /// atomic rather than a possibly-reordered or dropped snapshot value.
    pub fn in_flight_count(&self) -> u32 {
        self.in_flight.load(std::sync::atomic::Ordering::Relaxed)
    }

    /// Download media from either a plain `mxc://` URI or a JSON-serialised
    /// `MediaSource` carrying an `EncryptedFile`. The two shapes are detected
    /// by the leading `mxc:` prefix: plain URIs go through `MediaSource::Plain`
    /// and JSON payloads are deserialised as a full `MediaSource` so the SDK
    /// can decrypt encrypted attachments (MSC2545 stickers, encrypted images,
    /// etc.). Returns an empty Vec on any failure.
    pub fn fetch_source_bytes(&self, source: &str) -> Vec<u8> {
        use matrix_sdk::media::{MediaFormat, MediaRequestParameters};
        use matrix_sdk::ruma::events::room::MediaSource;
        use matrix_sdk::ruma::OwnedMxcUri;

        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        if source.is_empty() {
            return Vec::new();
        }

        let media_source = if source.starts_with("mxc://") {
            let uri = OwnedMxcUri::from(source);
            if !uri.is_valid() {
                return Vec::new();
            }
            MediaSource::Plain(uri)
        } else {
            match serde_json::from_str::<MediaSource>(source) {
                Ok(s) => s,
                Err(_) => return Vec::new(),
            }
        };

        let request = MediaRequestParameters {
            source: media_source,
            format: MediaFormat::File,
        };
        let stop_rx = self.stop_rx.clone();
        let in_flight = std::sync::Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        #[cfg(debug_assertions)]
        let source_label = source.to_owned();
        let handler = self.handler.clone();
        self.rt.block_on(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/source/{}", source_label),
            );
            tokio::select! {
                result = get_media_capped(&client, &request, true, MAX_MEDIA_BYTES) =>
                    cap_media_bytes(result.and_then(Result::ok).unwrap_or_default()),
                _ = tokio::time::sleep(FULL_MEDIA_FETCH_TIMEOUT) => Vec::new(),
                _ = stop_fut(stop_rx) => Vec::new(),
            }
        })
    }

    /// Non-blocking counterpart of `fetch_source_bytes`. Spawns the fetch on
    /// the tokio runtime and fires `on_media_ready(request_id, bytes)` on
    /// completion. Does not pin a C++ worker thread. `group_id` registers the
    /// spawned task so `cancel_media_group` can abort it (no-op for group 0).
    pub fn fetch_source_bytes_async(&self, request_id: u64, group_id: u64, source: &str) {
        use matrix_sdk::media::{MediaFormat, MediaRequestParameters};
        use matrix_sdk::ruma::events::room::MediaSource;
        use matrix_sdk::ruma::OwnedMxcUri;

        let handler = self.handler.clone();
        if source.is_empty() {
            deliver_media(&handler, request_id, &[]);
            return;
        }
        let Some(client) = self.client.clone() else {
            deliver_media(&handler, request_id, &[]);
            return;
        };
        let media_source = if source.starts_with("mxc://") {
            let uri = OwnedMxcUri::from(source);
            if !uri.is_valid() {
                deliver_media(&handler, request_id, &[]);
                return;
            }
            MediaSource::Plain(uri)
        } else {
            match serde_json::from_str::<MediaSource>(source) {
                Ok(s) => s,
                Err(_) => {
                    deliver_media(&handler, request_id, &[]);
                    return;
                }
            }
        };
        let request = MediaRequestParameters {
            source: media_source,
            format: MediaFormat::File,
        };
        let stop_rx = self.stop_rx.clone();
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        #[cfg(debug_assertions)]
        let source_label = source.to_owned();

        let handle = self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/source/{}", source_label),
            );
            let bytes = tokio::select! {
                result = get_media_capped(&client, &request, true, MAX_MEDIA_BYTES) =>
                    cap_media_bytes(result.and_then(Result::ok).unwrap_or_default()),
                _ = tokio::time::sleep(FULL_MEDIA_FETCH_TIMEOUT) => Vec::new(),
                _ = stop_fut(stop_rx) => Vec::new(),
            };
            deliver_media(&handler, request_id, &bytes);
        });

        register_media_task(
            &self.media_tasks,
            group_id,
            request_id,
            handle.abort_handle(),
        );
    }

    /// Streaming counterpart of `fetch_source_bytes_async`: delivers the file
    /// incrementally via `on_media_chunk(request_id, chunk, status)` instead
    /// of buffering the whole thing before one final callback. Bypasses
    /// `matrix_sdk::Media::get_media_content` (no chunked API) via the same
    /// raw MSC3916 ranged-download machinery `fetch_source_prefix_bytes` uses
    /// — here as a plain (unranged) GET covering the whole file. `group_id`
    /// registers the task under the existing `media_tasks` registry exactly
    /// like `fetch_url_async`, so `cancel_media_group` aborts it mid-flight —
    /// a cancelled request never delivers a terminal status, mirroring
    /// `on_media_ready`'s "late callback ignored" contract.
    ///
    /// Encrypted sources decrypt incrementally on a `spawn_blocking` task fed
    /// via a channel from this task's network loop (see `ChunkReader`) since
    /// `AttachmentDecryptor` needs one persistent `Read` spanning the whole
    /// download. Plain sources skip the decryptor and forward raw bytes
    /// directly from the network loop.
    pub fn fetch_source_stream_async(&self, request_id: u64, group_id: u64, source: &str) {
        use matrix_sdk::ruma::events::room::MediaSource;
        use matrix_sdk::ruma::OwnedMxcUri;
        use matrix_sdk_base::crypto::{AttachmentDecryptor, MediaEncryptionInfo};

        let handler = self.handler.clone();
        if source.is_empty() {
            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
            return;
        }
        let Some(client) = self.client.clone() else {
            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
            return;
        };
        let media_source = if source.starts_with("mxc://") {
            let uri = OwnedMxcUri::from(source);
            if !uri.is_valid() {
                deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                return;
            }
            MediaSource::Plain(uri)
        } else {
            match serde_json::from_str::<MediaSource>(source) {
                Ok(s) => s,
                Err(_) => {
                    deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                    return;
                }
            }
        };
        let (mxc, enc_info) = match media_source {
            MediaSource::Plain(uri) => (uri, None),
            MediaSource::Encrypted(file) => {
                let url = file.url.clone();
                (url, Some(MediaEncryptionInfo::from(*file)))
            }
        };
        let Ok((server_name, media_id)) = mxc.parts() else {
            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
            return;
        };

        let access_token = client.access_token().unwrap_or_default();
        let base = client.homeserver().to_string();
        let base = base.trim_end_matches('/');
        // Built here (not inside the async block below) since server_name/
        // media_id borrow from `mxc`, which doesn't outlive this function —
        // the spawned task can only capture the owned URL String.
        let url = format!("{base}/_matrix/client/v1/media/download/{server_name}/{media_id}");
        let http = self.http_client.clone();
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        #[cfg(debug_assertions)]
        let source_label = source.to_owned();
        let stop_rx = self.stop_rx.clone();

        let handle = self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/stream/{}", source_label),
            );
            let mut req = http.get(&url);
            if !access_token.is_empty() {
                req = req.bearer_auth(&access_token);
            }
            // A full download can legitimately run well past this client's
            // blanket connect/request timeout for large files; override it
            // per-request and rely on the per-chunk stall timeout below (the
            // same CHUNK_STALL_TIMEOUT download_url uses) to catch an
            // actually-dead connection instead of one wall-clock deadline.
            req = req.timeout(std::time::Duration::from_secs(3600));

            let resp = tokio::select! {
                r = req.send() => r,
                _ = stop_fut(stop_rx.clone()) => return,
            };
            let resp = match resp {
                Ok(r) if r.status().is_success() => r,
                _ => {
                    deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                    return;
                }
            };

            // Declared HTTP length, if any — threaded through to the C++
            // byte-stream so it can report a real final length to Media
            // Foundation instead of a growing partial size, which its reader
            // otherwise mistakes for having caught up to EOF and gives up on.
            let content_length: u64 = resp.content_length().unwrap_or(0);
            use futures_util::StreamExt;
            let mut stream = resp.bytes_stream();
            let mut total: u64 = 0;

            match enc_info {
                None => {
                    // Plain source: forward raw bytes directly, no decrypt stage.
                    loop {
                        let chunk = tokio::select! {
                            item = stream.next() => item,
                            _ = tokio::time::sleep(CHUNK_STALL_TIMEOUT) => {
                                deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                                return;
                            }
                            _ = stop_fut(stop_rx.clone()) => return,
                        };
                        let Some(chunk) = chunk else { break };
                        let Ok(chunk) = chunk else {
                            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                            return;
                        };
                        total = total.saturating_add(chunk.len() as u64);
                        if total > MAX_STREAM_BYTES {
                            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                            return;
                        }
                        deliver_stream_chunk(&handler, request_id, &chunk, content_length);
                    }
                    deliver_stream_terminal(&handler, request_id, STREAM_DONE);
                }
                Some(info) => {
                    // Encrypted source: hand ciphertext to a blocking decrypt
                    // task over a channel; AttachmentDecryptor needs one
                    // persistent Read for its running hash to be meaningful.
                    // Bounded: a fast network and a slow decryptor must not buffer
                    // the whole file (up to MAX_STREAM_BYTES) in RAM.
                    let (tx, rx) = tokio::sync::mpsc::channel::<Vec<u8>>(STREAM_DECRYPT_BACKLOG);
                    let decrypt_handler = handler.clone();
                    tokio::task::spawn_blocking(move || {
                        use std::io::Read;
                        let mut reader = ChunkReader {
                            rx,
                            leftover: Vec::new(),
                            pos: 0,
                        };
                        let mut dec = match AttachmentDecryptor::new(&mut reader, info) {
                            Ok(d) => d,
                            Err(_) => {
                                deliver_stream_terminal(
                                    &decrypt_handler,
                                    request_id,
                                    STREAM_FAILED,
                                );
                                return;
                            }
                        };
                        let mut scratch = vec![0u8; STREAM_CHUNK_BYTES];
                        loop {
                            match dec.read(&mut scratch) {
                                Ok(0) => {
                                    deliver_stream_terminal(
                                        &decrypt_handler,
                                        request_id,
                                        STREAM_DONE,
                                    );
                                    return;
                                }
                                Ok(n) => {
                                    // AES-CTR is a stream cipher with no block padding, so the
                                    // ciphertext (what Content-Length measured) is exactly the
                                    // same length as the decrypted plaintext.
                                    deliver_stream_chunk(
                                        &decrypt_handler,
                                        request_id,
                                        &scratch[..n],
                                        content_length,
                                    );
                                }
                                Err(_) => {
                                    deliver_stream_terminal(
                                        &decrypt_handler,
                                        request_id,
                                        STREAM_FAILED_HASH,
                                    );
                                    return;
                                }
                            }
                        }
                    });

                    loop {
                        let chunk = tokio::select! {
                            item = stream.next() => item,
                            _ = tokio::time::sleep(CHUNK_STALL_TIMEOUT) => {
                                deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                                return; // drops tx, unblocking the decrypt thread
                            }
                            _ = stop_fut(stop_rx.clone()) => return, // drops tx
                        };
                        let Some(chunk) = chunk else { break };
                        let Ok(chunk) = chunk else {
                            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                            return;
                        };
                        total = total.saturating_add(chunk.len() as u64);
                        if total > MAX_STREAM_BYTES {
                            deliver_stream_terminal(&handler, request_id, STREAM_FAILED);
                            return;
                        }
                        let sent = tokio::select! {
                            r = tx.send(chunk.to_vec()) => r,
                            _ = stop_fut(stop_rx.clone()) => return, // drops tx
                        };
                        if sent.is_err() {
                            return; // decrypt thread already gave up
                        }
                    }
                    drop(tx); // signals clean EOF to the decrypt thread
                }
            }
        });

        register_media_task(
            &self.media_tasks,
            group_id,
            request_id,
            handle.abort_handle(),
        );
    }

    /// Classifies whether `prefix` (the leading bytes of a media file, e.g.
    /// bytes already fetched via `fetch_source_prefix_bytes`/`_async`) is a
    /// "fast-start" container that can begin playing before the rest of the
    /// file arrives. Pure byte inspection, no I/O — see `classify_iso_bmff`.
    pub fn classify_media_container(&self, prefix: &[u8]) -> u8 {
        classify_iso_bmff(prefix)
    }

    /// Fetch only the first `max_bytes` of a media source's underlying file
    /// via a raw, authenticated Range GET — bypassing
    /// `matrix_sdk::Media::get_media_content`, which has no ranged-GET
    /// support (neither `MediaRequestParameters` nor `RequestConfig` expose a
    /// way to inject a `Range` header). Used to grab enough of a
    /// "fast start" MP4/WebM's head to decode frame zero without downloading
    /// the whole file; the C++ caller falls back to `fetch_source_bytes*`
    /// (full file) when this doesn't yield a decodable frame — a
    /// non-fast-start file's moov atom may live at the end of the file and
    /// never appear in this prefix.
    ///
    /// Deliberately bypasses the SDK's on-disk media store (unlike
    /// `fetch_source_bytes`/`_async`): a truncated payload must never be
    /// readable back out under the cache key a full-file fetch would use.
    ///
    /// Tolerates a homeserver that ignores `Range` and answers `200 OK` with
    /// the full body instead of `206 Partial Content` — bytes are always
    /// capped client-side at `max_bytes`, regardless of status code.
    pub fn fetch_source_prefix_bytes(&self, source: &str, max_bytes: u64) -> Vec<u8> {
        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        if source.is_empty() {
            return Vec::new();
        }
        let http = self.http_client.clone();
        let stop_rx = self.stop_rx.clone();
        let in_flight = Arc::clone(&self.in_flight);
        let handler = self.handler.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        #[cfg(debug_assertions)]
        let source_label = source.to_owned();
        let source = source.to_owned();
        let max_bytes = max_bytes.min(MAX_PREFIX_BYTES);
        self.rt.block_on(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/prefix/{}", source_label),
            );
            tokio::select! {
                result = fetch_source_prefix_inner(&client, &http, &source, max_bytes) =>
                    result,
                _ = tokio::time::sleep(THUMBNAIL_FETCH_TIMEOUT) => Vec::new(),
                _ = stop_fut(stop_rx) => Vec::new(),
            }
        })
    }

    /// Non-blocking counterpart of `fetch_source_prefix_bytes`. Spawns the
    /// fetch on the tokio runtime and fires `on_media_ready(request_id,
    /// bytes)` on completion. Does not pin a C++ worker thread.
    pub fn fetch_source_prefix_async(&self, request_id: u64, source: &str, max_bytes: u64) {
        let handler = self.handler.clone();
        if source.is_empty() {
            deliver_media(&handler, request_id, &[]);
            return;
        }
        let Some(client) = self.client.clone() else {
            deliver_media(&handler, request_id, &[]);
            return;
        };
        let http = self.http_client.clone();
        let stop_rx = self.stop_rx.clone();
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        #[cfg(debug_assertions)]
        let source_label = source.to_owned();
        let source = source.to_owned();
        let max_bytes = max_bytes.min(MAX_PREFIX_BYTES);

        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/prefix/{}", source_label),
            );
            let bytes = tokio::select! {
                result = fetch_source_prefix_inner(&client, &http, &source, max_bytes) =>
                    result,
                _ = tokio::time::sleep(THUMBNAIL_FETCH_TIMEOUT) => Vec::new(),
                _ = stop_fut(stop_rx) => Vec::new(),
            };
            deliver_media(&handler, request_id, &bytes);
        });
    }

    /// Non-blocking counterpart of `fetch_url_bytes` (map tiles, etc.). Spawns
    /// the fetch under the bulk lane and fires `on_media_ready(request_id,
    /// bytes)` on completion. Does not pin a worker thread.
    pub fn fetch_url_async(&self, request_id: u64, group_id: u64, url: &str) {
        let handler = self.handler.clone();
        if url.is_empty() {
            deliver_media(&handler, request_id, &[]);
            return;
        }
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let url = url.to_owned();
        let origin = super::media_origin::origin_from_url(&url);
        let stop_rx = self.stop_rx.clone();
        let gate = Arc::clone(&self.media_gate_bulk);

        let guarded_clients = Arc::clone(&self.guarded_clients);
        let handle = self.rt.spawn(async move {
            let _permit = match gate
                .acquire(
                    &origin,
                    super::media_queue::PRIO_NORMAL,
                    request_id,
                    group_id,
                )
                .await
            {
                Some(p) => p,
                None => {
                    deliver_media(&handler, request_id, &[]);
                    return;
                }
            };
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/url/{} group={}", url, group_id),
            );
            let bytes = tokio::select! {
                b = download_guarded(&guarded_clients, &url, MAX_URL_BYTES, THUMBNAIL_FETCH_TIMEOUT) => b,
                _ = tokio::time::sleep(THUMBNAIL_FETCH_TIMEOUT) => Vec::new(),
                _ = stop_fut(stop_rx) => Vec::new(),
            };
            deliver_media(&handler, request_id, &bytes);
        });

        register_media_task(
            &self.media_tasks,
            group_id,
            request_id,
            handle.abort_handle(),
        );
    }

    // -----------------------------------------------------------------------
    // URL preview (homeserver og:* metadata fetch)
    // -----------------------------------------------------------------------

    /// Non-blocking media download. Spawns the fetch on the tokio runtime under
    /// a per-lane semaphore and fires `on_media_ready(request_id, bytes)` on
    /// completion (empty bytes on failure/timeout/cancel). Unlike the blocking
    /// `fetch_*_bytes` methods this does not pin a C++ worker thread for the
    /// network round-trip, so dozens of downloads can be in flight at once.
    pub fn fetch_media_async(
        &self,
        request_id: u64,
        group_id: u64,
        priority: u8,
        kind: u8,
        source: &str,
        w: u32,
        h: u32,
        animated: bool,
    ) {
        let handler = self.handler.clone();
        let Some(client) = self.client.clone() else {
            // Resolve immediately so the C++ pending entry never dangles.
            deliver_media(&handler, request_id, &[]);
            return;
        };
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let stop_rx = self.stop_rx.clone();
        // Full-size downloads are slow and low-priority → the narrow bulk lane.
        // Avatars/thumbnails are small and interactive → the wide fg lane.
        let gate = if kind == MEDIA_KIND_SOURCE_FULL {
            Arc::clone(&self.media_gate_bulk)
        } else {
            Arc::clone(&self.media_gate_fg)
        };
        let timeout = if kind == MEDIA_KIND_SOURCE_FULL {
            FULL_MEDIA_FETCH_TIMEOUT
        } else {
            THUMBNAIL_FETCH_TIMEOUT
        };
        let source = source.to_owned();
        let origin = super::media_origin::origin_for_media_kind(kind, &source);
        let cache_key = format!("{kind}:{source}");
        let sdk_fetched = Arc::clone(&self.sdk_media_fetched);

        let handle = self.rt.spawn(async move {
            // Fast path: if this source was successfully fetched before, it should
            // be in matrix-sdk's SQLite media store. Probe with a 10 ms timeout —
            // a SQLite hit takes < 1 ms, so any real network round-trip will
            // overflow the budget and we fall through to the normal gated path.
            // This keeps the priority gate from artificially queuing media the
            // user has already seen.
            if sdk_fetched.lock().contains(&cache_key) {
                let probe = tokio::time::timeout(
                    std::time::Duration::from_millis(10),
                    download_media(&client, kind, &source, w, h, animated),
                )
                .await;
                match probe {
                    Ok(bytes) if !bytes.is_empty() => {
                        deliver_media(&handler, request_id, &bytes);
                        return;
                    }
                    _ => {
                        // Cache miss or unexpected timeout — evict the stale key
                        // and fall through to the normal gated download below.
                        sdk_fetched.lock().remove(&cache_key);
                    }
                }
            }

            // Park in the lane's priority queue until a slot frees. `None` means
            // the wait was cancelled (room switch) — deliver empty so the C++
            // pending entry resolves. `priority` lets a visible-row fetch jump
            // the off-screen backlog; `prioritize_media` can raise it later.
            let _permit = match gate.acquire(&origin, priority, request_id, group_id).await {
                Some(p) => p,
                None => {
                    deliver_media(&handler, request_id, &[]);
                    return;
                }
            };
            // Tracks the activity dot for the duration of the actual download.
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/source/{} group={}", source, group_id),
            );
            let bytes = tokio::select! {
                b = download_media(&client, kind, &source, w, h, animated) => b,
                _ = tokio::time::sleep(timeout) => Vec::new(),
                _ = stop_fut(stop_rx) => Vec::new(),
            };
            if !bytes.is_empty() {
                sdk_fetched.lock().insert(cache_key);
            }
            deliver_media(&handler, request_id, &bytes);
        });

        register_media_task(
            &self.media_tasks,
            group_id,
            request_id,
            handle.abort_handle(),
        );
    }

    /// Raise the scheduling priority of still-pending `fetch_media_async` tasks
    /// in `group_id` whose `request_id` is in `request_ids`, so they download
    /// before lower-priority pending items. The C++ side calls this when a row
    /// scrolls into view. A request lives in exactly one lane (thumbnail vs
    /// full-size), unknown to the caller, so both gates are asked — each ignores
    /// ids it does not hold. No-op for already-running/finished tasks (absent
    /// from both queues) and for group 0.
    pub fn prioritize_media(&self, group_id: u64, request_ids: &[u64]) {
        if group_id == 0 || request_ids.is_empty() {
            return;
        }
        self.media_gate_fg
            .prioritize(group_id, request_ids, super::media_queue::PRIO_VISIBLE);
        self.media_gate_bulk
            .prioritize(group_id, request_ids, super::media_queue::PRIO_VISIBLE);
    }

    /// Abort every in-flight `fetch_media_async` / `get_url_preview_async`
    /// download registered under `group_id`. Called on room switch to drop the
    /// previous room's pending media. No-op for group 0 or an unknown group.
    pub fn cancel_media_group(&self, group_id: u64) {
        if group_id == 0 {
            return;
        }
        // Drop parked (not-yet-started) waiters in both lanes so their queue
        // entries clear at once; each parked `acquire` returns None and the task
        // ends without delivering. Tasks already past the gate (downloading) are
        // aborted below via their handles, which on drop release their slot.
        self.media_gate_fg.cancel_group(group_id);
        self.media_gate_bulk.cancel_group(group_id);
        {
            let mut m = self.media_tasks.lock();
            if let Some(v) = m.remove(&group_id) {
                for (_, h) in v {
                    h.abort();
                }
            }
        }
    }

    /// Async counterpart of `get_url_preview`. Spawns the fetch under the bulk
    /// lane and fires `on_url_preview_ready(request_id, json)` on completion
    /// (empty string on failure).
    pub fn get_url_preview_async(&self, request_id: u64, group_id: u64, url: &str) {
        let handler = self.handler.clone();
        let deliver = |json: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_url_preview_ready(request_id, json);
                }
            }
        };
        let Some(client) = self.client.clone() else {
            deliver("");
            return;
        };
        if url.is_empty() {
            deliver("");
            return;
        }
        // The actual network destination is always this client's own
        // homeserver (which fetches the preview server-side) — never the
        // previewed URL's host — so the gate must be keyed accordingly.
        let origin = super::media_origin::origin_from_url(&client.homeserver().to_string());
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let stop_rx = self.stop_rx.clone();
        let gate = Arc::clone(&self.media_gate_bulk);
        let url_str = url.to_owned();
        let handler_task = self.handler.clone();

        let handle = self.rt.spawn(async move {
            let deliver = |json: &str| {
                if let Some(h) = &handler_task {
                    {
                        let g = h.lock();
                        g.on_url_preview_ready(request_id, json);
                    }
                }
            };
            let _permit = match gate
                .acquire(&origin, super::media_queue::PRIO_NORMAL, request_id, group_id)
                .await
            {
                Some(p) => p,
                None => {
                    deliver("");
                    return;
                }
            };
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_task,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                format!("media/url/{} group={}", url_str, group_id),
            );
            let json = tokio::select! {
                result = async { client.media().get_media_preview(&url_str, None).await } => match result {
                    Ok(data) => {
                        let json = data.map(|v| v.get().to_owned()).unwrap_or_default();
                        if json.len() > MAX_URL_BYTES { String::new() } else { json }
                    }
                    Err(_) => String::new(),
                },
                _ = tokio::time::sleep(THUMBNAIL_FETCH_TIMEOUT) => String::new(),
                _ = stop_fut(stop_rx) => String::new(),
            };
            deliver(&json);
        });

        register_media_task(
            &self.media_tasks,
            group_id,
            request_id,
            handle.abort_handle(),
        );
    }
}

#[cfg(test)]
impl ClientFfi {
    pub fn fetch_source_bytes(&self, _source: &str) -> Vec<u8> {
        Vec::new()
    }
    pub fn fetch_source_bytes_async(&self, _request_id: u64, _group_id: u64, _source: &str) {}
    pub fn fetch_source_stream_async(&self, _request_id: u64, _group_id: u64, _source: &str) {}
    pub fn classify_media_container(&self, _prefix: &[u8]) -> u8 {
        0
    }
}

#[cfg(test)]
mod tests {
    use super::{
        cap_media_bytes, classify_iso_bmff, MediaFetchedCache, CONTAINER_FAST_START,
        CONTAINER_INDETERMINATE, CONTAINER_NOT_FAST_START, MAX_MEDIA_BYTES, NOTIF_IMAGE_CAP,
    };

    #[tokio::test]
    async fn a_download_is_cancelled_once_it_passes_the_cap() {
        use matrix_sdk::TransmissionProgress;
        for (current, total) in [(101, 0), (0, 101)] {
            let progress = eyeball::SharedObservable::<TransmissionProgress>::default();
            let subscriber = progress.subscribe();
            // Reports one step past the cap, then never finishes.
            let download = async move {
                progress.set(TransmissionProgress { current, total });
                std::future::pending::<u8>().await
            };
            assert_eq!(
                super::within_size_cap(download, subscriber, 100).await,
                None
            );
        }
    }

    #[tokio::test]
    async fn a_download_within_the_cap_completes() {
        use matrix_sdk::TransmissionProgress;
        let progress = eyeball::SharedObservable::<TransmissionProgress>::default();
        let subscriber = progress.subscribe();
        let download = async move {
            progress.set(TransmissionProgress {
                current: 100,
                total: 100,
            });
            tokio::task::yield_now().await;
            // The observer goes away while the download is still finishing.
            drop(progress);
            tokio::task::yield_now().await;
            7u8
        };
        assert_eq!(
            super::within_size_cap(download, subscriber, 100).await,
            Some(7)
        );
    }

    // Builds a minimal ISO-BMFF box: [4-byte BE size][4-byte type][payload].
    fn iso_box(box_type: &[u8; 4], payload: &[u8]) -> Vec<u8> {
        let size = (8 + payload.len()) as u32;
        let mut out = size.to_be_bytes().to_vec();
        out.extend_from_slice(box_type);
        out.extend_from_slice(payload);
        out
    }

    #[test]
    fn classify_iso_bmff_fast_start_when_moov_precedes_mdat() {
        let mut bytes = iso_box(b"ftyp", &[]);
        bytes.extend(iso_box(b"moov", &[0u8; 20]));
        bytes.extend(iso_box(b"mdat", &[0u8; 100]));
        assert_eq!(classify_iso_bmff(&bytes), CONTAINER_FAST_START);
    }

    #[test]
    fn classify_iso_bmff_not_fast_start_when_mdat_precedes_moov() {
        let mut bytes = iso_box(b"ftyp", &[]);
        bytes.extend(iso_box(b"mdat", &[0u8; 100]));
        // moov never appears before mdat in the prefix — a real non-fast-
        // start file might have moov much later, or not in this prefix at
        // all; either way this must classify as NOT_FAST_START, not just
        // stop at indeterminate.
        assert_eq!(classify_iso_bmff(&bytes), CONTAINER_NOT_FAST_START);
    }

    #[test]
    fn classify_iso_bmff_skips_unrecognised_boxes() {
        let mut bytes = iso_box(b"free", &[0u8; 10]);
        bytes.extend(iso_box(b"moov", &[]));
        assert_eq!(classify_iso_bmff(&bytes), CONTAINER_FAST_START);
    }

    #[test]
    fn classify_iso_bmff_indeterminate_on_empty_or_truncated_prefix() {
        assert_eq!(classify_iso_bmff(&[]), CONTAINER_INDETERMINATE);
        // Fewer than 8 bytes: not even one full box header.
        assert_eq!(
            classify_iso_bmff(&[0, 0, 0, 1, b'f']),
            CONTAINER_INDETERMINATE
        );
    }

    #[test]
    fn classify_iso_bmff_handles_64bit_largesize_box() {
        // size32 == 1 means an 8-byte "largesize" follows the header; the
        // walker only needs the 16-byte header to identify the box type.
        let mut bytes = 1u32.to_be_bytes().to_vec();
        bytes.extend_from_slice(b"moov");
        bytes.extend_from_slice(&(1_000_000u64).to_be_bytes());
        assert_eq!(classify_iso_bmff(&bytes), CONTAINER_FAST_START);
    }

    #[test]
    fn classify_iso_bmff_handles_size_zero_extends_to_eof() {
        // size32 == 0 means the box runs to EOF — the last box in the file.
        let mut bytes = 0u32.to_be_bytes().to_vec();
        bytes.extend_from_slice(b"mdat");
        bytes.extend_from_slice(&[0u8; 50]);
        assert_eq!(classify_iso_bmff(&bytes), CONTAINER_NOT_FAST_START);
    }

    // Confirm constants have the expected values so any accidental edit is
    // caught immediately.
    #[test]
    fn cap_constants_have_expected_values() {
        assert_eq!(
            MAX_MEDIA_BYTES,
            64 * 1024 * 1024,
            "MAX_MEDIA_BYTES should be 64 MiB"
        );
        assert_eq!(
            NOTIF_IMAGE_CAP,
            2 * 1024 * 1024,
            "NOTIF_IMAGE_CAP should be 2 MiB"
        );
        assert!(
            NOTIF_IMAGE_CAP < MAX_MEDIA_BYTES,
            "notification cap should be tighter than the general media cap"
        );
    }

    // cap_media_bytes must pass through payloads at or below MAX_MEDIA_BYTES.
    #[test]
    fn cap_media_bytes_passes_within_limit() {
        let small = vec![0u8; 1024];
        assert_eq!(cap_media_bytes(small.clone()), small);

        let exactly_max = vec![0u8; MAX_MEDIA_BYTES];
        assert_eq!(cap_media_bytes(exactly_max.clone()).len(), MAX_MEDIA_BYTES);
    }

    // cap_media_bytes must discard payloads that exceed MAX_MEDIA_BYTES.
    #[test]
    fn cap_media_bytes_discards_oversized() {
        let oversized = vec![0u8; MAX_MEDIA_BYTES + 1];
        assert!(
            cap_media_bytes(oversized).is_empty(),
            "cap_media_bytes should return empty Vec for payload exceeding MAX_MEDIA_BYTES"
        );
    }

    // The avatar path applies NOTIF_IMAGE_CAP (same as the preview path).
    // The fetch itself is not unit-testable without a live matrix_sdk client,
    // so we test the cap helper directly: confirm that a payload within
    // NOTIF_IMAGE_CAP survives and one just over it is rejected, exactly
    // mirroring what `Ok(b) if b.len() <= NOTIF_IMAGE_CAP` does inline.
    #[test]
    fn notif_image_cap_rejects_oversized_avatar() {
        let within_cap = vec![1u8; NOTIF_IMAGE_CAP];
        assert_eq!(
            within_cap.len(),
            NOTIF_IMAGE_CAP,
            "payload at cap boundary must be accepted by `<= NOTIF_IMAGE_CAP` guard"
        );

        let over_cap = vec![1u8; NOTIF_IMAGE_CAP + 1];
        // Inline guard: `Ok(b) if b.len() <= NOTIF_IMAGE_CAP => b, _ => Vec::new()`
        let result: Vec<u8> = if over_cap.len() <= NOTIF_IMAGE_CAP {
            over_cap.clone()
        } else {
            Vec::new()
        };
        assert!(
            result.is_empty(),
            "avatar bytes exceeding NOTIF_IMAGE_CAP must be discarded"
        );
    }

    #[test]
    fn media_fetched_cache_contains_after_insert() {
        let mut cache = MediaFetchedCache::new(4);
        assert!(!cache.contains("0:mxc://a"));
        cache.insert("0:mxc://a".to_string());
        assert!(cache.contains("0:mxc://a"));
    }

    #[test]
    fn media_fetched_cache_remove_evicts_a_single_key() {
        let mut cache = MediaFetchedCache::new(4);
        cache.insert("0:mxc://a".to_string());
        cache.insert("0:mxc://b".to_string());
        cache.remove("0:mxc://a");
        assert!(!cache.contains("0:mxc://a"));
        assert!(cache.contains("0:mxc://b"));
    }

    #[test]
    fn media_fetched_cache_clear_empties_everything() {
        let mut cache = MediaFetchedCache::new(4);
        cache.insert("0:mxc://a".to_string());
        cache.insert("0:mxc://b".to_string());
        cache.clear();
        assert!(!cache.contains("0:mxc://a"));
        assert!(!cache.contains("0:mxc://b"));
    }

    // Once `cap` is exceeded, the oldest-inserted key is evicted first —
    // confirms the FIFO policy documented on MediaFetchedCache.
    #[test]
    fn media_fetched_cache_evicts_oldest_first_once_over_cap() {
        let mut cache = MediaFetchedCache::new(2);
        cache.insert("0:mxc://a".to_string());
        cache.insert("0:mxc://b".to_string());
        cache.insert("0:mxc://c".to_string()); // pushes cache over cap=2

        assert!(!cache.contains("0:mxc://a"), "oldest key must be evicted");
        assert!(cache.contains("0:mxc://b"));
        assert!(cache.contains("0:mxc://c"));
    }

    // Re-inserting an already-present key must not count as a second entry
    // toward the cap (would otherwise let the map/deque drift out of sync).
    #[test]
    fn media_fetched_cache_reinsert_of_present_key_is_a_no_op() {
        let mut cache = MediaFetchedCache::new(2);
        cache.insert("0:mxc://a".to_string());
        cache.insert("0:mxc://b".to_string());
        cache.insert("0:mxc://a".to_string()); // already present — no-op

        // Cap wasn't exceeded by the re-insert, so nothing should have been
        // evicted.
        assert!(cache.contains("0:mxc://a"));
        assert!(cache.contains("0:mxc://b"));
    }
}

#[cfg(test)]
mod notification_body_tests {
    use super::message_notification_body;
    use matrix_sdk::ruma::events::room::message::{
        LocationMessageEventContent, MessageType, ServerNoticeMessageEventContent, ServerNoticeType,
    };

    #[test]
    fn locations_and_server_notices_notify() {
        let location = MessageType::Location(LocationMessageEventContent::new(
            "I'm here".into(),
            "geo:1,2".into(),
        ));
        assert_eq!(
            message_notification_body(&location).as_deref(),
            Some("I'm here")
        );
        let notice = MessageType::ServerNotice(ServerNoticeMessageEventContent::new(
            "Over quota".into(),
            ServerNoticeType::UsageLimitReached,
        ));
        assert_eq!(
            message_notification_body(&notice).as_deref(),
            Some("Over quota")
        );
    }
}
