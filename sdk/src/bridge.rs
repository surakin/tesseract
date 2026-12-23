pub use super::client::hash::sha256;
pub use super::client::login_abort::LoginAbort;
pub use super::client::{image_metadata_strippable, ClientFfi};
pub use super::jxl::{jxl_decoder_new, jxl_is_animated, jxl_is_data, JxlDecoder};
pub use super::webp_anim::{webp_anim_decoder_new, webp_is_data, WebpAnimDecoder};

pub fn client_create(log_level: &str, filter_override: &str) -> Box<ClientFfi> {
    Box::new(ClientFfi::new(log_level, filter_override))
}

/// Download an SSO identity-provider icon (`mxc://`) on a private runtime.
/// Empty on any error, timeout or oversized icon. Always declared; empty when
/// the `legacy_login` Cargo feature isn't compiled in.
pub fn fetch_login_icon(homeserver: &str, mxc: &str) -> Vec<u8> {
    super::client::legacy_login_ffi::fetch_login_icon(homeserver, mxc)
}

/// Installs the Rust-side half of the optional local crash handler (see
/// client/src/crash_handler.cpp for the native half): a panic hook that
/// captures the panic message/location/backtrace and appends it to
/// `crash_file` before the process aborts crossing back over this FFI
/// boundary. `enabled` mirrors the persisted Settings toggle at call time;
/// `set_rust_crash_reporting_enabled` flips it afterward without
/// reinstalling the hook. Always declared so the cxx bridge is satisfied in
/// both TESSERACT_ENABLE_CRASH_HANDLER=ON and =OFF builds; a no-op when the
/// `crash_handler` Cargo feature isn't compiled in.
pub fn install_rust_panic_hook(crash_file: &str, enabled: bool) {
    #[cfg(not(feature = "crash_handler"))]
    {
        let _ = (crash_file, enabled);
    }

    #[cfg(feature = "crash_handler")]
    super::crash_reporter::install(crash_file, enabled);
}

/// See `install_rust_panic_hook`. No-op when `crash_handler` isn't compiled in.
pub fn set_rust_crash_reporting_enabled(enabled: bool) {
    #[cfg(not(feature = "crash_handler"))]
    {
        let _ = enabled;
    }

    #[cfg(feature = "crash_handler")]
    super::crash_reporter::set_enabled(enabled);
}

/// MSC4153 "exclude insecure devices" mode. Process-wide; read when each
/// matrix-sdk client is built, so call it before restoring/logging in.
pub fn set_exclude_insecure_devices(enabled: bool) {
    super::client::identity::set_exclude_insecure_devices(enabled);
}

/// Refuse a send when a verified member's identity changed or they have an
/// unsigned device (default on). Process-wide, read when each matrix-sdk
/// client is built.
pub fn set_block_sends_on_unverified_devices(enabled: bool) {
    super::client::identity::set_block_sends_on_unverified_devices(enabled);
}

/// Process-wide HTTP proxy (0 = system, 1 = none, 2 = manual). Call before
/// any client is built and before runtime threads start.
pub fn set_proxy(mode: u8, url: &str) -> bool {
    super::net_proxy::set_proxy(mode, url)
}

pub fn set_proxy_live(mode: u8, url: &str) -> bool {
    super::net_proxy::set_proxy_live(mode, url)
}

pub fn validate_proxy_url(url: &str) -> bool {
    super::net_proxy::validate_proxy_url(url)
}

/// Strict ruma parse of a Matrix identifier. `sigil` is `@` (user), `!` (room),
/// `#` (room alias) or `$` (event); anything else is invalid.
pub fn is_valid_matrix_id(sigil: u8, id: &str) -> bool {
    use matrix_sdk::ruma::{EventId, RoomAliasId, RoomId, UserId};
    match sigil {
        b'@' => UserId::parse(id).is_ok(),
        b'!' => RoomId::parse(id).is_ok(),
        b'#' => RoomAliasId::parse(id).is_ok(),
        b'$' => EventId::parse(id).is_ok(),
        _ => false,
    }
}

pub fn sanitize_filename_or_empty(raw: &str) -> String {
    super::media_type_check::sanitize_filename_or_empty(raw)
}

pub fn check_media_file(
    filename: &str,
    declared_mime: &str,
    head: &[u8],
) -> ffi::MediaTypeCheckFfi {
    use super::media_type_check::{check, Verdict};
    let r = check(filename, declared_mime, head);
    ffi::MediaTypeCheckFfi {
        verdict: match r.verdict {
            Verdict::Ok => 0,
            Verdict::ExtMimeMismatch => 1,
            Verdict::ContentMismatch => 2,
            Verdict::Executable => 3,
            Verdict::NotMedia => 4,
        },
        ext: r.ext,
        declared_mime: r.declared_mime,
        sniffed_mime: r.sniffed_mime,
        suggested_ext: r.suggested_ext,
        safe_filename: r.safe_filename,
        renamed_filename: r.renamed_filename,
        effective_mime: r.effective_mime,
    }
}

/// Zips a world directory deterministically (see `world_bundle`).
#[cfg(any(feature = "world", test))]
pub fn world_bundle_pack(dir: &str) -> ffi::WorldBundlePackResult {
    match super::world_bundle::pack_dir(std::path::Path::new(dir)) {
        Ok(bytes) => ffi::WorldBundlePackResult {
            ok: true,
            error: String::new(),
            bytes,
        },
        Err(error) => ffi::WorldBundlePackResult {
            ok: false,
            error,
            bytes: Vec::new(),
        },
    }
}

/// Validates a world bundle and extracts it to `dest` (created only on success).
#[cfg(any(feature = "world", test))]
pub fn world_bundle_extract(bytes: &[u8], dest: &str) -> ffi::WorldBundleExtractResult {
    let r = super::world_bundle::extract(
        bytes,
        std::path::Path::new(dest),
        &super::world_bundle::Limits::default(),
    )
    .and_then(|m| serde_json::to_string(&m).map_err(|e| e.to_string()));
    match r {
        Ok(manifest_json) => ffi::WorldBundleExtractResult {
            ok: true,
            error: String::new(),
            manifest_json,
        },
        Err(error) => ffi::WorldBundleExtractResult {
            ok: false,
            error,
            manifest_json: String::new(),
        },
    }
}

/// Parses a `dev.tesseract.world` event's content; `sender` is the event's
/// envelope sender, never read from the content. `present == false` if unusable.
#[cfg(any(feature = "world", test))]
pub fn world_event_parse(content_json: &str, sender: &str) -> ffi::RoomWorldFfi {
    super::client::world_event::parse_event_ffi(content_json, sender)
}

/// Lowercase hex SHA-256 of a world bundle.
#[cfg(any(feature = "world", test))]
pub fn world_bundle_hash(bytes: &[u8]) -> String {
    super::world_bundle::sha256_hex(bytes)
}

// Without the `world` feature the functions above still exist (the cxx bridge
// can't be cfg-gated) and report that the build has no 3D world.
#[cfg(not(any(feature = "world", test)))]
const WORLD_OFF: &str = "this build has no 3D world support";

#[cfg(not(any(feature = "world", test)))]
pub fn world_bundle_pack(_dir: &str) -> ffi::WorldBundlePackResult {
    ffi::WorldBundlePackResult {
        ok: false,
        error: WORLD_OFF.to_string(),
        bytes: Vec::new(),
    }
}

#[cfg(not(any(feature = "world", test)))]
pub fn world_bundle_extract(_bytes: &[u8], _dest: &str) -> ffi::WorldBundleExtractResult {
    ffi::WorldBundleExtractResult {
        ok: false,
        error: WORLD_OFF.to_string(),
        manifest_json: String::new(),
    }
}

#[cfg(not(any(feature = "world", test)))]
pub fn world_event_parse(_content_json: &str, _sender: &str) -> ffi::RoomWorldFfi {
    ffi::RoomWorldFfi {
        present: false,
        error: WORLD_OFF.to_string(),
        name: String::new(),
        hash: String::new(),
        url: String::new(),
        sender: String::new(),
        size: 0,
        format: 0,
    }
}

#[cfg(not(any(feature = "world", test)))]
pub fn world_bundle_hash(_bytes: &[u8]) -> String {
    String::new()
}

pub fn compute_waveform_from_ogg(bytes: &[u8]) -> Vec<u16> {
    super::waveform::compute_waveform_from_ogg(bytes)
}

pub fn init_waveform_store(path: &str) {
    super::waveform_store::init(std::path::Path::new(path))
}

pub fn load_voice_waveform(mxc_uri: &str) -> Vec<u16> {
    super::waveform_store::load(mxc_uri)
}

pub fn store_voice_waveform(mxc_uri: &str, waveform: &[u16]) {
    super::waveform_store::store(mxc_uri, waveform)
}

/// A Rust-owned copy of a C++ buffer in one go (`rust::Vec` can only be filled
/// byte by byte from C++).
pub fn copy_bytes(bytes: &[u8]) -> Vec<u8> {
    bytes.to_vec()
}

pub fn clear_voice_waveforms() {
    super::waveform_store::clear()
}

pub fn evict_voice_waveform(mxc_uri: &str) {
    super::waveform_store::evict(mxc_uri)
}

pub fn highlight_code(code: &str, lang: &str, dark: bool) -> Vec<ffi::HighlightSpan> {
    super::highlight::highlight_code(code, lang, dark)
}

pub fn parse_matrix_link(uri: &str) -> ffi::MatrixLinkResult {
    super::matrix_uri::parse_matrix_link(uri)
}

pub fn find_url_spans(text: &str) -> Vec<ffi::UrlSpan> {
    super::text_utils::find_url_spans(text)
}

pub fn find_preview_url_spans(text: &str) -> Vec<ffi::UrlSpan> {
    super::text_utils::find_preview_url_spans(text)
}

/// Classify whether `text` (expected to be the entire trimmed composed
/// message body) is a Google Maps / OpenStreetMap URL. See `MapsLinkResult`.
pub fn classify_maps_link(text: &str) -> ffi::MapsLinkResult {
    match super::maps_link::classify_maps_link(text) {
        super::maps_link::MapsLinkKind::NotAMapsLink => ffi::MapsLinkResult {
            matched: false,
            needs_resolve: false,
            lat: 0.0,
            lon: 0.0,
            shortlink_url: String::new(),
        },
        super::maps_link::MapsLinkKind::Direct { lat, lon } => ffi::MapsLinkResult {
            matched: true,
            needs_resolve: false,
            lat,
            lon,
            shortlink_url: String::new(),
        },
        super::maps_link::MapsLinkKind::Shortlink { url } => ffi::MapsLinkResult {
            matched: true,
            needs_resolve: true,
            lat: 0.0,
            lon: 0.0,
            shortlink_url: url,
        },
    }
}

pub fn markdown_to_html(text: &str) -> ffi::MarkdownFfiResult {
    super::markdown::markdown_to_html(text)
}

pub fn markdown_inline_to_html(text: &str) -> String {
    super::markdown::markdown_inline_to_html(text)
}

#[cxx::bridge(namespace = "tesseract_ffi")]
pub mod ffi {
    // -------------------------------------------------------------------------
    // Shared plain-data types
    // -------------------------------------------------------------------------

    /// Lightweight room descriptor returned by room_info_by_id().
    struct RoomInfo {
        id: String,
        name: String,
        topic: String,
        /// HTML body from the MSC3765 `m.topic` block; empty when absent.
        topic_html: String,
        /// BCP 47 tag from the MSC4334 room-language state event; empty when absent.
        language: String,
        /// Number of unread messages that matched a notify push-rule action.
        notification_count: u64,
        /// Subset of notification_count that matched a highlight (mention) action.
        highlight_count: u64,
        /// Total unread messages (client-side, regardless of push rules). Drives
        /// the room-list "quiet unread" dot for rooms whose activity doesn't
        /// notify (e.g. "mentions only"). Superset of `notification_count`.
        unread_count: u64,
        /// True when the user set this room's notification mode to Mute. A muted
        /// room is excluded from the quiet-unread dot (silenced on purpose).
        muted: bool,
        is_direct: bool,
        /// mxc:// URI of the room avatar, empty string if none.
        avatar_url: String,
        /// Fallback avatar mxc:// URI for an avatar-less DM: the other
        /// participant's avatar, with functional members (bridge bots, per
        /// MSC4171 `io.element.functional_members`) excluded so bridged
        /// DMs show the puppet user's avatar instead of the bot's. Empty
        /// when the room is not a DM, when it has its own avatar, or when
        /// no real counterpart could be identified.
        dm_avatar_url: String,
        /// Bare Matrix ID (e.g. `@alice:server`) of the DM counterpart.
        /// Empty when the room is not a 1:1 DM or no real counterpart was
        /// identified. Presence lookups should key on this field.
        dm_counterpart_user_id: String,
        /// Body text of the most recent message (best-effort, may be empty).
        last_message_body: String,
        /// Display name of the last-message sender; empty when the sender is
        /// the current user (render as "You"), or when there is no last message.
        last_message_sender_name: String,
        /// Kind of the latest event for preview rendering:
        /// "text" | "image" | "video" | "gif" | "file" | "audio" | "sticker" | "".
        last_message_kind: String,
        /// mxc:// URI of the sticker image when last_message_kind == "sticker";
        /// empty otherwise.
        last_message_sticker_url: String,
        /// mxc:// URI used for the room-list thumbnail chip:
        /// populated for "image" (the image mxc) and "sticker" (same as sticker_url);
        /// empty for all other kinds.
        last_message_thumbnail_url: String,
        /// Unix timestamp in milliseconds of the most recent activity, or 0.
        last_activity_ts: u64,
        /// True when this room's type is "m.space".
        is_space: bool,
        /// Stable, sorted, \x01-joined summary of this room's current
        /// m.space.child children (only ever non-empty when is_space) — see
        /// room_list_fingerprint's doc comment in client/mod.rs for why this
        /// exists: adding/removing a space child is a state change on the
        /// SPACE's own room, not the child's, so none of this room's other
        /// fields change when it happens. Not consumed on the C++ side
        /// (space_children()/space_children_all() remain the real data
        /// source there) — this exists purely so the fingerprint notices.
        space_children_summary: String,
        /// True when this room's `m.room.create` `creation_content.type` is
        /// the MSC3417 call-room type (`org.matrix.msc3417.call`, or the
        /// eventual stable `m.call`).
        is_call_room: bool,
        /// True when the room is tagged `m.favourite` by the current user.
        is_favorite: bool,
        /// True when the room is tagged `m.lowpriority` by the current user.
        is_low_priority: bool,
        /// True when the room has encryption enabled.
        is_encrypted: bool,
        /// True when any participant has an active MatrixRTC call in this room
        /// (`m.call.member` state events with non-empty content).
        has_active_call: bool,
        /// Distinct users (oldest join first) with a live call membership in
        /// the room, excluding this device. Empty when nobody else is in a call.
        call_members: Vec<String>,
        /// `"video"`, `"audio"` or empty: the intent of the room's live call.
        call_intent: String,
        /// True when the room has a `uk.half-shot.bridge` state event (MSC2346),
        /// indicating it is bridged to another platform. Used to suppress
        /// features that bridges cannot relay (calls, threads). This is the
        /// raw detection result — the C++ side may still show the room as
        /// not-bridged if the user has locally overridden it.
        is_bridged: bool,
        /// Display name of the bridged network/protocol (e.g. "WhatsApp"),
        /// parsed from the `uk.half-shot.bridge` event's `network`/`protocol`
        /// content. Empty when not bridged or the event has no displayname.
        bridge_network_name: String,
        /// `mxc://` avatar URI of the bridged network/protocol, parsed the
        /// same way as `bridge_network_name`. Empty when unavailable.
        bridge_network_avatar_url: String,
        /// Features the bridge advertises via `com.beeper.room_features`.
        /// All-false when the room is not bridged or has no such event.
        bridge_capabilities: BridgeCapabilities,
        /// Room history visibility: "world_readable" | "shared" | "invited" | "joined".
        history_visibility: String,
        /// Room join rule: "public" | "invite" | "knock" | "restricted" |
        /// "knock_restricted" | "private" | "" (unknown/absent).
        join_rule: String,
        /// True when GuestAccess::CanJoin (guests may join without an account).
        guest_access: bool,
        /// Snapshot of `m.room.pinned_events` resolved against the local event
        /// cache (sender + body snippet + timestamp). Sorted newest-first so
        /// the pinned-events banner can render without a separate fetch.
        /// `body_preview` is a text code (image, file, …) for non-text events
        /// and `unavailable` when the id cannot be resolved.
        pinned_events: Vec<PinnedEvent>,
        /// Canonical alias of the room (`#alias:server`), or empty when none
        /// is set.  Read from local state — no network round-trip.
        canonical_alias: String,
        /// Room upgrade (`m.room.create` `predecessor`): id of the room this
        /// one replaces, empty when this room is not an upgrade.
        predecessor_room_id: String,
        /// Candidate servers to join `predecessor_room_id` through.
        predecessor_via: Vec<String>,
        /// Room upgrade (`m.room.tombstone` `replacement_room`): id of the
        /// room that replaces this one, empty when this room is not tombstoned.
        successor_room_id: String,
        /// Free-text reason from the tombstone's `body`; empty when absent.
        successor_reason: String,
        /// Candidate servers to join `successor_room_id` through.
        successor_via: Vec<String>,
        /// True when the successor room is one the user has already joined.
        successor_joined: bool,
    }

    /// One entry from `m.room.pinned_events` resolved for the banner UI.
    /// `event_id` is the canonical Matrix event id; the rest is best-effort
    /// metadata pulled from the local event cache. `body_preview` falls back
    /// to the `unavailable` text code when the id cannot be resolved without a network
    /// round-trip — in that case `sender_name` is empty and `timestamp` is 0,
    /// but click-to-jump still works for events present in loaded history.
    struct PinnedEvent {
        event_id: String,
        sender_name: String,
        body_preview: String,
        timestamp: u64,
    }

    /// Lightweight descriptor for a pending room invitation, returned by
    /// `list_invites()` and carried by `on_invites_updated()` callbacks.
    /// `invited_at_ts` is the Unix timestamp in milliseconds of the invite
    /// event; 0 when unavailable (stripped-state events omit the timestamp
    /// unless the homeserver implements MSC4319).
    #[derive(PartialEq)]
    struct InviteInfo {
        room_id: String,
        room_name: String,
        room_avatar_url: String,
        room_topic: String,
        is_direct: bool,
        inviter_user_id: String,
        inviter_display_name: String,
        inviter_avatar_url: String,
        invited_at_ts: u64,
        /// The invite reason, from the invitee's own `m.room.member` event
        /// content (unencrypted, sent as-is by the inviter). Empty when
        /// absent.
        reason: String,
    }

    /// A room the current user has knocked on (MSC2403) and is awaiting a
    /// decision for, returned by `list_my_knocks()` and carried by
    /// `on_my_knocks_updated()`. `knocked_at_ts` is the Unix timestamp in
    /// milliseconds of the local knock membership event; 0 when unavailable.
    #[derive(PartialEq)]
    struct KnockedRoomInfo {
        room_id: String,
        room_name: String,
        room_avatar_url: String,
        room_topic: String,
        knocked_at_ts: u64,
        /// The reason supplied when knocking, if any. Empty when absent.
        reason: String,
    }

    /// One pending knock request on a room the current user moderates,
    /// returned by `list_knock_requests()`; refreshed on every
    /// `on_knock_requests_updated()` poke for that room. `timestamp_ts` is
    /// the Unix timestamp in milliseconds of the knock event; 0 when
    /// unavailable.
    struct KnockRequestInfo {
        room_id: String,
        user_id: String,
        display_name: String,
        avatar_url: String,
        /// The reason the requester supplied, if any. Empty when absent.
        reason: String,
        timestamp_ts: u64,
    }

    /// One colored run of a syntax-highlighted code block. `text` may contain
    /// newlines; concatenating every span's `text` reproduces the input code.
    /// `r`/`g`/`b` are the run's foreground color from the active syntect theme.
    struct HighlightSpan {
        text: String,
        r: u8,
        g: u8,
        b: u8,
    }

    /// One aggregated reaction key on a `TimelineEvent`.
    /// `count` always equals `senders.len()`.
    struct ReactionGroup {
        /// Unicode emoji string for normal reactions, or `:shortcode:` for
        /// MSC 4027 custom-image reactions.
        key: String,
        count: u64,
        /// True when the current user is among the senders for this key.
        reacted_by_me: bool,
        /// mxc:// URI when this is an MSC 4027 custom-image reaction.
        /// Empty string for plain Unicode reactions.
        source_url: String,
        /// Display label for each sender, in iteration order from the SDK.
        /// Each entry is the member's display name when resolvable from the
        /// room state, otherwise the bare Matrix ID.
        senders: Vec<String>,
    }

    /// One answer of a poll (MSC3381) as the UI shows it.
    struct PollAnswerFfi {
        id: String,
        text: String,
        /// Votes for this answer; always 0 while an undisclosed poll is open.
        votes: u32,
        /// The current user's latest valid vote includes this answer.
        mine: bool,
    }

    /// One MSC4095 bundled URL preview carried inline on a `TimelineEvent`
    /// (`com.beeper.linkpreviews` / `m.url_previews`). The sender generated
    /// this preview; the client renders it without contacting the homeserver's
    /// preview endpoint. `matched_url` is the URL from the message body this
    /// entry previews and is guaranteed (Rust-side filter) to appear verbatim
    /// in `body`. An entry with empty `title`/`description` and no image is the
    /// MSC's "ask your homeserver for this URL instead" signal.
    struct UrlPreviewFfi {
        /// URL from the message body this preview matched on.
        matched_url: String,
        /// og:title, or empty.
        title: String,
        /// og:description, or empty.
        description: String,
        /// og:url (canonical URL) for display; empty when absent.
        canonical_url: String,
        /// mxc:// URI of the preview image (plaintext location, or the
        /// ciphertext location for an encrypted image). Empty when no image.
        image_url: String,
        /// Non-empty only when the preview image is encrypted; the full JSON
        /// MediaSource blob for Client::fetch_source_bytes (same shape as the
        /// other `*_encrypted_json` fields).
        image_encrypted_json: String,
        /// og:image:width / og:image:height in pixels; 0 when absent.
        image_width: u64,
        image_height: u64,
    }

    /// One user's most recent read receipt landing on a timeline event.
    /// `display_name` is the room member's resolved name (falls back to the
    /// bare Matrix ID); `avatar_url` is the member's mxc:// URI (empty when
    /// unset). Receipts for the current user are filtered on the Rust side
    /// so the UI never has to render its own avatar on every message.
    /// `timestamp_ms` is the Unix timestamp in milliseconds the receipt was
    /// sent, or 0 when the homeserver omitted it. The vector is sorted
    /// newest-first by `timestamp_ms` (unknown timestamps sort last).
    struct ReadReceipt {
        user_id: String,
        display_name: String,
        avatar_url: String,
        timestamp_ms: u64,
    }

    /// A joined member of a room. `display_name` resolves to the user's
    /// localpart when no display name is set. `avatar_url` is the mxc://
    /// URI of the member's avatar, or empty when unset. `power_level` is the
    /// member's effective power level via ruma's `RoomPowerLevels::for_user`
    /// (NOT a hand-rolled `users`/`users_default` lookup — see
    /// `RoomOwnPowerLevelFfi` below for why); `i64::MAX` marks a room v12+
    /// privileged creator's "infinite" power level.
    struct RoomMember {
        user_id: String,
        display_name: String,
        avatar_url: String,
        power_level: i64,
        /// Listed in the room's service-member hints (MSC4171, e.g. a bridge
        /// bot); the room info panel shows these apart from regular members.
        is_service_member: bool,
    }

    /// One banned member of a room, for the Room Settings → Moderation
    /// tab. `reason` / `banned_by` come from the ban's m.room.member event
    /// (empty when absent). `can_unban` = the current user may lift this
    /// specific ban (ruma's target-aware `user_can_unban_user`).
    struct BannedMember {
        user_id: String,
        display_name: String,
        avatar_url: String,
        reason: String,
        banned_by: String,
        can_unban: bool,
    }

    /// The banned list of a room. `complete` is false when the member sync
    /// timed out or failed, or the list could not be read, so `members` may
    /// be missing bans.
    struct BannedMemberList {
        members: Vec<BannedMember>,
        complete: bool,
    }

    /// Result of a `resolve_user_profile` lookup. `exists` is true only when
    /// the homeserver returned a profile for the requested mxid (i.e. the user
    /// exists). `display_name` falls back to the localpart when the user has no
    /// display name set; `avatar_url` is the mxc:// URI or empty when unset.
    /// When `exists` is false the other fields are empty.
    struct UserProfile {
        exists: bool,
        user_id: String,
        display_name: String,
        avatar_url: String,
        /// Pronouns summary text (e.g. "she/her"), empty if not set.
        /// Parsed from `m.pronouns` (stable) or `io.fsky.nyx.pronouns` (unstable).
        pronouns: String,
        /// IANA timezone string (e.g. "Europe/Madrid"), empty if not set.
        /// Parsed from `m.tz` (stable) or `us.cloke.msc4175.tz` (unstable).
        tz: String,
        /// Plain-text biography body, empty if not set.
        /// Parsed from `m.biography` (stable) or `gay.fomx.biography` (unstable).
        biography: String,
    }

    /// One item inside an `m.gallery` (MSC4274) event's `itemtypes` array.
    /// Shape is a flattened union of the per-type fields already carried on
    /// `TimelineEvent` for m.image/m.video/m.audio/m.file, since a gallery
    /// item can be any of those four. `itemtype` discriminates which fields
    /// are meaningful, using the same "m.image"/"m.video"/"m.audio"/"m.file"
    /// strings as `TimelineEvent::msg_type`.
    struct GalleryItemFfi {
        itemtype: String,
        /// Per-item caption/filename fallback (MSC2530-style `body`).
        body: String,
        source_url: String,
        source_encrypted_json: String,
        /// Video only. Empty for image/audio/file.
        thumbnail_url: String,
        thumbnail_encrypted_json: String,
        /// Image/video only.
        width: u64,
        height: u64,
        mime: String,
        /// Explicit MSC2530 filename, distinct from `body`. May be empty.
        filename: String,
        file_size: u64,
        /// Video/audio only.
        duration_ms: u64,
        /// Audio only (MSC1767), each sample clamped to 0..=1024.
        waveform: Vec<u16>,
        /// Image/video only (MSC2448).
        blurhash: String,
        /// Image only (MSC4230).
        animated: bool,
    }

    /// One item to upload as part of an outgoing `send_gallery_async` call.
    /// Mirrors the fields the four existing scalar sends (`send_image_async`
    /// etc.) each take individually, flattened into one struct since a
    /// gallery item can be any of the four kinds. `kind` discriminates which
    /// fields are meaningful, using the same lowercase strings as
    /// `PendingAttachment::Kind` on the C++ side ("image"/"video"/"audio"/"file").
    struct GalleryItemOutFfi {
        kind: String,
        bytes: Vec<u8>,
        mime_type: String,
        filename: String,
        /// Image/video only.
        width: u32,
        height: u32,
        /// Image only (MSC4230). Note: v1 does not preserve MSC4230 fields
        /// for animated images sent inside a gallery — the raw-send bypass
        /// used for standalone animated images posts a whole event, which
        /// doesn't compose with "one item in a gallery". Animated images
        /// upload as plain image items here.
        is_animated: bool,
        /// Video only: raw JPEG first-frame thumbnail bytes.
        thumbnail_bytes: Vec<u8>,
        thumb_width: u32,
        thumb_height: u32,
        /// Video/audio only.
        duration_ms: u64,
    }

    /// A single timeline event (message).
    /// Discriminated union: inspect `msg_type` to determine which fields are valid.
    /// For `m.image`   → source_url / source_encrypted_json, width, height are populated.
    ///                   image_filename is non-empty only when the sender supplied
    ///                   an explicit MSC2530 filename; in that case `body` is a caption.
    ///                   image_animated is true when MSC4230 is_animated flag is set.
    /// For `m.file`    → file_url / file_encrypted_json, file_name, file_size are populated.
    /// For `m.sticker` → source_url / source_encrypted_json, width, height (same as m.image).
    ///                   image_animated is true when MSC4230 is_animated flag is set.
    /// For `m.voice`   → audio_url / audio_encrypted_json, audio_duration_ms, audio_waveform,
    ///                   audio_mime are populated (MSC3245 voice messages).
    ///                   Non-voice `m.audio` events are converted to "m.file"
    ///                   on the Rust side so the file-card path renders them.
    /// For `m.video`   → source_url / source_encrypted_json (video source), width, height,
    ///                   image_filename (MSC2530 caption filename),
    ///                   video_thumbnail_url / video_thumbnail_encrypted_json,
    ///                   video_duration_ms, video_mime.
    /// Thumbnail fields → *_url is always the mxc:// URI; *_encrypted_json is non-empty
    ///                   only when the thumbnail itself is encrypted.
    /// Reply fields   → in_reply_to_id is non-empty when this event is a reply.
    ///                   in_reply_to_sender_name and in_reply_to_body carry the
    ///                   replied-to event's display name and body snippet (populated
    ///                   only when the replied-to item is present in the local cache;
    ///                   both are empty strings when the cache doesn't have it yet).
    /// Thread fields  → thread_root_id is non-empty when this event is an in-thread
    ///                   reply (MSC3440). is_thread_root is true when this event roots
    ///                   a thread; only then are thread_reply_count and the
    ///                   thread_latest_* preview fields meaningful (they describe the
    ///                   most recent reply and stay empty/0 until the summary resolves).
    struct TimelineEvent {
        event_id: String,
        room_id: String,
        sender: String,
        sender_name: String,
        /// True when another room member shares sender_name; the UI then appends the Matrix ID.
        sender_name_ambiguous: bool,
        sender_avatar_url: String,
        /// MSC4426 status emoji / text of the sender; empty when unset.
        sender_status_emoji: String,
        sender_status_text: String,
        body: String,
        /// Unix timestamp in milliseconds.
        timestamp: u64,
        /// "m.text" | "m.image" | "m.file" | "m.sticker" | "m.voice" | "m.redacted" | …
        /// "m.redacted" → body is empty; render as a tombstone placeholder.
        /// Virtual items passed through from matrix-sdk-ui:
        ///   "virtual.date_divider"  → timestamp = day epoch in ms (local midnight).
        ///   "virtual.read_marker"   → marks the user's last-read position.
        ///   "virtual.timeline_start"→ no earlier history to paginate.
        msg_type: String,
        /// mxc:// URI of the primary media source (m.image, m.sticker, m.video).
        source_url: String,
        /// Non-empty only when the primary source is encrypted; contains the full
        /// JSON MediaSource blob for Client::fetch_source_bytes.
        source_encrypted_json: String,
        width: u64,
        height: u64,
        /// mxc:// URI of the file attachment (m.file).
        file_url: String,
        /// Non-empty only when the file attachment is encrypted.
        file_encrypted_json: String,
        file_name: String,
        file_size: u64,
        /// Non-empty when msg_type is "m.file" and the sender provided an explicit
        /// MSC2530 `filename` field (distinct from `body`). When set, `body` is a
        /// user-written caption and should be displayed below the file card.
        file_filename: String,
        /// Non-empty when msg_type is "m.image" and the sender provided an explicit
        /// MSC2530 `filename` field (distinct from `body`).  When set, `body` is a
        /// user-written caption and should be displayed below the image.
        image_filename: String,
        /// Declared `info.mimetype` of an m.image; empty when absent.
        image_mime: String,
        /// Declared `info.mimetype` of an m.file; empty when absent.
        file_mime: String,
        /// mxc:// URI of the audio/voice clip (m.voice / m.audio).
        audio_url: String,
        /// Non-empty only when the audio source is encrypted.
        audio_encrypted_json: String,
        /// Duration of the voice clip in milliseconds (MSC1767 `audio.duration`,
        /// falling back to `info.duration`). 0 when neither is provided.
        audio_duration_ms: u64,
        /// MSC1767 waveform samples, each clamped to 0..=1024. Empty when the
        /// sender did not include one (the UI renders flat placeholder bars).
        audio_waveform: Vec<u16>,
        /// MIME type advertised by the sender (typically "audio/ogg"). May be
        /// empty when missing from `info.mimetype`.
        audio_mime: String,
        /// mxc:// URI of the video thumbnail (m.video). Empty when absent.
        video_thumbnail_url: String,
        /// Non-empty only when the video thumbnail is encrypted.
        video_thumbnail_encrypted_json: String,
        /// mxc:// URI of the image/sticker thumbnail. Empty when absent.
        image_thumbnail_url: String,
        /// Non-empty only when the image thumbnail is encrypted.
        image_thumbnail_encrypted_json: String,
        /// Duration of the video in milliseconds. 0 when not provided.
        video_duration_ms: u64,
        /// MIME type of the video (e.g. "video/mp4"). May be empty.
        video_mime: String,
        /// fi.mau.* vendor hints from content.info. All false when absent.
        /// autoplay: start playback immediately on load.
        /// loop: restart the clip at end-of-stream.
        /// no_audio: mute the audio track.
        /// hide_controls: suppress the player controls bar.
        /// gif: composite marker — implies all four above.
        video_autoplay: bool,
        video_loop: bool,
        video_no_audio: bool,
        video_hide_controls: bool,
        video_gif: bool,
        /// MSC4095 bundled URL previews carried on the event content
        /// (`com.beeper.linkpreviews` / `m.url_previews`). Only populated for
        /// `msg_type == "m.text"`. Each entry's `matched_url` is verified to
        /// appear in `body` before it crosses the FFI.
        bundled_url_previews: Vec<UrlPreviewFfi>,
        /// True when the event content carried a `com.beeper.linkpreviews` /
        /// `m.url_previews` field at all — even an empty array or one whose
        /// entries were all filtered out. When true the client must NOT fall
        /// back to a homeserver preview for this message (an empty array is the
        /// sender explicitly opting out of previews). When false the field was
        /// absent and the legacy homeserver-preview path applies.
        bundled_url_previews_present: bool,
        /// Aggregated reactions, grouped by key. May be empty.
        reactions: Vec<ReactionGroup>,
        /// Users (other than the current user) whose latest read receipt
        /// landed on this event. Order matches the SDK's iteration order.
        read_receipts: Vec<ReadReceipt>,
        /// Event ID of the message being replied to. Empty when this is not a reply.
        in_reply_to_id: String,
        /// Display name of the replied-to sender (room profile, or bare Matrix ID
        /// as fallback). Empty when not a reply or the event isn't cached yet.
        in_reply_to_sender_name: String,
        /// Short body snippet of the replied-to message. For non-text types this is
        /// a language-neutral code (`client/text_code.rs`: image, file, voice,
        /// sticker, or deleted for redacted) that the UI translates.
        /// Empty when not a reply.
        in_reply_to_body: String,
        /// Sanitized HTML `formatted_body` of the replied-to message, when it had
        /// one (text messages only). Empty otherwise. Lets the reply-quote card
        /// render inline formatting (bold/italic/code/links) instead of the raw
        /// markdown-ish plain body.
        in_reply_to_formatted_body: String,
        /// True when the replied-to message was redacted (deleted).
        in_reply_to_deleted: bool,
        /// mxc:// URI of the replied-to image thumbnail (or full-res when no
        /// thumbnail exists). Non-empty only when the reply target is an m.image
        /// event whose content is present in the local cache.
        in_reply_to_image_url: String,
        /// JSON-serialised EncryptedFile for in_reply_to_image_url when the
        /// media is E2EE-encrypted. Empty for unencrypted media.
        in_reply_to_image_encrypted_json: String,
        /// True when the body has been superseded by an `m.replace` edit.
        /// Only set for `msg_type == "m.text"`; always false for other types.
        is_edited: bool,
        /// HTML body from `formatted_body` when `format == "org.matrix.custom.html"`.
        /// Empty string for all non-text message types and plain-text messages.
        formatted_body: String,
        /// BlurHash placeholder string for this media item (MSC2448).
        /// Empty when absent. Decoded by the UI layer before the real
        /// bytes arrive; the unstable field name is xyz.amorgan.blurhash.
        blurhash: String,
        /// JSON-serialised `ImageInfo` for `m.sticker` events (width, height,
        /// mimetype, size, etc. as sent by the sender). Empty string for all
        /// other message types. Lets right-click handlers pass real metadata
        /// to `save_sticker_to_user_pack` instead of `"{}"`.
        sticker_info_json: String,
        /// True when the sender set MSC4230 `org.matrix.msc4230.is_animated` to true
        /// in the event `info` block. Valid for `m.image` and `m.sticker`; always
        /// false for all other message types.
        image_animated: bool,
        /// Local-echo send state: "sending" | "failed" | "" (server event).
        pending_state: String,
        /// Human-readable error message when `pending_state == "failed"`.
        pending_error: String,
        /// True when the failure is recoverable (retry re-enables the queue).
        pending_recoverable: bool,
        /// Transaction ID of the pending local echo (for abort_send).
        pending_txn_id: String,
        /// Users an encryption check named when `pending_error` is a
        /// `identity_violation` / `insecure_devices` code.
        pending_error_users: Vec<String>,
        // m.location / MSC3488 (valid when msg_type == "m.location")
        location_lat: f64,
        location_lon: f64,
        location_description: String,
        // Live location share (MSC3489); all default/false for static m.location.
        location_live_share: bool,
        location_live: bool,
        location_live_expires_ms: u64,
        location_updated_ms: u64,
        location_awaiting_fix: bool,
        poll_answers: Vec<PollAnswerFfi>,
        poll_max_selections: u32,
        poll_ended: bool,
        poll_results_visible: bool,
        poll_total_votes: u32,
        // ----- MSC3440 threads -----
        /// Event ID of the thread root when this event is an in-thread reply
        /// (`content().thread_root()`); empty otherwise.
        thread_root_id: String,
        /// True when this event roots a thread (`content().thread_summary().is_some()`).
        is_thread_root: bool,
        /// Replies in the thread excluding the root (`ThreadSummary.num_replies`).
        /// 0 when this event is not a thread root.
        thread_reply_count: u64,
        /// Display name of the latest thread reply's sender (resolved profile,
        /// bare Matrix ID fallback). Empty when not a root or summary not ready.
        thread_latest_sender_name: String,
        /// Snippet of the latest thread reply (a text code for non-text).
        /// Empty when not a root or summary not ready.
        thread_latest_body: String,
        /// Unix-ms timestamp of the latest thread reply. 0 when unavailable.
        thread_latest_ts: u64,
        /// "m.room.member" only: stable discriminant for the membership
        /// transition this row represents. One of "joined" | "left" |
        /// "banned" | "unbanned" | "kicked" | "invited" |
        /// "kicked_and_banned" | "invitation_accepted" |
        /// "invitation_rejected" | "invitation_revoked" | "knocked" |
        /// "knock_accepted" | "knock_retracted" | "knock_denied", or a profile
        /// change by an already-joined member: "avatar_changed" |
        /// "avatar_removed" | "display_name_changed" | "display_name_removed" |
        /// "profile_changed" (both). Never
        /// English prose — the C++ layer maps this to a tk::tr()/tk::trf()
        /// phrase (see CLAUDE.md's i18n rule). Empty for all other msg_types.
        membership_action: String,
        /// "m.room.member" only: Matrix user ID whose membership changed —
        /// the *subject*/target of the change. May differ from `sender`
        /// (e.g. an admin `sender` banning/kicking/inviting a different
        /// target).
        membership_target_user_id: String,
        /// "m.room.member" only: target's display name as recorded in this
        /// state event's content. Empty when the target had no display name.
        membership_target_name: String,
        /// "m.room.member" display-name changes only: the name the target
        /// had before this event. Empty when unknown or previously unset.
        membership_target_old_name: String,
        /// "m.room.member" only: mxc:// avatar URL of the target as
        /// recorded in this state event's content. Empty when absent.
        membership_target_avatar_url: String,
        /// "m.room.member" only: the optional free-text `reason` from the
        /// state event's content (e.g. a kick/ban reason). Empty when absent.
        membership_reason: String,
        /// "m.room.name" only: the new room name. Empty when the name was
        /// removed. Never English prose — the raw name value only.
        room_name_new: String,
        /// "m.room.name" only: the previous room name, empty when the room
        /// had none before (or the diff carries no previous content).
        room_name_old: String,
        /// "m.room.tombstone" only: id of the replacement room (`body` carries
        /// the optional reason). Empty otherwise.
        replacement_room_id: String,
        /// "m.gallery" only (MSC4274): ordered gallery items. Empty for all
        /// other msg_types.
        gallery_items: Vec<GalleryItemFfi>,
        // ----- MSC4553 forwarded messages -----
        /// True when the event carries an MSC4553 `forwarded` object. All
        /// other fields then describe the forwarded (original) content, never
        /// an edit of it, and `is_edited` is false.
        forwarded: bool,
        /// Matrix ID of the original sender; empty when the forward gives none.
        forwarded_sender: String,
        /// Display name of the original sender when the current room's member
        /// cache has it (no network); empty otherwise, the UI shows the ID.
        forwarded_sender_name: String,
        /// Room and event the content was forwarded from; empty when absent.
        forwarded_room_id: String,
        forwarded_event_id: String,
        /// Original `origin_server_ts` in Unix milliseconds; 0 when absent.
        forwarded_origin_ts: i64,
        // ----- MSC4391 bot command invocations -----
        /// Command of the invocation the message carries; empty when none.
        bot_command: String,
        /// The invocation's `arguments` object as JSON; empty when none.
        bot_command_arguments_json: String,
        // ----- MSC4144 per-message profiles -----
        /// The `id` of the event's per-message profile; empty when it has none
        /// (or an invalid one). The UI groups consecutive messages by it.
        profile_id: String,
        /// The profile's display name, bidi overrides removed; empty when the
        /// profile gives none (the UI then shows the member's name).
        profile_name: String,
        /// True when the profile sets an avatar, including an empty one that
        /// clears it (`profile_avatar_url` and `_encrypted_json` both empty:
        /// initials of the profile name). False: show the member's avatar.
        profile_avatar_set: bool,
        /// The profile avatar's `mxc://` URI, plain or encrypted.
        profile_avatar_url: String,
        /// MediaSource JSON of an encrypted profile avatar; empty for a plain
        /// one.
        profile_avatar_encrypted_json: String,
        // ----- structured state-event rows (msg_type "m.state") -----
        /// Event type of the state change (e.g. `m.room.join_rules`); empty
        /// for other rows.
        state_type: String,
        /// The state event's `state_key`.
        state_key: String,
        /// `set`, `changed`, `removed` or `added`; empty for other rows.
        state_change: String,
        /// Per-type parameters (new value first, old second where noted).
        state_params: Vec<String>,
    }

    /// Result of `world_bundle_pack`.
    struct WorldBundlePackResult {
        ok: bool,
        error: String,
        bytes: Vec<u8>,
    }

    /// A room's `dev.tesseract.world`: `sender` is the event envelope's sender.
    /// `present == false` with an empty `error` means the room has no world; with an `error` the
    /// event is unusable (`format` is what its content said, 0 if unreadable).
    struct RoomWorldFfi {
        present: bool,
        error: String,
        name: String,
        hash: String,
        url: String,
        sender: String,
        size: u64,
        format: u32,
    }

    /// Result of `download_world_bundle`; `bytes` are verified when `ok`.
    struct WorldBundleDownloadFfi {
        ok: bool,
        error: String,
        bytes: Vec<u8>,
    }

    /// Result of `world_bundle_extract`; `manifest_json` is the validated manifest.
    struct WorldBundleExtractResult {
        ok: bool,
        error: String,
        manifest_json: String,
    }

    /// Outcome of an asynchronous SDK operation.
    struct OpResult {
        ok: bool,
        message: String,
    }

    /// Outcome of starting a MatrixRTC call. The call itself comes up on the
    /// runtime: `session_id` (non-zero on success) is the id every later event
    /// of the call carries, and a call that cannot be set up ends with an
    /// `on_rtc_session_ended` whose reason starts with `start_failed:`.
    struct RtcStartResult {
        ok: bool,
        message: String,
        session_id: u64,
    }

    /// Plain-data descriptor for a MatrixRTC call participant.
    /// Always compiled so the cxx-generated header is unconditional; the fields
    /// are only populated when the `calls` Cargo feature is active.
    struct RtcParticipantInfo {
        participant_id: String,
        user_id: String,
        device_id: String,
        is_audio_muted: bool,
        is_video_muted: bool,
        is_screen_sharing: bool,
        /// On our SFU without having joined the call in the room.
        is_unverified: bool,
        /// Unverified in an unencrypted call: they receive our media.
        hears_us: bool,
        /// The member advertises the 3D call world capability.
        world_capable: bool,
        /// This is our own participant.
        is_local: bool,
    }

    /// Result of a GitHub release update check.
    /// `has_update` is `true` when a newer version than the running one was
    /// found. `version` is the release tag (leading `v` stripped) and `url`
    /// is the GitHub release page. Both are empty when `has_update` is false.
    struct UpdateResult {
        has_update: bool,
        version: String,
        url: String,
    }

    /// One homeserver from the community list (servers.joinmatrix.org).
    /// Link fields are `https://` URLs or empty; only sliding-sync servers
    /// are ever returned.
    struct ServerListEntryFfi {
        name: String,
        client_domain: String,
        homepage: String,
        description: String,
        jurisdiction: String,
        languages: Vec<String>,
        software: String,
        reg_method: String,
        reg_link: String,
        rules: String,
        privacy: String,
        longstanding: bool,
        online: bool,
        is_public: bool,
    }

    /// Result of `load_server_list`. `ok` is false when there was neither a
    /// fresh fetch nor a usable cache; `from_cache` marks a cached answer.
    struct ServerListFfi {
        entries: Vec<ServerListEntryFfi>,
        ok: bool,
        from_cache: bool,
        /// Provider's display name and `https://` page; empty when `!ok`.
        source_name: String,
        source_url: String,
    }

    /// Outcome of a back-pagination or forward-pagination call.
    /// `reached_start` is `true` when matrix-sdk-ui reports the timeline has
    /// no further history to load (the room's first event has been seen). UIs
    /// use this to stop firing the "near top" pagination trigger.
    /// `reached_end` is `true` when forward-pagination signals that the live
    /// end of the timeline has been reached (only meaningful for focused
    /// timelines; always `false` for live timelines). UIs use this to switch
    /// back to live mode after the user scrolls past the focus point.
    struct PaginateResult {
        ok: bool,
        message: String,
        reached_start: bool,
        reached_end: bool,
    }

    /// First-phase result of an OAuth flow.
    struct OAuthBegin {
        ok: bool,
        message: String,
        auth_url: String,
        redirect_uri: String,
    }

    /// First-phase result of a QR grant flow: the RGBA pixel bitmap for display.
    struct QrGrantBitmap {
        ok: bool,
        message: String,
        pixels: Vec<u8>, // RGBA, side×side×4 bytes
        side: u32,       // width == height (QR is always square)
        /// Not ready yet: wait with `qr_grant_wait_bitmap`.
        pending: bool,
    }

    /// Returned when the QR grant flow reaches the WaitingForAuth phase.
    struct QrGrantAuth {
        ok: bool,
        message: String,
        verification_uri: String,
    }

    /// Result of one slice of a QR grant wait. While `pending` is set, the flow
    /// has not answered yet and the other fields are empty.
    struct QrWaitStep {
        pending: bool,
        ok: bool,
        message: String,
        verification_uri: String,
    }

    /// Result of one slice of the OAuth browser wait. While `pending` is set,
    /// the browser has not answered yet and the other fields are empty.
    struct OAuthWaitStep {
        pending: bool,
        ok: bool,
        message: String,
    }

    /// Features a bridge supports, parsed from the `com.beeper.room_features`
    /// state event (an undocumented Beeper/mautrix-go event). `threads` is true
    /// when its `thread` support level is >= 1 (partial or full).
    #[derive(Clone, Copy, Default)]
    struct BridgeCapabilities {
        threads: bool,
    }

    /// One of the 7 emoji displayed during an SAS device-verification flow.
    /// `symbol` is the Unicode emoji string (one or more codepoints);
    /// `description` is the English label from the Matrix spec table (e.g. "Dog").
    /// The UI renders both side-by-side for each of the 7 tiles so the user
    /// can compare them with the other device's display.
    #[derive(Clone)]
    struct VerificationEmoji {
        symbol: String,
        description: String,
    }

    /// The short authentication string for one SAS flow, delivered via
    /// `on_sas_ready`. `decimals` is always set: three numbers in 1000..=9191,
    /// the spec's `decimal` method (MSC4405 makes it the preferred one).
    /// `emojis` holds the 7 emoji when the `emoji` method was also agreed and
    /// is empty when the other device offered decimal only.
    #[derive(Clone)]
    struct VerificationSas {
        emojis: Vec<VerificationEmoji>,
        decimals: [u16; 3],
    }

    /// One GIF search result delivered to C++ via `on_gif_results`. URLs point
    /// at the provider CDN: `preview_url` is a small static JPEG for the result
    /// strip; `image_url` is the animated *send* form (MP4 preferred, WebP
    /// fallback, GIF last resort, per `image_mime`) fetched at send time;
    /// `strip_url` is the animated form the strip *displays* (WebP/GIF, decoded
    /// natively without a video pipeline; falls back to `image_url`).
    struct GifResult {
        id: String,
        preview_url: String,
        preview_w: u32,
        preview_h: u32,
        image_url: String,
        image_w: u32,
        image_h: u32,
        image_mime: String,
        strip_url: String,
        strip_mime: String,
    }

    /// One full-text message-search hit delivered to C++ via
    /// `on_search_results`. The local FTS5 index (per-account `search_index.db`)
    /// stores only what is needed to render a result row and jump to the
    /// message; `room_name` is resolved at query time from the live client so
    /// the UI need not look it up. `body` is the decrypted plaintext that
    /// matched (encrypted-room messages included).
    struct SearchHit {
        event_id: String,
        room_id: String,
        room_name: String,
        sender: String,
        sender_name: String,
        body: String,
        /// Unix timestamp in milliseconds.
        timestamp_ms: u64,
    }

    /// One row of the per-room media index (`room_media` table in
    /// `app_cache.db`), delivered to C++ via `on_room_media_page`. Carries
    /// exactly the fields `RoomMediaView` needs to render a gallery cell and
    /// open the full-screen viewer, so the gallery can paint without the SDK
    /// timeline being subscribed. `kind`: 0 = image, 1 = video.
    struct MediaIndexRowFfi {
        event_id: String,
        /// Unix timestamp in milliseconds.
        ts_ms: u64,
        sender: String,
        sender_name: String,
        sender_avatar_mxc: String,
        kind: u8,
        /// MSC2530 caption (non-empty only when the sender set an explicit
        /// filename, making `body` a user caption).
        caption: String,
        /// Full-resolution source: plain mxc:// URI, or ciphertext mxc:// with
        /// `src_encrypted` set and `src_json` carrying the MediaSource blob.
        src_mxc: String,
        src_encrypted: bool,
        src_json: String,
        /// Thumbnail source; `thumb_mxc` empty => no server thumbnail.
        thumb_mxc: String,
        thumb_encrypted: bool,
        thumb_json: String,
        media_w: u32,
        media_h: u32,
        blurhash: String,
        /// Video duration in ms; 0 for images.
        duration_ms: u64,
        video_mime: String,
        video_autoplay: bool,
        video_loop: bool,
        video_no_audio: bool,
        video_hide_controls: bool,
        video_gif: bool,
        image_animated: bool,
    }

    /// One room from a public-room-directory search page, delivered via
    /// `on_room_directory_search_results`. Mirrors matrix-sdk's
    /// `room_directory_search::RoomDescription`; string fields are empty
    /// when the corresponding `Option` was `None`. `join_rule` is one of
    /// "public" | "knock" | "invite" | "restricted" | "knock_restricted" |
    /// "private" | "unknown".
    struct RoomDirectoryEntryFfi {
        room_id: String,
        name: String,
        topic: String,
        alias: String,
        avatar_url: String,
        join_rule: String,
        is_world_readable: bool,
        joined_members: u64,
    }

    /// Summary of the local search index for the Settings panel.
    /// `backfill_done` is true once the one-time history crawl has finished a
    /// full pass; `oldest_ts_ms` is 0 when the index is empty.
    /// `index_bytes` is populated separately via `search_index_size_bytes`
    /// (the `dbstat` walk is computed once on panel open, not on every poll).
    struct SearchIndexStats {
        message_count: u64,
        room_count: u64,
        oldest_ts_ms: u64,
        backfill_done: bool,
        /// Always 0 in this struct; populated C++-side from `search_index_size_bytes`.
        index_bytes: u64,
    }

    /// One background job in the Activity Monitor snapshot.
    struct ActivityEntry {
        name: String,
        group: String,
        /// "loop", "periodic" or "one-shot".
        kind: String,
        /// 0 idle, 1 running, 2 error.
        state: u8,
        run_count: u64,
        /// Unix epoch milliseconds; 0 if it has never run.
        last_started_ms: i64,
        last_finished_ms: i64,
        /// Last error, else a short status string; may be empty.
        detail: String,
    }

    /// One row from the `media_backoff` table in `app_cache.db`.
    /// Loaded at sync-start and used to repopulate `ShellBase::media_fetch_failed_`.
    struct MediaBackoffEntry {
        /// MXC URI or HTTP URL that failed to fetch.
        url: String,
        /// Clamped attempt count (1–7); determines the next backoff window on
        /// subsequent failure.
        attempts: u32,
        /// Unix epoch seconds (UTC) after which the URL may be retried.
        deadline_secs: i64,
    }

    /// One row from the `room_summary_backoff` table in `app_cache.db`.
    /// Loaded at sync-start and used to repopulate `ShellBase::unjoined_fetch_retry_`.
    struct RoomSummaryBackoffEntry {
        /// Matrix room ID that failed to fetch a preview.
        room_id: String,
        /// Attempt count; determines the next backoff window on subsequent failure.
        attempts: u32,
        /// Unix epoch seconds (UTC) after which the room may be retried.
        deadline_secs: i64,
    }

    /// Snapshot of the server-side key-backup state plus a running counter of
    /// imported room keys for this device. Carried by `on_backup_progress`
    /// callbacks and returned by `backup_state()`.
    ///
    /// `state` is a `u8` because cxx does not support C++-side enums in shared
    /// structs without extra boilerplate; the C++ wrapper translates it to a
    /// typed `tesseract::BackupState` enum.
    ///   0 = Unknown
    ///   1 = Disabled    (no backup on the server)
    ///   2 = Enabled     (steady-state: backup is up to date for this device)
    ///   3 = Downloading (still importing keys from the backup)
    ///   4 = Creating    (uploading initial backup)
    struct BackupProgress {
        state: u8,
        /// Room keys imported into the local store since recover() started,
        /// or 0 when no recover is in progress.
        imported_keys: u64,
        /// Best-effort total of room keys present on the server-side backup,
        /// or 0 when unknown.
        total_keys: u64,
    }

    /// One MSC2545 image pack surfaced to C++. Three sources:
    /// `source_kind == "user"` is the per-account pack stored in account_data;
    /// `source_kind == "room"` is a state event in `source_room` at the given
    /// `source_state_key`. `usage_mask` is a bitset where 1 = sticker and
    /// 2 = emoticon; per-image usage may override it. `attribution` is
    /// optional metadata from the pack author.
    struct ImagePackFfi {
        id: String,
        display_name: String,
        avatar_url: String,
        attribution: String,
        usage_mask: u8,
        source_kind: String,
        source_room: String,
        source_state_key: String,
        /// Only meaningful when `source_kind == "room"`; true when this pack
        /// is in the user's explicit `m.image_pack.rooms` /
        /// `im.ponies.emote_rooms` subscription list, as opposed to being
        /// visible only because the user is joined to the source room.
        is_subscribed: bool,
        /// For a pack that exists only under the unstable
        /// `im.ponies.room_emotes` type: ids of stable packs that hold every
        /// one of its images. Pickers hide it when one of those is shown.
        covered_by: Vec<String>,
    }

    /// One image entry inside a pack. `usage_mask` is the per-image usage
    /// after inheriting from the pack when not set on the image. `info_json`
    /// is the literal `info` object serialised as JSON (`"{}"` when absent).
    struct ImageEntryFfi {
        pack_id: String,
        shortcode: String,
        url: String,
        body: String,
        info_json: String,
        usage_mask: u8,
        favorite: bool,
    }

    /// One resolved image for `save_room_pack` — `url` must already be an
    /// uploaded `mxc://` URI (the caller uploads any brand-new image bytes
    /// via `upload_media` first); this call never uploads anything itself.
    struct PackImageInputFfi {
        shortcode: String,
        url: String,
        body: String,
        info_json: String,
    }

    /// MSC4391 in-room bot command: one parameter of a `CommandDescriptionFfi`.
    /// `schema_json` is the parameter's `ParamSchema` (see `bot_commands.rs`)
    /// serialised as JSON — cxx cannot carry a recursive enum-with-payload
    /// across the FFI boundary, so C++ decodes this once in `ffi_convert.h`
    /// rather than the bridge modeling every schema variant as its own type.
    struct CommandParameterFfi {
        key: String,
        schema_json: String,
        description_text: String,
        optional: bool,
    }

    /// One MSC4391 `m.bot.command_description` state event, aggregated and
    /// validated by `bot_commands.rs` / `fetch_room_bot_commands`. `sender`
    /// is the bot's mxid (from the state event, not its content); `valid` is
    /// false when the content is structurally parseable but violates a
    /// value-level invariant (duplicate parameter keys, literal value/type
    /// mismatch) — see `bot_commands::CommandDescription::valid`'s doc
    /// comment. Callers should filter out `!valid` entries before offering
    /// the command for autocomplete/dispatch.
    struct CommandDescriptionFfi {
        command: String,
        sender: String,
        sender_display_name: String,
        state_key: String,
        room_id: String,
        parameters: Vec<CommandParameterFfi>,
        description_text: String,
        valid: bool,
    }

    /// One Matrix device/session for the current user, returned by
    /// `list_devices()`. `verification_state` is 0=Unknown, 1=Unverified,
    /// 2=Verified. `is_current` is true for the device this client is
    /// logged in as. `last_seen_ts` is unix milliseconds, 0 when absent.
    struct DeviceFfi {
        device_id: String,
        display_name: String,
        last_seen_ip: String,
        last_seen_ts: u64,
        verification_state: u8,
        is_current: bool,
    }

    /// One user's presence snapshot, delivered by `on_presence_changed`.
    /// `state` uses the same encoding as the wire enum: 1=Online,
    /// 2=Unavailable, 3=Offline (0 is never sent). `last_active_ts` is unix
    /// milliseconds derived from the server's `last_active_ago`, or 0 when the
    /// homeserver reported none (never seen / its presence is disabled).
    /// `currently_active` is the server's own "right now" flag, present only
    /// for some servers. `status_msg` is the user's free-form status text,
    /// empty when unset.
    struct PresenceFfi {
        user_id: String,
        state: u8,
        last_active_ts: u64,
        currently_active: bool,
        status_msg: String,
    }

    /// One thread in a room, flattened from matrix-sdk-ui's ThreadListItem.
    /// `latest_*` fields are empty/0 when no reply summary is available.
    struct ThreadInfo {
        root_event_id: String,
        root_sender_name: String,
        root_body: String,
        root_timestamp: u64,
        latest_event_id: String,
        latest_sender_name: String,
        latest_body: String,
        latest_timestamp: u64,
        num_replies: u64,
        /// The latest reply is newer than the user's threaded read receipt
        /// (MSC3771) for this thread. `false` when the user sent the latest
        /// reply or there are no replies.
        unread: bool,
        /// Best-effort: the latest reply carries an `m.mentions` block naming
        /// the user (or `room: true`). v1 checks the latest reply only — not
        /// every unread reply — and does no push-rule / display-name /
        /// keyword evaluation.
        mentions_me: bool,
        /// The user follows this thread (MSC4306). Always `false` when the
        /// homeserver doesn't support thread subscriptions — check
        /// `thread_subscriptions_enabled`. While enabled, an unfollowed
        /// thread never reports `unread` / `mentions_me`.
        subscribed: bool,
    }

    /// Result of `begin_delete_device`. On a clean success `needs_uia` is
    /// false. When the homeserver requires User-Interactive Auth, `needs_uia`
    /// is true and `fallback_url` is a homeserver URL the UI must open in a
    /// browser; once the user authenticates there, the UI calls
    /// `complete_delete_device(device_id, session)` to finish the delete.
    struct DeleteDeviceBegin {
        ok: bool,
        message: String,
        needs_uia: bool,
        fallback_url: String,
        session: String,
        /// Finish with `complete_delete_device_with_password` instead of a
        /// browser page.
        needs_password: bool,
    }

    /// Result of `begin_reset_crypto_identity`. On `needs_approval == true`
    /// the homeserver requires the user to approve the cross-signing reset in
    /// a browser: the UI opens `approval_url` and waits for the asynchronous
    /// `on_crypto_reset_result` callback (the SDK polls until approval). When
    /// `needs_approval` is false and `ok` is true the reset completed with no
    /// further auth. `ok == false` means the reset could not be started.
    struct CryptoResetBegin {
        ok: bool,
        message: String,
        needs_approval: bool,
        approval_url: String,
        /// Continue with `reset_crypto_identity_with_password`.
        needs_password: bool,
    }

    /// MSC4278 global media-preview config. `media_previews` is a u8 because
    /// cxx shared structs can't carry C++-side enums without boilerplate; the
    /// C++ wrapper maps it to `MediaPreviewConfig::Mode`:
    ///   0 = off, 1 = private (non-public rooms only), 2 = on.
    struct MediaPreviewConfigFfi {
        media_previews: u8,
        invite_avatars: bool,
    }

    /// Per-room MSC4278 context for the current room. `has_media_previews`
    /// is true only when the room's own account-data overrides the field;
    /// when false the caller falls back to the global value and
    /// `media_previews` is meaningless. `join_rule` is the room's local join
    /// rule ("public", "invite", "knock", "restricted", "knock_restricted",
    /// "private", or "" when indeterminate) — used to evaluate the `private`
    /// preview mode. Empty / unknown should be treated as public.
    struct MediaPreviewOverrideFfi {
        has_media_previews: bool,
        media_previews: u8,
        join_rule: String,
    }

    /// A room's m.room.power_levels event, narrowed to the fields the
    /// Permissions room-settings tab edits. Field names describe the UI
    /// action they gate, not the raw Matrix field name (noted in comments)
    /// — read/written synchronously (Room::power_levels() is a cached local
    /// read, no network round-trip), unlike the async GET /state fetch the
    /// Security & Privacy tab needs for fields sliding sync doesn't reliably
    /// deliver.
    struct RoomPowerLevelsFfi {
        default_role: i64,       // users_default
        send_messages: i64,      // events_default
        invite_users: i64,       // invite
        change_settings: i64,    // state_default
        kick_users: i64,         // kick
        ban_users: i64,          // ban
        remove_messages: i64,    // redact
        notify_everyone: i64,    // notifications.room
        change_permissions: i64, // events["m.room.power_levels"], falls back to state_default
        // events["org.matrix.msc3401.call"], falling back to state_default —
        // gates opening the call slot (Element's "Start Element Call calls").
        start_calls: i64,
        // events["org.matrix.msc4143.rtc.member"], falling back to
        // events["org.matrix.msc3401.call.member"], falling back to
        // state_default — gates the call-member state events sent by
        // sdk/src/client/rtc/session.rs (Element's "Join Element Call
        // calls"). Written to both event-type keys together on save.
        join_calls: i64,
    }

    /// Options for creating a new room via `create_room`/`create_room_async`.
    /// Mirrors the C++ `RoomCreateOptions` (client/include/tesseract/types.h),
    /// converted via `to_ffi()` in client/src/ffi_convert.h — a single
    /// multi-field write struct, same shape as RoomPowerLevelsFfi, not the
    /// JSON-string pattern used for read models like RoomSummary.
    struct RoomCreateOptionsFfi {
        name: String,
        topic: String,
        room_alias_local_part: String,
        /// "public" | "private"
        visibility: String,
        encrypted: bool,
        is_space: bool,
        /// Sets `creation_content.type` to the MSC3417 call-room type
        /// (`org.matrix.msc3417.call`) — see `build_create_room_request` in
        /// room_list.rs.
        is_call_room: bool,
        invite: Vec<String>,
        /// Reason shown to invitees. Empty = no reason. When non-empty,
        /// invitees are invited via a follow-up `/invite` call (carrying the
        /// reason) instead of createRoom's own `invite` list — see
        /// `build_create_room_request` in room_list.rs.
        invite_reason: String,
    }

    /// Options for `start_room_export_async`. Mirrors the C++
    /// `RoomExportOptions` (client/include/tesseract/types.h).
    struct RoomExportOptionsFfi {
        /// Destination folder chosen by the user, or the `.zip` path's
        /// parent folder when `zip_output` — Rust decides the exact
        /// filename(s) within it.
        out_path: String,
        /// "txt" | "html" — any other value is rejected.
        format: String,
        /// HTML only; ignored for "txt".
        include_images: bool,
        /// Package the document (and any images) directly into a single
        /// `.zip` under `out_path` — no loose folder is ever materialized.
        zip_output: bool,
        /// Oldest event to include, Unix ms. 0 = walk all the way to the
        /// room's creation.
        stop_at_ts_ms: u64,
        /// Events per window before the isolated timeline is dropped and
        /// rebuilt further back — the memory bound and the checkpoint
        /// granularity. 0 = a sensible default.
        window_events: u32,
        /// Fixed-order `tk::tr`/`tk::trf` templates built by
        /// `HistoryExportController::build_labels_()`. Rust only
        /// substitutes `{0}`/`{1}` placeholders in these — it never
        /// composes English prose itself (see the i18n rule in CLAUDE.md
        /// and the `history_export::labels` module doc).
        labels: Vec<String>,
        /// Resume from this event id (a prior checkpoint's
        /// `oldest_event_id`). Empty = start from the room's newest event.
        resume_from_event_id: String,
    }

    /// Progress payload for `on_room_export_progress`.
    struct RoomExportProgressFfi {
        request_id: u64,
        room_id: String,
        events_written: u64,
        bytes_written: u64,
        /// Oldest event timestamp written so far, Unix ms (0 before the
        /// first window completes).
        oldest_ts_ms: u64,
        /// Newest event's timestamp, captured once at the start of the walk.
        newest_ts_ms: u64,
        /// The room's `m.room.create` timestamp, Unix ms (0 if
        /// unresolvable — the UI should treat this export as
        /// indeterminate in that case, since there's no time-range to
        /// estimate a fraction against).
        room_created_ts_ms: u64,
        /// The effective time-range cutoff this run is walking to, Unix
        /// ms; 0 = none (all the way to the room's creation). Echoes
        /// `RoomExportOptionsFfi::stop_at_ts_ms`, except on a resumed
        /// export, where it reflects the checkpoint's persisted original
        /// value rather than whatever the resume request sent — so the UI
        /// can show the true target regardless of how it came to be
        /// showing this export (a fresh start, or re-opening while one
        /// already runs).
        stop_at_ts_ms: u64,
        images_downloaded: u64,
        images_skipped: u64,
        images_failed: u64,
        reached_start: bool,
        /// True for every tick fired once the walk has finished and local
        /// assembly (concatenating segments, then zipping if requested)
        /// has begun — a real, sometimes-lengthy step of its own for a
        /// large room, distinct from both "still paginating" and "done".
        finalizing: bool,
        /// Assembly-phase progress: segments concatenated so far, then
        /// (if zipping) continuing into files written to the zip. Only
        /// meaningful while `finalizing` is true; 0/0 otherwise.
        assembly_done: u64,
        assembly_total: u64,
    }

    /// A persisted export checkpoint, returned by `room_export_checkpoint`.
    struct RoomExportCheckpointFfi {
        exists: bool,
        room_id: String,
        out_path: String,
        format: String,
        /// Feed back as `RoomExportOptionsFfi::resume_from_event_id`.
        oldest_event_id: String,
        oldest_ts_ms: u64,
        events_written: u64,
        updated_at_secs: i64,
    }

    /// The room's `m.fully_read` marker, returned by `fully_read_marker`.
    /// `event_id` is empty when there is none. `ts_ms` is the event's
    /// origin_server_ts when the event cache holds it, else 0.
    struct FullyReadMarkerFfi {
        event_id: String,
        ts_ms: u64,
    }

    /// The current user's own effective power level in a room, via ruma's
    /// `RoomPowerLevels::for_user` (NOT a hand-rolled `users`/`users_default`
    /// lookup — room versions 12+ give creators an "infinite" power level
    /// that never appears in the `users` map, which `for_user` accounts for
    /// and a naive map lookup would miss, misreporting a creator as having
    /// only `users_default`'s power, often 0). `has_explicit_override` is
    /// true when this level is fixed regardless of a staged `users_default`
    /// change (an explicit `users` entry, or a privileged creator);
    /// `level` uses i64::MAX for the "infinite" case, which sorts above any
    /// valid Matrix power level. Used to check whether a staged
    /// RoomPowerLevelsFfi change would lock the user out of ever editing
    /// permissions again.
    struct RoomOwnPowerLevelFfi {
        level: i64,
        has_explicit_override: bool,
    }

    /// A direct GET /state read of the four Security & Privacy tab fields,
    /// delivered via `on_room_security_state_ready`. Bypasses sliding sync
    /// entirely: `guest_access` is absent from matrix-sdk-ui's hardcoded
    /// required_state lists (never delivered live at all), and the other
    /// three fields are subject to a separate room_list_fingerprint
    /// staleness issue.
    struct RoomSecurityStateFfi {
        is_encrypted: bool,
        join_rule: String,
        guest_access: bool,
        history_visibility: String,
    }

    /// A homeserver-advertised Matrix spec version (`v1.6` → 1, 6).
    struct SpecVersionFfi {
        major: u32,
        minor: u32,
    }

    /// Homeserver spec versions, feature flags and capabilities, returned by
    /// `get_server_info` / delivered via `on_server_info_ready`. `ok` is false
    /// on failure or when not logged in; the rest is then meaningless and the
    /// C++ side substitutes its own defaults.
    struct ServerInfoFfi {
        ok: bool,
        homeserver_url: String,
        spec_versions: Vec<SpecVersionFfi>,
        supports_msc3030: bool,
        can_change_password: bool,
        can_set_displayname: bool,
        can_set_avatar: bool,
        supports_profile_fields: bool,
        profile_fields_enabled: bool,
        preview_url_enabled: bool,
        supports_qr_grant: bool,
        supports_calls: bool,
        default_room_version: String,
        /// True when MSC4133 is advertised under its stable key
        /// (`uk.tcpip.msc4133.stable`) rather than only the unstable one.
        profile_fields_stable: bool,
        /// Server advertises MSC4491 invite reasons.
        supports_invite_reason: bool,
        /// Server supports MSC2666 mutual rooms (unstable or stable endpoint).
        supports_mutual_rooms: bool,
        /// Server software from `/_matrix/federation/v1/version`; both empty
        /// when the endpoint is unreachable.
        server_name: String,
        server_version: String,
        /// Max upload size in bytes from the media config; 0 when unknown.
        upload_size_limit: u64,
        /// `m.login.*` flow types from `GET /login`, prefix stripped
        /// (`password`, `sso`, `token`, ...); empty when unknown.
        login_flows: Vec<String>,
    }

    /// Result of `parse_matrix_link`.  `kind` values:
    ///   0 = unknown / not a matrix link
    ///   1 = room ID  (`!room:server`)
    ///   2 = room alias (`#alias:server`)
    ///   3 = user  (`@user:server`)
    ///   4 = event (`!room:server` + `$event:server`)
    struct MatrixLinkResult {
        kind: u8,
        primary: String,
        event_id: String,
        /// Server names from the link's `?via=` params (may be empty), in the
        /// order they appeared. Pass these to `join_room[_async]` /
        /// `knock_room_async` / `get_room_summary` so a room our homeserver
        /// doesn't already know is still reachable.
        via: Vec<String>,
    }

    /// Returned by `markdown_to_html`. `formatted_body` is empty when the
    /// input contains no markdown syntax (caller should use the plain body).
    /// Result of `check_media_file`. `verdict`: 0 = ok, 1 = extension/mime
    /// mismatch, 2 = content contradicts mime/extension, 3 = executable,
    /// 4 = consistent but not a known-safe media type (ask before opening).
    struct MediaTypeCheckFfi {
        verdict: u8,
        ext: String,
        declared_mime: String,
        sniffed_mime: String,
        suggested_ext: String,
        safe_filename: String,
        renamed_filename: String,
        effective_mime: String,
    }

    struct MarkdownFfiResult {
        formatted_body: String,
    }

    /// One linkable URI span inside a plain-text string.
    /// `start` and `end` are byte offsets into the source string (UTF-8).
    /// `url` is the verbatim URI text (identical to `source[start..end]`).
    struct UrlSpan {
        start: usize,
        end: usize,
        url: String,
    }

    /// Result of classifying (or resolving) a Google Maps / OpenStreetMap
    /// link found in composed message text. `needs_resolve` is set only by
    /// `classify_maps_link`, when `shortlink_url` requires an HTTP
    /// redirect-follow (via `resolve_maps_shortlink`) before coordinates are
    /// known; `resolve_maps_shortlink`'s own return never sets it. `lat`/
    /// `lon` are valid only when `matched` is true and `needs_resolve` is
    /// false.
    struct MapsLinkResult {
        matched: bool,
        needs_resolve: bool,
        lat: f64,
        lon: f64,
        shortlink_url: String,
    }

    // -------------------------------------------------------------------------
    // C++ types that Rust calls back into
    // -------------------------------------------------------------------------
    //
    // The four timeline callbacks below mirror matrix-sdk-ui's
    // `VectorDiff<TimelineItem>` semantics so that the C++ message vector is
    // a faithful, index-aligned mirror of the visible (non-virtual) prefix
    // of the SDK's timeline. Every operation carries the *visible* index
    // (virtual items such as day-dividers are filtered out on the Rust
    // side; the Rust dispatcher maintains a `Vec<bool>` visibility mirror
    // to translate raw indices into visible ones).
    unsafe extern "C++" {
        include!("tesseract/event_handler_bridge.h");

        type EventHandlerBridge;

        /// Atomically reset a room's timeline to `snapshot` (oldest-first).
        /// The callee clears its model for `room_id` and rebuilds it from
        /// the snapshot in a single update.
        fn on_timeline_reset(
            self: &EventHandlerBridge,
            room_id: &str,
            snapshot: &Vec<TimelineEvent>,
        );
        /// Insert `event` at visible-index `index` in `room_id`'s
        /// timeline. `index == current_length` means "append at the end".
        fn on_message_inserted(
            self: &EventHandlerBridge,
            room_id: &str,
            index: u64,
            event: &TimelineEvent,
        );
        /// Replace the event currently at visible-index `index` with
        /// `event` (edit, redaction, reaction change, sender-profile
        /// resolution).
        fn on_message_updated(
            self: &EventHandlerBridge,
            room_id: &str,
            index: u64,
            event: &TimelineEvent,
        );
        /// Remove the event at visible-index `index`.
        fn on_message_removed(self: &EventHandlerBridge, room_id: &str, index: u64);

        /// Batch prepend: N older messages added at the front of `room_id`'s
        /// timeline (back-pagination). Events are oldest-first so C++ can
        /// insert them at the front in one pass. Replaces N individual
        /// `on_message_inserted(idx=0)` calls.
        fn on_messages_prepended(
            self: &EventHandlerBridge,
            room_id: &str,
            events: &Vec<TimelineEvent>,
        );
        /// Batch append: N newer messages added at the end of `room_id`'s
        /// timeline (forward-pagination, VectorDiff::Append, or a live-sync
        /// burst of more than one event). Events are oldest-first.
        fn on_messages_appended(
            self: &EventHandlerBridge,
            room_id: &str,
            events: &Vec<TimelineEvent>,
        );
        /// Batch update: multiple visible events replaced simultaneously
        /// (receipt-refresh pass after fetch_members, or a VectorDiff::Set
        /// burst). `indices` and `events` are parallel arrays of equal length;
        /// `indices[i]` is the visible-index of `events[i]`.
        fn on_messages_updated_batch(
            self: &EventHandlerBridge,
            room_id: &str,
            indices: &Vec<u64>,
            events: &Vec<TimelineEvent>,
        );

        /// Thread-timeline twins of the four room-timeline callbacks. `room_id`
        /// is the host room; `thread_root` is the thread root event id. Indices
        /// follow the same visible-index VectorDiff semantics.
        fn on_thread_reset(
            self: &EventHandlerBridge,
            room_id: &str,
            thread_root: &str,
            snapshot: &Vec<TimelineEvent>,
        );
        fn on_thread_inserted(
            self: &EventHandlerBridge,
            room_id: &str,
            thread_root: &str,
            index: u64,
            event: &TimelineEvent,
        );
        fn on_thread_updated(
            self: &EventHandlerBridge,
            room_id: &str,
            thread_root: &str,
            index: u64,
            event: &TimelineEvent,
        );
        fn on_thread_removed(
            self: &EventHandlerBridge,
            room_id: &str,
            thread_root: &str,
            index: u64,
        );
        /// Batch prepend for a thread timeline (back-pagination of thread history).
        /// Events are oldest-first.
        fn on_thread_messages_prepended(
            self: &EventHandlerBridge,
            room_id: &str,
            thread_root: &str,
            events: &Vec<TimelineEvent>,
        );
        /// Batch append for a thread timeline (forward-pagination or live burst).
        /// Events are oldest-first.
        fn on_thread_messages_appended(
            self: &EventHandlerBridge,
            room_id: &str,
            thread_root: &str,
            events: &Vec<TimelineEvent>,
        );

        fn on_rooms_updated(self: &EventHandlerBridge, rooms: &Vec<RoomInfo>);
        /// Fired when the set of pending room invitations changes (first sync,
        /// accept/decline, or a new invite arriving via push). The UI should
        /// refresh its invitation list via `list_invites()` or use the snapshot
        /// carried by this callback directly.
        fn on_invites_updated(self: &EventHandlerBridge, invites: &Vec<InviteInfo>);
        /// Fired when the set of rooms the current user has knocked on
        /// (MSC2403) changes (knock sent, retracted, accepted, or denied).
        /// The UI should refresh via `list_my_knocks()` or use the snapshot
        /// carried by this callback directly.
        fn on_my_knocks_updated(self: &EventHandlerBridge, knocks: &Vec<KnockedRoomInfo>);
        fn on_error(self: &EventHandlerBridge, context: &str, message: &str, soft_logout: bool);
        /// Fired when the homeserver stops or starts answering. Sync failing
        /// arms a `/_matrix/client/versions` check; `false` comes only when
        /// that check fails, `true` when a later check or a resumed sync shows
        /// the server is back. Drives the offline banner.
        fn on_server_reachability(self: &EventHandlerBridge, reachable: bool);
        fn on_session_refreshed(self: &EventHandlerBridge, session_json: &str);
        /// Synchronously persist a refreshed OAuth session blob to the
        /// platform-authoritative secret store (SessionStore::save_account ->
        /// SecretStore: Credential Manager / Keychain / libsecret, with a
        /// plaintext fallback when the backend is unavailable). Called from
        /// matrix-sdk's save_session_callback on a worker thread so a rotated
        /// refresh token survives an unclean shutdown even when the async
        /// TokensRefreshed watcher is aborted mid-flight. `user_id` is the full
        /// MXID the session belongs to.
        fn persist_session(user_id: &str, session_json: &str);
        /// Fired when the key-backup state changes or when imported-key
        /// counters advance during a recover() call.
        fn on_backup_progress(self: &EventHandlerBridge, progress: &BackupProgress);
        /// Fired as `enable_recovery()` progresses through setup stages.
        /// `step` encodes EnableProgress: 0=Starting 1=CreatingBackup
        /// 2=CreatingRecoveryKey 3=BackingUp 4=Done 5=Error 6=RoomKeyUploadError.
        /// Step 6 is non-fatal — the SDK will retry backup automatically.
        /// When step==4, `recovery_key` holds the generated key (empty if
        /// passphrase mode was chosen). When step==3, `backed_up`/`total`
        /// carry the running backup count. When step==5, `recovery_key` holds
        /// the error description.
        fn on_enable_recovery_progress(
            self: &EventHandlerBridge,
            step: u8,
            recovery_key: &str,
            backed_up: u32,
            total: u32,
        );
        /// Fired when an in-progress cross-signing reset (started via
        /// `begin_reset_crypto_identity`) resolves. `ok` is true when the
        /// browser approval succeeded and the new identity was uploaded;
        /// otherwise `message` carries the failure / cancellation reason.
        fn on_crypto_reset_result(self: &EventHandlerBridge, ok: bool, message: &str);
        /// Fired when the `RoomListService` state changes (Init →
        /// SettingUp → Running, etc.). `state` is one of the
        /// `ROOM_LIST_STATE_*` constants:
        ///   0 = Init        (initial state — no sync yet)
        ///   1 = SettingUp   (first rooms are being synced)
        ///   2 = Recovering  (recovering from error/terminated/stale)
        ///   3 = Running     (steady-state — all rooms syncing)
        ///   4 = Error       (sync stopped due to error)
        ///   5 = Terminated  (sync stopped by request)
        /// UIs use this to surface "Syncing rooms…" progress in the status
        /// bar while the joined-room set is still being hydrated.
        fn on_room_list_state(self: &EventHandlerBridge, state: u8);
        /// Fired when the count of in-flight extra HTTP requests changes
        /// (media downloads, /messages back-pagination). Does not include
        /// the sync long-poll; C++ adds 1 for that when RoomListState is
        /// Running or Recovering. Fires on every increment and decrement so
        /// the status-bar dot tracks the exact concurrent-request count.
        fn on_inflight_changed(self: &EventHandlerBridge, count: u32);
        /// Fired (debug builds only) in place of `on_inflight_changed`, carrying
        /// the same count plus a newline-joined list of active operation labels so
        /// the status-bar dot tooltip can show which requests are in flight.
        fn on_inflight_changed_debug(self: &EventHandlerBridge, count: u32, urls: &str);
        /// Fired when the cached set of MSC2545 image packs changes
        /// (user-pack edit, room-pack subscription edit, or live state-event
        /// update on a referenced room). The UI re-queries via
        /// `list_image_packs` / `list_pack_images`.
        fn on_image_packs_updated(self: &EventHandlerBridge);
        /// Fired when the `im.gnomos.tesseract` global account-data event
        /// changes (either on first sync or after `save_prefs` writes a new
        /// value). `json` is the raw event content, or `"{}"` when missing.
        /// The UI re-reads via `load_prefs` and applies any changed fields.
        fn on_account_prefs_updated(self: &EventHandlerBridge, json: &str);
        /// Fired when the global MSC4278 `m.media_preview_config` account-data
        /// event changes (first sync, local `set_media_preview_config`, or a
        /// change from another device). `json` is the raw event content, or
        /// `"{}"` when missing. The UI re-reads via `media_preview_config`.
        fn on_media_preview_config_updated(self: &EventHandlerBridge, json: &str);
        /// Fired when the logged-in user's global profile changes during sync
        /// (MSC4262 Profiles extension), e.g. an edit made on another device.
        /// `has_*` is false when the server hasn't delivered that field, in
        /// which case the value is meaningless. The UI re-fetches the
        /// extended profile for the remaining fields.
        fn on_own_profile_changed(
            self: &EventHandlerBridge,
            has_display_name: bool,
            display_name: &str,
            has_avatar_url: bool,
            avatar_url: &str,
        );
        /// Fired shortly after `on_room_preview_override_ready` when
        /// `room_media_preview_override_async`'s background network
        /// verification (see its doc — sliding sync's account-data extension
        /// only delivers a room's account data once it's in the "room
        /// subscriptions" set, which can lag a fresh room switch) disagrees
        /// with the fast local-cache value already returned. `json` is
        /// `{"has_media_previews":bool,"media_previews":N,"join_rule":"..."}`,
        /// the same shape as `on_room_preview_override_ready`.
        fn on_room_media_preview_override_updated(
            self: &EventHandlerBridge,
            room_id: &str,
            json: &str,
        );
        /// Fired when a new message matches push rules and a notification
        /// should be shown. Only called for non-self messages, only for live
        /// PushBack (not pagination). `is_mention` is true when the push rules
        /// returned a `SetHighlight(true)` tweak (@ mention or highlight rule).
        fn on_notification(
            self: &EventHandlerBridge,
            room_id: &str,
            room_name: &str,
            sender: &str,
            body: &str,
            is_mention: bool,
            avatar_bytes: &[u8],
            image_bytes: &[u8],
            event_id: &str,
        );

        /// Fired when an incoming SAS verification request arrives from another
        /// device (`incoming = true`), or when an outgoing request we sent has
        /// been accepted and is ready for key exchange (`incoming = false`).
        /// `flow_id` is the opaque transaction ID that identifies this request
        /// across all subsequent verification calls.
        fn on_verification_request(
            self: &EventHandlerBridge,
            flow_id: &str,
            user_id: &str,
            device_id: &str,
            incoming: bool,
        );

        /// Fired when the SAS short-auth-string key exchange completes and the
        /// codes are ready to compare. The UI should show the decimals, plus
        /// the emoji tiles when `sas.emojis` is non-empty. `flow_id` matches
        /// the one supplied by `on_verification_request`.
        fn on_sas_ready(self: &EventHandlerBridge, flow_id: &str, sas: &VerificationSas);

        /// Fired after both sides called `confirm_sas` — the device is now
        /// cross-signing verified. The UI should transition to Done state and
        /// then dismiss the banner.
        fn on_verification_done(self: &EventHandlerBridge, flow_id: &str);

        /// Fired when a verification flow is cancelled for any reason
        /// (mismatch, timeout, explicit cancel by either party). `reason` is a
        /// human-readable description from the cancel code.
        fn on_verification_cancelled(self: &EventHandlerBridge, flow_id: &str, cancel_code: &str);

        /// Fired when the cross-signing verification state for the current
        /// account changes. `verified` is `true` when the SDK considers the
        /// current device's own identity fully verified (all cross-signing keys
        /// are consistent and confirmed). Use this to show/hide the
        /// "Verify this device" banner.
        fn on_verification_state_changed(self: &EventHandlerBridge, verified: bool);

        /// Fired when the account's recovery state changes (e.g. Incomplete →
        /// Enabled once another device has shared its secrets after an emoji
        /// verification). Same encoding as `recovery_state()`: 0 = Unknown,
        /// 1 = Disabled, 2 = Enabled, 3 = Incomplete.
        fn on_recovery_state_changed(self: &EventHandlerBridge, state: u8);

        /// Fired when the set of typing users in `room_id` changes. `typing_user_ids`
        /// contains the localpart of each typing user (excluding the local user).
        /// An empty vec means no one is typing.
        fn on_typing_changed(
            self: &EventHandlerBridge,
            room_id: &str,
            typing_user_ids: &Vec<String>,
        );

        /// Fired when the stored cross-signing identity of these users changed
        /// (keys downloaded, a verification signature arrived, a reset), so
        /// the UI can re-read `get_user_trust` for any it is showing.
        fn on_user_identities_changed(self: &EventHandlerBridge, user_ids: &Vec<String>);

        /// Fired while `room_id` (an encrypted room) is subscribed, with the
        /// room's full current set of members whose cryptographic identity
        /// changed: parallel vecs of user id, display name (may be empty) and
        /// kind (1 = changed since first seen, 2 = changed after being
        /// verified). An empty set means no warning. The first call after
        /// subscribing is only made when the set is non-empty.
        fn on_identity_status_changed(
            self: &EventHandlerBridge,
            room_id: &str,
            user_ids: &Vec<String>,
            display_names: &Vec<String>,
            kinds: &Vec<u8>,
        );

        /// Fired when a presence event arrives for `user_id`. `state` encodes:
        ///   1 = Online  2 = Unavailable  3 = Offline
        fn on_presence_changed(self: &EventHandlerBridge, presence: &PresenceFfi);

        /// Fired when the cached thread list for `room_id` changes. The UI
        /// re-queries via list_room_threads (re-query ping, like
        /// on_image_packs_updated).
        fn on_threads_updated(self: &EventHandlerBridge, room_id: &str);

        /// Fired when the cached list of pending knock requests (MSC2403)
        /// for `room_id` changes (new knock, retracted, accepted, or
        /// denied). Re-query via `list_knock_requests(room_id)` — like
        /// `on_threads_updated`, this is a re-query ping, not a payload.
        fn on_knock_requests_updated(self: &EventHandlerBridge, room_id: &str);

        /// Fired when the cached set of MSC4391 bot command descriptions for
        /// `room_id` is (re)built: after the room becomes newly active
        /// (`set_active_room`'s fetch, the source of truth), and, best effort,
        /// after a description state event (stable or unstable type) or a
        /// membership change of a known bot sender arrives in that room's
        /// timeline (debounced, only for rooms already cached or active). It
        /// fires even if the list is unchanged. Room-scoped, unlike the global
        /// `on_image_packs_updated` — command descriptions have no cross-room
        /// aggregation. The UI re-queries via `list_room_bot_commands` and
        /// refreshes any open slash-command popup for that room.
        fn on_bot_commands_updated(self: &EventHandlerBridge, room_id: &str);

        /// Fired when sync delivers a `dev.tesseract.world` state event for
        /// `room_id` (the room's world was set, replaced or removed), and after
        /// this client changes it. A re-query ping: call `room_world`.
        fn on_room_world_changed(self: &EventHandlerBridge, room_id: &str);

        /// Fired when an async media download started via `fetch_media_async`
        /// completes (or fails / times out / is cancelled — `bytes` is empty in
        /// those cases). `request_id` is the opaque correlation token the caller
        /// passed to `fetch_media_async`; the C++ side looks up the pending
        /// request, writes the disk cache, decodes and repaints. A late callback
        /// for an already-cancelled request is ignored on the C++ side.
        fn on_media_ready(self: &EventHandlerBridge, request_id: u64, bytes: &[u8]);

        /// Fired one or more times per `fetch_source_stream_async(request_id,
        /// ...)`. `chunk` is decrypted (or, for a plain/unencrypted source,
        /// raw) plaintext bytes in file order — empty for a terminal-only
        /// call. `status`:
        ///   0 STREAM_CHUNK      — chunk is non-empty, more will follow
        ///   1 STREAM_DONE       — terminal/success (integrity hash verified
        ///                         for an encrypted source); chunk empty
        ///   2 STREAM_FAILED     — terminal/failure (network/parse error);
        ///                         chunk empty
        ///   3 STREAM_FAILED_HASH — terminal/failure; chunk empty; every byte
        ///       already delivered under this request_id is now unverified
        /// A cancelled request (`cancel_media_group`) simply stops calling
        /// back — no terminal status fires, mirroring `on_media_ready`'s
        /// "late callback ignored" contract. `total_size` is the declared
        /// HTTP Content-Length (0 if unknown/not a STREAM_CHUNK delivery) —
        /// the C++ side needs this to report a real final length to Media
        /// Foundation instead of a growing partial size, which its reader
        /// otherwise mistakes for having caught up to EOF.
        fn on_media_chunk(
            self: &EventHandlerBridge,
            request_id: u64,
            chunk: &[u8],
            status: u8,
            total_size: u64,
        );

        /// Fired when an async URL-preview fetch started via
        /// `get_url_preview_async` completes. `request_id` is the correlation
        /// token; `preview_json` is the same JSON shape `get_url_preview`
        /// returns synchronously (an empty string on failure).
        fn on_url_preview_ready(self: &EventHandlerBridge, request_id: u64, preview_json: &str);

        /// Fired when an async GIF search started via `gif_search_async`
        /// completes successfully. `request_id` is the correlation token the
        /// caller passed; the C++ side drops results whose id is stale (a newer
        /// search has since been issued).
        fn on_gif_results(self: &EventHandlerBridge, request_id: u64, results: &Vec<GifResult>);

        /// Fired when an async GIF search fails (network / provider error).
        /// `request_id` is the correlation token; `message` is human-readable.
        fn on_gif_search_failed(self: &EventHandlerBridge, request_id: u64, message: &str);

        /// Fired when `forward_event` completes successfully.
        /// `request_id` is the correlation token the caller passed.
        fn on_forward_done(self: &EventHandlerBridge, request_id: u64);

        /// Fired when `forward_event` fails. `request_id` is the correlation
        /// token; `message` is a human-readable error string.
        fn on_forward_failed(self: &EventHandlerBridge, request_id: u64, message: &str);

        /// Fired when an async space-child summary fetch started via
        /// `get_space_child_summary_async` completes. `summary_json` is the
        /// same JSON shape as the synchronous `get_space_child_summary` return
        /// value (empty string on failure or timeout).
        fn on_space_child_summary_ready(
            self: &EventHandlerBridge,
            request_id: u64,
            summary_json: &str,
        );

        /// Fired when an async server-info fetch started via
        /// `get_server_info_async` completes (`ok` false on failure or when
        /// not logged in).
        fn on_server_info_ready(self: &EventHandlerBridge, request_id: u64, info: &ServerInfoFfi);

        /// Fired when an async `media_preview_config_async` fetch completes.
        /// `config_json` is `{"media_previews":N,"invite_avatars":bool}`.
        fn on_media_preview_config_ready(
            self: &EventHandlerBridge,
            request_id: u64,
            config_json: &str,
        );

        /// Fired when an async `room_media_preview_override_async` fetch
        /// completes. `override_json` is
        /// `{"has_media_previews":bool,"media_previews":N,"join_rule":"..."}`.
        fn on_room_preview_override_ready(
            self: &EventHandlerBridge,
            request_id: u64,
            override_json: &str,
        );

        /// Fired when an async `fetch_room_security_state_async` GET /state
        /// fetch completes.
        fn on_room_security_state_ready(
            self: &EventHandlerBridge,
            request_id: u64,
            state: &RoomSecurityStateFfi,
        );

        /// Fired when an async full-text search started via
        /// `search_messages_async` completes successfully. `request_id` is the
        /// correlation token the caller passed; the C++ side drops results
        /// whose id is stale (a newer query has since been issued).
        fn on_search_results(self: &EventHandlerBridge, request_id: u64, results: &Vec<SearchHit>);

        /// Fired when an async full-text search fails (e.g. the index is not
        /// open). `request_id` is the correlation token; `message` is
        /// human-readable.
        fn on_search_failed(self: &EventHandlerBridge, request_id: u64, message: &str);

        /// Fired when a page of a public-room-directory search (started via
        /// `room_directory_search_start_async` or continued via
        /// `room_directory_next_page_async`) arrives. Carries only the rows
        /// new to this page — the UI appends them to what it already has.
        /// `reached_end` is true once the server has no further pages.
        fn on_room_directory_search_results(
            self: &EventHandlerBridge,
            request_id: u64,
            entries: &Vec<RoomDirectoryEntryFfi>,
            reached_end: bool,
        );

        /// Fired when a room-directory search or page fetch fails.
        /// `request_id` is the correlation token; `message` is human-readable.
        fn on_room_directory_search_failed(
            self: &EventHandlerBridge,
            request_id: u64,
            message: &str,
        );

        /// Fired when an async pagination request started via
        /// `paginate_back_async` or `paginate_forward_async` completes (or
        /// fails). `request_id` is the correlation token. For backward
        /// pagination `reached_start` indicates no more history; for forward
        /// pagination `reached_end` indicates the live end was reached.
        fn on_paginate_result(
            self: &EventHandlerBridge,
            request_id: u64,
            ok: bool,
            reached_start: bool,
            reached_end: bool,
            message: &str,
        );

        /// Fired when an async `paginate_media_view_back_async` request
        /// completes (or fails). `request_id` is the correlation token.
        /// `media_count` is an authoritative snapshot count of Image/Video
        /// timeline items, queried directly from the SDK's timeline rather
        /// than the C++-side row count (which lags behind the separate,
        /// slower diff-streaming task that delivers rendered rows).
        fn on_media_view_paginate_result(
            self: &EventHandlerBridge,
            request_id: u64,
            ok: bool,
            reached_start: bool,
            media_count: u64,
            message: &str,
        );

        /// Fired when an async `load_room_media_page_async` request completes.
        /// `rows` is a newest-first page of the per-room media index (SQLite,
        /// no network). `reached_db_end` is true when fewer than the requested
        /// limit came back — the caller then falls back to network pagination.
        /// `total` is `COUNT(*)` of indexed image/video for the room.
        fn on_room_media_page(
            self: &EventHandlerBridge,
            request_id: u64,
            rows: &Vec<MediaIndexRowFfi>,
            reached_db_end: bool,
            total: u64,
        );

        /// Throttled progress for an in-flight `start_room_export_async`
        /// (roughly once per window, not per event — a 100k-message room
        /// would otherwise flood the UI thread).
        fn on_room_export_progress(self: &EventHandlerBridge, progress: &RoomExportProgressFfi);

        /// Terminal state for an export started via
        /// `start_room_export_async`. Exactly one fires per `request_id` —
        /// on success, on failure, and on cooperative cancel (`cancelled`).
        /// `reached_start` is true only when the walk genuinely reached the
        /// room's first event. `out_path` is the final written path
        /// (folder or `.zip`) on success, empty otherwise.
        fn on_room_export_complete(
            self: &EventHandlerBridge,
            request_id: u64,
            ok: bool,
            cancelled: bool,
            reached_start: bool,
            out_path: &str,
            events_written: u64,
            bytes_written: u64,
            message: &str,
        );

        /// Fired when an async room action (accept_invite_async,
        /// join_room_async, leave_room_async) completes or fails.
        /// `request_id` is the correlation token. `joined_room_id` carries
        /// the canonical room ID returned by a join (empty on failure or for
        /// non-join actions). `message` is a human-readable error on failure.
        fn on_room_action_complete(
            self: &EventHandlerBridge,
            request_id: u64,
            ok: bool,
            joined_room_id: &str,
            message: &str,
        );

        /// Fired when an async media upload started via send_image_async,
        /// send_file_async, send_audio_async, or send_video_async completes
        /// or fails. `request_id` is the correlation token. `message` is a
        /// human-readable error on failure (empty on success).
        fn on_upload_complete(self: &EventHandlerBridge, request_id: u64, ok: bool, message: &str);

        /// Reports byte progress for a user-initiated message-media upload.
        fn on_upload_progress(
            self: &EventHandlerBridge,
            request_id: u64,
            current_bytes: u64,
            total_bytes: u64,
        );

        /// Fired when an async `set_or_delete_profile_field_async` completes.
        /// `key` is the field key that was written/deleted; `ok` is success;
        /// `message` is a human-readable error on failure (empty on success).
        fn on_profile_field_result(
            self: &EventHandlerBridge,
            request_id: u64,
            key: &str,
            ok: bool,
            message: &str,
        );

        /// Fired when an async `get_extended_profile_async` or
        /// `resolve_user_profile_async` fetch completes. `profile_json` is the
        /// full `UserProfile` serialised as JSON (7 fields + `"exists"`).
        fn on_extended_profile_ready(
            self: &EventHandlerBridge,
            request_id: u64,
            profile_json: &str,
        );

        /// Fired when an async `get_mutual_rooms_async` page completes.
        /// `json` is `{"joined":[room ids],"count":N,"next_batch":"","error":""}`;
        /// a non-empty `error` means the request failed.
        fn on_mutual_rooms_ready(self: &EventHandlerBridge, request_id: u64, json: &str);

        // --- MatrixRTC call event callbacks ---

        /// Fired when a remote participant opens a call slot in a joined room,
        /// or when an m.rtc.notification ring event arrives (MSC4075).
        /// `call_intent` is "audio" | "video" | "" (empty = unknown).
        /// `lifetime_ms` is the remaining ms before the ring expires; 0 when
        /// triggered by a member-state event (no explicit timeout).
        /// `notification_event_id` is the "$..." event id of the ring
        /// notification, or "" when triggered by a member-state event.
        fn on_rtc_invitation(
            self: &EventHandlerBridge,
            room_id: &str,
            slot_id: &str,
            caller_user_id: &str,
            call_intent: &str,
            lifetime_ms: u64,
            notification_event_id: &str,
        );

        /// Fired when a remote participant joins the active call.
        fn on_rtc_participant_joined(
            self: &EventHandlerBridge,
            session_id: u64,
            info: &RtcParticipantInfo,
        );

        /// Fired when a remote participant leaves the active call.
        fn on_rtc_participant_left(
            self: &EventHandlerBridge,
            session_id: u64,
            participant_id: &str,
        );

        /// Fired when a participant's mute state changes within the active call.
        fn on_rtc_participant_updated(
            self: &EventHandlerBridge,
            session_id: u64,
            info: &RtcParticipantInfo,
        );

        /// Fired when the active call session ends for any reason.
        fn on_rtc_session_ended(self: &EventHandlerBridge, session_id: u64, reason: &str);

        /// Fired per decoded RGBA video frame from a remote participant (~30fps).
        /// `rgba` is `width * height * 4` bytes, row-major.
        fn on_rtc_video_frame(
            self: &EventHandlerBridge,
            session_id: u64,
            participant_id: &str,
            width: u32,
            height: u32,
            rgba: &[u8],
        );

        /// Fired per accepted 3D call world pose frame (never coalesced).
        fn on_rtc_world_frame(
            self: &EventHandlerBridge,
            session_id: u64,
            participant_id: &str,
            payload: &[u8],
        );

        /// Fired per decoded RGBA screen share frame from a remote participant (~15fps).
        /// `rgba` is `width * height * 4` bytes, row-major.
        fn on_rtc_screen_frame(
            self: &EventHandlerBridge,
            session_id: u64,
            participant_id: &str,
            width: u32,
            height: u32,
            rgba: &[u8],
        );

        /// Fired per audio frame from a remote participant.
        /// `samples` is S16LE PCM, `sample_rate` Hz, `num_channels` channels.
        fn on_rtc_audio_frame(
            self: &EventHandlerBridge,
            session_id: u64,
            participant_id: &str,
            samples: &[i16],
            sample_rate: u32,
            num_channels: u32,
        );
    }

    // -------------------------------------------------------------------------
    // Rust-owned opaque type exposed to C++
    // -------------------------------------------------------------------------
    extern "Rust" {
        type ClientFfi;

        /// Cancels a sign-in from any thread, without the client lock.
        type LoginAbort;
        fn login_abort_handle(self: &ClientFfi) -> Box<LoginAbort>;
        fn abort(self: &LoginAbort);
        fn reset(self: &LoginAbort);

        /// `filter_override`: a `--log-level`/`--verbose` command-line value
        /// (bare level or full EnvFilter directives); empty when not given.
        /// Takes precedence over RUST_LOG and the persisted `log_level`.
        fn client_create(log_level: &str, filter_override: &str) -> Box<ClientFfi>;

        // ----- Optional local crash handler -----

        fn install_rust_panic_hook(crash_file: &str, enabled: bool);
        fn set_rust_crash_reporting_enabled(enabled: bool);

        // ----- MSC4153 exclude-insecure-devices mode -----

        /// Share room keys only with cross-signed devices and hide messages
        /// from devices that aren't. Process-wide, read when a client is
        /// built: call before `restore_session` / `oauth_begin`.
        fn set_exclude_insecure_devices(enabled: bool);

        /// Refuse a send when a verified member's identity changed or they
        /// have an unsigned device. Process-wide, read when a client is built.
        fn set_block_sends_on_unverified_devices(enabled: bool);

        // ----- Network proxy -----

        /// Process-wide HTTP proxy: mode 0 = system, 1 = none, 2 = manual
        /// (`url` is `http(s)://[user:pass@]host:port`). Returns false and
        /// falls back to system if the mode/URL is invalid. Call at launch
        /// before any client is built.
        fn set_proxy(mode: u8, url: &str) -> bool;
        /// Like `set_proxy` but safe once runtime threads exist: it leaves the
        /// process environment alone, so only clients built afterwards pick
        /// it up.
        fn set_proxy_live(mode: u8, url: &str) -> bool;
        fn validate_proxy_url(url: &str) -> bool;
        fn is_valid_matrix_id(sigil: u8, id: &str) -> bool;

        /// Compare a received file's name, declared mime and leading bytes
        /// (pass up to ~8 KiB) before handing it to an OS viewer.
        fn check_media_file(filename: &str, declared_mime: &str, head: &[u8]) -> MediaTypeCheckFfi;

        /// Filesystem-safe leaf of a sender-supplied name (no directories,
        /// control/bidi chars, Windows-invalid chars or reserved names, at
        /// most 120 bytes); empty when nothing usable remains.
        fn sanitize_filename_or_empty(raw: &str) -> String;

        // ----- 3D world bundles -----

        /// Packs the directory `dir` into a deterministic world bundle zip.
        fn world_bundle_pack(dir: &str) -> WorldBundlePackResult;

        /// Validates `bytes` as a world bundle and extracts it into the new
        /// directory `dest`; nothing is left behind on failure.
        fn world_bundle_extract(bytes: &[u8], dest: &str) -> WorldBundleExtractResult;

        /// Lowercase hex SHA-256 of the bundle bytes.
        fn world_bundle_hash(bytes: &[u8]) -> String;

        /// Parses a `dev.tesseract.world` event's content with its envelope sender.
        fn world_event_parse(content_json: &str, sender: &str) -> RoomWorldFfi;

        // ----- Local waveform generation -----

        /// Decode an Ogg/Opus buffer and compute MSC1767 waveform samples
        /// (0..=1024, up to 200 values). Returns empty on invalid input.
        fn compute_waveform_from_ogg(bytes: &[u8]) -> Vec<u16>;

        /// Open (or create) the waveform SQLite store at `path`. Idempotent —
        /// safe to call multiple times; only the first call takes effect.
        fn init_waveform_store(path: &str);

        /// Look up a cached waveform by MXC URI. Returns empty when not found.
        fn load_voice_waveform(mxc_uri: &str) -> Vec<u16>;

        /// Persist a waveform for `mxc_uri`, evicting oldest entries beyond 2000.
        fn store_voice_waveform(mxc_uri: &str, waveform: &[u16]);

        /// Remove the cached waveform for `mxc_uri` (e.g. after media eviction).
        fn evict_voice_waveform(mxc_uri: &str);
        fn clear_voice_waveforms();
        fn copy_bytes(bytes: &[u8]) -> Vec<u8>;

        // ----- Code-block syntax highlighting -----

        /// Syntax-highlight `code` as language `lang` (a markdown fence token
        /// like "rust" or "py") for the given light/dark mode. Returns colored
        /// runs whose concatenated text equals `code`; an empty vec means the
        /// language was not recognized and the caller should render plain text.
        fn highlight_code(code: &str, lang: &str, dark: bool) -> Vec<HighlightSpan>;

        // ----- Matrix URI / matrix.to link parsing -----

        /// Parse a `https://matrix.to/#/…` URL or a `matrix:` URI (MSC2312)
        /// into a structured result.  Returns `kind == 0` for unrecognised
        /// input.  Both `?via=` and `?action=join` query params are stripped.
        /// Percent-encoded path components are decoded.
        fn parse_matrix_link(uri: &str) -> MatrixLinkResult;

        // ----- Plain-text URL detection -----

        /// Find all http(s) and `matrix:` URIs in `text`.
        /// Returns byte-offset spans sorted by `start`.  Used by the C++
        /// autolinker to build clickable TextSpan lists from plain-text bodies.
        fn find_url_spans(text: &str) -> Vec<UrlSpan>;

        /// Like `find_url_spans`, but excludes spans inside a Markdown code
        /// region (fenced block or inline code span) — a URL shown as code
        /// was not meant as a link to preview. Used by the C++ legacy
        /// URL-preview fallback (`first_url_from_plain`).
        fn find_preview_url_spans(text: &str) -> Vec<UrlSpan>;

        // ----- Maps link detection -----

        /// Classify whether `text` (expected to be the entire trimmed
        /// composed message body) is a Google Maps / OpenStreetMap URL.
        /// Cheap, synchronous, no I/O — safe to call from the UI thread.
        fn classify_maps_link(text: &str) -> MapsLinkResult;

        // ----- Animated WebP decode (macOS canvas) -----

        /// SHA-256 of `bytes` (32 bytes).
        fn sha256(bytes: &[u8]) -> Vec<u8>;

        type WebpAnimDecoder;
        fn webp_is_data(bytes: &[u8]) -> bool;
        /// Never throws; check `valid()`.
        fn webp_anim_decoder_new(bytes: &[u8]) -> Box<WebpAnimDecoder>;
        fn valid(self: &WebpAnimDecoder) -> bool;
        fn canvas_width(self: &WebpAnimDecoder) -> u32;
        fn canvas_height(self: &WebpAnimDecoder) -> u32;
        fn frame_count(self: &WebpAnimDecoder) -> u32;
        fn has_more_frames(self: &WebpAnimDecoder) -> bool;
        fn next_frame(self: &mut WebpAnimDecoder) -> bool;
        /// Premultiplied BGRA; valid until the next `next_frame`/`reset`.
        fn frame_pixels(self: &WebpAnimDecoder) -> &[u8];
        fn frame_timestamp_ms(self: &WebpAnimDecoder) -> i32;
        fn reset(self: &mut WebpAnimDecoder);

        // ----- JPEG XL decode (all canvases) -----

        type JxlDecoder;
        fn jxl_is_data(bytes: &[u8]) -> bool;
        /// True when the image's metadata can be confidently stripped (format
        /// recognised and parsed, or known metadata-free).
        fn image_metadata_strippable(bytes: &[u8], mime_type: &str) -> bool;
        /// Header-only: true when the JXL header declares an animation.
        fn jxl_is_animated(bytes: &[u8]) -> bool;
        /// Never throws; check `valid()`. Output is downscaled to fit max_w x max_h.
        fn jxl_decoder_new(bytes: &[u8], max_w: u32, max_h: u32) -> Box<JxlDecoder>;
        fn valid(self: &JxlDecoder) -> bool;
        fn width(self: &JxlDecoder) -> u32;
        fn height(self: &JxlDecoder) -> u32;
        fn frame_count(self: &JxlDecoder) -> u32;
        fn has_more_frames(self: &JxlDecoder) -> bool;
        fn next_frame(self: &mut JxlDecoder) -> bool;
        /// Straight RGBA8; valid until the next `next_frame`/`reset`.
        fn frame_pixels(self: &JxlDecoder) -> &[u8];
        fn frame_delay_ms(self: &JxlDecoder) -> i32;
        fn reset(self: &mut JxlDecoder);

        // ----- Markdown -----

        /// Convert `text` to Matrix HTML using pulldown-cmark.  Returns an
        /// empty `formatted_body` when no markdown syntax is detected so the
        /// caller can send the plain-text body without a redundant HTML copy.
        fn markdown_to_html(text: &str) -> MarkdownFfiResult;

        /// Inline-only variant: always returns HTML (outer `<p>` stripped).
        /// Even plain text is HTML-escaped, making it safe for use inside
        /// other HTML elements such as `<span data-mx-spoiler>`.
        fn markdown_inline_to_html(text: &str) -> String;

        // ----- Data directory -----

        /// Override the matrix-sdk SQLite store path for this client. Must be
        /// called before `oauth_begin` / `restore_session` so the SDK opens
        /// the store at the correct location. Used by the multi-account host
        /// to scope each account's store under its own directory. Passing an
        /// empty string is a no-op (the client keeps the default path).
        fn set_data_dir(self: &mut ClientFfi, path: &str);

        /// Set the key that encrypts the matrix-sdk SQLite store for a
        /// restored session (looked up by the caller from the platform secret
        /// store). Must be called before `restore_session`. Pass an empty
        /// slice, or simply don't call this, for a session that predates
        /// store encryption — it opens unencrypted, permanently.
        fn set_store_key(self: &mut ClientFfi, key: &[u8]);

        /// Retrieve the store-encryption key — either one set via
        /// `set_store_key`, or one freshly generated by `oauth_begin` /
        /// `login_password` for a brand-new login. Call right after a new
        /// login succeeds and persist the result via the platform secret
        /// store. Returns an empty vector when no key is set.
        fn store_key(self: &ClientFfi) -> Vec<u8>;

        // ----- OAuth -----

        /// Begin the OAuth login (or, when `register_account` is true,
        /// registration via OIDC prompt=create) flow. Returns the auth URL to
        /// open in a browser. A non-empty `user_id_hint` (a full Matrix ID) is sent as
        /// the MSC4198 login hint so the server can prefill the username. With
        /// `external_redirect` the redirect is a private-use-scheme URI whose
        /// callback the app delivers via `oauth_deliver_callback`, instead of a
        /// loopback listener.
        fn oauth_begin(
            self: &mut ClientFfi,
            homeserver: &str,
            register_account: bool,
            user_id_hint: &str,
            external_redirect: bool,
        ) -> OAuthBegin;

        /// Hand the browser's private-use-scheme redirect to an External-mode
        /// flow. Fast; callable while a wait slice is in progress.
        fn oauth_deliver_callback(self: &ClientFfi, url: &str) -> OpResult;

        /// Best-effort: does `homeserver` advertise OIDC registration support
        /// (`prompt_values_supported` contains `create`)? Blocks — worker thread.
        fn homeserver_supports_registration(self: &ClientFfi, homeserver: &str) -> bool;

        /// Best-effort: does `homeserver` advertise OAuth2/OIDC support at all
        /// (authorization-server metadata is fetchable)? Blocks — worker thread.
        fn homeserver_supports_oauth(self: &ClientFfi, homeserver: &str) -> bool;

        /// One slice of the browser-redirect wait (loopback hit or app-delivered callback). Returns `pending`
        /// until the browser answers or the flow fails. The C++ side calls it in
        /// a loop, releasing the shared lock between calls. `&ClientFfi` (not
        /// `&mut`) so `oauth_cancel` can run concurrently — see the comment on
        /// `ClientFfi::oauth_await_slice`.
        fn oauth_await_slice(self: &ClientFfi) -> OAuthWaitStep;
        /// Store the `Client` a successful `oauth_await_slice` produced.
        /// Fast/non-blocking, called right after a slice reports success.
        fn oauth_commit(self: &mut ClientFfi) -> OpResult;
        fn oauth_cancel(self: &ClientFfi);

        // ----- Legacy username/password login (m.login.password) -----

        /// Log in with a Matrix user ID (or localpart) and password, as a
        /// fallback for homeservers without OIDC/MAS. Blocks — worker thread.
        /// Always declared so the cxx bridge is satisfied in both
        /// TESSERACT_ENABLE_LEGACY_LOGIN=ON and =OFF builds; returns a failure
        /// OpResult when the `legacy_login` Cargo feature isn't compiled in.
        fn login_password(
            self: &mut ClientFfi,
            homeserver: &str,
            username: &str,
            password: &str,
        ) -> OpResult;

        /// Begin the legacy SSO login (`m.login.sso`); `idp_id` "" selects the
        /// generic redirect. Returns the URL to open in a browser; wait with
        /// `oauth_await_slice` / `oauth_commit` / `oauth_cancel`. Blocks —
        /// worker thread. Always declared; fails when `legacy_login` is off.
        fn sso_begin(
            self: &mut ClientFfi,
            homeserver: &str,
            idp_id: &str,
            external_redirect: bool,
        ) -> OAuthBegin;

        /// Download an SSO identity-provider icon (`mxc://`). Empty on any
        /// error. Free function (touches no `ClientFfi` state, so the caller
        /// holds no lock); blocks up to ~10 s — worker thread.
        fn fetch_login_icon(homeserver: &str, mxc: &str) -> Vec<u8>;

        // ----- QR grant login (MSC4108) -----

        /// Start a QR grant flow (existing device generates QR for new device to scan).
        /// Blocks until the QR bitmap is ready; returns RGBA pixel data.
        fn qr_grant_start(self: &mut ClientFfi) -> QrGrantBitmap;

        /// One slice of waiting for the bitmap after `qr_grant_start` returned
        /// `pending`.
        fn qr_grant_wait_bitmap(self: &ClientFfi) -> QrGrantBitmap;
        /// One slice (about 50 ms) of waiting for the new device to scan the QR
        /// code. Returns `pending` while the flow still runs, so the caller
        /// releases its FFI lock and asks again. Uses &self, so SH_FFI is held.
        fn qr_grant_wait_scanned(self: &ClientFfi) -> QrWaitStep;
        /// Non-blocking: sends the check code (read from new device) into the running flow.
        /// Uses &self — see qr_grant_wait_scanned.
        fn qr_grant_submit_check_code(self: &ClientFfi, code: u8) -> OpResult;
        /// One slice of waiting for the flow to reach WaitingForAuth. On success
        /// `verification_uri` carries the URI. Uses &self — see qr_grant_wait_scanned.
        fn qr_grant_wait_auth(self: &ClientFfi) -> QrWaitStep;
        /// One slice of waiting for the grant flow to complete (Done or error).
        /// Uses &self — see qr_grant_wait_scanned.
        fn qr_grant_wait_complete(self: &ClientFfi) -> QrWaitStep;
        /// Cancel the grant flow at any phase.
        /// Uses &self so cancellation works even while an await call holds SH_FFI.
        fn qr_grant_cancel(self: &ClientFfi);

        // ----- Session -----

        fn restore_session(self: &mut ClientFfi, session_json: &str) -> OpResult;
        fn export_session(self: &ClientFfi) -> String;

        /// Fetch homeserver spec versions and enabled capabilities.
        /// Returns `ok == false` when not logged in / on error.
        /// Blocks — call from a worker thread only.
        fn get_server_info(self: &ClientFfi) -> ServerInfoFfi;

        // ----- Sync -----

        /// Attach the event-handler bridge without starting the sync loop
        /// itself. Lets the encryption-setup overlay's enable_recovery/
        /// recover progress callbacks (routed through the same handler)
        /// work while a fresh login's real sync is deliberately withheld —
        /// see ShellBase::finalize_login_blocking_'s gating and
        /// start_sync's own handler wiring, which this mirrors. start_sync
        /// re-attaches the same way (harmlessly) when it later actually
        /// spawns the sync tasks.
        fn attach_event_handler(self: &mut ClientFfi, handler: UniquePtr<EventHandlerBridge>);
        fn start_sync(self: &mut ClientFfi, handler: UniquePtr<EventHandlerBridge>);
        /// While a fresh login's full sync is withheld behind the encryption
        /// dialog: run an encryption-only sliding sync (key upload, to-device
        /// verification traffic, secret sharing — no room lists). Needs
        /// `attach_event_handler` first; `start_sync` hands over from it.
        fn start_encryption_sync(self: &mut ClientFfi);
        /// Signals shutdown (session flush + stop channel) without the
        /// exclusive lock `stop_sync` needs, so it can run immediately even
        /// while a concurrent `&self` call (send_message, subscribe_room,
        /// ...) is mid-flight. `stop_sync` calls this too, so callers that
        /// only ever call `stop_sync` are unaffected; callers that want
        /// shutdown to preempt an in-flight blocking send should call this
        /// first.
        fn request_stop(self: &ClientFfi);
        fn stop_sync(self: &mut ClientFfi);
        fn clear_caches(self: &mut ClientFfi) -> OpResult;
        /// Tear the client down in place, keeping every on-disk store, so the
        /// next `restore_session` rebuilds it with the current build-time flags.
        fn reload_client(self: &mut ClientFfi) -> OpResult;

        // ----- Media backoff persistence -----

        /// Load all rows from the `media_backoff` table in `app_cache.db`.
        /// Returns an empty vec when the DB is not yet open or on any error.
        fn load_media_backoff(self: &ClientFfi) -> Vec<MediaBackoffEntry>;
        fn activity_snapshot(self: &ClientFfi) -> Vec<ActivityEntry>;

        /// Upsert a backoff entry for `url` (on fetch failure). No-op when the
        /// DB is not yet open.
        fn note_media_backoff_failed(
            self: &ClientFfi,
            url: &str,
            attempts: u32,
            deadline_secs: i64,
        );

        /// Delete the backoff entry for `url` (on fetch success). No-op when
        /// the DB is not yet open or the entry does not exist.
        fn note_media_backoff_ok(self: &ClientFfi, url: &str);

        /// Delete all rows from `media_backoff` (on cache wipe / logout).
        fn clear_media_backoff_db(self: &ClientFfi);

        /// Load all rows from the `room_summary_backoff` table in `app_cache.db`.
        /// Returns an empty vec when the DB is not yet open or on any error.
        fn load_room_summary_backoff(self: &ClientFfi) -> Vec<RoomSummaryBackoffEntry>;

        /// Upsert a backoff entry for `room_id` (on fetch failure). No-op when
        /// the DB is not yet open.
        fn note_room_summary_backoff_failed(
            self: &ClientFfi,
            room_id: &str,
            attempts: u32,
            deadline_secs: i64,
        );

        /// Delete the backoff entry for `room_id` (on fetch success). No-op when
        /// the DB is not yet open or the entry does not exist.
        fn note_room_summary_backoff_ok(self: &ClientFfi, room_id: &str);

        /// Live count of extra in-flight HTTP operations (excludes the sync
        /// long-poll). Cheap atomic read; safe to call from any thread.
        fn in_flight_count(self: &ClientFfi) -> u32;

        // ----- Room list -----

        /// `RoomInfo` for one joined room, bypassing the room-list filter that
        /// hides a tombstoned room once its successor is joined. Returns an
        /// empty vec when the room is unknown or not joined, otherwise exactly
        /// one element. Reads the local SDK cache; blocks — worker thread only.
        fn room_info_by_id(self: &ClientFfi, room_id: &str) -> Vec<RoomInfo>;

        // ----- Invitations -----

        /// Snapshot of all pending room invitations. Reads the local SDK
        /// cache — no network roundtrip. The list updates when
        /// `on_invites_updated` fires.
        fn list_invites(self: &ClientFfi) -> Vec<InviteInfo>;

        /// Non-blocking accept. Spawns the join as a tokio task and delivers
        /// the result via `on_room_action_complete(request_id, ok, room_id, message)`.
        fn accept_invite_async(self: &ClientFfi, request_id: u64, room_id: &str);

        /// Non-blocking decline. Spawns `room.leave()` as a tokio task; the
        /// outcome arrives as `on_room_action_complete`.
        fn decline_invite_async(self: &ClientFfi, request_id: u64, room_id: &str);

        /// Non-blocking block-invite. Spawns leave + ignore_user as a tokio
        /// task; the outcome arrives as `on_room_action_complete`.
        fn block_invite_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            inviter_user_id: &str,
        );

        // ----- Room knocking (MSC2403) -----

        /// Non-blocking knock. Spawns `Client::knock()` as a tokio task and
        /// delivers the result via
        /// `on_room_action_complete(request_id, ok, room_id, message)`,
        /// mirroring `join_room_async`. `reason` is sent as the knock
        /// membership event's reason; pass an empty string for none.
        fn knock_room_async(
            self: &ClientFfi,
            request_id: u64,
            room_id_or_alias: &str,
            reason: &str,
            via: &Vec<String>,
        );

        /// Snapshot of every room the current user has knocked on and is
        /// still awaiting a decision for. Reads the local SDK cache — no
        /// network roundtrip. Updates when `on_my_knocks_updated` fires.
        fn list_my_knocks(self: &ClientFfi) -> Vec<KnockedRoomInfo>;

        /// Subscribe to the live list of pending knock requests for
        /// `room_id` (rooms the current user moderates). Spawns a watcher
        /// task; fires an immediate `on_knock_requests_updated(room_id)`
        /// poke, then one on every subsequent change. Mirrors
        /// `subscribe_room_threads`. Re-subscribing the same room aborts the
        /// previous watcher.
        fn subscribe_room_knock_requests(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Unsubscribe from `room_id`'s knock-request watcher and cancel its
        /// background task. No-op if not subscribed.
        fn unsubscribe_room_knock_requests(self: &ClientFfi, room_id: &str);

        /// Snapshot of the pending knock requests for `room_id` from the
        /// cache populated by `subscribe_room_knock_requests`. Empty if not
        /// subscribed.
        fn list_knock_requests(self: &ClientFfi, room_id: &str) -> Vec<KnockRequestInfo>;

        /// Non-blocking accept: invites `user_id` into `room_id` (the same
        /// effect as `KnockRequest::accept()`). Delivers the result via
        /// `on_room_action_complete(request_id, ok, room_id, message)`.
        fn accept_knock_request_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
        );

        /// Non-blocking decline: kicks `user_id` from `room_id` with an
        /// optional reason (the same effect as `KnockRequest::decline()`).
        /// The outcome arrives as `on_room_action_complete`.
        fn decline_knock_request_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            reason: &str,
        );

        /// Non-blocking decline-and-ban: bans `user_id` from `room_id` with
        /// an optional reason (the same effect as
        /// `KnockRequest::decline_and_ban()`). The outcome arrives as
        /// `on_room_action_complete`.
        fn decline_and_ban_knock_request_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            reason: &str,
        );

        // ----- Timeline subscription (Step 2) -----

        /// Subscribe to a room's timeline. Fires an immediate empty
        /// `on_timeline_reset` so the UI clears prior content, then a
        /// follow-up `on_timeline_reset` carrying the initial cached
        /// snapshot once it has been converted. Subsequent live changes
        /// arrive as positional `on_message_inserted` /
        /// `on_message_updated` / `on_message_removed` callbacks. Call
        /// `paginate_back_with_status` to load older history.
        fn subscribe_room(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Unsubscribe from a room's timeline and cancel its background task.
        fn unsubscribe_room(self: &ClientFfi, room_id: &str);

        /// Paginate backwards in a subscribed room's timeline, reporting
        /// whether the timeline has reached its first event (no further
        /// pagination possible). Older items arrive as `on_message_inserted`
        /// callbacks at the front of the timeline (index 0, or wherever the
        /// cache grafts them in). UIs use `reached_start` to latch their
        /// scroll-up trigger off.
        fn paginate_back_with_status(self: &ClientFfi, room_id: &str, count: u16)
            -> PaginateResult;

        /// Non-blocking counterpart of `paginate_back_with_status`. Spawns the
        /// HTTP paginate as a tokio task and fires
        /// `on_paginate_result(request_id, ok, reached_start, false, message)`
        /// on completion. Does not pin a C++ worker thread.
        fn paginate_back_async(self: &ClientFfi, request_id: u64, room_id: &str, count: u16);

        /// Backward pagination dedicated to the room-media gallery. Same
        /// network/local-store call as `paginate_back_async`, but fires
        /// `on_media_view_paginate_result(request_id, ok, reached_start,
        /// media_count, message)` — carrying an authoritative Image/Video
        /// count that doesn't depend on the separate diff-streaming task
        /// having caught up. Shares the same cancellation registry as
        /// `paginate_back_async`, so `cancel_paginate_back` cancels either.
        fn paginate_media_view_back_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            count: u16,
        );

        /// Abort an in-flight `paginate_back_async` task if one is still
        /// running under `request_id`. No-op if it already completed or was
        /// never registered. No `on_paginate_result` fires for a cancelled
        /// request — callers should tear down their own bookkeeping for
        /// `request_id` immediately rather than waiting on the callback.
        fn cancel_paginate_back(self: &ClientFfi, request_id: u64);

        /// Starts (or restarts) a public-room-directory search. `filter` is
        /// a server-side search term over room name/topic/alias (empty =
        /// list everything); `server` optionally names another homeserver
        /// to browse via federation (empty = the logged-in account's own
        /// homeserver). Delivers the first page via
        /// `on_room_directory_search_results`, or `on_room_directory_search_failed`
        /// on error. Non-blocking; a fresh `request_id` should be used per
        /// search so stale in-flight results can be told apart.
        fn room_directory_search_start_async(
            self: &ClientFfi,
            request_id: u64,
            filter: &str,
            server: &str,
        );

        /// Fetches the next page of a search started by
        /// `room_directory_search_start_async`. Delivers only the newly
        /// appended rows via `on_room_directory_search_results`.
        /// Non-blocking.
        fn room_directory_next_page_async(self: &ClientFfi, request_id: u64);

        /// Drops the search stored under `request_id` (Browse tab closed, or
        /// about to start a fresh search under a new id). No callback fires.
        fn cancel_room_directory_search(self: &ClientFfi, request_id: u64);

        /// Starts a full-history export of `room_id` on an isolated,
        /// detached focused timeline — never the live view's shared
        /// `Timeline` — so this can safely run while the room is open in
        /// another window. Non-blocking: reports via
        /// `on_room_export_progress` (throttled to roughly once per
        /// window) and exactly one `on_room_export_complete`. Only one
        /// export runs app-wide at a time; a second call while one is in
        /// flight completes immediately with `ok=false`.
        fn start_room_export_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            options: RoomExportOptionsFfi,
        );

        /// Cooperatively cancels an in-flight export. Unlike
        /// `cancel_paginate_back`, a completion callback DOES fire
        /// (`cancelled=true`) once the partial output is flushed and a
        /// resumable checkpoint persisted. No-op if `request_id` isn't a
        /// currently-running export.
        fn cancel_room_export(self: &ClientFfi, request_id: u64);
        fn stop_room_export(self: &ClientFfi, request_id: u64);

        /// Last persisted export checkpoint for `room_id` (for offering a
        /// "resume" option), or `exists: false` when none. A local SQLite
        /// read — call off the UI thread.
        fn room_export_checkpoint(self: &ClientFfi, room_id: &str) -> RoomExportCheckpointFfi;

        /// Forgets a room's export checkpoint (user declined resume, or
        /// started a fresh export over an old one).
        fn clear_room_export_checkpoint(self: &ClientFfi, room_id: &str);

        /// Non-blocking counterpart of `paginate_forward`. Spawns the HTTP
        /// paginate as a tokio task and fires
        /// `on_paginate_result(request_id, ok, false, reached_end, message)`
        /// on completion. Does not pin a C++ worker thread.
        fn paginate_forward_async(self: &ClientFfi, request_id: u64, room_id: &str, count: u16);

        /// MSC3030 Jump to Date: resolve a Unix millisecond timestamp to the
        /// nearest event ID in `room_id`. `dir` is `"f"` (forward — first
        /// event ≥ ts) or `"b"` (backward — last event ≤ ts). On success
        /// `OpResult.message` holds the event ID string; on failure it holds
        /// the error description.
        fn timestamp_to_event(self: &ClientFfi, room_id: &str, ts_ms: u64, dir: &str) -> OpResult;

        /// MSC3030 Jump to Date: subscribe to a room's timeline focused on a
        /// specific event. Behaves like `subscribe_room` but builds a
        /// `TimelineFocus::Event` timeline centered on `focus_event_id`.
        /// Fires `on_timeline_reset` + individual event callbacks identically
        /// to `subscribe_room`.
        fn subscribe_room_at(self: &ClientFfi, room_id: &str, focus_event_id: &str) -> OpResult;

        // ----- Thread timeline subscription -----

        /// Subscribe to the thread rooted at `root_event_id` in `room_id`.
        /// Fires `on_thread_reset` (empty) immediately, then live
        /// `on_thread_inserted` / `on_thread_updated` / `on_thread_removed`
        /// callbacks as replies arrive. Call `paginate_thread_back` for older
        /// replies.
        fn subscribe_thread(self: &ClientFfi, room_id: &str, root_event_id: &str) -> OpResult;

        /// Unsubscribe from a thread timeline and cancel its background tasks.
        fn unsubscribe_thread(self: &ClientFfi, room_id: &str, root_event_id: &str);

        /// Paginate backwards in a subscribed thread timeline. Older replies
        /// arrive as `on_thread_inserted` callbacks at the front of the thread.
        /// `reached_start` is `true` when there are no more replies to fetch.
        fn paginate_thread_back(
            self: &ClientFfi,
            room_id: &str,
            root_event_id: &str,
            count: u16,
        ) -> PaginateResult;

        // ----- Thread list subscription -----

        /// Start watching the thread list for `room_id`: builds a
        /// ThreadListService, kicks an initial pagination, and fires
        /// on_threads_updated when the list changes.
        fn subscribe_room_threads(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Stop watching the thread list for `room_id`.
        fn unsubscribe_room_threads(self: &ClientFfi, room_id: &str);

        /// Snapshot of the current thread list for `room_id` (most-recent
        /// first). Empty when not subscribed or none known yet.
        fn list_room_threads(self: &ClientFfi, room_id: &str) -> Vec<ThreadInfo>;

        /// Thread root of `event_id` when it is an in-thread reply; empty
        /// otherwise. Checks the event cache, then fetches the event from the
        /// homeserver. Blocks on the runtime (and possibly the network), so
        /// call it off the UI thread.
        fn thread_root_for_event(self: &ClientFfi, room_id: &str, event_id: &str) -> String;

        /// Whether MSC4306 thread subscriptions are active: the homeserver
        /// advertises `org.matrix.msc4306` and the client opted in.
        fn thread_subscriptions_enabled(self: &ClientFfi) -> bool;

        /// Whether the user follows the thread rooted at `thread_root_id`.
        /// `false` when subscriptions aren't enabled or the lookup fails.
        fn is_thread_followed(self: &ClientFfi, room_id: &str, thread_root_id: &str) -> bool;

        /// Follow (`follow == true`, a manual subscription) or unfollow a
        /// thread. Fires `on_threads_updated` on success.
        fn set_thread_followed(
            self: &ClientFfi,
            room_id: &str,
            thread_root_id: &str,
            follow: bool,
        ) -> OpResult;

        /// Paginate older threads. reached_start == true means list exhausted.
        fn paginate_room_threads(self: &ClientFfi, room_id: &str) -> PaginateResult;

        /// Kick off a background pass that paginates every joined room not
        /// currently subscribed, up to ~50 events each, with bounded
        /// concurrency. Idempotent — safe to call from every room-open
        /// path. Silent: emits no `on_message_event` / `on_timeline_reset`
        /// callbacks for the rooms it visits. The persistent SDK event
        /// cache is what gets warmed.
        fn start_background_backfill(self: &ClientFfi, room_ids: &Vec<String>) -> OpResult;

        /// Cancel an in-progress background backfill. No-op if none is
        /// running. Also called automatically from `stop_sync` and `Drop`.
        fn stop_background_backfill(self: &ClientFfi);

        /// Cancel only the visible-rooms backfill (`start_background_backfill`),
        /// leaving the all-rooms pass (`start_background_backfill_all_uncached`)
        /// running. Used when the visible set changes.
        fn stop_visible_backfill(self: &ClientFfi);

        /// Like `start_background_backfill` but auto-selects every joined
        /// room whose timestamp is absent from the in-memory backfill cache
        /// and whose SDK event cache has no `latest_event_timestamp`. Called
        /// when the "group inactive rooms" feature is active to ensure all
        /// rooms get a classification timestamp, not just those visible in
        /// the list.
        fn start_background_backfill_all_uncached(self: &ClientFfi) -> OpResult;

        /// For each room_id with no cached bridge-status entry (bridge_status
        /// SQLite table), fetch GET /rooms/{id}/state, filter for
        /// uk.half-shot.bridge, and persist. Fires on_rooms_updated if any
        /// newly discovered bridged room changes what the UI shows. Idempotent
        /// while a check is already in flight. Called by the shell when the
        /// visible room set changes (same pattern as start_background_backfill).
        fn start_bridge_status_check(self: &ClientFfi, room_ids: &Vec<String>) -> OpResult;

        /// One-shot prefetch of recent messages for the given unread rooms into
        /// the SDK event cache, so opening them is instant. The caller passes
        /// the already capped + LRU-ordered (most-recently-active first) set of
        /// unread, non-muted rooms. Unlike `start_background_backfill` this does
        /// NOT skip rooms that already have a timestamp / are cached — unread
        /// rooms always have a timestamp yet still need their *newest* messages.
        /// Skips rooms with a live timeline (open room + pop-outs). Bounded
        /// concurrency on a task independent of the inactive-grouping backfill,
        /// so the two never abort each other. Silent (no callbacks). Idempotent
        /// while a prefetch is in flight.
        fn start_unread_prefetch(self: &ClientFfi, room_ids: &Vec<String>) -> OpResult;

        /// Cancel an in-progress unread prefetch. No-op if none is running.
        /// Also called automatically from `stop_sync` and `Drop`.
        fn stop_unread_prefetch(self: &ClientFfi);

        // ----- Messaging -----

        /// `url_previews_json` is the MSC4095 bundled-preview array returned
        /// by `generate_url_previews` (empty string for none); the same
        /// trailing argument on `send_reply` / `send_thread_message` /
        /// `send_thread_reply` / `send_edit` means the same thing.
        fn send_message(
            self: &ClientFfi,
            room_id: &str,
            body: &str,
            formatted_body: &str,
            url_previews_json: &str,
        ) -> OpResult;

        /// Send an `m.emote` message (the `/me` slash command). Same arguments
        /// and semantics as `send_message` but the event carries an `m.emote`
        /// msgtype. Callers are expected to have already stripped the `/me `
        /// prefix from `body` / `formatted_body`.
        fn send_emote(
            self: &ClientFfi,
            room_id: &str,
            body: &str,
            formatted_body: &str,
        ) -> OpResult;

        /// Re-enable the send queue for `room_id` after a recoverable failure.
        /// The SDK automatically retries all pending sends. When `txn_id` is
        /// non-empty that local echo is also unwedged first, which is what a
        /// send blocked by an encryption check (see `pending_error`) needs
        /// once the user has resolved it.
        fn retry_send(self: &ClientFfi, room_id: &str, txn_id: &str) -> OpResult;

        /// Abort a pending local echo identified by `txn_id` in `room_id`.
        fn abort_send(self: &ClientFfi, room_id: &str, txn_id: &str) -> OpResult;

        /// Send a typing notice to `room_id`. Fire-and-forget — errors are
        /// silently swallowed. Does not require `subscribe_room`.
        fn send_typing_notice(self: &ClientFfi, room_id: &str, typing: bool);

        /// Send `body` as an `m.text` reply to `event_id` in `room_id`. Builds the
        /// `m.in_reply_to` relation and sends via `room.send()`. Does not require
        /// `subscribe_room`. Does not add the plain-text fallback body (Tesseract
        /// renders its own quote block for the reply indicator).
        fn send_reply(
            self: &ClientFfi,
            room_id: &str,
            event_id: &str,
            body: &str,
            formatted_body: &str,
            url_previews_json: &str,
        ) -> OpResult;

        /// Send `body` as a message into the thread rooted at `thread_root`
        /// (MSC3440 `m.thread` relation). Does not require `subscribe_room`.
        fn send_thread_message(
            self: &ClientFfi,
            room_id: &str,
            thread_root: &str,
            body: &str,
            formatted_body: &str,
            url_previews_json: &str,
        ) -> OpResult;

        /// Send `body` as a reply to `in_reply_to_event_id` *within* the thread
        /// rooted at `thread_root`. Does not require `subscribe_room`.
        fn send_thread_reply(
            self: &ClientFfi,
            room_id: &str,
            thread_root: &str,
            in_reply_to_event_id: &str,
            body: &str,
            formatted_body: &str,
            url_previews_json: &str,
        ) -> OpResult;

        /// Trigger an async fetch of the details of the event referenced by
        /// `m.in_reply_to`. `thread_root` empty resolves against `room_id`'s
        /// main timeline (requires `subscribe_room`); non-empty resolves
        /// against that thread's own timeline instead (requires
        /// `subscribe_thread`). Returns immediately; the result arrives via
        /// `on_message_updated`/`on_thread_updated` for every message in the
        /// subscribed timeline that references `event_id`.
        fn fetch_reply_details(
            self: &ClientFfi,
            room_id: &str,
            thread_root: &str,
            event_id: &str,
        ) -> OpResult;

        /// Follow `url`'s HTTP redirects (best-effort, `timeout_ms` budget)
        /// and classify the resolved target. Blocking — call only from a
        /// background thread, never the UI thread. Returns `matched: false`
        /// on any failure, non-coordinate target, or timeout.
        fn resolve_maps_shortlink(self: &ClientFfi, url: &str, timeout_ms: u64) -> MapsLinkResult;

        /// Send `body` as an `m.location` event (MSC3488) at the given
        /// coordinates. `body` is the plain-text fallback shown by clients
        /// that don't render locations.
        fn send_location(
            self: &ClientFfi,
            room_id: &str,
            lat: f64,
            lon: f64,
            body: &str,
        ) -> OpResult;

        /// Start an MSC3381 poll (unstable event type) in `room_id`. `answers`
        /// must hold 2-20 non-empty strings; `max_selections` is clamped to
        /// 1..=answers.len(). `disclosed == false` hides results until the
        /// poll ends (enforced by clients).
        fn send_poll(
            self: &ClientFfi,
            room_id: &str,
            question: &str,
            answers: &Vec<String>,
            max_selections: u32,
            disclosed: bool,
        ) -> OpResult;

        /// Cast or replace the current user's vote. `answer_ids` is the full
        /// selection (empty clears the vote). Routed to whichever subscribed
        /// timeline (room or thread) holds the poll.
        fn send_poll_response(
            self: &ClientFfi,
            room_id: &str,
            poll_event_id: &str,
            answer_ids: &Vec<String>,
        ) -> OpResult;

        /// Close a poll. The caller is responsible for checking the user is
        /// the creator or has redaction power.
        fn end_poll(self: &ClientFfi, room_id: &str, poll_event_id: &str) -> OpResult;

        /// Send an image to `room_id`. `bytes` are the already-encoded image
        /// payload (PNG/JPEG/etc. as identified by `mime_type`); the SDK
        /// uploads them via the homeserver's media repository and posts an
        /// `m.image` event. `filename` is the user-visible file name (e.g.
        /// `clipboard-20260512-141503.png`). When `caption` is non-empty the
        /// event follows MSC2530 framing: `body` is set to the caption and
        /// the dedicated `filename` field carries the file name. When
        /// `caption` is empty, `body` is set to the filename and the
        /// MSC2530 `filename` field is omitted (legacy fallback). `width`
        /// and `height` populate `info.{w,h}`; pass 0 when unknown. When
        /// `is_animated` is true the image is sent as a raw `m.image` event
        /// carrying the MSC4230 `org.matrix.msc4230.is_animated` flag and the
        /// `fi.mau.gif` vendor hint so animated GIFs/WebPs autoplay and
        /// loop on capable clients (the standard `send_attachment` path
        /// strips these fields).
        fn send_image(
            self: &ClientFfi,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            width: u32,
            height: u32,
            is_animated: bool,
            /// When non-empty, adds an `m.in_reply_to` relation.
            reply_event_id: &str,
            /// When non-empty, sends the media into this thread root (MSC3440).
            thread_root: &str,
        ) -> OpResult;

        /// Send an arbitrary file to `room_id` as an `m.file` event. `bytes`
        /// are the raw file payload (no client-side re-encoding); `mime_type`
        /// is best-effort guessed by the caller from extension / OS metadata
        /// (`application/octet-stream` is acceptable when unknown).
        /// `filename` is the user-visible file name. When `caption` is
        /// non-empty the event follows MSC2530 framing: `body` carries the
        /// caption and the dedicated `filename` field carries the file name.
        /// matrix-sdk handles plain and E2EE rooms transparently.
        fn send_file(
            self: &ClientFfi,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            /// When non-empty, adds an `m.in_reply_to` relation.
            reply_event_id: &str,
            /// When non-empty, sends the media into this thread root (MSC3440).
            thread_root: &str,
        ) -> OpResult;

        /// Send an audio file to `room_id` as a plain `m.audio` event (not
        /// MSC3245 voice). `duration_ms` populates `info.duration`; pass 0
        /// when unknown. `caption`/`reply_event_id` follow MSC2530/m.in_reply_to
        /// framing identical to `send_file`.
        fn send_audio(
            self: &ClientFfi,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            duration_ms: u64,
            /// When non-empty, adds an `m.in_reply_to` relation.
            reply_event_id: &str,
            /// When non-empty, sends the media into this thread root (MSC3440).
            thread_root: &str,
        ) -> OpResult;

        /// Send a video file to `room_id` as an `m.video` event. `width`/`height`
        /// are the video source dimensions; `thumb_bytes` is a JPEG first-frame
        /// thumbnail (empty slice if unavailable); `thumb_width`/`thumb_height`
        /// are its dimensions; `duration_ms` populates `info.duration`. The SDK
        /// uploads the thumbnail as a separate media item and sets
        /// `info.thumbnail_url`. E2EE rooms are handled transparently.
        fn send_video(
            self: &ClientFfi,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            width: u32,
            height: u32,
            thumb_bytes: &[u8],
            thumb_width: u32,
            thumb_height: u32,
            duration_ms: u64,
            reply_event_id: &str,
            /// When non-empty, sends the media into this thread root (MSC3440).
            thread_root: &str,
        ) -> OpResult;

        /// Non-blocking image send. Spawns the upload as a tokio task and
        /// delivers the result via `on_upload_complete`. `bytes` are cloned
        /// before returning; the caller need not keep them alive.
        /// `formatted_caption` is the caption's HTML (empty for a plain
        /// caption); user mentions in it become `m.mentions`.
        fn send_image_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            formatted_caption: &str,
            width: u32,
            height: u32,
            is_animated: bool,
            reply_event_id: &str,
            thread_root: &str,
        );

        /// Non-blocking file send. Spawns the upload as a tokio task and
        /// delivers the result via `on_upload_complete`. `formatted_caption`
        /// is the caption's HTML, as for `send_image_async`.
        fn send_file_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            formatted_caption: &str,
            reply_event_id: &str,
            thread_root: &str,
        );

        /// Non-blocking audio send. Spawns the upload as a tokio task and
        /// delivers the result via `on_upload_complete`. `formatted_caption`
        /// is the caption's HTML, as for `send_image_async`.
        fn send_audio_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            formatted_caption: &str,
            duration_ms: u64,
            reply_event_id: &str,
            thread_root: &str,
        );

        /// Non-blocking video send. Spawns the upload as a tokio task and
        /// delivers the result via `on_upload_complete`. `formatted_caption`
        /// is the caption's HTML, as for `send_image_async`.
        fn send_video_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            bytes: &[u8],
            mime_type: &str,
            filename: &str,
            caption: &str,
            formatted_caption: &str,
            width: u32,
            height: u32,
            thumb_bytes: &[u8],
            thumb_width: u32,
            thumb_height: u32,
            duration_ms: u64,
            reply_event_id: &str,
            thread_root: &str,
        );

        /// Non-blocking gallery send (MSC4274 `m.gallery`). Uploads every
        /// item in `items` and posts a single event carrying all of them,
        /// with one shared `caption`. Delivers the result via
        /// `on_upload_complete` once the whole gallery has been enqueued —
        /// mirrors the enqueue-is-done semantics `send_edit` already uses,
        /// not per-item upload progress. Requires 2+ items; the composer
        /// sends a lone attachment via the scalar `send_*_async` calls
        /// instead. `formatted_caption` is the caption's HTML, as for
        /// `send_image_async`; ignored when `caption` is empty.
        fn send_gallery_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            items: Vec<GalleryItemOutFfi>,
            caption: &str,
            formatted_caption: &str,
            reply_event_id: &str,
            thread_root: &str,
        );

        /// Encode raw signed 16-bit mono 48 kHz PCM (`pcm` byte slice,
        /// little-endian) into an Ogg/Opus stream and send it as an MSC3245
        /// `m.voice` event in `room_id`. `waveform` carries up to 256 MSC1767
        /// amplitude samples (0–1024); `duration_ms` populates
        /// `info.duration`. `caption` / `reply_event_id` follow the same
        /// MSC2530 / m.in_reply_to framing as `send_image` and `send_file`.
        fn send_voice(
            self: &ClientFfi,
            room_id: &str,
            pcm: &[u8],
            duration_ms: u64,
            waveform: &[u16],
            caption: &str,
            /// When non-empty, adds an `m.in_reply_to` relation.
            reply_event_id: &str,
            /// When non-empty, sends the media into this thread root (MSC3440).
            thread_root: &str,
        ) -> OpResult;

        /// Non-blocking voice-message encode/upload/send. Progress and final
        /// outcome use the same callbacks as other attachment sends.
        fn send_voice_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            pcm: &[u8],
            duration_ms: u64,
            waveform: &[u16],
            caption: &str,
            reply_event_id: &str,
            thread_root: &str,
        );

        /// Edit `event_id` in `room_id` replacing its body with `new_body`.
        /// Uses `Room::make_edit_event` + `RoomSendQueue::send` so the edit
        /// is correctly formatted (Replacement relation + fallback body). Only
        /// works on own `m.text` events; returns `ok=false` for non-own or
        /// non-text events.
        fn send_edit(
            self: &ClientFfi,
            room_id: &str,
            event_id: &str,
            new_body: &str,
            formatted_body: &str,
            url_previews_json: &str,
        ) -> OpResult;

        /// Edit the caption of an image/file/video/audio/voice `event_id` in
        /// `room_id`. Uses `Room::make_edit_event` with
        /// `EditedContent::MediaCaption`, which preserves the original media
        /// content (url/info/msgtype) and only patches the caption. Only
        /// works on own media events. An empty `new_caption` removes the
        /// caption entirely. `formatted_caption` is the new caption's HTML
        /// (empty for a plain caption); user mentions in it become
        /// `m.mentions`. Does not require `subscribe_room`.
        fn send_caption_edit(
            self: &ClientFfi,
            room_id: &str,
            event_id: &str,
            new_caption: &str,
            formatted_caption: &str,
        ) -> OpResult;

        /// Forward `event_id` from `source_room_id` to `target_room_id`.
        /// Fetches the event (decrypting it when the source room is E2EE),
        /// strips `m.relates_to` so the copy is free-standing in the target
        /// room, then sends it as a new event. All message-like event types
        /// (m.room.message, m.sticker, …) are supported.
        /// Non-blocking: result delivered via on_forward_done / on_forward_failed.
        fn forward_event(
            self: &ClientFfi,
            request_id: u64,
            source_room_id: &str,
            event_id: &str,
            target_room_id: &str,
        );

        /// Read the raw, pretty-printed JSON of `event_id`'s *original*
        /// event (not a later edit), from the room's already-loaded
        /// timeline state. No network roundtrip — only works for an event
        /// currently held in the room's subscribed timeline's item list.
        /// Returns an empty string if the room isn't subscribed or the
        /// event isn't currently in its item list.
        fn get_event_source(self: &ClientFfi, room_id: &str, event_id: &str) -> String;

        /// Homeserver-reported maximum upload size in bytes
        /// (`/_matrix/media/v3/config`). Cached after the first successful
        /// query; returns `0` when the server does not advertise a limit, the
        /// query has not yet completed, or the client is not logged in.
        fn media_upload_limit(self: &ClientFfi) -> u64;

        /// Toggle the current user's `key` reaction on `event_id` in
        /// `room_id`. Adds the reaction when the user has not yet reacted
        /// with this key; redacts it when they have. Wraps matrix-sdk-ui's
        /// `Timeline::toggle_reaction`. Requires that `room_id` is
        /// currently subscribed via `subscribe_room`.
        fn send_reaction(self: &ClientFfi, room_id: &str, event_id: &str, key: &str) -> OpResult;

        /// Send an MSC4027 custom-image reaction. `key` is the mxc:// URI of
        /// the image; `shortcode` is the optional human-readable fallback
        /// (e.g. `:partyparrot:`) stored as `com.beeper.reaction.shortcode`.
        /// Omit shortcode (pass "") to skip the field. Unlike `send_reaction`
        /// this always sends (not toggles); redaction uses `send_reaction`.
        fn send_reaction_custom(
            self: &ClientFfi,
            room_id: &str,
            event_id: &str,
            key: &str,
            shortcode: &str,
        ) -> OpResult;

        /// Send public `m.read` and private `m.read.private` receipts for
        /// `event_id` in `room_id`. Does not require the room to be subscribed.
        fn send_read_receipt(self: &ClientFfi, room_id: &str, event_id: &str) -> OpResult;

        /// Send public `m.read` and private `m.read.private` receipts for the
        /// latest cached event in `room_id`, plus `m.fully_read` when
        /// `include_fully_read` is set. Used to clear the unread badge.
        /// Does not require a subscription.
        fn mark_room_as_read(self: &ClientFfi, room_id: &str, include_fully_read: bool)
            -> OpResult;

        /// Move the `m.fully_read` marker ("New messages" divider) to
        /// `event_id` in `room_id`. Does not require a subscription.
        fn set_fully_read_marker(self: &ClientFfi, room_id: &str, event_id: &str) -> OpResult;

        /// The room's `m.fully_read` marker: its event id (empty when none)
        /// and, when the event cache holds that event, its timestamp.
        fn fully_read_marker(self: &ClientFfi, room_id: &str) -> FullyReadMarkerFfi;

        /// Timestamp (ms) of the newest content event (message, sticker,
        /// undecryptable) in the room's in-memory event cache; 0 when none.
        fn last_content_event_ts(self: &ClientFfi, room_id: &str) -> u64;

        /// Send public + private MSC3771 **threaded** read receipts for the
        /// thread rooted at `thread_root_id`. This is the only call that
        /// clears a thread's `ThreadInfo::unread` flag; the unthreaded receipt
        /// calls above do not move a thread's read position. Fires
        /// `on_threads_updated` on success.
        ///
        /// `event_id` is the reply the user has actually read up to (the
        /// newest reply visible in the thread view). When non-empty it is
        /// used verbatim as the receipt target — pass it whenever the caller
        /// knows it, so the receipt lands on a real in-thread reply rather
        /// than on a guessed target. When empty, the target falls back to the
        /// subscribed thread list's latest known reply, or the thread root.
        fn send_thread_read_receipt(
            self: &ClientFfi,
            room_id: &str,
            thread_root_id: &str,
            event_id: &str,
        ) -> OpResult;

        /// Send threaded read receipts for every thread in `room_id` that has
        /// an unread foreign reply — the thread-list panel's "mark all as
        /// read". Best-effort; fires `on_threads_updated` once.
        fn mark_all_threads_read(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Redact (delete) `event_id` in `room_id`. `reason` may be empty.
        /// Wraps matrix-sdk-ui's `Timeline::redact`. Requires that the room
        /// is currently subscribed via `subscribe_room`. Server-side
        /// permission errors surface as `OpResult { ok: false, message: ... }`.
        fn redact_event(self: &ClientFfi, room_id: &str, event_id: &str, reason: &str) -> OpResult;

        /// Report `event_id` to the homeserver administrators. `reason` may be
        /// empty. Requires a joined room; does not notify room moderators.
        fn report_event(self: &ClientFfi, room_id: &str, event_id: &str, reason: &str) -> OpResult;

        /// True iff the current user may redact OTHER users' events in this
        /// room (own events are always redactable — see redact_event).
        /// Cached read, no network round-trip.
        fn can_redact_in_room(self: &ClientFfi, room_id: &str) -> bool;

        // ----- MSC4391 in-room bot commands -----

        /// Snapshot of every MSC4391 bot command description currently known
        /// for `room_id`: valid and invalid entries alike (see
        /// `CommandDescriptionFfi::valid`'s doc comment) from senders
        /// currently joined to the room. Reads the local cache only — no
        /// network roundtrip. The cache is populated/refreshed live as sync
        /// delivers `m.bot.command_description` state events for a room the
        /// client currently has a live timeline for; `on_bot_commands_updated`
        /// fires on every change.
        fn list_room_bot_commands(self: &ClientFfi, room_id: &str) -> Vec<CommandDescriptionFfi>;

        /// Send an MSC4391 bot command invocation as an `m.room.message` in
        /// `room_id`. `body`/`formatted_body` are the human-readable fallback
        /// (same contract as `send_message`); `mentioned_user_ids` is unioned
        /// with any mentions `derive_mentions` finds in `formatted_body`
        /// rather than replacing them. `arguments_json` must already be the
        /// coerced, schema-conformant `{key: value}` argument map serialised
        /// as JSON — this call does no schema validation, it only assembles
        /// and sends the event; callers validate via
        /// `Client::match_bot_command_arguments` (C++ layer) first. Unlike
        /// `send_message`, this does not use the live timeline's local-echo
        /// path — it sends via `Room::send_raw` directly (same as the
        /// animated-image/sticker raw-content sends elsewhere in this file).
        fn send_bot_command(
            self: &ClientFfi,
            room_id: &str,
            body: &str,
            formatted_body: &str,
            mentioned_user_ids: &Vec<String>,
            command: &str,
            arguments_json: &str,
        ) -> OpResult;

        // ----- MSC2545 image packs (Step 8) -----

        /// Snapshot of every MSC2545 image pack the client currently knows
        /// about. Aggregated from the user's `im.ponies.user_emotes` /
        /// `m.image_pack` account-data, plus every room pack referenced from
        /// the user's `im.ponies.emote_rooms` / `m.image_pack.rooms`. Reads
        /// the local cache only — no network roundtrip. The cache is rebuilt
        /// when sync delivers a relevant event and `on_image_packs_updated`
        /// fires; subscribe to that callback before calling this if the UI
        /// is open before the first sync settles.
        fn list_image_packs(self: &ClientFfi) -> Vec<ImagePackFfi>;

        /// Every room-sourced MSC2545 pack known so far, for the "Known
        /// Packs" settings page. A fast local read (sqlite + account data,
        /// no network roundtrip) — rooms are discovered lazily as the user
        /// visits them or as soon as they're in `m.image_pack.rooms` /
        /// `im.ponies.emote_rooms`, persisted to `app_cache.db` as they're
        /// found. A room that's neither subscribed nor yet visited won't
        /// appear until visited.
        fn list_known_room_packs(self: &ClientFfi) -> Vec<ImagePackFfi>;

        /// Return every image entry in `pack_id` whose usage mask matches
        /// `usage_filter` ("sticker" | "emoticon" | "any"). Order is
        /// well-defined and stable for a given pack snapshot.
        fn list_pack_images(
            self: &ClientFfi,
            pack_id: &str,
            usage_filter: &str,
        ) -> Vec<ImageEntryFfi>;

        /// Return every image flagged as a favourite by the current user
        /// (across all packs). Backs the StickerPicker "Favorites" tab.
        fn list_favorite_stickers(self: &ClientFfi) -> Vec<ImageEntryFfi>;

        /// Send `m.sticker` to `room_id`. `body` is the description shown by
        /// fallback clients; `image_url` is the `mxc://` source; `info_json`
        /// is the literal MSC2545 `info` object (`"{}"` is acceptable).
        /// matrix-sdk handles E2EE rooms transparently.
        fn send_sticker(
            self: &ClientFfi,
            room_id: &str,
            body: &str,
            image_url: &str,
            info_json: &str,
            /// When non-empty, adds an `m.in_reply_to` relation.
            reply_event_id: &str,
        ) -> OpResult;

        /// Send `m.sticker` into the thread rooted at `thread_root` (MSC3440).
        /// Same semantics as `send_sticker` but emits a full `m.thread`
        /// relation so the sticker appears inside the thread timeline.
        fn send_thread_sticker(
            self: &ClientFfi,
            room_id: &str,
            thread_root: &str,
            body: &str,
            image_url: &str,
            info_json: &str,
            /// When non-empty, the sticker becomes a threaded reply to this
            /// event instead of falling back to the thread root.
            reply_event_id: &str,
        ) -> OpResult;

        /// Add a sticker to the user's MSC2545 personal pack
        /// (`im.ponies.user_emotes`), creating the pack on first use with
        /// display_name "Saved Stickers". When the suggested `shortcode`
        /// collides with an existing entry a numeric suffix is appended.
        /// GET-modify-PUT against the homeserver; on success the local cache
        /// updates on the next sync settle and `on_image_packs_updated`
        /// fires.
        fn save_sticker_to_user_pack(
            self: &ClientFfi,
            shortcode: &str,
            body: &str,
            image_url: &str,
            info_json: &str,
        ) -> OpResult;

        /// True when `image_url` is already present in the user's personal
        /// pack. Used by the right-click context menu to hide the "Add to
        /// Saved Stickers" item for stickers the user has already saved.
        fn user_pack_has_sticker(self: &ClientFfi, image_url: &str, info_json: &str) -> bool;

        /// Flip the `im.tesseract.favorite` flag on the user-pack entry
        /// whose `url` matches `image_url`. No-op when the sticker isn't in
        /// the user pack (call `save_sticker_to_user_pack` first).
        fn toggle_favorite_sticker(self: &ClientFfi, image_url: &str) -> OpResult;

        /// Replace the personal pack's images with the editor's staged list
        /// in one update; `removed_urls` are the images the user deleted.
        fn save_user_pack(
            self: &ClientFfi,
            images: Vec<PackImageInputFfi>,
            removed_urls: Vec<String>,
        ) -> OpResult;

        /// Remove `shortcode` from the user's personal pack. No-op (ok:true)
        /// if the shortcode doesn't exist. GET-modify-PUT; local cache
        /// updates immediately (no need to wait for the next sync).
        fn remove_user_pack_image(self: &ClientFfi, shortcode: &str) -> OpResult;

        /// Rename `old_shortcode` to `new_shortcode` in the user's personal
        /// pack. If `new_shortcode` collides with an existing entry, a
        /// numeric suffix is appended (mirrors `save_sticker_to_user_pack`'s
        /// collision handling) — on success, `OpResult::message` carries the
        /// actually-applied shortcode, which may differ from the requested
        /// one.
        fn rename_user_pack_image(
            self: &ClientFfi,
            old_shortcode: &str,
            new_shortcode: &str,
        ) -> OpResult;

        /// Explicitly subscribe/unsubscribe `(room_id, state_key)`'s image
        /// pack via the user's `m.image_pack.rooms` / `im.ponies.emote_rooms`
        /// account data. Read/written under both event types when
        /// `set_msc2545_legacy_compat(true)` (default) is in effect;
        /// stable-name-only otherwise. Forces a synchronous local rebuild
        /// before returning, so `ImagePackFfi::is_subscribed` and
        /// `list_image_packs()` reflect the change immediately;
        /// `on_image_packs_updated` fires too.
        fn set_pack_room_subscribed(
            self: &ClientFfi,
            room_id: &str,
            state_key: &str,
            subscribed: bool,
        ) -> OpResult;

        /// Create or replace one of a room's MSC2545 packs — a wholesale
        /// replace of its `images` map with exactly `images` (not an
        /// upsert), since the caller (ImagePackEditorView) always stages a
        /// full snapshot per pack, not a diff. `state_key` is ignored when
        /// `is_new` (a fresh, collision-free key is assigned from
        /// `display_name` and returned in `OpResult::message` on success);
        /// otherwise it must name an existing pack. When
        /// `set_msc2545_legacy_compat(true)` (default) is in effect: a
        /// brand-new pack is dual-written to both the stable and unstable
        /// types, and an existing pack is written back to exactly whichever
        /// of the stable/unstable types it currently has content under
        /// (both, if both), so this never introduces a duplicate copy under
        /// a type the room didn't already use. When compat mode is off,
        /// every write (new or existing) targets the stable
        /// `m.room.image_pack` type only. Invalidates this room's cached
        /// full state and forces a synchronous local rebuild before returning (mirrors
        /// `set_pack_room_subscribed`), so `list_image_packs()` /
        /// `list_known_room_packs()` and `on_image_packs_updated` reflect
        /// the change immediately. Blocks — worker thread.
        fn save_room_pack(
            self: &ClientFfi,
            room_id: &str,
            state_key: &str,
            is_new: bool,
            display_name: &str,
            usage_mask: u8,
            images: Vec<PackImageInputFfi>,
        ) -> OpResult;

        /// Empty an existing room pack's `images` map (`{"images": {}}`),
        /// written to whichever of the stable/unstable event types it
        /// currently has content under. Matrix state events cannot be
        /// truly deleted — the (now-empty) state event remains in the
        /// room's history and this pack will keep showing up as a
        /// zero-image entry anywhere packs are listed, for this and every
        /// other client, until/unless the room's state history is
        /// redacted. Same cache-invalidate-and-rebuild tail as
        /// `save_room_pack`. Blocks — worker thread.
        fn remove_room_pack(self: &ClientFfi, room_id: &str, state_key: &str) -> OpResult;

        // ----- Application prefs (im.gnomos.tesseract global account-data) -----

        /// Read the current `im.gnomos.tesseract` account-data event from
        /// the SDK's local sync cache. Returns the raw JSON content object,
        /// or `"{}"` when the event has never been written or the client is
        /// not logged in. No network roundtrip.
        fn load_prefs(self: &ClientFfi) -> String;

        /// Write `json` (the full content object) back to the homeserver as
        /// the `im.gnomos.tesseract` account-data event. Fire-and-forget —
        /// returns immediately; errors are silently swallowed. The next sync
        /// deliver of the event will trigger `on_account_prefs_updated`.
        fn save_prefs(self: &ClientFfi, json: &str);

        /// Blocking variant of `save_prefs`, for the one call site that must
        /// know the write actually landed before proceeding: window close.
        /// Deliberately synchronous — the caller wants shutdown itself to
        /// wait — blocking the calling thread until the PUT completes or a
        /// bounded internal timeout (a few seconds) elapses.
        fn save_prefs_blocking(self: &ClientFfi, json: &str) -> OpResult;

        // ----- MSC4278 media-preview config (m.media_preview_config) -----

        /// Write the global MSC4278 config, dual-writing the stable and
        /// unstable account-data types. Fire-and-forget; the echo arrives on
        /// the next sync and triggers `on_media_preview_config_updated`.
        fn set_media_preview_config(self: &ClientFfi, media_previews: u8, invite_avatars: bool);

        /// Write (or clear) the per-room MSC4278 `media_previews` override
        /// for `room_id`, dual-writing stable + unstable room-account-data
        /// types. Blocking — worker thread (mirrors `set_room_topic`): the
        /// caller needs to know synchronously whether the write actually
        /// reached the homeserver, so it can surface a failure instead of
        /// silently discarding it as the old fire-and-forget version did.
        /// `has_override == false` clears the override; `media_previews` is
        /// ignored in that case. A read shortly after this write (e.g. the
        /// same room revisited, or another device) may still need
        /// `room_media_preview_override_async`'s background network
        /// verification to see it — see that function's doc.
        fn set_room_media_preview_override(
            self: &ClientFfi,
            room_id: &str,
            has_override: bool,
            media_previews: u8,
        ) -> OpResult;

        // ----- Recent emoji (MSC4356 + io.element.recent_emoji account-data) -----

        /// Top-N glyphs from the user's recent-emoji account-data (MSC4356,
        /// else Element's `io.element.recent_emoji`), most-used first. Reads the SDK's local sync cache;
        /// no network roundtrip. Returns an empty vector when not logged in
        /// or before the first sync has populated the cache.
        fn recent_emoji_top(self: &ClientFfi, n: u32) -> Vec<String>;

        /// Record one use of `glyph` in the MSC4356 types and Element's
        /// `io.element.recent_emoji`. Fire-and-forget against the homeserver
        /// (each is a GET-modify-PUT and would otherwise stall the UI).
        fn recent_emoji_bump(self: &ClientFfi, glyph: &str);

        // ----- Identity -----

        /// Returns the current user's Matrix ID (e.g. @alice:example.org), or
        /// an empty string if not logged in.
        fn user_id(self: &ClientFfi) -> String;

        /// Returns the current device ID (e.g. "ABCDEFGHIJ"), or an empty
        /// string if not logged in. Used by the Settings UI to mark the
        /// "This device" row in the sessions list.
        fn device_id(self: &ClientFfi) -> String;

        /// Returns the current user's display name, or an empty string when
        /// none is set / not logged in / the network fetch fails. Cached by
        /// matrix-sdk after the first call.
        fn current_user_display_name(self: &ClientFfi) -> String;

        /// Returns the mxc:// URI of the current user's avatar, or an empty
        /// string when none is set / not logged in / the network fetch fails.
        /// Cached by matrix-sdk after the first call.
        fn current_user_avatar_url(self: &ClientFfi) -> String;

        // ----- Media -----

        /// Download media from a JSON-serialised `MediaSource` (plain mxc:// or
        /// encrypted `EncryptedFile`). Returns raw bytes on success or an
        /// empty Vec on failure (invalid JSON, decrypt error, network, etc.).
        fn fetch_source_bytes(self: &ClientFfi, source_json: &str) -> Vec<u8>;

        /// Non-blocking counterpart of `fetch_source_bytes`. Spawns the fetch
        /// on the tokio runtime and fires `on_media_ready(request_id, bytes)`
        /// on completion. Does not pin a C++ worker thread. `group_id` (0 for
        /// never-cancelled) registers the task so `cancel_media_group` can
        /// abort it, same as `fetch_url_async`.
        fn fetch_source_bytes_async(
            self: &ClientFfi,
            request_id: u64,
            group_id: u64,
            source_json: &str,
        );

        /// Fetch only the first `max_bytes` of a media source's underlying
        /// file via a raw authenticated Range GET, bypassing the SDK's media
        /// store entirely (a truncated payload is never cached under the
        /// full-file key). Returns raw bytes (possibly the full file, if the
        /// homeserver ignores Range and it's under `max_bytes`) or an empty
        /// Vec on failure.
        fn fetch_source_prefix_bytes(
            self: &ClientFfi,
            source_json: &str,
            max_bytes: u64,
        ) -> Vec<u8>;

        /// Non-blocking counterpart of `fetch_source_prefix_bytes`. Spawns the
        /// fetch on the tokio runtime and fires `on_media_ready(request_id,
        /// bytes)` on completion. Does not pin a C++ worker thread.
        fn fetch_source_prefix_async(
            self: &ClientFfi,
            request_id: u64,
            source_json: &str,
            max_bytes: u64,
        );

        /// Streaming counterpart of `fetch_source_bytes_async`: delivers the
        /// file incrementally via `on_media_chunk(request_id, chunk, status)`
        /// instead of one final `on_media_ready` call, so playback can start
        /// before the whole file has downloaded. `group_id` (0 = never
        /// cancelled) registers the task under the same registry
        /// `cancel_media_group` already drains — a cancelled request never
        /// delivers a terminal status.
        fn fetch_source_stream_async(
            self: &ClientFfi,
            request_id: u64,
            group_id: u64,
            source_json: &str,
        );

        /// Classifies whether `prefix` (the leading bytes of a media file —
        /// e.g. already fetched via `fetch_source_prefix_bytes`/`_async`) is
        /// a "fast-start" container (MP4/MOV whose `moov` index box precedes
        /// `mdat`) that progressive/streaming playback can actually start
        /// on. Pure byte inspection, no I/O.
        ///   0 = indeterminate (not enough data, or not MP4-family) — treat
        ///       as NOT streamable, fall back to fetch_source_bytes_async
        ///   1 = fast-start — safe to use fetch_source_stream_async
        ///   2 = definitely not fast-start — fall back, streaming would stall
        fn classify_media_container(self: &ClientFfi, prefix: &[u8]) -> u8;

        /// Check the GitHub Releases API for a newer version than `current_version`.
        /// `repo` is the `owner/repo` slug. Blocks the calling thread (call from a
        /// worker, never from the UI thread). Returns `UpdateResult::has_update ==
        /// false` on any network error, rate limit, or when already up-to-date.
        fn check_for_update(self: &ClientFfi, repo: &str, current_version: &str) -> UpdateResult;

        /// Load the community homeserver list: the on-disk cache at
        /// `cache_path` if under 24 h old, else a fresh fetch (written back to
        /// the cache), else a stale cache. Blocks the calling thread (call from
        /// a worker, never from the UI thread).
        fn load_server_list(self: &ClientFfi, cache_dir: &str) -> ServerListFfi;

        /// The favicon (`/favicon.ico`) of a listed server's https homepage, as
        /// raw image bytes; empty when there is none. Size-capped and guarded
        /// like other third-party fetches. Blocks the calling thread (worker
        /// only); the caller caches the bytes.
        fn fetch_server_icon(self: &ClientFfi, homepage: &str) -> Vec<u8>;

        /// Check the AUR RPC API for a newer version of `pkgname` than
        /// `current_version`. Blocks the calling thread (call from a worker,
        /// never from the UI thread). Returns `UpdateResult::has_update ==
        /// false` on any network error or when already up-to-date.
        fn check_for_aur_update(
            self: &ClientFfi,
            pkgname: &str,
            current_version: &str,
        ) -> UpdateResult;

        // ----- Async media downloads (non-blocking) -----

        /// Start an async media download. Spawns the fetch on the tokio runtime
        /// (so it does NOT pin a C++ worker thread for the network round-trip),
        /// bounded by a per-lane priority gate, and fires `on_media_ready(
        /// request_id, bytes)` on completion. `request_id` is a caller-owned
        /// correlation token. `group_id` groups downloads for bulk cancellation
        /// via `cancel_media_group` and scopes `prioritize_media` (0 =
        /// ungrouped/never-cancelled). `priority` orders pending fetches within a
        /// lane (see MediaPriority: 0 = normal, 1 = visible row); a higher value
        /// is granted a free slot first. `kind` selects the source shape and lane
        /// (see MEDIA_KIND_* in media.rs):
        ///   0 room-avatar thumbnail (room_id in `source`)
        ///   1 mxc thumbnail   2 source thumbnail   3 full source
        /// `w`/`h`/`animated` apply to the thumbnail kinds. Empty bytes on
        /// failure/timeout/cancel, mirroring the blocking variants.
        fn fetch_media_async(
            self: &ClientFfi,
            request_id: u64,
            group_id: u64,
            priority: u8,
            kind: u8,
            source: &str,
            w: u32,
            h: u32,
            animated: bool,
        );

        /// Raise the priority of still-pending `fetch_media_async` tasks in
        /// `group_id` whose `request_id` is in `request_ids`, so they are
        /// downloaded before lower-priority pending items. Called when rows
        /// scroll into view. No-op for already-running/finished requests (they
        /// hold a slot already) and for `group_id == 0`.
        fn prioritize_media(self: &ClientFfi, group_id: u64, request_ids: &[u64]);

        /// Abort every still-running `fetch_media_async` download registered
        /// under `group_id`. Used on room switch to drop the previous room's
        /// in-flight media so the new room's downloads get the slots.
        /// No-op for `group_id == 0` or an unknown group.
        fn cancel_media_group(self: &ClientFfi, group_id: u64);

        /// Async counterpart of `get_url_preview`: spawns the fetch and fires
        /// `on_url_preview_ready(request_id, preview_json)` on completion
        /// (an empty string on failure). Does not pin a worker thread.
        fn get_url_preview_async(self: &ClientFfi, request_id: u64, group_id: u64, url: &str);

        /// Non-blocking counterpart of `fetch_url_bytes` (map tiles). Spawns the
        /// fetch under the bulk lane and fires `on_media_ready(request_id,
        /// bytes)` on completion (empty on failure). Does not pin a thread.
        fn fetch_url_async(self: &ClientFfi, request_id: u64, group_id: u64, url: &str);

        // ----- GIF search + send -----

        /// Search the configured GIF provider (Klipy) for `query`, returning at
        /// most `limit` results via `on_gif_results(request_id, …)` (or
        /// `on_gif_search_failed`). Non-blocking; runs on a worker thread.
        /// `api_key` comes from app settings; a non-empty `client_key` is hashed
        /// into the Klipy customer_id in place of the MXID.
        fn gif_search_async(
            self: &ClientFfi,
            request_id: u64,
            query: &str,
            api_key: &str,
            client_key: &str,
            limit: u32,
        );

        // ----- Full-text message search -----

        /// Enable or disable local message indexing for full-text search. Off
        /// by default (opt-in privacy setting). Turning it on kicks off a lazy
        /// background backfill of joined rooms; turning it off clears the index
        /// (decrypted plaintext is removed from disk). Cheap + synchronous: it
        /// only flips a flag and spawns/cleans up; safe to call from the UI
        /// thread on a settings toggle or once after login.
        fn set_search_indexing_enabled(self: &ClientFfi, enabled: bool);

        /// Full-text search the local index for `query`, returning at most
        /// `limit` hits via `on_search_results(request_id, …)` (or
        /// `on_search_failed`). A non-empty `room_id` scopes the search to one
        /// room (in-room find); empty searches the whole active account (global
        /// overlay). A non-empty `thread_root_id` additionally restricts to
        /// messages in that one thread (find-in-thread); empty doesn't filter
        /// by thread. Non-blocking; runs on a worker thread. The C++
        /// controller debounces input and drops stale `request_id`s.
        fn search_messages_async(
            self: &ClientFfi,
            request_id: u64,
            query: &str,
            room_id: &str,
            thread_root_id: &str,
            limit: u32,
        );

        /// Instant offline page of the per-room media index (newest first),
        /// delivered via `on_room_media_page(request_id, …)`. Seeds the index
        /// from the local SDK event-cache store on the first call for a room
        /// (no network); later calls are a plain indexed SQLite read.
        /// `before_ts_ms == 0` requests the newest page; otherwise the page
        /// what comes after the previous page's last row (pass its `ts_ms` and
        /// `event_id`). Non-blocking; runs on a worker thread.
        fn load_room_media_page_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            before_ts_ms: u64,
            before_event_id: &str,
            limit: u32,
        );

        /// Synchronous `COUNT(*)` of a room's indexed image/video. 0 until the
        /// room's gallery has been opened once (which triggers the seed).
        /// Cheap indexed count; safe from the UI thread on the "Media (N)"
        /// badge's user-paced refresh sites.
        fn room_media_count(self: &ClientFfi, room_id: &str) -> u64;

        /// Synchronous summary of the local search index (message/room counts,
        /// oldest indexed timestamp, backfill-complete flag) for the Settings
        /// panel. Cheap single-aggregate read; not for hot paths.
        /// `index_bytes` in the returned struct is always 0; use
        /// `search_index_size_bytes` for the on-disk size (dbstat walk, once on
        /// panel open only).
        fn search_index_stats(self: &ClientFfi) -> SearchIndexStats;

        /// On-disk size of the search index in bytes via the SQLite `dbstat`
        /// virtual table. This is an O(pages) B-tree walk — call only once when
        /// the Settings panel opens, not on the 2-second refresh poll.
        fn search_index_size_bytes(self: &ClientFfi) -> u64;

        /// Send a pre-fetched GIF MP4 into `room_id` as an `m.video` carrying
        /// the `fi.mau.gif` vendor hint. `thumb_bytes` is a static poster image
        /// (`thumb_mime`, e.g. `image/png`); empty to omit. MP4 + thumbnail are
        /// encrypted when the room is encrypted, plaintext otherwise. Blocks the
        /// calling thread.
        fn send_gif_video(
            self: &ClientFfi,
            room_id: &str,
            mp4_bytes: &[u8],
            mime_type: &str,
            body: &str,
            width: u32,
            height: u32,
            duration_ms: u64,
            thumb_bytes: &[u8],
            thumb_mime: &str,
            thumb_width: u32,
            thumb_height: u32,
            reply_event_id: &str,
            thread_root: &str,
        ) -> OpResult;

        /// Fetch `image_url` (and optionally `preview_url`) from the CDN and
        /// send the GIF into `room_id` asynchronously. For `video/mp4` sends
        /// as `m.video`; otherwise sends as `m.image`. Fires
        /// `on_upload_complete(request_id, ok, message)` when done.
        fn send_gif_from_urls_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            image_url: &str,
            image_mime: &str,
            body: &str,
            width: u32,
            height: u32,
            preview_url: &str,
            preview_w: u32,
            preview_h: u32,
            reply_event_id: &str,
            thread_root: &str,
        );

        // ----- MSC3266 room summary / join -----

        /// Fetch a room summary (name, topic, avatar, member count, join rule,
        /// encryption state) for any room the homeserver can see, whether or
        /// not the client is a member. Accepts a room ID (`!id:server`) or
        /// alias (`#alias:server`). Returns a JSON object on success or an
        /// empty string on error. Blocks the calling thread.
        fn get_room_summary(self: &ClientFfi, room_id_or_alias: &str, via: &Vec<String>) -> String;
        /// Return the cached MSC3266 room summary for `room_id` from
        /// `app_cache.db`, or an empty string when no entry exists.
        /// Synchronous, DB-only — no network. Safe to call from any thread.
        fn get_cached_room_summary(self: &ClientFfi, room_id: &str) -> String;
        /// Join a room by its ID or alias. Returns the canonical room ID
        /// (e.g. `!id:server`) on success, or an empty string on failure.
        /// Blocks the calling thread — call only from a worker thread.
        /// `via` carries extra routing server names (a permalink's `?via=`);
        /// pass an empty vec when there are none.
        fn join_room(self: &ClientFfi, room_id_or_alias: &str, via: &Vec<String>) -> String;

        /// Non-blocking join. Spawns the join as a tokio task and delivers
        /// the result via `on_room_action_complete(request_id, ok, joined_room_id, message)`.
        /// `via` carries extra routing server names (a permalink's `?via=`);
        /// pass an empty vec when there are none.
        fn join_room_async(
            self: &ClientFfi,
            request_id: u64,
            room_id_or_alias: &str,
            via: &Vec<String>,
        );

        /// Create a new room from `options`. Returns the canonical room ID
        /// (`!id:server`) on success, or an empty string on failure. Blocks
        /// the calling thread — call only from a worker thread.
        fn create_room(self: &ClientFfi, options: RoomCreateOptionsFfi) -> String;

        /// Non-blocking create. Spawns the create as a tokio task and
        /// delivers the result via
        /// `on_room_action_complete(request_id, ok, room_id, message)` —
        /// reuses the join/leave callback shape since it fits exactly.
        fn create_room_async(self: &ClientFfi, request_id: u64, options: RoomCreateOptionsFfi);

        /// Leave a room. Blocks the calling thread — call from a worker thread.
        fn leave_room(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Non-blocking leave. Spawns the leave as a tokio task and delivers
        /// the result via `on_room_action_complete(request_id, ok, "", message)`.
        fn leave_room_async(self: &ClientFfi, request_id: u64, room_id: &str);

        /// Non-blocking invite. Spawns as a tokio task; result delivered via
        /// on_room_action_complete(request_id, ok, "", message). `reason`
        /// empty = no reason.
        fn invite_user_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            reason: &str,
        );

        /// Non-blocking kick. Spawns as a tokio task; result delivered via
        /// on_room_action_complete(request_id, ok, "", message). `reason`
        /// empty = no reason.
        fn kick_user_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            reason: &str,
        );

        /// Non-blocking ban. Same delivery contract as `kick_user_async`.
        fn ban_user_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            reason: &str,
        );

        /// Non-blocking unban. Same delivery contract as `kick_user_async`.
        fn unban_user_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            reason: &str,
        );

        /// Non-blocking change of one member's power level. Same delivery
        /// contract as `kick_user_async`: result via
        /// on_room_action_complete(request_id, ok, "", message).
        fn set_user_power_level_async(
            self: &ClientFfi,
            request_id: u64,
            room_id: &str,
            user_id: &str,
            level: i64,
        );

        /// Banned members of a room. Syncs the member list first (bounded by
        /// a timeout, since lazy-loaded rooms may not have ban events
        /// locally), then reads the store. Blocks — worker thread.
        fn get_banned_members(self: &ClientFfi, room_id: &str) -> BannedMemberList;

        /// Fetch the joined member list for a room. Blocks — worker thread.
        fn get_room_members(self: &ClientFfi, room_id: &str) -> Vec<RoomMember>;
        fn room_joined_member_count(self: &ClientFfi, room_id: &str) -> u64;

        /// Send an m.room.topic state event. Blocks — worker thread.
        fn set_room_topic(self: &ClientFfi, room_id: &str, topic: &str) -> OpResult;

        /// Enable encryption for a room (m.room.encryption). No-op if
        /// already encrypted; there is no operation to disable it. Blocks —
        /// worker thread.
        fn set_room_encryption(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Send an m.room.join_rules state event. `join_rule` must be one of
        /// "public"/"invite"/"knock" — any other value is rejected. Blocks —
        /// worker thread.
        fn set_room_join_rule(self: &ClientFfi, room_id: &str, join_rule: &str) -> OpResult;

        /// Send an m.room.guest_access state event. Blocks — worker thread.
        fn set_room_guest_access(self: &ClientFfi, room_id: &str, allow: bool) -> OpResult;

        /// Send an m.room.history_visibility state event. `visibility` must
        /// be one of "world_readable"/"shared"/"invited"/"joined". Blocks —
        /// worker thread.
        fn set_room_history_visibility(
            self: &ClientFfi,
            room_id: &str,
            visibility: &str,
        ) -> OpResult;

        /// Append `event_id` to this room's `m.room.pinned_events` state
        /// event. No-op (returns ok) if already pinned. Blocks — worker thread.
        fn pin_event(self: &ClientFfi, room_id: &str, event_id: &str) -> OpResult;

        /// Remove `event_id` from this room's `m.room.pinned_events` state
        /// event. No-op (returns ok) if not pinned. Blocks — worker thread.
        fn unpin_event(self: &ClientFfi, room_id: &str, event_id: &str) -> OpResult;

        /// True iff the current user has permission to send
        /// `m.room.pinned_events` state events in this room. Reads cached
        /// power levels — no network round-trip. False on any uncertainty.
        fn can_pin_in_room(self: &ClientFfi, room_id: &str) -> bool;

        /// Non-blocking ignore. Spawns the SDK call as a tokio task; no
        /// callback — failures are logged internally.
        fn ignore_user_async(self: &ClientFfi, user_id: &str);

        /// Non-blocking unignore. Spawns the SDK call as a tokio task; no
        /// callback — failures are logged internally.
        fn unignore_user_async(self: &ClientFfi, user_id: &str);

        /// Set the current user's display name. Blocks — worker thread.
        fn set_display_name(self: &ClientFfi, name: &str) -> OpResult;

        /// Upload an avatar for the current user. `bytes` is the image payload
        /// (PNG/JPEG/etc.); `mime_type` specifies the image format. Blocks — worker thread.
        fn upload_avatar(self: &ClientFfi, bytes: &[u8], mime_type: &str) -> OpResult;

        /// Upload bytes to the media server; returns the mxc:// URI in OpResult.message.
        /// Does NOT change the user's global profile avatar. Blocks — worker thread.
        fn upload_media(self: &ClientFfi, bytes: &[u8], mime_type: &str) -> OpResult;

        /// Remove the current user's avatar. Blocks — worker thread.
        fn remove_avatar(self: &ClientFfi) -> OpResult;

        /// Set the current user's display name in a specific room
        /// (m.room.member state event). Blocks — worker thread.
        fn set_user_room_display_name(self: &ClientFfi, room_id: &str, name: &str) -> OpResult;

        /// Set the current user's avatar in a specific room
        /// (m.room.member state event). Blocks — worker thread.
        fn set_user_room_avatar(self: &ClientFfi, room_id: &str, mxc_uri: &str) -> OpResult;
        /// Reset the own avatar in `room_id` to the account (profile) avatar.
        fn reset_user_room_avatar(self: &ClientFfi, room_id: &str) -> OpResult;
        fn set_user_room_avatar_from_url(self: &ClientFfi, room_id: &str, url: &str) -> OpResult;
        /// The user's own avatar mxc in `room_id` from the local store; empty if none.
        fn own_room_avatar(self: &ClientFfi, room_id: &str) -> String;

        /// Send an m.room.name state event to set the room's own display name
        /// (visible to all members) — distinct from set_user_room_display_name,
        /// which only sets the current user's per-room member override.
        /// Blocks — worker thread.
        fn set_room_display_name(self: &ClientFfi, room_id: &str, name: &str) -> OpResult;

        /// Set or clear the room's m.room.avatar state event (visible to all
        /// members) — distinct from set_user_room_avatar, which only sets the
        /// current user's per-room member override. Pass an empty mxc_uri to
        /// clear the room avatar. Blocks — worker thread.
        fn set_room_avatar(self: &ClientFfi, room_id: &str, mxc_uri: &str) -> OpResult;

        /// True iff the current user's power level meets the requirement for
        /// sending m.room.name/m.room.topic/m.room.avatar respectively in this
        /// room. Independent per field; false on any uncertainty. Blocks —
        /// worker thread (reads cached power levels, no network round-trip).
        fn can_set_room_name(self: &ClientFfi, room_id: &str) -> bool;
        fn can_set_room_topic(self: &ClientFfi, room_id: &str) -> bool;
        fn can_set_room_avatar(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user's power level meets the requirement for
        /// sending m.room.encryption/m.room.join_rules/m.room.guest_access/
        /// m.room.history_visibility respectively in this room. Independent
        /// per field; false on any uncertainty. Blocks — worker thread
        /// (reads cached power levels, no network round-trip).
        fn can_set_room_encryption(self: &ClientFfi, room_id: &str) -> bool;
        fn can_set_room_join_rules(self: &ClientFfi, room_id: &str) -> bool;
        fn can_set_room_guest_access(self: &ClientFfi, room_id: &str) -> bool;
        fn can_set_room_history_visibility(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user's power level lets them invite other
        /// users into this room (gates accepting a knock request, which
        /// invites the requester). False on any uncertainty. Blocks — worker
        /// thread (reads cached power levels, no network round-trip).
        fn can_invite_users(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user's power level lets them kick other
        /// users from this room (gates declining a knock request, which
        /// kicks the requester). False on any uncertainty. Blocks — worker
        /// thread (reads cached power levels, no network round-trip).
        fn can_kick_users(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user's power level lets them ban other users
        /// from this room (gates the "Deny & Ban" knock-request action).
        /// False on any uncertainty. Blocks — worker thread (reads cached
        /// power levels, no network round-trip).
        fn can_ban_users(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user may kick `target_user_id` specifically
        /// (meets the kick level and outranks the target; false for self).
        /// Blocks — worker thread (cached power levels, no network).
        fn can_kick_user(self: &ClientFfi, room_id: &str, target_user_id: &str) -> bool;

        /// Ban counterpart of `can_kick_user`.
        fn can_ban_user(self: &ClientFfi, room_id: &str, target_user_id: &str) -> bool;

        /// True iff the current user may change `target_user_id`'s power
        /// level (may send m.room.power_levels and outranks the target; false
        /// for self). Blocks — worker thread (cached power levels, no network).
        fn can_change_user_power_level(
            self: &ClientFfi,
            room_id: &str,
            target_user_id: &str,
        ) -> bool;

        /// True iff the current user's power level meets the requirement for
        /// sending m.room.power_levels in this room — the single all-or-
        /// nothing gate for the whole Permissions tab (Matrix has no finer
        /// granularity than this). False on any uncertainty. Blocks — worker
        /// thread (reads cached power levels, no network round-trip).
        fn can_set_room_power_levels(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user's power level meets the requirement for
        /// sending the room's MSC2545 image-pack state event (either the
        /// stable m.room.image_pack or unstable im.ponies.room_emotes type —
        /// permission to send either is enough to edit a room's packs).
        /// False on any uncertainty. Blocks — worker thread (reads cached
        /// power levels, no network round-trip).
        fn can_set_room_image_packs(self: &ClientFfi, room_id: &str) -> bool;

        /// True iff the current user's power level allows sending the room's
        /// `dev.tesseract.world` state event. Cached, no network; false on any
        /// uncertainty. Blocks: worker thread.
        fn can_set_room_world(self: &ClientFfi, room_id: &str) -> bool;

        /// Publishes `bundle` (a world zip) as the room's world: hashes it,
        /// reuses an earlier upload of the same bytes if the server still has it,
        /// else uploads, then sends the state event. Blocks: worker thread.
        fn set_room_world(self: &ClientFfi, room_id: &str, name: &str, bundle: &[u8]) -> OpResult;

        /// The room's world with its envelope sender, or `present == false`.
        /// Reads the cached full room state. Blocks: worker thread.
        fn room_world(self: &ClientFfi, room_id: &str) -> RoomWorldFfi;

        /// Downloads `world`'s bundle and verifies its size and SHA-256.
        /// Blocks: worker thread.
        fn download_world_bundle(self: &ClientFfi, world: &RoomWorldFfi) -> WorldBundleDownloadFfi;

        /// Empties the room's world event (it reads as none afterwards).
        /// Blocks: worker thread.
        fn remove_room_world(self: &ClientFfi, room_id: &str) -> OpResult;

        /// Read the room's current power levels, narrowed to the fields the
        /// Permissions tab edits. Synchronous — Room::power_levels() is a
        /// cached local read with no network round-trip, unlike the fields
        /// the Security & Privacy tab needs an async GET /state fetch for.
        /// Returns Matrix spec defaults on any error (not logged in, room
        /// not found, etc). Blocks briefly — worker thread.
        fn room_power_levels(self: &ClientFfi, room_id: &str) -> RoomPowerLevelsFfi;

        /// Send an updated m.room.power_levels state event with the 9 fields
        /// from `levels`. Blocks — worker thread.
        fn set_room_power_levels(
            self: &ClientFfi,
            room_id: &str,
            levels: RoomPowerLevelsFfi,
        ) -> OpResult;

        /// The current user's own effective power level in this room:
        /// their explicit per-user override from `m.room.power_levels`'
        /// `users` map if one exists, else the room's `users_default`
        /// (`has_explicit_override` says which). Used to determine whether
        /// a staged Permissions change would lock the user out of ever
        /// editing permissions again. Cached read — no network round-trip.
        /// Blocks — worker thread.
        fn room_own_power_level(self: &ClientFfi, room_id: &str) -> RoomOwnPowerLevelFfi;

        /// The highest effective power level among every OTHER joined
        /// member of this room, in the same shape as `room_own_power_level`.
        /// Used to warn (not block) when a staged Permissions change would
        /// leave no one but the current user able to edit permissions.
        /// Zero-value default when there are no other joined members.
        /// Cached read — no network round-trip. Blocks — worker thread.
        fn room_best_other_power_level(self: &ClientFfi, room_id: &str) -> RoomOwnPowerLevelFfi;

        // ----- Devices / sessions -----

        /// Fetch the user's full device list from the homeserver. Each entry
        /// is cross-referenced with the local crypto store for verification
        /// state. The current device sorts first; other devices follow in
        /// descending `last_seen_ts` order. Returns empty on error or when
        /// not logged in. Blocks — call from a worker thread.
        fn list_devices(self: &ClientFfi) -> Vec<DeviceFfi>;

        /// Rename a device on the homeserver (no UIA required). `device_id`
        /// must belong to the current user. Blocks — worker thread.
        fn set_device_display_name(self: &ClientFfi, device_id: &str, name: &str) -> OpResult;

        /// Begin deleting a device. If the homeserver returns a UIA challenge
        /// (which it always does on a fresh request for `/devices/{id}`), the
        /// returned `DeleteDeviceBegin` carries `needs_uia=true` plus the
        /// fallback URL and session id the UI uses to complete auth in a
        /// browser. Pass the session back to `complete_delete_device` once
        /// the user has authenticated. Blocks — worker thread.
        fn begin_delete_device(self: &ClientFfi, device_id: &str) -> DeleteDeviceBegin;

        /// Retry a device deletion after the user has completed UIA in a
        /// browser. `session` is the value returned by `begin_delete_device`.
        /// Blocks — worker thread.
        fn complete_delete_device(self: &ClientFfi, device_id: &str, session: &str) -> OpResult;

        /// Finish a delete that asked for the account password. The password
        /// is used for this request only. Blocks — worker thread.
        fn complete_delete_device_with_password(
            self: &ClientFfi,
            device_id: &str,
            session: &str,
            password: &str,
        ) -> OpResult;

        /// Continue a pending identity reset that asked for the account
        /// password; `on_crypto_reset_result` reports the outcome.
        fn reset_crypto_identity_with_password(self: &mut ClientFfi, password: &str) -> OpResult;

        // ----- Presence -----

        /// Publish the current user's Matrix presence via
        /// `PUT /presence/{userId}/status`. `state` is the same 1/2/3 wire
        /// encoding the receive side uses: 1=Online, 2=Unavailable, 3=Offline.
        /// Any other value is rejected with `ok=false`. Blocks — worker thread.
        fn set_presence(self: &ClientFfi, state: u8) -> OpResult;

        /// Non-blocking counterpart of `set_presence`. Spawns the PUT as a
        /// tokio task; no callback — failures are silently ignored.
        fn set_presence_async(self: &ClientFfi, state: u8);

        /// Enable or disable background presence polling of DM counterparts.
        /// When disabled the polling loop skips every tick; already-received
        /// presence values are left unchanged. Thread-safe; may be called on
        /// any thread.
        fn set_presence_polling_enabled(self: &ClientFfi, enabled: bool);

        /// Enter or leave "low power mode". When active the SDK suspends
        /// auxiliary background work that is not required to keep the
        /// sliding-sync long-poll alive: per-room warm-check auto-pagination,
        /// the all-rooms search-index backfill crawl (paused between rooms —
        /// never cleared), and proactive image-pack rebuilds. Message sync,
        /// encryption sync and user-driven pagination are unaffected. The C++
        /// shell separately halts background backfill / unread prefetch /
        /// bridge-status checks. Thread-safe; may be called on any thread.
        fn set_low_power_mode(self: &ClientFfi, active: bool);

        /// Enable or disable rendering of room membership-change rows
        /// (join/leave/kick/ban/invite/knock and their accept/reject/revoke
        /// variants) in the timeline. Thread-safe; may be called on any
        /// thread. Takes effect on the next timeline reset for
        /// currently-subscribed rooms — callers should re-`subscribe_room`
        /// the active room after toggling to refresh it immediately.
        fn set_show_membership_events(self: &ClientFfi, enabled: bool);

        /// Developer setting: render events the timeline does not otherwise
        /// handle (custom message-likes, unrendered state events, unsupported
        /// msgtypes, unparseable events) as single-line `dev.unhandled` rows
        /// whose `body` is the event type (state events with a state key append
        /// ` [state_key]`). Thread-safe; any thread. matrix-sdk-ui drops
        /// filtered events on arrival, so a change of value invalidates the
        /// reusable live timelines: callers must re-`subscribe_room` every open
        /// room afterwards, which then rebuilds the timeline.
        fn set_show_unhandled_events(self: &ClientFfi, enabled: bool);
        /// Show or hide state-event rows (server ACL, bridge information,
        /// service members, …) in room and thread timelines; off by default.
        /// Same refresh rule as `set_show_membership_events`.
        fn set_show_state_events(self: &ClientFfi, enabled: bool);
        /// Show or hide redacted (deleted) event rows in room and thread
        /// timelines; on by default. Same refresh rule as
        /// `set_show_membership_events`.
        fn set_show_redacted_events(self: &ClientFfi, enabled: bool);

        /// Configure sender-side MSC4095 bundled URL previews. `enabled`
        /// previews http(s) links in outgoing `m.text` messages (sends,
        /// replies, thread messages, edits) via the homeserver's
        /// `/preview_url` and bundles them into the event; `direct` (only
        /// honoured with `enabled`) fetches the page from Tesseract itself
        /// through an SSRF-guarded client first, falling back to the
        /// homeserver. Thread-safe; takes effect on the next send.
        fn set_bundled_url_previews(self: &ClientFfi, enabled: bool, direct: bool);

        /// Generate MSC4095 bundled previews for the http(s) links in `body`
        /// (an outgoing `m.text` body for `room_id`), per the
        /// `set_bundled_url_previews` opt-ins. Returns the preview array as
        /// JSON for the send calls' `url_previews_json` argument, or an empty
        /// string when the opt-in is off, the body has no links, or nothing
        /// could be previewed. Blocks for up to ~8 s; call it on a worker
        /// thread, not the one serialising `&mut` FFI calls.
        fn generate_url_previews(self: &ClientFfi, room_id: &str, body: &str) -> String;

        /// Enable/disable MSC2545 "historical compatibility": when true
        /// (default), room image-pack state and the emote-rooms
        /// subscription list are read/written under both unstable
        /// (`im.ponies.*`) and stable (`m.image_pack*`) event-type names,
        /// and the personal pack (`im.ponies.user_emotes`, unstable-only —
        /// no stable equivalent exists) is loaded/editable. When false, only
        /// the stable names are used for room-level packs and the personal
        /// pack is not loaded; personal-pack mutation calls return an error.
        /// Thread-safe; may be called on any thread. Synchronously rebuilds
        /// the image-pack cache before returning.
        fn set_msc2545_legacy_compat(self: &ClientFfi, enabled: bool);

        /// Record `room_id` as recently active (main-window tab switch,
        /// pop-out window open) so the image-pack cache keeps that room's
        /// own MSC2545 pack fetched over the network even without an
        /// explicit m.image_pack.rooms subscription. Thread-safe; no-op for
        /// an empty room_id.
        fn set_active_room(self: &ClientFfi, room_id: &str);

        /// Issue one immediate round of DM presence polls without waiting
        /// for the 60s interval, unless a round started within the last 15 s.
        /// Used by the UI shell when the window returns to focus, polling
        /// turns on or a DM is opened, so presence is fresh where it is seen.
        /// No-op if sync isn't running or polling is disabled. Thread-safe.
        fn poll_presence_now(self: &ClientFfi);

        /// Return room ID of an existing DM with user_id, or create one.
        /// `reason` empty = no reason (ignored on the existing-DM path).
        /// Returns empty string on error. Blocks — worker thread.
        fn get_or_create_dm(self: &ClientFfi, user_id: &str, reason: &str) -> String;

        /// Async counterpart of `get_extended_profile`. Spawns the fetch on
        /// the tokio runtime and fires
        /// `on_extended_profile_ready(request_id, profile_json)` on
        /// completion. Does not pin a C++ worker thread.
        fn get_extended_profile_async(self: &ClientFfi, request_id: u64, user_id: &str);

        /// Fetch one page of the rooms shared with `user_id` (MSC2666) and fire
        /// `on_mutual_rooms_ready(request_id, json)`. `from` is the previous
        /// page's `next_batch` (empty for the first). Does not pin a thread.
        fn get_mutual_rooms_async(self: &ClientFfi, request_id: u64, user_id: &str, from: &str);

        /// Async counterpart of `resolve_user_profile`. Delegates to
        /// `get_extended_profile_async` and fires the same callback.
        /// Does not pin a C++ worker thread.
        fn resolve_user_profile_async(self: &ClientFfi, request_id: u64, user_id: &str);

        /// Async entry point for both set and delete. Branches on
        /// `value_json == "null"` (delete) vs. any other value (set).
        /// Spawns the HTTP call on the tokio runtime and fires
        /// `on_profile_field_result(request_id, key, ok, message)` on
        /// completion. Does not pin a C++ worker thread.
        fn set_or_delete_profile_field_async(
            self: &ClientFfi,
            request_id: u64,
            key: &str,
            value_json: &str,
        );

        /// Discover the homeserver URL for a server name or Matrix ID.
        /// Accepts "matrix.org", "@user:matrix.org", or "https://matrix.org".
        /// Returns JSON: `{"base_url":"https://...","error":""}` on success or
        /// `{"base_url":"","error":"message"}` on failure.
        /// Blocks the calling thread — call only from a worker thread.
        fn discover_homeserver(self: &ClientFfi, server_name_or_mxid: &str) -> String;

        // ----- Spaces -----

        /// Returns the room IDs of all direct children declared by a space
        /// (via `m.space.child` state events). Only returns IDs of rooms the
        /// client is a member of (i.e. present in the room list).
        fn space_children(self: &ClientFfi, space_id: &str) -> Vec<String>;

        /// Like `space_children` but returns ALL child room IDs regardless of
        /// join/membership status — includes rooms the user has not joined.
        fn space_children_all(self: &ClientFfi, space_id: &str) -> Vec<String>;

        /// Fetch the MSC3266 room preview for a single unjoined space child.
        /// Returns a JSON-serialised `RoomSummaryJson`, or an empty string on
        /// failure (timeout after 30 s, server error, or stop signal).
        fn get_space_child_summary(self: &ClientFfi, space_id: &str, room_id: &str) -> String;

        /// Async counterpart of `get_space_child_summary`. Spawns the fetch on
        /// the tokio runtime and fires `on_space_child_summary_ready(
        /// request_id, summary_json)` on completion. Does not pin a thread.
        fn get_space_child_summary_async(
            self: &ClientFfi,
            request_id: u64,
            space_id: &str,
            room_id: &str,
        );

        /// Abort every still-running `get_space_child_summary_async` fetch
        /// registered under `space_id`. Used when the user navigates away from
        /// a space so its still-pending unjoined-room preview fetches don't
        /// keep running.
        fn cancel_space_summaries(self: &ClientFfi, space_id: &str);

        /// True iff the current user's power level meets the requirement for
        /// sending m.space.child in this space. Cached read — no network
        /// round-trip. Used to gate drag-drop/add-remove UI affordances.
        fn can_edit_space_children(self: &ClientFfi, space_id: &str) -> bool;

        /// Add `room_id` as a child of `space_id` (m.space.child state event,
        /// state_key = room_id, non-empty via). Non-blocking; spawns on the
        /// tokio runtime; result delivered via
        /// on_room_action_complete(request_id, ok, "", message).
        fn add_room_to_space_async(
            self: &ClientFfi,
            request_id: u64,
            space_id: &str,
            room_id: &str,
            via: &Vec<String>,
        );

        /// Remove `room_id` as a child of `space_id` (m.space.child state
        /// event, state_key = room_id, empty via — per spec this invalidates
        /// the child). Non-blocking; result delivered via
        /// on_room_action_complete(request_id, ok, "", message).
        fn remove_room_from_space_async(
            self: &ClientFfi,
            request_id: u64,
            space_id: &str,
            room_id: &str,
        );

        /// Async counterpart of `get_server_info`. Spawns the fetch on the
        /// tokio runtime and fires `on_server_info_ready(request_id, info)`
        /// on completion. Does not pin a thread.
        fn get_server_info_async(self: &ClientFfi, request_id: u64);

        /// Async counterpart of `media_preview_config`. Spawns the cache read
        /// on the tokio runtime and fires
        /// `on_media_preview_config_ready(request_id, config_json)` on
        /// completion. Does not pin a C++ worker thread.
        fn media_preview_config_async(self: &ClientFfi, request_id: u64);

        /// Async counterpart of `room_media_preview_override`. Spawns the
        /// cache read on the tokio runtime and fires
        /// `on_room_preview_override_ready(request_id, override_json)` on
        /// completion. Does not pin a C++ worker thread.
        fn room_media_preview_override_async(self: &ClientFfi, request_id: u64, room_id: &str);

        /// Fetch the room's current encryption/join_rules/guest_access/
        /// history_visibility state via a direct GET /state request,
        /// bypassing the local sync cache. Spawns on the tokio runtime and
        /// fires `on_room_security_state_ready(request_id, state)` on
        /// completion. Does not pin a C++ worker thread.
        fn fetch_room_security_state_async(self: &ClientFfi, request_id: u64, room_id: &str);

        // ----- Recovery / key backup (Step 6) -----

        /// Returns true when this device is missing the cross-signing /
        /// backup secrets that already exist on the server. The UI should
        /// surface a "Verify this device" banner when this is true.
        fn needs_recovery(self: &ClientFfi) -> bool;

        /// Returns the current recovery state as a u8:
        /// 0 = Unknown, 1 = Disabled, 2 = Enabled, 3 = Incomplete.
        fn recovery_state(self: &ClientFfi) -> u8;

        /// Whether a cross-signing identity already exists for our user
        /// (local crypto-store read, no network). Distinguishes a pristine
        /// account from one whose identity was set up on another device.
        fn own_identity_exists(self: &ClientFfi) -> bool;

        /// Whether this device is currently cross-signed / verified
        /// (synchronous local read of the verification state).
        fn device_verified(self: &ClientFfi) -> bool;

        /// Whether the cross-signing PRIVATE keys are present locally (this
        /// device bootstrapped the identity, or has recovered it). Unlike
        /// `device_verified()` this does not depend on the verification state
        /// having settled, so the UI can reliably tell a fresh first device
        /// (keys present → Fresh setup) from a foreign identity synced from
        /// another device (keys absent → Recover).
        fn have_cross_signing_keys(self: &ClientFfi) -> bool;

        /// Whether another of our devices (cross-signed by our identity) can
        /// confirm this one via emoji verification. Runs the initial keys
        /// query itself; blocks on the network.
        fn has_devices_to_verify_against(self: &ClientFfi) -> bool;

        /// Unlock the server-side secret storage with a recovery key or
        /// passphrase, import the cross-signing private keys + backup
        /// decryption key into this device, and start downloading historical
        /// room keys. Returns once the SDK reports a steady-state backup, or
        /// with an error if the key is wrong / no secret storage exists.
        fn recover(self: &ClientFfi, key_or_passphrase: &str) -> OpResult;

        /// Bootstrap cross-signing and key backup for a fresh account.
        /// Empty `passphrase` → generate a random recovery key.
        /// Non-empty → derive key from passphrase (reported key is "").
        /// Progress events fire via `on_enable_recovery_progress` before return.
        /// If the server already has a key backup this device can't use,
        /// nothing is deleted: progress step 7 fires and the result message is
        /// `backup_exists`; retry with `replace_existing_backup = true` once
        /// the user confirmed.
        fn enable_recovery(
            self: &ClientFfi,
            passphrase: &str,
            replace_existing_backup: bool,
        ) -> OpResult;

        /// Turn recovery off: delete the server-side key backup, clear secret
        /// storage and mark backup as not to be re-enabled automatically.
        /// Blocks — worker thread.
        fn disable_recovery(self: &ClientFfi) -> OpResult;

        /// Whether the user turned key backup off for the account from any
        /// client (`m.key_backup` / `m.org.matrix.custom.backup_disabled`,
        /// read from the server): 0 = no, 1 = yes, 2 = couldn't tell.
        /// Blocks — worker thread.
        fn backup_disabled_by_user(self: &ClientFfi) -> u8;

        /// Current snapshot of the backup state and import counters.
        fn backup_state(self: &ClientFfi) -> BackupProgress;

        /// Export all Megolm room keys to a passphrase-encrypted file at
        /// `path` (standard Matrix key-export format). Blocks — worker thread.
        fn export_room_keys(self: &ClientFfi, path: &str, passphrase: &str) -> OpResult;

        /// Import Megolm room keys from the passphrase-encrypted file at
        /// `path` (standard Matrix key-export format). Blocks — worker thread.
        fn import_room_keys(self: &ClientFfi, path: &str, passphrase: &str) -> OpResult;

        /// Begin resetting the user's cross-signing identity (Element's "Reset
        /// cryptographic identity"). Uploads a fresh cross-signing identity;
        /// on OAuth/OIDC servers the user must approve in a browser. Returns
        /// quickly: if `needs_approval` is set, open `approval_url` and await
        /// the `on_crypto_reset_result` callback (the SDK polls in the
        /// background, so this does NOT block). Destructive — other sessions
        /// and contacts must re-verify afterward.
        fn begin_reset_crypto_identity(self: &mut ClientFfi) -> CryptoResetBegin;

        /// Abort an in-progress cross-signing reset started by
        /// `begin_reset_crypto_identity` (before `on_crypto_reset_result`
        /// fires). No-op when no reset is pending.
        fn cancel_reset_crypto_identity(self: &mut ClientFfi);

        // ----- SAS device verification -----

        /// Send an `m.key.verification.request` to-device event to every other
        /// device of the current user. On success `message` is the new flow id.
        /// When one accepts, `on_verification_request` fires with
        /// `incoming = false` and the UI should call `start_sas`.
        fn request_self_verification(self: &ClientFfi) -> OpResult;

        /// Request verification of another user's cross-signing identity,
        /// sent in the DM shared with them (created if missing). On success
        /// `message` is the flow id; `on_verification_request` fires with
        /// `incoming = false` once they accept. Blocks — worker thread.
        fn request_user_verification(self: &ClientFfi, user_id: &str) -> OpResult;

        /// Trust in `user_id`'s identity: 0 = unknown (no identity), 1 = not
        /// verified, 2 = verified, 3 = verified but reset since. Blocks —
        /// worker thread.
        fn get_user_trust(self: &ClientFfi, user_id: &str) -> u8;

        /// Accept `user_id`'s changed identity (pin the new one) after the
        /// identity-change warning. Blocks — worker thread.
        fn pin_user_identity(self: &ClientFfi, user_id: &str) -> OpResult;

        /// Withdraw verification of `user_id` whose identity changed after
        /// being verified; the new identity becomes pinned. Blocks — worker
        /// thread.
        fn withdraw_user_verification(self: &ClientFfi, user_id: &str) -> OpResult;

        /// Accept an incoming verification request identified by `flow_id`.
        /// Call after receiving `on_verification_request(incoming=true)`.
        fn accept_verification(self: &ClientFfi, flow_id: &str) -> OpResult;

        /// Start the SAS key-exchange on a ready request. The SDK will fire
        /// `on_sas_ready` with the SAS codes once both sides have exchanged keys.
        fn start_sas(self: &ClientFfi, flow_id: &str) -> OpResult;

        /// Confirm that the SAS codes shown on this device match the other device's
        /// display. Fires `on_verification_done` when both sides confirm.
        fn confirm_sas(self: &ClientFfi, flow_id: &str) -> OpResult;

        /// Cancel or decline a verification flow (e.g. SAS mismatch or user
        /// dismissed). Fires `on_verification_cancelled` on both sides.
        fn cancel_verification(self: &ClientFfi, flow_id: &str) -> OpResult;

        /// Return the SAS codes for `flow_id` after `on_sas_ready` has fired.
        /// Before the key exchange completes, `emojis` is empty and
        /// `decimals` is all zeros.
        fn get_sas(self: &ClientFfi, flow_id: &str) -> VerificationSas;

        // ----- Server pushers (Step 12) -----

        /// Register (or update) an HTTP pusher on the homeserver.
        /// `pushkey` uniquely identifies this pusher instance (e.g. sanitised
        /// Matrix user ID + hostname). `endpoint_url` is the push gateway URL
        /// provided by the UnifiedPush distributor.
        fn register_pusher(
            self: &ClientFfi,
            pushkey: &str,
            app_id: &str,
            app_display_name: &str,
            device_display_name: &str,
            endpoint_url: &str,
            lang: &str,
        ) -> OpResult;

        /// Remove a pusher from the homeserver by `pushkey` / `app_id`.
        fn remove_pusher(self: &ClientFfi, pushkey: &str, app_id: &str) -> OpResult;

        /// Hint that a push notification arrived for `room_id`. Requests a
        /// targeted sliding-sync subscription for that room (union with any
        /// already-open rooms) so the next sync cycle delivers fresh state
        /// before the regular sync loop catches up.
        fn hint_push_room(self: &ClientFfi, room_id: &str) -> OpResult;

        // ----- Per-room notification mode -----

        /// Return the effective notification mode for a room from the local
        /// push-rules cache. Returns "default" | "all" | "mentions" | "off".
        /// Blocks — call from a worker thread.
        fn get_room_notification_mode(self: &ClientFfi, room_id: &str) -> String;

        /// Set the per-room notification mode by writing push rules to the
        /// homeserver. `mode` must be "default" | "all" | "mentions" | "off".
        /// Fire-and-forget; errors are logged. Blocks — worker thread.
        fn set_room_notification_mode(self: &ClientFfi, room_id: &str, mode: &str);

        // ----- Global mention / @room / general-message / keyword controls -----

        /// Whether @-mentions of the current user notify (`.m.rule.is_user_mention`).
        /// Fails open (true) on error. Blocks — call from a worker thread.
        fn get_mentions_enabled(self: &ClientFfi) -> bool;

        /// Enable/disable @-mention notifications. Returns false on failure
        /// so the caller can revert its UI toggle. Blocks — worker thread.
        fn set_mentions_enabled(self: &ClientFfi, enabled: bool) -> bool;

        /// Whether `@room` mentions notify (`.m.rule.is_room_mention`).
        /// Fails open (true) on error. Blocks — call from a worker thread.
        fn get_room_mentions_enabled(self: &ClientFfi) -> bool;

        /// Enable/disable `@room` notifications. Returns false on failure.
        /// Blocks — worker thread.
        fn set_room_mentions_enabled(self: &ClientFfi, enabled: bool) -> bool;

        /// Global default notification mode for rooms with no per-room
        /// override: true = notify for every message, false = mentions/
        /// keywords only. Fails open (true) on error. Blocks — worker thread.
        fn get_default_notify_all_messages(self: &ClientFfi) -> bool;

        /// Sets the global default across all room categories (encrypted x
        /// one-to-one). Returns false if any category failed to update.
        /// Blocks — worker thread.
        fn set_default_notify_all_messages(self: &ClientFfi, all_messages: bool) -> bool;

        /// Whether any keyword rule is currently enabled — the master
        /// "Notify on keywords" toggle. Defaults to false (nothing to
        /// enable) rather than failing open. Blocks — worker thread.
        fn get_notify_on_keywords_enabled(self: &ClientFfi) -> bool;

        /// Enable/disable every existing keyword rule at once, without
        /// adding or removing any keyword. Returns false if any rule failed
        /// to update. Blocks — worker thread.
        fn set_notify_on_keywords_enabled(self: &ClientFfi, enabled: bool) -> bool;

        /// Currently enabled notification keywords, in server order.
        /// Blocks — call from a worker thread.
        fn get_notification_keywords(self: &ClientFfi) -> Vec<String>;

        /// Add a keyword-notification rule. Returns false on failure (e.g.
        /// server error). Blocks — worker thread.
        fn add_notification_keyword(self: &ClientFfi, keyword: &str) -> bool;

        /// Remove a keyword-notification rule. Returns false on failure.
        /// Blocks — worker thread.
        fn remove_notification_keyword(self: &ClientFfi, keyword: &str) -> bool;

        // ----- Per-room tags (favourite / low priority) -----

        /// Add or remove the `m.favourite` tag for a room. Setting it removes
        /// `m.lowpriority` if present (mutually exclusive). Fire-and-forget.
        /// Blocks — call from a worker thread.
        fn set_room_favourite(self: &ClientFfi, room_id: &str, value: bool);

        /// Add or remove the `m.lowpriority` tag for a room. Setting it removes
        /// `m.favourite` if present (mutually exclusive). Fire-and-forget.
        /// Blocks — call from a worker thread.
        fn set_room_low_priority(self: &ClientFfi, room_id: &str, value: bool);

        // ----- Session teardown -----

        fn logout(self: &mut ClientFfi) -> OpResult;

        // --- MatrixRTC calls ---
        // Always declared; bodies return an error when the `calls` feature is off.

        /// True iff the current user has permission to send
        /// `org.matrix.msc3401.call.member` state events in this room — the
        /// event that both starting and joining a MatrixRTC call requires.
        /// Reads cached power levels — no network round-trip. False on any
        /// uncertainty.
        fn can_start_call_in_room(self: &ClientFfi, room_id: &str) -> bool;

        /// Decline an incoming MatrixRTC invite: sends `m.rtc.decline`
        /// referencing `invite_event_id`. Non-blocking, no callback.
        fn rtc_decline_invite_async(self: &ClientFfi, room_id: &str, invite_event_id: &str);
        fn can_join_call_in_room(self: &ClientFfi, room_id: &str) -> bool;

        /// Start a MatrixRTC call in `room_id` / `slot_id`. Returns at once with
        /// the new call's session id (an error when not logged in); the call is
        /// set up on the runtime, after the previous one has fully left, and
        /// its failure arrives as `on_rtc_session_ended` with a reason that
        /// starts with `start_failed:`. Mute requests made meanwhile apply
        /// when the call is up. `slot_id` is typically `"call#default"`.
        fn rtc_start_call(
            self: &mut ClientFfi,
            room_id: &str,
            slot_id: &str,
            audio_only: bool,
        ) -> RtcStartResult;

        /// Gracefully leave the active call and release its resources, without
        /// waiting: the leave events go out on the runtime, and the next
        /// `rtc_start_call` waits for them. No-op when no call is active or
        /// when the `calls` feature is disabled.
        fn rtc_end_call(self: &mut ClientFfi);

        /// Like `rtc_end_call`, but returns once the leave has gone out and the
        /// SFU connections are closed (a few seconds at most). For callers that
        /// tear the client down right after.
        fn rtc_end_call_wait(self: &mut ClientFfi);

        /// Mute or unmute the local audio track. The track stays published but
        /// delivers silence when muted. No-op when no call is active.
        fn rtc_set_audio_muted(self: &ClientFfi, muted: bool);

        /// Whether this process can render the 3D call world. When true, new
        /// call memberships advertise the `dev.tesseract.world.v1` capability.
        /// Process-wide; call it before joining a call.
        fn rtc_set_world_available(self: &ClientFfi, available: bool);

        /// Mute or unmute the local video track. No-op when no call is active.
        fn rtc_set_video_muted(self: &ClientFfi, muted: bool);

        /// Offer a 3D call world pose frame to the live call. No-op when no call
        /// is active.
        fn rtc_send_world_frame(self: &ClientFfi, payload: &[u8]);

        /// Inject a raw I420 video frame into the live session. No-op when no
        /// call is active.
        fn rtc_push_video_frame_i420(
            self: &ClientFfi,
            y: &[u8],
            u: &[u8],
            v: &[u8],
            width: u32,
            height: u32,
            stride_y: u32,
            stride_u: u32,
            stride_v: u32,
        );

        /// Start publishing a local screen share track. No-op when no call is active.
        fn rtc_start_screen_share(self: &ClientFfi) -> OpResult;

        /// Stop the local screen share track. No-op when no call is active.
        fn rtc_stop_screen_share(self: &ClientFfi);

        /// Inject a raw I420 screen frame into the live session. No-op when no call active.
        fn rtc_push_screen_frame_i420(
            self: &ClientFfi,
            y: &[u8],
            u: &[u8],
            v: &[u8],
            width: u32,
            height: u32,
            stride_y: u32,
            stride_u: u32,
            stride_v: u32,
        );
    }
}

// cxx-bridge shared structs cannot use `#[derive(Clone)]`, but the sync
// watcher in `client::sync` needs to clone `RoomInfo` out of a cache when
// emitting the room-list snapshot to the UI. All fields are `String` / `bool`
// / `u64` — the field-by-field copy below has the same semantics as a derived
// `Clone`.
impl Clone for ffi::RoomInfo {
    fn clone(&self) -> Self {
        Self {
            id: self.id.clone(),
            name: self.name.clone(),
            topic: self.topic.clone(),
            topic_html: self.topic_html.clone(),
            language: self.language.clone(),
            notification_count: self.notification_count,
            highlight_count: self.highlight_count,
            unread_count: self.unread_count,
            muted: self.muted,
            is_direct: self.is_direct,
            avatar_url: self.avatar_url.clone(),
            dm_avatar_url: self.dm_avatar_url.clone(),
            dm_counterpart_user_id: self.dm_counterpart_user_id.clone(),
            last_message_body: self.last_message_body.clone(),
            last_message_sender_name: self.last_message_sender_name.clone(),
            last_message_kind: self.last_message_kind.clone(),
            last_message_sticker_url: self.last_message_sticker_url.clone(),
            last_message_thumbnail_url: self.last_message_thumbnail_url.clone(),
            last_activity_ts: self.last_activity_ts,
            is_space: self.is_space,
            space_children_summary: self.space_children_summary.clone(),
            is_call_room: self.is_call_room,
            is_favorite: self.is_favorite,
            is_low_priority: self.is_low_priority,
            is_encrypted: self.is_encrypted,
            has_active_call: self.has_active_call,
            call_members: self.call_members.clone(),
            call_intent: self.call_intent.clone(),
            is_bridged: self.is_bridged,
            bridge_network_name: self.bridge_network_name.clone(),
            bridge_network_avatar_url: self.bridge_network_avatar_url.clone(),
            bridge_capabilities: self.bridge_capabilities,
            history_visibility: self.history_visibility.clone(),
            join_rule: self.join_rule.clone(),
            guest_access: self.guest_access,
            pinned_events: self.pinned_events.clone(),
            canonical_alias: self.canonical_alias.clone(),
            predecessor_room_id: self.predecessor_room_id.clone(),
            predecessor_via: self.predecessor_via.clone(),
            successor_room_id: self.successor_room_id.clone(),
            successor_reason: self.successor_reason.clone(),
            successor_via: self.successor_via.clone(),
            successor_joined: self.successor_joined,
        }
    }
}

// PinnedEvent is held inside `RoomInfo.pinned_events: Vec<PinnedEvent>`, so
// it must implement Clone for the RoomInfo Clone impl above to compile.
impl Clone for ffi::PinnedEvent {
    fn clone(&self) -> Self {
        Self {
            event_id: self.event_id.clone(),
            sender_name: self.sender_name.clone(),
            body_preview: self.body_preview.clone(),
            timestamp: self.timestamp,
        }
    }
}

// ---------------------------------------------------------------------------
// MatrixRTC bridge sink
//
// Implements `RtcEventSink` by forwarding call events to C++ through the
// same `EventHandlerBridge` used by all other SDK callbacks.
// ---------------------------------------------------------------------------

pub(crate) struct RtcCxxBridgeSink {
    pub(crate) handler: std::sync::Arc<parking_lot::Mutex<super::client::SendHandler>>,
}

impl super::client::rtc::RtcEventSink for RtcCxxBridgeSink {
    fn on_invitation(
        &self,
        room_id: &str,
        slot_id: &str,
        caller_user_id: &str,
        call_intent: &str,
        lifetime_ms: u64,
        notification_event_id: &str,
    ) {
        let g = self.handler.lock();
        g.on_rtc_invitation(
            room_id,
            slot_id,
            caller_user_id,
            call_intent,
            lifetime_ms,
            notification_event_id,
        );
    }

    fn on_participant_joined(&self, session_id: u64, info: super::client::rtc::RtcParticipantInfo) {
        let g = self.handler.lock();
        g.on_rtc_participant_joined(
            session_id,
            &ffi::RtcParticipantInfo {
                participant_id: info.participant_id,
                user_id: info.user_id,
                device_id: info.device_id,
                is_audio_muted: info.is_audio_muted,
                is_video_muted: info.is_video_muted,
                is_screen_sharing: info.is_screen_sharing,
                is_unverified: info.is_unverified,
                hears_us: info.hears_us,
                world_capable: info.world_capable,
                is_local: info.is_local,
            },
        );
    }

    fn on_participant_left(&self, session_id: u64, participant_id: &str) {
        let g = self.handler.lock();
        g.on_rtc_participant_left(session_id, participant_id);
    }

    fn on_participant_updated(
        &self,
        session_id: u64,
        info: super::client::rtc::RtcParticipantInfo,
    ) {
        let g = self.handler.lock();
        g.on_rtc_participant_updated(
            session_id,
            &ffi::RtcParticipantInfo {
                participant_id: info.participant_id,
                user_id: info.user_id,
                device_id: info.device_id,
                is_audio_muted: info.is_audio_muted,
                is_video_muted: info.is_video_muted,
                is_screen_sharing: info.is_screen_sharing,
                is_unverified: info.is_unverified,
                hears_us: info.hears_us,
                world_capable: info.world_capable,
                is_local: info.is_local,
            },
        );
    }

    fn on_session_ended(&self, session_id: u64, reason: &str) {
        let g = self.handler.lock();
        g.on_rtc_session_ended(session_id, reason);
    }

    fn on_video_frame(
        &self,
        session_id: u64,
        participant_id: &str,
        width: u32,
        height: u32,
        rgba: Vec<u8>,
    ) {
        let g = self.handler.lock();
        g.on_rtc_video_frame(session_id, participant_id, width, height, &rgba);
    }

    #[cfg(any(feature = "world", test))]
    fn on_world_frame(&self, session_id: u64, participant_id: &str, payload: &[u8]) {
        let g = self.handler.lock();
        g.on_rtc_world_frame(session_id, participant_id, payload);
    }

    fn on_screen_frame(
        &self,
        session_id: u64,
        participant_id: &str,
        width: u32,
        height: u32,
        rgba: Vec<u8>,
    ) {
        let g = self.handler.lock();
        g.on_rtc_screen_frame(session_id, participant_id, width, height, &rgba);
    }

    fn on_audio_frame(
        &self,
        session_id: u64,
        participant_id: &str,
        samples: &[i16],
        sample_rate: u32,
        num_channels: u32,
    ) {
        let g = self.handler.lock();
        g.on_rtc_audio_frame(
            session_id,
            participant_id,
            samples,
            sample_rate,
            num_channels,
        );
    }
}

#[cfg(test)]
mod matrix_id_tests {
    use super::is_valid_matrix_id;

    #[test]
    fn accepts_well_formed_ids() {
        assert!(is_valid_matrix_id(b'@', "@bob:example.org"));
        assert!(is_valid_matrix_id(b'#', "#room:example.org"));
        assert!(is_valid_matrix_id(b'!', "!abc:example.org"));
        assert!(is_valid_matrix_id(b'$', "$eventid"));
    }

    #[test]
    fn rejects_malformed_ids() {
        assert!(!is_valid_matrix_id(b'@', "bob:example.org"));
        assert!(!is_valid_matrix_id(b'@', "@bob"));
        assert!(!is_valid_matrix_id(b'@', "@bob :example.org"));
        assert!(!is_valid_matrix_id(b'#', "@bob:example.org"));
        assert!(!is_valid_matrix_id(b'?', "?x:example.org"));
    }
}
