//! User account methods: identity (user_id, display name, avatar), profile
//! editing, device management, presence, DM lookup, homeserver discovery,
//! ignored-user list, recent-emoji ranking, and application prefs.
//!
//! Split out of `client.rs` in the modularization refactor; behavior unchanged.

use super::{err, ok, ClientFfi};

use crate::ffi::OpResult;

#[cfg(not(test))]
use super::{build_uia_fallback_url, require_room, try_op};

#[cfg(not(test))]
use matrix_sdk::Client;

#[cfg(not(test))]
use matrix_sdk_base::recent_emojis::RecentEmojisContent;

#[cfg(not(test))]
use std::sync::Arc;

// ---------------------------------------------------------------------------
// Free helpers (called by methods in this module and from sync.rs)
// ---------------------------------------------------------------------------

/// Publish our presence state without touching the status message, which may
/// have been set in another client. The server clears a message the request
/// leaves out, so read it first; if that fails, change nothing.
async fn set_presence_keeping_status(
    client: &matrix_sdk::Client,
    presence: matrix_sdk::ruma::presence::PresenceState,
) -> Result<(), String> {
    use matrix_sdk::ruma::api::client::presence::get_presence;
    let me = client.user_id().ok_or("not logged in")?.to_owned();
    let current = client
        .send(get_presence::v3::Request::new(me))
        .await
        .map_err(|e| e.to_string())?;
    client
        .set_presence(presence, current.status_msg, true)
        .await
        .map_err(|e| e.to_string())
}

/// Outcome of `ClientFfi::validate_homeserver()` — distinguishes *why* a
/// candidate URL didn't validate, so `discover_homeserver()` can surface a
/// specific reason instead of one generic "could not reach" message.
#[cfg(not(test))]
enum ValidateOutcome {
    Ok,
    Timeout,
    ConnectionFailed,
    NotMatrix,
}

/// First half of deleting a device on an OAuth (MAS) homeserver: hand the UI
/// the account-management page for that device. `session` stays empty.
#[cfg(not(test))]
async fn oauth_delete_device_begin(
    client: &Client,
    device_id: &matrix_sdk::ruma::DeviceId,
) -> crate::ffi::DeleteDeviceBegin {
    use matrix_sdk::ruma::api::client::discovery::get_authorization_server_metadata::v1::{
        AccountManagementActionData, DeviceDeleteData,
    };
    let fail = |message: String| crate::ffi::DeleteDeviceBegin {
        ok: false,
        message,
        needs_uia: false,
        fallback_url: String::new(),
        session: String::new(),
        needs_password: false,
    };
    let metadata = match client.oauth().server_metadata().await {
        Ok(m) => m,
        Err(e) => return fail(e.to_string()),
    };
    match metadata.account_management_url_with_action(AccountManagementActionData::DeviceDelete(
        DeviceDeleteData::new(device_id),
    )) {
        Some(url) => crate::ffi::DeleteDeviceBegin {
            ok: true,
            message: String::new(),
            needs_uia: true,
            fallback_url: url.to_string(),
            session: String::new(),
            needs_password: false,
        },
        None => fail(super::NO_ACCOUNT_MANAGEMENT_PAGE.into()),
    }
}

/// Read the user's MSC4356 recent-emoji blob with stable → unstable →
/// Element (`io.element.recent_emoji`) precedence. Returns an empty Vec if no blob exists, the client
/// is in a fresh-login state, or every parse path errors out.
#[cfg(not(test))]
pub(super) async fn read_recent_emoji_entries(client: &Client) -> Vec<crate::recent_emoji::Entry> {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    use serde_json::Value;

    async fn fetch(client: &Client, ty: &str) -> Option<Value> {
        let et = GlobalAccountDataEventType::from(ty);
        let raw = client.account().account_data_raw(et).await.ok().flatten()?;
        serde_json::from_str::<Value>(raw.json().get()).ok()
    }

    if let Some(v) = fetch(client, crate::recent_emoji::TYPE_STABLE).await {
        let entries = crate::recent_emoji::parse_msc4356(&v);
        if !entries.is_empty() {
            return entries;
        }
    }
    if let Some(v) = fetch(client, crate::recent_emoji::TYPE_UNSTABLE).await {
        let entries = crate::recent_emoji::parse_msc4356(&v);
        if !entries.is_empty() {
            return entries;
        }
    }
    // Element's own blob, through the SDK's typed content. Unreadable reads as
    // empty so a broken blob never stalls the picker.
    let legacy = client
        .account()
        .account_data::<RecentEmojisContent>()
        .await
        .ok()
        .flatten()
        .and_then(|raw| raw.deserialize().ok());
    legacy
        .map(|c| crate::recent_emoji::entries_from_element(&c))
        .unwrap_or_default()
}

/// The recent-emoji list as the server holds it, for a write that replaces the
/// list. The local cache can be empty before the first sync, so reading it
/// there would replace the server's entries with one. A failed request, or a
/// blob that does not parse, is an error here rather than an empty list.
#[cfg(not(test))]
async fn fetch_recent_emoji_entries(
    client: &Client,
) -> Result<Vec<crate::recent_emoji::Entry>, ()> {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    use serde_json::Value;

    async fn fetch(client: &Client, ty: &str) -> Result<Option<Value>, ()> {
        let et = GlobalAccountDataEventType::from(ty);
        match client.account().fetch_account_data(et).await {
            Ok(None) => Ok(None),
            Ok(Some(raw)) => serde_json::from_str::<Value>(raw.json().get())
                .map(Some)
                .map_err(|_| ()),
            Err(_) => Err(()),
        }
    }

    if let Some(v) = fetch(client, crate::recent_emoji::TYPE_STABLE).await? {
        let entries = crate::recent_emoji::parse_msc4356(&v);
        if !entries.is_empty() {
            return Ok(entries);
        }
    }
    if let Some(v) = fetch(client, crate::recent_emoji::TYPE_UNSTABLE).await? {
        let entries = crate::recent_emoji::parse_msc4356(&v);
        if !entries.is_empty() {
            return Ok(entries);
        }
    }
    match client
        .account()
        .fetch_account_data_static::<RecentEmojisContent>()
        .await
    {
        Ok(None) => Ok(Vec::new()),
        Ok(Some(raw)) => raw
            .deserialize()
            .map(|c| crate::recent_emoji::entries_from_element(&c))
            .map_err(|_| ()),
        Err(_) => Err(()),
    }
}

/// Whether a request failed because the homeserver has no such resource (an
/// account-data type that was never written).
#[cfg(not(test))]
fn is_not_found(e: &matrix_sdk::Error) -> bool {
    e.as_client_api_error()
        .is_some_and(|err| err.status_code == matrix_sdk::reqwest::StatusCode::NOT_FOUND)
}

/// Raw media upload — bytes → mxc:// URI. Does not mutate any user profile.
/// Called by `upload_avatar` (upload + set global avatar) and by the
/// `upload_media` FFI (bare upload for room-member avatar, etc.).
#[cfg(not(test))]
pub(super) async fn upload_bytes(
    client: &Client,
    bytes: Vec<u8>,
    mime: &mime::Mime,
) -> matrix_sdk::Result<matrix_sdk::ruma::OwnedMxcUri> {
    Ok(client.media().upload(mime, bytes, None).await?.content_uri)
}

/// Read the raw JSON content of the `im.gnomos.tesseract` account-data event
/// from the SDK's local sync cache. Returns `"{}"` when missing or on error.
#[cfg(not(test))]
pub(super) async fn read_prefs_json(client: &Client) -> String {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    let et = GlobalAccountDataEventType::from("im.gnomos.tesseract");
    client
        .account()
        .account_data_raw(et)
        .await
        .ok()
        .flatten()
        .map(|r| r.json().get().to_owned())
        .unwrap_or_else(|| "{}".to_owned())
}

/// Read the MSC4278 global media-preview config from the local sync cache,
/// with stable → unstable precedence. Returns the MSC defaults (previews on,
/// invite avatars on) when no event exists or on any parse error.
#[cfg(not(test))]
pub(super) async fn read_media_preview_config(client: &Client) -> crate::media_preview::Config {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    use serde_json::Value;

    async fn fetch(client: &Client, ty: &str) -> Option<Value> {
        let et = GlobalAccountDataEventType::from(ty);
        let raw = client.account().account_data_raw(et).await.ok().flatten()?;
        serde_json::from_str::<Value>(raw.json().get()).ok()
    }

    if let Some(v) = fetch(client, crate::media_preview::TYPE_STABLE).await {
        return crate::media_preview::parse_global(&v);
    }
    if let Some(v) = fetch(client, crate::media_preview::TYPE_UNSTABLE).await {
        return crate::media_preview::parse_global(&v);
    }
    crate::media_preview::Config::default()
}

/// Raw JSON of whichever MSC4278 global event exists (stable preferred), or
/// `"{}"` when none does. Used by the sync watcher to detect changes.
#[cfg(not(test))]
pub(super) async fn read_media_preview_config_json(client: &Client) -> String {
    use matrix_sdk::ruma::events::GlobalAccountDataEventType;
    for ty in [
        crate::media_preview::TYPE_STABLE,
        crate::media_preview::TYPE_UNSTABLE,
    ] {
        let et = GlobalAccountDataEventType::from(ty);
        if let Some(raw) = client.account().account_data_raw(et).await.ok().flatten() {
            return raw.json().get().to_owned();
        }
    }
    "{}".to_owned()
}

/// The FFI-visible shape for "no per-room override" — room not found, not
/// logged in, or no override event present.
fn none_room_override_json() -> String {
    r#"{"has_media_previews":false,"media_previews":2,"join_rule":""}"#.to_owned()
}

/// Read the per-room MSC4278 override for `room_id` from the SDK's local
/// sliding-sync cache (no network roundtrip; stable event type preferred,
/// falling back to unstable). Returns
/// `{"has_media_previews":bool,"media_previews":N,"join_rule":"..."}`, or
/// `none_room_override_json()` when the room isn't known. This can be stale
/// or empty immediately after a room switch — sliding sync's account-data
/// extension only delivers a room's account data once that room is in the
/// "room subscriptions" set, which is only pushed once its timeline is
/// subscribed to (see `set_room_media_preview_override`'s doc) — so
/// `room_media_preview_override_async` follows this fast read with a
/// `fetch_room_media_preview_override_live` network verification.
#[cfg(not(test))]
pub(super) async fn read_room_media_preview_override_json(
    client: &Client,
    room_id: &str,
) -> String {
    use matrix_sdk::ruma::events::RoomAccountDataEventType;
    use serde_json::Value;

    let Ok(rid) = matrix_sdk::ruma::RoomId::parse(room_id) else {
        return none_room_override_json();
    };
    let Some(room) = client.get_room(&rid) else {
        return none_room_override_json();
    };
    let join_rule = room
        .join_rule()
        .map(|r| r.as_str().to_owned())
        .unwrap_or_default();

    async fn fetch(room: &matrix_sdk::Room, ty: &str) -> Option<Value> {
        let et = RoomAccountDataEventType::from(ty);
        let raw = room.account_data(et).await.ok().flatten()?;
        serde_json::from_str::<Value>(raw.json().get()).ok()
    }

    let v = match fetch(&room, crate::media_preview::TYPE_STABLE).await {
        Some(v) => Some(v),
        None => fetch(&room, crate::media_preview::TYPE_UNSTABLE).await,
    };
    let mp = v
        .as_ref()
        .and_then(crate::media_preview::parse_media_previews_field);
    serde_json::json!({
        "has_media_previews": mp.is_some(),
        "media_previews": mp.unwrap_or(crate::media_preview::MediaPreviews::On).to_u8(),
        "join_rule": join_rule,
    })
    .to_string()
}

/// Live, network-only counterpart of `read_room_media_preview_override_json`
/// — issues `GET /rooms/{room_id}/account_data/{type}` directly (stable
/// type, falling back to unstable), bypassing the local sliding-sync cache
/// entirely. Used to verify the fast local read isn't stale because the
/// room wasn't yet in sliding sync's "room subscriptions" set at the time
/// of that read (see `room_media_preview_override_async`'s doc).
///
/// Returns `None` when the request itself failed (offline, timeout, a
/// non-`M_NOT_FOUND` server error) — the caller should leave whatever value
/// it already has alone rather than clobber it with an indeterminate
/// result. A definitive `M_NOT_FOUND` on both event types is a real answer
/// (no override set) and returns `Some(none_room_override_json())`.
#[cfg(not(test))]
async fn fetch_room_media_preview_override_live(client: &Client, room_id: &str) -> Option<String> {
    use matrix_sdk::ruma::api::client::config::get_room_account_data;
    use matrix_sdk::ruma::api::error::ErrorKind;
    use matrix_sdk::ruma::events::RoomAccountDataEventType;
    use matrix_sdk::ruma::{OwnedRoomId, OwnedUserId};
    use serde_json::Value;

    let rid: OwnedRoomId = room_id.parse().ok()?;
    let uid: OwnedUserId = client.user_id()?.to_owned();
    let join_rule = client
        .get_room(&rid)
        .and_then(|room| room.join_rule().map(|r| r.as_str().to_owned()))
        .unwrap_or_default();

    // `Ok(None)` means "definitively absent" (404 M_NOT_FOUND); `Err(())`
    // means the request itself didn't get a usable answer.
    async fn fetch(
        client: &Client,
        uid: &OwnedUserId,
        rid: &OwnedRoomId,
        ty: &str,
    ) -> Result<Option<Value>, ()> {
        let event_type = RoomAccountDataEventType::from(ty);
        let req = get_room_account_data::v3::Request::new(uid.clone(), rid.clone(), event_type);
        match client.send(req).await {
            Ok(resp) => Ok(serde_json::from_str::<Value>(resp.account_data.json().get()).ok()),
            Err(e) if matches!(e.client_api_error_kind(), Some(ErrorKind::NotFound)) => Ok(None),
            Err(_) => Err(()),
        }
    }

    let stable = match fetch(client, &uid, &rid, crate::media_preview::TYPE_STABLE).await {
        Ok(v) => v,
        Err(()) => return None,
    };
    let v = match stable {
        Some(v) => Some(v),
        None => match fetch(client, &uid, &rid, crate::media_preview::TYPE_UNSTABLE).await {
            Ok(v) => v,
            Err(()) => return None,
        },
    };
    let mp = v
        .as_ref()
        .and_then(crate::media_preview::parse_media_previews_field);
    Some(
        serde_json::json!({
            "has_media_previews": mp.is_some(),
            "media_previews": mp.unwrap_or(crate::media_preview::MediaPreviews::On).to_u8(),
            "join_rule": join_rule,
        })
        .to_string(),
    )
}

// ---------------------------------------------------------------------------
// FFI impl
// ---------------------------------------------------------------------------

impl ClientFfi {
    /// Top-N glyphs from the user's MSC4356 `recent_emoji` account-data,
    /// ordered by `total` desc. Reads with the precedence stable
    /// (`m.recent_emoji`) → unstable
    /// (`io.github.johennes.msc4356.recent_emoji`) → legacy
    /// (`io.element.recent_emoji`) so existing Element users see their
    /// historical history on the first MSC4356 run without losing it. Reads
    /// the local sync cache only — no network roundtrip. Returns an empty
    /// vec when not logged in, when no blob has ever been written, or on
    /// any deserialization error: a broken blob never stalls the picker.
    #[cfg(not(test))]
    pub fn recent_emoji_top(&self, n: u32) -> Vec<String> {
        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/load_prefs".to_string(),
        );
        let entries = self
            .rt
            .block_on(async move { read_recent_emoji_entries(&client).await });
        crate::recent_emoji::top_by_count(&entries, n as usize)
    }

    #[cfg(test)]
    pub fn recent_emoji_top(&self, _n: u32) -> Vec<String> {
        Vec::new()
    }

    /// Record one use of `glyph` in the user's account-data. Fire-and-forget
    /// against the homeserver: the GET-modify-PUT round-trips would
    /// otherwise stall every emoji click, and the picker's "most used"
    /// ranking tolerates the occasional dropped bump on rapid input
    /// (matrix's last-write-wins account-data semantics merge cleanly on
    /// the next sync). Dual-writes the canonical `m.recent_emoji` and the
    /// unstable `io.github.johennes.msc4356.recent_emoji` so other MSC4356
    /// clients pick the data up regardless of which side has reached
    /// stable yet. The legacy `io.element.recent_emoji` blob is read on
    /// fallback but never written, leaving Element / other clients to
    /// manage their own copy.
    #[cfg(not(test))]
    pub fn recent_emoji_bump(&self, glyph: &str) {
        if glyph.is_empty() {
            return;
        }
        let Some(client) = self.client.clone() else {
            return;
        };
        let glyph = glyph.to_owned();
        let ad_lock = Arc::clone(&self.account_data_lock);
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            use matrix_sdk::ruma::events::GlobalAccountDataEventType;
            use matrix_sdk::ruma::serde::Raw;

            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/save_prefs".to_string(),
            );
            // Serialize the whole GET→modify→PUT against other account-data
            // writers so rapid bumps build on each other instead of racing.
            let _ad_guard = ad_lock.lock().await;
            let Ok(entries) = fetch_recent_emoji_entries(&client).await else {
                // Unreadable now: a write would replace the list with the bumped
                // glyph alone. The next pick tries again.
                return;
            };
            let bumped = crate::recent_emoji::bump(entries, &glyph);
            let content = crate::recent_emoji::serialize_msc4356(&bumped);
            let raw = match Raw::new(&content) {
                Ok(r) => r.cast_unchecked(),
                Err(_) => return,
            };
            // Dual-write to stable + unstable types. Errors are swallowed
            // by the fire-and-forget contract.
            for ty in [
                crate::recent_emoji::TYPE_STABLE,
                crate::recent_emoji::TYPE_UNSTABLE,
            ] {
                let ev_type = GlobalAccountDataEventType::from(ty);
                let _ = client
                    .account()
                    .set_account_data_raw(ev_type, raw.clone())
                    .await;
            }
            // Element's own type, so its clients see the pick. add_recent_emoji
            // does its own GET-modify-PUT and fails on a 404 when the blob does
            // not exist yet, so seed it with the full history in that case.
            if let Err(e) = client.account().add_recent_emoji(&glyph).await {
                if is_not_found(&e) {
                    let _ = client
                        .account()
                        .set_account_data(crate::recent_emoji::element_content_from(&bumped))
                        .await;
                }
            }
        });
    }

    #[cfg(test)]
    pub fn recent_emoji_bump(&self, _glyph: &str) {}

    // ----- Application prefs (im.gnomos.tesseract global account-data) -----

    #[cfg(not(test))]
    pub fn load_prefs(&self) -> String {
        let Some(client) = self.client.clone() else {
            return "{}".to_owned();
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/load_prefs".to_string(),
        );
        self.rt.block_on(async move {
            use matrix_sdk::ruma::events::GlobalAccountDataEventType;
            let et = GlobalAccountDataEventType::from("im.gnomos.tesseract");
            client
                .account()
                .account_data_raw(et)
                .await
                .ok()
                .flatten()
                .map(|r| r.json().get().to_owned())
                .unwrap_or_else(|| "{}".to_owned())
        })
    }

    #[cfg(test)]
    pub fn load_prefs(&self) -> String {
        "{}".to_owned()
    }

    #[cfg(not(test))]
    pub fn save_prefs(&self, json: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let json = json.to_owned();
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        let ad_lock = Arc::clone(&self.account_data_lock);
        let order = Arc::clone(&self.prefs_saves);
        // Numbered now, in call order, so the spawned writes can be sorted.
        let seq = order.next();
        self.rt.spawn(async move {
            use matrix_sdk::ruma::events::GlobalAccountDataEventType;
            use matrix_sdk::ruma::serde::Raw;

            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/save_prefs".to_string(),
            );
            let report = |msg: String| {
                tracing::warn!("save_prefs: {msg}");
                if order.note_result(true) {
                    if let Some(h) = handler_for_guard.as_ref() {
                        h.lock().on_error(
                            "save_prefs",
                            &crate::client::text_code_arg("save_layout_failed", &msg),
                            false,
                        );
                    }
                }
            };
            let raw = match serde_json::from_str::<serde_json::Value>(&json)
                .map_err(|e| e.to_string())
                .and_then(|v| Raw::new(&v).map_err(|e| e.to_string()))
            {
                Ok(raw) => raw,
                Err(e) => return report(format!("invalid prefs json: {e}")),
            };
            // Writes do not interleave, and an older save that a newer one has
            // overtaken is not sent: the server would keep the older document.
            let _ad_guard = ad_lock.lock().await;
            if !order.is_newest(seq) {
                return;
            }
            let et = GlobalAccountDataEventType::from("im.gnomos.tesseract");
            match client
                .account()
                .set_account_data_raw(et, raw.cast_unchecked())
                .await
            {
                Ok(_) => {
                    order.note_result(false);
                }
                Err(e) => report(e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn save_prefs(&self, _json: &str) {}

    /// Blocking variant of `save_prefs`, for window-close: `save_prefs`'s
    /// spawned task is untracked (its `JoinHandle` is discarded), so nothing
    /// stops `ClientFfi::drop` — right behind which the process exits — from
    /// tearing the runtime down before the PUT lands, silently losing the
    /// just-closed window's room layout. This blocks the calling thread
    /// until the write completes or `SAVE_PREFS_SHUTDOWN_TIMEOUT` elapses,
    /// so the caller can be sure the save has actually happened (or
    /// definitively failed/timed out) before shutdown proceeds.
    #[cfg(not(test))]
    pub fn save_prefs_blocking(&self, json: &str) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;

        const SAVE_PREFS_SHUTDOWN_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(3);

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let Ok(raw_value) = serde_json::from_str::<serde_json::Value>(json) else {
            return err("invalid json");
        };
        let Ok(raw) = Raw::new(&raw_value) else {
            return err("invalid json");
        };
        let ad_lock = Arc::clone(&self.account_data_lock);
        let order = Arc::clone(&self.prefs_saves);
        let seq = order.next();
        let _in_flight = self.in_flight_guard("save-prefs");
        self.rt.block_on(async move {
            let et = GlobalAccountDataEventType::from("im.gnomos.tesseract");
            // The lock and the newest check are inside the timeout, so waiting
            // behind a write in flight is bounded too.
            let write = async move {
                let _ad_guard = ad_lock.lock().await;
                if !order.is_newest(seq) {
                    // A later save has been queued and carries this state.
                    return Ok(());
                }
                client
                    .account()
                    .set_account_data_raw(et, raw.cast_unchecked())
                    .await
                    .map(|_| ())
            };
            match tokio::time::timeout(SAVE_PREFS_SHUTDOWN_TIMEOUT, write).await {
                Ok(Ok(())) => ok(""),
                Ok(Err(e)) => err(format!("save prefs failed: {e}")),
                Err(_) => err("save prefs timed out"),
            }
        })
    }

    #[cfg(test)]
    pub fn save_prefs_blocking(&self, _json: &str) -> OpResult {
        ok("")
    }

    // ----- MSC4278 media-preview config (m.media_preview_config) -----

    /// Async form: spawns the cache read on
    /// the tokio runtime and fires `on_media_preview_config_ready(request_id,
    /// config_json)` on completion. Does not pin a C++ worker thread.
    /// `config_json` is `{"media_previews":N,"invite_avatars":bool}`.
    #[cfg(not(test))]
    pub fn media_preview_config_async(&self, request_id: u64) {
        let default_json = r#"{"media_previews":2,"invite_avatars":true}"#;
        let Some(client) = self.client.clone() else {
            if let Some(ref h) = self.handler {
                h.lock()
                    .on_media_preview_config_ready(request_id, default_json);
            }
            return;
        };
        let handler = self.handler.clone();
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/get_media_preview_config".to_string(),
            );
            let cfg = read_media_preview_config(&client).await;
            let json = format!(
                r#"{{"media_previews":{},"invite_avatars":{}}}"#,
                cfg.media_previews.to_u8(),
                cfg.invite_avatars,
            );
            if let Some(h) = handler {
                h.lock().on_media_preview_config_ready(request_id, &json);
            }
        });
    }
    #[cfg(test)]
    pub fn media_preview_config_async(&self, _request_id: u64) {}

    /// Async counterpart of `room_media_preview_override`. Spawns the cache
    /// read on the tokio runtime and fires
    /// `on_room_preview_override_ready(request_id, override_json)` on
    /// completion. Does not pin a C++ worker thread.
    /// `override_json` is
    /// `{"has_media_previews":bool,"media_previews":N,"join_rule":"..."}`.
    ///
    /// After firing that callback with the fast local-cache snapshot (so
    /// timeline-gating on room switch isn't delayed by a network round
    /// trip), also verifies the value directly against the server in the
    /// background: sliding sync's account-data extension only delivers a
    /// room's account data once that room is in the "room subscriptions"
    /// set (see `set_room_media_preview_override`'s doc), which is only
    /// pushed once its timeline is actually subscribed to — a genuine
    /// ordering dependency on a fresh room switch (e.g. right after app
    /// startup restores the last-open room), not a transient race that
    /// resolves on its own. If the live value disagrees with the local
    /// snapshot, fires `on_room_media_preview_override_updated(room_id,
    /// live_json)` to correct it.
    #[cfg(not(test))]
    pub fn room_media_preview_override_async(&self, request_id: u64, room_id: &str) {
        let Some(client) = self.client.clone() else {
            if let Some(ref h) = self.handler {
                h.lock()
                    .on_room_preview_override_ready(request_id, &none_room_override_json());
            }
            return;
        };
        let room_id = room_id.to_owned();
        let handler = self.handler.clone();
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/room_media_preview_override".to_string(),
            );
            let local = read_room_media_preview_override_json(&client, &room_id).await;
            if let Some(h) = handler.as_ref() {
                h.lock().on_room_preview_override_ready(request_id, &local);
            }

            if let Some(live) = fetch_room_media_preview_override_live(&client, &room_id).await {
                if live != local {
                    if let Some(h) = handler {
                        h.lock()
                            .on_room_media_preview_override_updated(&room_id, &live);
                    }
                }
            }
        });
    }
    #[cfg(test)]
    pub fn room_media_preview_override_async(&self, _request_id: u64, _room_id: &str) {}

    /// Write (or clear) the per-room MSC4278 `media_previews` override for
    /// `room_id`, dual-writing stable + unstable room-account-data types.
    /// Blocking — worker thread (mirrors `set_room_topic` in room_list.rs):
    /// the caller (`ShellBase::apply_room_settings_`) needs to know
    /// synchronously whether the write actually reached the homeserver, so
    /// it can surface a failure like every other room-settings field instead
    /// of silently discarding one as the old fire-and-forget version did.
    /// `has_override == false` clears the override (`media_previews` ignored).
    /// Foreign changes to this override (another device, or this write's own
    /// late echo) are separately reconciled for the recently-active room set
    /// — see `sync.rs`'s use of `read_room_media_preview_override_json`.
    #[cfg(not(test))]
    pub fn set_room_media_preview_override(
        &self,
        room_id: &str,
        has_override: bool,
        media_previews: u8,
    ) -> OpResult {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let mode =
            has_override.then(|| crate::media_preview::MediaPreviews::from_u8(media_previews));
        let content = crate::media_preview::serialize_room_override(mode);
        let raw = match matrix_sdk::ruma::serde::Raw::new(&content) {
            Ok(r) => r.cast_unchecked(),
            Err(e) => return err(e.to_string()),
        };
        let ad_lock = Arc::clone(&self.account_data_lock);
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/set_room_media_preview_override".to_string(),
        );
        self.rt.block_on(async move {
            use matrix_sdk::ruma::events::RoomAccountDataEventType;

            let _ad_guard = ad_lock.lock().await;
            for ty in [
                crate::media_preview::TYPE_STABLE,
                crate::media_preview::TYPE_UNSTABLE,
            ] {
                let ev_type = RoomAccountDataEventType::from(ty);
                if let Err(e) = room.set_account_data_raw(ev_type, raw.clone()).await {
                    return err(e.to_string());
                }
            }
            ok("")
        })
    }

    #[cfg(test)]
    pub fn set_room_media_preview_override(
        &self,
        _room_id: &str,
        _has_override: bool,
        _media_previews: u8,
    ) -> OpResult {
        err("not logged in")
    }

    /// Write the global MSC4278 config, dual-writing the stable and unstable
    /// account-data types so other MSC4278 clients pick it up regardless of
    /// which side has reached stable. Fire-and-forget against the homeserver;
    /// the echo arrives on the next sync and triggers
    /// `on_media_preview_config_updated`.
    #[cfg(not(test))]
    pub fn set_media_preview_config(&self, media_previews: u8, invite_avatars: bool) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let cfg = crate::media_preview::Config {
            media_previews: crate::media_preview::MediaPreviews::from_u8(media_previews),
            invite_avatars,
        };
        let ad_lock = Arc::clone(&self.account_data_lock);
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            use matrix_sdk::ruma::events::GlobalAccountDataEventType;
            use matrix_sdk::ruma::serde::Raw;

            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/set_media_preview_config".to_string(),
            );
            let _ad_guard = ad_lock.lock().await;
            let content = crate::media_preview::serialize(cfg);
            let raw = match Raw::new(&content) {
                Ok(r) => r.cast_unchecked(),
                Err(_) => return,
            };
            for ty in [
                crate::media_preview::TYPE_STABLE,
                crate::media_preview::TYPE_UNSTABLE,
            ] {
                let ev_type = GlobalAccountDataEventType::from(ty);
                let _ = client
                    .account()
                    .set_account_data_raw(ev_type, raw.clone())
                    .await;
            }
        });
    }

    #[cfg(test)]
    pub fn set_media_preview_config(&self, _media_previews: u8, _invite_avatars: bool) {}

    pub fn user_id(&self) -> String {
        self.client
            .as_ref()
            .and_then(|c| c.user_id())
            .map(|id| id.to_string())
            .unwrap_or_default()
    }

    pub fn current_user_display_name(&self) -> String {
        let Some(client) = self.client.clone() else {
            return String::new();
        };
        #[cfg(not(test))]
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/get_display_name".to_string(),
        );
        self.rt.block_on(async move {
            client
                .account()
                .get_display_name()
                .await
                .ok()
                .flatten()
                .unwrap_or_default()
        })
    }

    pub fn current_user_avatar_url(&self) -> String {
        let Some(client) = self.client.clone() else {
            return String::new();
        };
        #[cfg(not(test))]
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/get_avatar_url".to_string(),
        );
        self.rt.block_on(async move {
            client
                .account()
                .get_avatar_url()
                .await
                .ok()
                .flatten()
                .map(|u| u.to_string())
                .unwrap_or_default()
        })
    }

    // -----------------------------------------------------------------------
    // Ignored users / profile edits
    // -----------------------------------------------------------------------

    /// Non-blocking counterpart of `ignore_user`. Spawns the SDK call as a
    /// tokio task; no callback — failures are logged internally.
    #[cfg(not(test))]
    pub fn ignore_user_async(&self, user_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(user_id) else {
            return;
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/ignore_user".to_string(),
            );
            let _ = client.account().ignore_user(&uid).await;
        });
    }
    #[cfg(test)]
    pub fn ignore_user_async(&self, _user_id: &str) {}

    /// Non-blocking counterpart of `unignore_user`. Spawns the SDK call as a
    /// tokio task; no callback — failures are logged internally.
    #[cfg(not(test))]
    pub fn unignore_user_async(&self, user_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(user_id) else {
            return;
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/unignore_user".to_string(),
            );
            let _ = client.account().unignore_user(&uid).await;
        });
    }
    #[cfg(test)]
    pub fn unignore_user_async(&self, _user_id: &str) {}

    #[cfg(not(test))]
    pub fn set_display_name(&self, name: &str) -> OpResult {
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/set_display_name".to_string(),
        );
        match self
            .rt
            .block_on(client.account().set_display_name(Some(name)))
        {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn set_display_name(&self, _name: &str) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn upload_avatar(&self, bytes: &[u8], mime_type: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let data = bytes.to_vec();
        let mime: mime::Mime = match mime_type.parse() {
            Ok(m) => m,
            Err(_) => return err(format!("invalid mime type: {mime_type}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/upload_avatar".to_string(),
        );
        let Some(data) = super::strip_meta::strip_image_or_refuse(&data, mime_type) else {
            return err("metadata can't be removed from this image");
        };
        let data = data.into_owned();
        match self.rt.block_on(async {
            let mxc = upload_bytes(&client, data, &mime).await?;
            client.account().set_avatar_url(Some(&mxc)).await?;
            Ok::<_, matrix_sdk::Error>(mxc.to_string())
        }) {
            Ok(mxc) => ok(mxc),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn upload_avatar(&self, _bytes: &[u8], _mime_type: &str) -> OpResult {
        err("not logged in")
    }

    /// Upload bytes to the media server; returns the mxc:// URI in OpResult.message.
    /// Does NOT change the user's global profile avatar.
    #[cfg(not(test))]
    pub fn upload_media(&self, bytes: &[u8], mime_type: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let data = bytes.to_vec();
        let mime: mime::Mime = match mime_type.parse() {
            Ok(m) => m,
            Err(_) => return err(format!("invalid mime type: {mime_type}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/upload_media".to_string(),
        );
        let Some(data) = super::strip_meta::strip_image_or_refuse(&data, mime_type) else {
            return err("metadata can't be removed from this image");
        };
        let data = data.into_owned();
        match self.rt.block_on(upload_bytes(&client, data, &mime)) {
            Ok(mxc) => ok(mxc.to_string()),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn upload_media(&self, _bytes: &[u8], _mime_type: &str) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn remove_avatar(&self) -> OpResult {
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/remove_avatar".to_string(),
        );
        match self.rt.block_on(client.account().set_avatar_url(None)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn remove_avatar(&self) -> OpResult {
        err("not logged in")
    }

    // -----------------------------------------------------------------------
    // Devices / sessions
    // -----------------------------------------------------------------------

    pub fn device_id(&self) -> String {
        self.client
            .as_ref()
            .and_then(|c| c.device_id())
            .map(|id| id.to_string())
            .unwrap_or_default()
    }

    #[cfg(not(test))]
    pub fn list_devices(&self) -> Vec<crate::ffi::DeviceFfi> {
        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        let current_device = client.device_id().map(|d| d.to_owned());
        let user_id = client.user_id().map(|u| u.to_owned());
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/list_devices".to_string(),
        );
        self.rt.block_on(async move {
            let response = match client.devices().await {
                Ok(r) => r,
                Err(e) => {
                    tracing::warn!("list_devices: {e}");
                    return Vec::new();
                }
            };
            let mut out = Vec::with_capacity(response.devices.len());
            for d in response.devices {
                let id_str = d.device_id.to_string();
                let verification = if let Some(uid) = user_id.as_deref() {
                    match client.encryption().get_device(uid, &d.device_id).await {
                        Ok(Some(dev)) => {
                            if dev.is_verified() {
                                2u8
                            } else {
                                1u8
                            }
                        }
                        Ok(None) => 0u8,
                        Err(_) => 0u8,
                    }
                } else {
                    0u8
                };
                let is_current = current_device
                    .as_ref()
                    .map(|c| c.as_str() == id_str.as_str())
                    .unwrap_or(false);
                out.push(crate::ffi::DeviceFfi {
                    device_id: id_str,
                    display_name: d.display_name.unwrap_or_default(),
                    last_seen_ip: d.last_seen_ip.unwrap_or_default(),
                    last_seen_ts: d.last_seen_ts.map(|ts| u64::from(ts.get())).unwrap_or(0),
                    verification_state: verification,
                    is_current,
                });
            }
            // Current device first; then by last_seen_ts desc; stable on ties.
            out.sort_by(|a, b| {
                b.is_current
                    .cmp(&a.is_current)
                    .then_with(|| b.last_seen_ts.cmp(&a.last_seen_ts))
            });
            out
        })
    }
    #[cfg(test)]
    pub fn list_devices(&self) -> Vec<crate::ffi::DeviceFfi> {
        Vec::new()
    }

    #[cfg(not(test))]
    pub fn set_device_display_name(&self, device_id: &str, name: &str) -> OpResult {
        use matrix_sdk::ruma::OwnedDeviceId;
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let owned: OwnedDeviceId = device_id.into();
        let trimmed = name.to_owned();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/set_device_display_name".to_string(),
        );
        let result = self
            .rt
            .block_on(async move { client.rename_device(&owned, &trimmed).await });
        match result {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn set_device_display_name(&self, _device_id: &str, _name: &str) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn begin_delete_device(&self, device_id: &str) -> crate::ffi::DeleteDeviceBegin {
        use matrix_sdk::ruma::OwnedDeviceId;
        let Some(client) = self.client.clone() else {
            return crate::ffi::DeleteDeviceBegin {
                ok: false,
                message: "not logged in".into(),
                needs_uia: false,
                fallback_url: String::new(),
                session: String::new(),
                needs_password: false,
            };
        };
        let homeserver = client.homeserver().to_string();
        let owned: OwnedDeviceId = device_id.into();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/begin_delete_device".to_string(),
        );
        self.rt.block_on(async move {
            // OAuth (MAS) homeservers don't serve `/delete_devices`; the user
            // ends the session on the account-management page instead.
            if client.oauth().full_session().is_some() {
                return oauth_delete_device_begin(&client, &owned).await;
            }
            match client.delete_devices(&[owned], None).await {
                Ok(_) => crate::ffi::DeleteDeviceBegin {
                    ok: true,
                    message: String::new(),
                    needs_uia: false,
                    fallback_url: String::new(),
                    session: String::new(),
                    needs_password: false,
                },
                Err(http_err) => {
                    if let Some(info) = http_err.as_uiaa_response() {
                        let session = info.session.clone().unwrap_or_default();
                        let (needs_password, fallback_url) = match super::uia::method_for(info) {
                            super::uia::UiaMethod::Password => (true, String::new()),
                            super::uia::UiaMethod::Fallback(stage) => {
                                (false, build_uia_fallback_url(&homeserver, &stage, &session))
                            }
                        };
                        crate::ffi::DeleteDeviceBegin {
                            ok: true,
                            message: String::new(),
                            needs_uia: true,
                            fallback_url,
                            session,
                            needs_password,
                        }
                    } else {
                        crate::ffi::DeleteDeviceBegin {
                            ok: false,
                            message: http_err.to_string(),
                            needs_uia: false,
                            fallback_url: String::new(),
                            session: String::new(),
                            needs_password: false,
                        }
                    }
                }
            }
        })
    }
    #[cfg(test)]
    pub fn begin_delete_device(&self, _device_id: &str) -> crate::ffi::DeleteDeviceBegin {
        crate::ffi::DeleteDeviceBegin {
            ok: false,
            message: "not logged in".into(),
            needs_uia: false,
            fallback_url: String::new(),
            session: String::new(),
            needs_password: false,
        }
    }

    #[cfg(not(test))]
    pub fn complete_delete_device_with_password(
        &self,
        device_id: &str,
        session: &str,
        password: &str,
    ) -> OpResult {
        use matrix_sdk::ruma::api::client::uiaa;
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let Some(user) = client.user_id().map(|u| u.to_string()) else {
            return err("not logged in");
        };
        let mut auth = uiaa::Password::new(
            uiaa::UserIdentifier::Matrix(uiaa::MatrixUserIdentifier::new(user)),
            password.to_owned(),
        );
        auth.session = Some(session.to_owned());
        let owned: matrix_sdk::ruma::OwnedDeviceId = device_id.into();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/complete_delete_device".to_string(),
        );
        match self.rt.block_on(async move {
            client
                .delete_devices(&[owned], Some(uiaa::AuthData::Password(auth)))
                .await
        }) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn complete_delete_device_with_password(
        &self,
        _device_id: &str,
        _session: &str,
        _password: &str,
    ) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn complete_delete_device(&self, device_id: &str, session: &str) -> OpResult {
        use matrix_sdk::ruma::api::client::uiaa;
        use matrix_sdk::ruma::OwnedDeviceId;
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let owned: OwnedDeviceId = device_id.into();
        if client.oauth().full_session().is_some() {
            // The session was ended on the account-management page: confirm
            // the device is really gone instead of replaying a UIA session.
            let _guard = super::InFlightGuard::new(
                &self.in_flight,
                &self.handler,
                #[cfg(debug_assertions)]
                &self.in_flight_urls,
                #[cfg(debug_assertions)]
                "account/complete_delete_device".to_string(),
            );
            return match self.rt.block_on(client.devices()) {
                Ok(r) if r.devices.iter().any(|d| d.device_id == owned) => {
                    err(super::DEVICE_STILL_SIGNED_IN)
                }
                Ok(_) => ok(""),
                Err(e) => err(e.to_string()),
            };
        }
        let auth = uiaa::AuthData::FallbackAcknowledgement(uiaa::FallbackAcknowledgement::new(
            session.to_owned(),
        ));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/complete_delete_device".to_string(),
        );
        match self
            .rt
            .block_on(client.delete_devices(&[owned], Some(auth)))
        {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }
    #[cfg(test)]
    pub fn complete_delete_device(&self, _device_id: &str, _session: &str) -> OpResult {
        err("not logged in")
    }

    // -----------------------------------------------------------------------
    // Presence
    // -----------------------------------------------------------------------

    #[cfg(not(test))]
    pub fn set_presence(&self, state: u8) -> OpResult {
        use matrix_sdk::ruma::presence::PresenceState;
        let presence = match state {
            1 => PresenceState::Online,
            2 => PresenceState::Unavailable,
            3 => PresenceState::Offline,
            _ => return err(format!("invalid presence state {state}")),
        };
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/set_presence".to_string(),
        );
        let result = self
            .rt
            .block_on(async move { set_presence_keeping_status(&client, presence).await });
        match result {
            Ok(()) => ok(""),
            Err(e) => err(e),
        }
    }
    #[cfg(test)]
    pub fn set_presence(&self, state: u8) -> OpResult {
        if !matches!(state, 1 | 2 | 3) {
            return err(format!("invalid presence state {state}"));
        }
        err("not logged in")
    }

    /// Non-blocking counterpart of `set_presence`. Spawns the PUT as a tokio
    /// task; no callback — failures are silently ignored.
    #[cfg(not(test))]
    pub fn set_presence_async(&self, state: u8) {
        use matrix_sdk::ruma::presence::PresenceState;
        let presence = match state {
            1 => PresenceState::Online,
            2 => PresenceState::Unavailable,
            3 => PresenceState::Offline,
            _ => return,
        };
        let Some(client) = self.client.clone() else {
            return;
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "account/set_presence".to_string(),
            );
            let _ = set_presence_keeping_status(&client, presence).await;
        });
    }
    #[cfg(test)]
    pub fn set_presence_async(&self, _state: u8) {}

    /// Return room ID of an existing DM with user_id, or create one.
    /// `reason` is optional (empty = no reason) and, when set on a newly
    /// created DM, is attached to the invite — see `create_dm_with_reason`.
    /// Ignored on the existing-DM fast path (the user is already a member).
    /// Returns empty string on error. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn get_or_create_dm(&self, user_id: &str, reason: &str) -> String {
        let Some(client) = self.client.as_ref() else {
            return String::new();
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(user_id) else {
            return String::new();
        };
        let http = self.http_client.clone();
        let use_msc4491 = !reason.is_empty() && *self.supports_invite_reason.read().unwrap();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/get_or_create_dm".to_string(),
        );
        self.rt.block_on(async {
            // Look for an existing DM with this user. Functional members
            // (bridge bots, per MSC4171) are excluded from the member count
            // so a bridged 1:1 (you + bot + puppet) still matches as a DM.
            for room in client.joined_rooms() {
                if room.is_direct().await.unwrap_or(false) {
                    if let Ok(ids) = room
                        .human_member_ids(matrix_sdk::RoomMemberships::JOIN)
                        .await
                    {
                        if ids.len() == 2
                            && ids.iter().any(|id| *id == uid)
                            && client
                                .user_id()
                                .is_some_and(|me| ids.iter().any(|id| id == me))
                        {
                            return room.room_id().to_string();
                        }
                    }
                }
            }
            // Create a new DM
            if reason.is_empty() {
                match client.create_dm(&uid).await {
                    Ok(room) => room.room_id().to_string(),
                    Err(_) => String::new(),
                }
            } else if use_msc4491 {
                Self::create_dm_atomic_with_reason(client, &http, &uid, reason)
                    .await
                    .unwrap_or_default()
            } else {
                Self::create_dm_with_reason(client, &uid, reason).await
            }
        })
    }

    #[cfg(test)]
    pub fn get_or_create_dm(&self, _user_id: &str, _reason: &str) -> String {
        String::new()
    }

    /// Builds the same request `matrix_sdk::Client::create_dm` builds
    /// internally, except `invite` is passed in explicitly rather than
    /// always being the one target user: the two-step fallback (no MSC4491
    /// support) needs `invite` left empty — `create_dm` invites the user
    /// atomically inside this same request with no reason slot, so leaving
    /// them here and inviting again afterward would hit "already invited"
    /// on the follow-up call — while the MSC4491 atomic path
    /// (`build_msc4491_dm_create_room_body`) wants `invite` populated with
    /// the one target user, since the reason rides along as an extra JSON
    /// key merged onto this same request's fields. Pulled out as a pure
    /// function so its shape (is_direct, preset, the encryption and call-slot
    /// initial_state entries) can be unit tested without a live homeserver.
    fn build_dm_create_room_request(
        invite: Vec<matrix_sdk::ruma::OwnedUserId>,
    ) -> matrix_sdk::ruma::api::client::room::create_room::v3::Request {
        use matrix_sdk::ruma::api::client::room::create_room::v3::{Request, RoomPreset};
        use matrix_sdk::ruma::events::{
            room::encryption::RoomEncryptionEventContent, InitialStateEvent,
        };

        let mut request = Request::new();
        request.is_direct = true;
        request.preset = Some(RoomPreset::TrustedPrivateChat);
        request.invite = invite;
        request.initial_state = vec![
            InitialStateEvent::with_empty_state_key(
                RoomEncryptionEventContent::with_recommended_defaults(),
            )
            .to_raw_any(),
            // MSC4196: a private room starts with calls enabled.
            crate::client::rtc::mrtc_membership::slot_initial_state_event(true),
        ];
        request
    }

    /// Builds the JSON body for an atomic MSC4491 DM-creation call: the same
    /// fields `build_dm_create_room_request` sets (with `invite` populated
    /// with the one target user), plus the extra unstable key. Pure/no I/O —
    /// mirrors `room_list.rs`'s `build_msc4491_create_room_body`; see that
    /// function's doc comment for why the request is re-serialized
    /// field-by-field instead of as one aggregate value (the whole
    /// `create_room::v3::Request` struct doesn't implement `Serialize` in
    /// this dependency configuration).
    fn build_msc4491_dm_create_room_body(
        user_id: &matrix_sdk::ruma::UserId,
        reason: &str,
    ) -> serde_json::Value {
        let request = Self::build_dm_create_room_request(vec![user_id.to_owned()]);
        let mut body = serde_json::json!({
            "is_direct": request.is_direct,
            "preset": request.preset,
            "invite": request.invite,
            "initial_state": request.initial_state,
        });
        body["uk.timedout.msc4491.invite_reason"] = serde_json::json!(reason);
        body
    }

    /// Creates a new DM with `user_id`, attaching `reason` to the invite via
    /// a follow-up call (mirrors `matrix_sdk::Client::create_dm`, which
    /// invites atomically with no reason support). Returns the new room ID,
    /// or empty on error creating the room itself.
    ///
    /// `mark_as_dm`/the reason-carrying invite are both best-effort: by the
    /// time they run the room already exists, so failing the whole call
    /// over either of them would report an error to the UI while leaving a
    /// real room behind — and a user-initiated retry wouldn't find it via
    /// `get_or_create_dm`'s existing-DM fast path (which requires the
    /// invitee to already be a member), silently creating a second, orphan
    /// DM. `Client::create_room` already treats its own internal
    /// `mark_as_dm` call the same way (log-and-continue), for the same
    /// reason.
    #[cfg(not(test))]
    async fn create_dm_with_reason(
        client: &matrix_sdk::Client,
        user_id: &matrix_sdk::ruma::UserId,
        reason: &str,
    ) -> String {
        let request = Self::build_dm_create_room_request(Vec::new());
        let Ok(room) = client.create_room(request).await else {
            return String::new();
        };
        if let Err(e) = client
            .account()
            .mark_as_dm(room.room_id(), &[user_id.to_owned()])
            .await
        {
            tracing::error!("Failed to mark new DM room as DM: {e}");
        }
        if let Err(e) = ClientFfi::invite_user_with_reason(&room, user_id, reason).await {
            tracing::error!("Failed to attach reason to new DM invite: {e}");
        }
        room.room_id().to_string()
    }

    /// Atomic MSC4491 counterpart of `create_dm_with_reason`: attaches
    /// `reason` inside the createRoom call itself (see
    /// `build_msc4491_dm_create_room_body`) via
    /// `ClientFfi::send_msc4491_create_room` (shared with `room_list.rs`'s
    /// room-creation path — generic client/http/body-in, room-id-or-error-
    /// out, nothing room-creation-specific about it). `mark_as_dm` is still
    /// needed here even though the atomic body sets `is_direct: true`:
    /// that field is only ever a hint to the *invitee's* client for how to
    /// render the invite — marking the room as a DM in the *current* user's
    /// own account data is purely a client-side action neither `is_direct`
    /// nor the homeserver ever performs automatically. Best-effort, same
    /// rationale as `create_dm_with_reason`'s own `mark_as_dm` call: the
    /// room already exists by this point, so failing the whole call over
    /// it would risk a duplicate orphan DM on a user-initiated retry.
    #[cfg(not(test))]
    async fn create_dm_atomic_with_reason(
        client: &matrix_sdk::Client,
        http: &reqwest::Client,
        user_id: &matrix_sdk::ruma::UserId,
        reason: &str,
    ) -> Result<String, String> {
        let body = Self::build_msc4491_dm_create_room_body(user_id, reason);
        let room_id = ClientFfi::send_msc4491_create_room(client, http, body).await?;
        let Ok(parsed_room_id) = <&matrix_sdk::ruma::RoomId>::try_from(room_id.as_str()) else {
            return Ok(room_id);
        };
        if let Err(e) = client
            .account()
            .mark_as_dm(parsed_room_id, &[user_id.to_owned()])
            .await
        {
            tracing::error!("Failed to mark new DM room as DM: {e}");
        }
        Ok(room_id)
    }

    /// Async counterpart of `resolve_user_profile`. Delegates to
    /// `get_extended_profile_async` and fires the same
    /// `on_extended_profile_ready(request_id, profile_json)` callback.
    /// Does not pin a C++ worker thread.
    pub fn resolve_user_profile_async(&self, request_id: u64, user_id: &str) {
        self.get_extended_profile_async(request_id, user_id);
    }

    // -----------------------------------------------------------------------
    // Homeserver discovery
    // -----------------------------------------------------------------------

    // Fetch .well-known/matrix/client and return m.homeserver.base_url, or
    // None if the server returned non-2xx or the key is absent.
    #[cfg(not(test))]
    async fn fetch_well_known(http: &reqwest::Client, server: &str) -> Option<String> {
        let url = format!("https://{}/.well-known/matrix/client", server);
        let resp = http.get(&url).send().await.ok()?;
        if !resp.status().is_success() {
            return None;
        }
        let body: serde_json::Value = resp.json().await.ok()?;
        let base = body["m.homeserver"]["base_url"]
            .as_str()?
            .trim_end_matches('/')
            .to_owned();
        // A published http:// base would carry credentials in cleartext; ignore it
        // and let the caller fall back to https://{server}.
        base.starts_with("https://").then_some(base)
    }

    // Confirm the candidate base URL actually speaks Matrix by hitting
    // /_matrix/client/versions and expecting any 2xx response.
    #[cfg(not(test))]
    async fn validate_homeserver(http: &reqwest::Client, base_url: &str) -> ValidateOutcome {
        let url = format!("{}/_matrix/client/versions", base_url);
        match http.get(&url).send().await {
            Ok(r) if r.status().is_success() => ValidateOutcome::Ok,
            Ok(_) => ValidateOutcome::NotMatrix,
            Err(e) if e.is_timeout() => ValidateOutcome::Timeout,
            Err(_) => ValidateOutcome::ConnectionFailed,
        }
    }

    // Best-effort probe of the homeserver's `GET /login` flows (password, SSO,
    // identity providers). Isolated from `homeserver_supports_registration`
    // (oauth.rs) — a separate, additive probe with no shared code path, so it
    // carries no regression risk to the existing OIDC "Create an account" gate.
    #[cfg(not(test))]
    #[cfg(feature = "legacy_login")]
    async fn probe_login_methods(http: &reqwest::Client, base_url: &str) -> LoginMethods {
        let url = format!("{base_url}/_matrix/client/v3/login");
        let Ok(resp) = http.get(&url).send().await else {
            return LoginMethods::default();
        };
        let Ok(body) = resp.json::<serde_json::Value>().await else {
            return LoginMethods::default();
        };
        parse_login_methods(&body)
    }

    /// Discover the homeserver base URL for a server name or Matrix ID.
    /// Returns JSON: `{"base_url":"https://...","error":"","supports_password":bool,
    /// "supports_sso":bool,"identity_providers":[{"id","name","icon","brand"}]}`
    /// on success or the same shape with an empty `base_url`, an `error` and no
    /// sign-in methods on failure. Uses raw HTTP — no SDK Client construction required.
    fn discovery_json_str(base_url: &str, error: &str, methods: &LoginMethods) -> String {
        serde_json::json!({
            "base_url": base_url,
            "error": error,
            "supports_password": methods.password,
            "supports_sso": methods.sso,
            "identity_providers": methods.identity_providers,
        })
        .to_string()
    }

    #[cfg(not(test))]
    pub fn discover_homeserver(&self, server_name_or_mxid: &str) -> String {
        let input = server_name_or_mxid.trim();

        // Extract server name from a full MXID (@user:server.org → server.org).
        let server = if input.starts_with('@') {
            match input.find(':') {
                Some(i) => &input[i + 1..],
                None => {
                    return Self::discovery_json_str(
                        "",
                        "Invalid Matrix ID — expected @user:server",
                        &LoginMethods::default(),
                    );
                }
            }
        } else {
            input
        };

        if server.is_empty() {
            return Self::discovery_json_str("", "", &LoginMethods::default());
        }

        let server = server.to_owned();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "account/discover_homeserver".to_string(),
        );
        self.rt.block_on(async move {
            let http = match crate::net_proxy::apply(reqwest::Client::builder())
                .timeout(std::time::Duration::from_secs(5))
                .build()
            {
                Ok(c) => c,
                Err(e) => return Self::discovery_json_str("", &e.to_string(), &LoginMethods::default()),
            };

            // Plain http would send the password and tokens in cleartext, so only
            // https homeservers are accepted, whether typed in or published in
            // .well-known. The user gets a clear reason, not a silent fallback.
            if server.starts_with("http://") {
                return Self::discovery_json_str(
                    "",
                    "Use an https:// address; plain http is not accepted for a homeserver",
                    &LoginMethods::default(),
                );
            }
            let (candidate, outcome) = if server.starts_with("https://") {
                // Caller passed a full URL — validate it directly.
                let candidate = server.trim_end_matches('/').to_owned();
                let outcome = Self::validate_homeserver(&http, &candidate).await;
                (candidate, outcome)
            } else {
                // Try .well-known first; fall back to https://{server} on failure.
                // A failed well-known lookup is an expected fallback trigger, not
                // a reportable error — only the outcome of validating whichever
                // candidate we actually land on gets surfaced to the user.
                let candidate = Self::fetch_well_known(&http, &server)
                    .await
                    .unwrap_or_else(|| format!("https://{}", server));
                let outcome = Self::validate_homeserver(&http, &candidate).await;
                (candidate, outcome)
            };

            match outcome {
                ValidateOutcome::Ok => {
                    #[cfg(feature = "legacy_login")]
                    let methods = Self::probe_login_methods(&http, &candidate).await;
                    #[cfg(not(feature = "legacy_login"))]
                    let methods = LoginMethods::default();

                    Self::discovery_json_str(&candidate, "", &methods)
                }
                ValidateOutcome::Timeout => Self::discovery_json_str(
                    "",
                    &format!("{server} took too long to respond"),
                    &LoginMethods::default(),
                ),
                ValidateOutcome::ConnectionFailed => Self::discovery_json_str(
                    "",
                    &format!(
                        "Could not connect to {server} — check the address and your internet connection"
                    ),
                    &LoginMethods::default(),
                ),
                ValidateOutcome::NotMatrix => Self::discovery_json_str(
                    "",
                    &format!("{server} doesn't appear to be a Matrix homeserver"),
                    &LoginMethods::default(),
                ),
            }
        })
    }

    #[cfg(test)]
    pub fn discover_homeserver(&self, _: &str) -> String {
        r#"{"base_url":"","error":"","supports_password":false,"supports_sso":false,"identity_providers":[]}"#.to_owned()
    }
}

/// One identity provider advertised by an `m.login.sso` flow.
#[derive(Debug, Default, Clone, PartialEq, serde::Serialize)]
pub(crate) struct IdentityProviderInfo {
    pub id: String,
    pub name: String,
    /// `mxc://` icon URI, or empty.
    pub icon: String,
    /// Brand hint such as `github`, or empty.
    pub brand: String,
}

/// Sign-in methods a homeserver advertises on `GET /login`.
#[derive(Debug, Default, Clone, PartialEq)]
pub(crate) struct LoginMethods {
    pub password: bool,
    pub sso: bool,
    pub identity_providers: Vec<IdentityProviderInfo>,
}

/// Parse a `GET /_matrix/client/v3/login` response body into sign-in methods.
/// Works on raw JSON because the unstable MSC3824 compatibility key is not
/// modelled by the SDK. Pure/sync so it's unit-testable without a network.
#[cfg(feature = "legacy_login")]
fn parse_login_methods(body: &serde_json::Value) -> LoginMethods {
    let mut methods = LoginMethods::default();
    let Some(flows) = body["flows"].as_array() else {
        return methods;
    };
    for flow in flows {
        match flow["type"].as_str() {
            Some("m.login.password") => methods.password = true,
            Some("m.login.sso") => {
                // A MAS-delegated homeserver lists SSO only for compatibility
                // with legacy clients; it is really OIDC, handled elsewhere.
                if flow["org.matrix.msc3824.delegated_oidc_compatibility"].as_bool() == Some(true) {
                    continue;
                }
                methods.sso = true;
                let Some(providers) = flow["identity_providers"].as_array() else {
                    continue;
                };
                for idp in providers {
                    let Some(id) = idp["id"].as_str().filter(|s| !s.is_empty()) else {
                        continue;
                    };
                    let text = |k: &str| idp[k].as_str().unwrap_or("").to_owned();
                    let name = idp["name"]
                        .as_str()
                        .filter(|s| !s.is_empty())
                        .unwrap_or(id)
                        .to_owned();
                    methods.identity_providers.push(IdentityProviderInfo {
                        id: id.to_owned(),
                        name,
                        icon: text("icon"),
                        brand: text("brand"),
                    });
                }
            }
            _ => {}
        }
    }
    methods
}

#[cfg(test)]
mod account_dm_tests {
    use super::ClientFfi;

    fn user_id() -> matrix_sdk::ruma::OwnedUserId {
        matrix_sdk::ruma::UserId::parse("@bob:example.org").unwrap()
    }

    // Regression guard: this must stay empty when the two-step fallback is
    // used. `Client::create_dm` (what `build_dm_create_room_request` mirrors)
    // invites atomically inside this same request — if `invite` were ever
    // repopulated here for that path, the follow-up `invite_user_with_reason`
    // call in `create_dm_with_reason` would hit "already invited" on the
    // homeserver, which is exactly the bug this whole two-step design exists
    // to avoid.
    #[test]
    fn dm_create_request_leaves_invite_empty_when_excluded() {
        let request = ClientFfi::build_dm_create_room_request(Vec::new());
        assert!(request.invite.is_empty());
    }

    #[test]
    fn dm_create_request_is_direct_trusted_private_with_encryption() {
        let request = ClientFfi::build_dm_create_room_request(Vec::new());
        assert!(request.is_direct);
        assert_eq!(
            request.preset.as_ref().map(|p| p.as_str()),
            Some("trusted_private_chat")
        );
        // Encryption, then the call slot (a DM is a private room: calls on).
        assert_eq!(request.initial_state.len(), 2);
        let slot: serde_json::Value =
            serde_json::from_str(request.initial_state[1].json().get()).unwrap();
        assert_eq!(slot["type"], "org.matrix.msc4143.rtc.slot");
        assert_eq!(slot["content"]["encryption"]["type"], "m.per_member");
    }

    #[test]
    fn dm_create_request_includes_invite_when_given() {
        let request = ClientFfi::build_dm_create_room_request(vec![user_id()]);
        assert_eq!(request.invite, vec![user_id()]);
    }

    // --- build_msc4491_dm_create_room_body ---

    #[test]
    fn msc4491_dm_body_includes_invite_and_reason() {
        let uid = user_id();
        let body = ClientFfi::build_msc4491_dm_create_room_body(&uid, "join us!");
        assert_eq!(body["invite"], serde_json::json!(["@bob:example.org"]));
        assert_eq!(body["uk.timedout.msc4491.invite_reason"], "join us!");
    }

    #[test]
    fn msc4491_dm_body_is_direct_trusted_private_with_encryption() {
        let uid = user_id();
        let body = ClientFfi::build_msc4491_dm_create_room_body(&uid, "a reason");
        assert_eq!(body["is_direct"], true);
        assert_eq!(body["preset"], "trusted_private_chat");
        let initial_state = body["initial_state"].as_array().unwrap();
        assert_eq!(initial_state.len(), 2);
        assert_eq!(initial_state[0]["type"], "m.room.encryption");
        assert_eq!(initial_state[1]["type"], "org.matrix.msc4143.rtc.slot");
    }
}

#[cfg(all(test, feature = "legacy_login"))]
mod login_methods_tests {
    use super::{parse_login_methods, LoginMethods};
    use serde_json::json;

    #[test]
    fn password_only() {
        let m = parse_login_methods(&json!({"flows":[{"type":"m.login.password"}]}));
        assert!(m.password && !m.sso && m.identity_providers.is_empty());
    }

    #[test]
    fn sso_without_providers() {
        let m = parse_login_methods(&json!({"flows":[{"type":"m.login.sso"}]}));
        assert!(m.sso && m.identity_providers.is_empty());
    }

    #[test]
    fn sso_with_providers() {
        let m = parse_login_methods(&json!({"flows":[{
            "type":"m.login.sso",
            "identity_providers":[
                {"id":"oidc-github","name":"GitHub","brand":"github","icon":"mxc://x/y"},
                {"id":"saml","name":"Corp"}
            ]
        }]}));
        assert!(m.sso);
        assert_eq!(m.identity_providers.len(), 2);
        assert_eq!(m.identity_providers[0].id, "oidc-github");
        assert_eq!(m.identity_providers[0].name, "GitHub");
        assert_eq!(m.identity_providers[0].brand, "github");
        assert_eq!(m.identity_providers[0].icon, "mxc://x/y");
        assert_eq!(m.identity_providers[1].id, "saml");
        assert_eq!(m.identity_providers[1].name, "Corp");
        assert_eq!(m.identity_providers[1].icon, "");
        assert_eq!(m.identity_providers[1].brand, "");
    }

    #[test]
    fn provider_without_name_uses_id() {
        let m = parse_login_methods(&json!({"flows":[{
            "type":"m.login.sso","identity_providers":[{"id":"kc"},{"id":"e","name":""}]
        }]}));
        assert_eq!(m.identity_providers[0].name, "kc");
        assert_eq!(m.identity_providers[1].name, "e");
    }

    #[test]
    fn provider_without_id_is_skipped() {
        let m = parse_login_methods(&json!({"flows":[{
            "type":"m.login.sso","identity_providers":[{"name":"X"},{"id":"","name":"Y"}]
        }]}));
        assert!(m.sso && m.identity_providers.is_empty());
    }

    #[test]
    fn mas_compat_flag_disables_sso() {
        let m = parse_login_methods(&json!({"flows":[{
            "type":"m.login.sso",
            "org.matrix.msc3824.delegated_oidc_compatibility":true,
            "identity_providers":[{"id":"mas","name":"MAS"}]
        }]}));
        assert!(!m.sso && m.identity_providers.is_empty());
    }

    #[test]
    fn garbage_body() {
        assert_eq!(parse_login_methods(&json!({})), LoginMethods::default());
        assert_eq!(
            parse_login_methods(&json!({"flows":"x"})),
            LoginMethods::default()
        );
    }
}

#[cfg(test)]
mod json_helper_tests {
    use super::*;

    #[test]
    fn no_room_override_json_is_valid_and_reports_no_override() {
        let v: serde_json::Value = serde_json::from_str(&none_room_override_json()).unwrap();
        assert_eq!(v["has_media_previews"], false);
        assert_eq!(v["join_rule"], "");
        // Must agree with the FFI encoding of the default ("on") preview mode.
        assert_eq!(
            v["media_previews"],
            crate::media_preview::MediaPreviews::On.to_u8()
        );
    }

    #[test]
    fn discovery_json_carries_all_three_fields() {
        let v: serde_json::Value = serde_json::from_str(&ClientFfi::discovery_json_str(
            "https://hs.example.org",
            "",
            &LoginMethods {
                password: true,
                sso: true,
                identity_providers: vec![IdentityProviderInfo {
                    id: "gh".into(),
                    name: "GitHub".into(),
                    icon: "mxc://x/y".into(),
                    brand: "github".into(),
                }],
            },
        ))
        .unwrap();
        assert_eq!(v["base_url"], "https://hs.example.org");
        assert_eq!(v["error"], "");
        assert_eq!(v["supports_password"], true);
        assert_eq!(v["supports_sso"], true);
        assert_eq!(v["identity_providers"][0]["id"], "gh");
        assert_eq!(v["identity_providers"][0]["name"], "GitHub");
        assert_eq!(v["identity_providers"][0]["icon"], "mxc://x/y");
        assert_eq!(v["identity_providers"][0]["brand"], "github");
    }

    #[test]
    fn discovery_json_error_has_empty_base_url_shape() {
        let v: serde_json::Value = serde_json::from_str(&ClientFfi::discovery_json_str(
            "",
            "nope",
            &LoginMethods::default(),
        ))
        .unwrap();
        assert_eq!(v["base_url"], "");
        assert_eq!(v["error"], "nope");
        assert_eq!(v["supports_password"], false);
    }

    #[test]
    fn discovery_json_escapes_quotes_and_newlines_in_errors() {
        let msg = "bad \"host\"\nline2 \\ end";
        let v: serde_json::Value = serde_json::from_str(&ClientFfi::discovery_json_str(
            "",
            msg,
            &LoginMethods::default(),
        ))
        .unwrap();
        assert_eq!(v["error"], msg);
    }

    #[test]
    fn dm_request_invite_is_preserved_in_order() {
        let a = matrix_sdk::ruma::UserId::parse("@a:x.org").unwrap();
        let b = matrix_sdk::ruma::UserId::parse("@b:x.org").unwrap();
        let r = ClientFfi::build_dm_create_room_request(vec![a.clone(), b.clone()]);
        assert_eq!(r.invite, vec![a, b]);
    }

    #[test]
    fn dm_initial_state_is_an_encryption_event_with_megolm() {
        let r = ClientFfi::build_dm_create_room_request(Vec::new());
        let json: serde_json::Value =
            serde_json::from_str(r.initial_state[0].json().get()).unwrap();
        assert_eq!(json["type"], "m.room.encryption");
        assert_eq!(json["state_key"], "");
        assert_eq!(json["content"]["algorithm"], "m.megolm.v1.aes-sha2");
    }

    #[test]
    fn msc4491_dm_body_reason_is_not_trimmed_or_dropped_when_empty() {
        let uid = matrix_sdk::ruma::UserId::parse("@bob:example.org").unwrap();
        let body = ClientFfi::build_msc4491_dm_create_room_body(&uid, "");
        assert_eq!(body["uk.timedout.msc4491.invite_reason"], "");
        let body = ClientFfi::build_msc4491_dm_create_room_body(&uid, "  spaced \"q\" ");
        assert_eq!(body["uk.timedout.msc4491.invite_reason"], "  spaced \"q\" ");
    }

    #[test]
    fn identity_accessors_are_empty_when_not_logged_in() {
        let c = ClientFfi::new();
        assert_eq!(c.user_id(), "");
        assert_eq!(c.device_id(), "");
        assert_eq!(c.current_user_display_name(), "");
        assert_eq!(c.current_user_avatar_url(), "");
    }
}

#[cfg(test)]
mod presence_tests {
    use super::set_presence_keeping_status;
    use crate::client::test_server::{logged_in, serve};
    use matrix_sdk::ruma::presence::PresenceState;

    fn presence_puts(seen: &parking_lot::Mutex<Vec<String>>) -> Vec<String> {
        seen.lock()
            .iter()
            .filter(|r| r.starts_with("PUT ") && r.contains("/presence/"))
            .cloned()
            .collect()
    }

    #[tokio::test]
    async fn a_presence_change_keeps_the_status_message() {
        let (base, seen) = serve((200, r#"{"presence":"online","status_msg":"at lunch"}"#)).await;
        let client = logged_in(&base).await;
        set_presence_keeping_status(&client, PresenceState::Unavailable)
            .await
            .unwrap();
        let puts = presence_puts(&seen);
        assert_eq!(puts.len(), 1);
        assert!(
            puts[0].contains(r#""status_msg":"at lunch""#),
            "{}",
            puts[0]
        );
    }

    #[tokio::test]
    async fn an_unreadable_status_message_is_not_overwritten() {
        let (base, seen) = serve((403, r#"{"errcode":"M_FORBIDDEN","error":"no"}"#)).await;
        let client = logged_in(&base).await;
        assert!(set_presence_keeping_status(&client, PresenceState::Offline)
            .await
            .is_err());
        assert!(presence_puts(&seen).is_empty());
    }
}
