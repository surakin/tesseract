#![recursion_limit = "256"]
#![cfg_attr(test, allow(dead_code))] // production-only code is cfg(not(test)); the non-test build checks dead code

// Route every allocation (Rust and, via unprefixed interposition, the C++
// side) through jemalloc on Linux. Gated on TESSERACT_ENABLE_JEMALLOC in the
// root CMakeLists.txt; the dependency is Linux-only, hence the target guard.
#[cfg(all(feature = "jemalloc", target_os = "linux"))]
#[global_allocator]
static GLOBAL: tikv_jemallocator::Jemalloc = tikv_jemallocator::Jemalloc;

mod avatar_image;
mod bot_commands;
mod client;
#[cfg(feature = "crash_handler")]
mod crash_reporter;
mod event_json;
mod highlight;
mod html_sanitize;
mod image_packs;
mod jxl;
mod log_rate_limit;
mod maps_link;
mod markdown;
mod matrix_uri;
mod media_preview;
mod media_type_check;
mod msc;
mod net_guard;
mod net_proxy;
mod oauth;
#[cfg(feature = "legacy_login")]
mod password_login;
mod private_fs;
mod recent_emoji;
#[cfg(feature = "request_log")]
mod request_log;
#[cfg(feature = "legacy_login")]
mod sso_login;
// Without the feature the call sites stay, as no-ops.
#[cfg(not(feature = "request_log"))]
mod request_log {
    pub(crate) fn note(_msg: impl AsRef<str>) {}
}
mod text_utils;
mod upsert_media_store;
mod url_preview;
mod waveform;
mod waveform_store;
mod webp_anim;
#[cfg(any(feature = "world", test))]
mod world_bundle;

// Production cxx bridge — skipped during `cargo test` to avoid needing C++ linked.
// Tests use the pure-Rust stub module below instead.
#[cfg(not(test))]
mod bridge;
#[cfg(not(test))]
pub use bridge::ffi;

/// Pure-Rust stubs that mirror the cxx-generated shapes, compiled only during
/// `cargo test`. They let unit tests run without a C++ toolchain.
#[cfg(test)]
pub mod ffi {
    #[derive(Debug, PartialEq, Default)]
    pub struct MarkdownFfiResult {
        pub formatted_body: String,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct RtcParticipantInfo {
        pub participant_id: String,
        pub user_id: String,
        pub device_id: String,
        pub is_audio_muted: bool,
        pub is_video_muted: bool,
        pub is_screen_sharing: bool,
        pub world_capable: bool,
        pub is_local: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct InviteInfo {
        pub room_id: String,
        pub room_name: String,
        pub room_avatar_url: String,
        pub room_topic: String,
        pub is_direct: bool,
        pub inviter_user_id: String,
        pub inviter_display_name: String,
        pub inviter_avatar_url: String,
        pub invited_at_ts: u64,
        pub reason: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct KnockedRoomInfo {
        pub room_id: String,
        pub room_name: String,
        pub room_avatar_url: String,
        pub room_topic: String,
        pub knocked_at_ts: u64,
        pub reason: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct KnockRequestInfo {
        pub room_id: String,
        pub user_id: String,
        pub display_name: String,
        pub avatar_url: String,
        pub reason: String,
        pub timestamp_ts: u64,
    }

    #[derive(Debug, PartialEq, Default, Clone, Copy)]
    pub struct BridgeCapabilities {
        pub threads: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct RoomInfo {
        pub id: String,
        pub name: String,
        pub topic: String,
        pub topic_html: String,
        pub language: String,
        pub notification_count: u64,
        pub highlight_count: u64,
        pub unread_count: u64,
        pub muted: bool,
        pub is_direct: bool,
        pub avatar_url: String,
        pub dm_avatar_url: String,
        pub dm_counterpart_user_id: String,
        pub last_message_body: String,
        pub last_message_sender_name: String,
        pub last_message_kind: String,
        pub last_message_sticker_url: String,
        pub last_message_thumbnail_url: String,
        pub last_activity_ts: u64,
        pub is_space: bool,
        /// Stable, sorted, \x01-joined summary of this room's current
        /// m.space.child children (only ever non-empty when is_space) — see
        /// room_list_fingerprint's doc comment in client/mod.rs for why this
        /// exists: adding/removing a space child is a state change on the
        /// SPACE's own room, not the child's, so none of this room's other
        /// fields change when it happens. Not consumed on the C++ side
        /// (space_children()/space_children_all() remain the real data
        /// source there) — this exists purely so the fingerprint notices.
        pub space_children_summary: String,
        pub is_call_room: bool,
        pub is_favorite: bool,
        pub is_low_priority: bool,
        pub is_encrypted: bool,
        pub has_active_call: bool,
        pub call_members: Vec<String>,
        pub call_intent: String,
        pub history_visibility: String,
        pub join_rule: String,
        pub guest_access: bool,
        pub pinned_events: Vec<PinnedEvent>,
        pub canonical_alias: String,
        pub predecessor_room_id: String,
        pub predecessor_via: Vec<String>,
        pub successor_room_id: String,
        pub successor_reason: String,
        pub successor_via: Vec<String>,
        pub successor_joined: bool,
        pub is_bridged: bool,
        pub bridge_network_name: String,
        pub bridge_network_avatar_url: String,
        pub bridge_capabilities: BridgeCapabilities,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct PinnedEvent {
        pub event_id: String,
        pub sender_name: String,
        pub body_preview: String,
        pub timestamp: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct HighlightSpan {
        pub text: String,
        pub r: u8,
        pub g: u8,
        pub b: u8,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ReactionGroup {
        pub key: String,
        pub count: u64,
        pub reacted_by_me: bool,
        pub source_url: String,
        pub senders: Vec<String>,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct PollAnswerFfi {
        pub id: String,
        pub text: String,
        pub votes: u32,
        pub mine: bool,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct UrlPreviewFfi {
        pub matched_url: String,
        pub title: String,
        pub description: String,
        pub canonical_url: String,
        pub image_url: String,
        pub image_encrypted_json: String,
        pub image_width: u64,
        pub image_height: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ReadReceipt {
        pub user_id: String,
        pub display_name: String,
        pub avatar_url: String,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct GalleryItemFfi {
        pub itemtype: String,
        pub body: String,
        pub source_url: String,
        pub source_encrypted_json: String,
        pub thumbnail_url: String,
        pub thumbnail_encrypted_json: String,
        pub width: u64,
        pub height: u64,
        pub mime: String,
        pub filename: String,
        pub file_size: u64,
        pub duration_ms: u64,
        pub waveform: Vec<u16>,
        pub blurhash: String,
        pub animated: bool,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct GalleryItemOutFfi {
        pub kind: String,
        pub bytes: Vec<u8>,
        pub mime_type: String,
        pub filename: String,
        pub width: u32,
        pub height: u32,
        pub is_animated: bool,
        pub thumbnail_bytes: Vec<u8>,
        pub thumb_width: u32,
        pub thumb_height: u32,
        pub duration_ms: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct RoomMember {
        pub user_id: String,
        pub display_name: String,
        pub avatar_url: String,
    }

    #[derive(Debug, Clone, Default)]
    pub struct BannedMember {
        pub user_id: String,
        pub display_name: String,
        pub avatar_url: String,
        pub reason: String,
        pub banned_by: String,
        pub can_unban: bool,
    }

    #[derive(Debug, Clone, Default)]
    pub struct BannedMemberList {
        pub members: Vec<BannedMember>,
        pub complete: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct UserProfile {
        pub exists: bool,
        pub user_id: String,
        pub display_name: String,
        pub avatar_url: String,
        pub pronouns: String,
        pub tz: String,
        pub biography: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct TimelineEvent {
        pub event_id: String,
        pub room_id: String,
        pub sender: String,
        pub sender_name: String,
        pub sender_name_ambiguous: bool,
        pub sender_avatar_url: String,
        pub body: String,
        pub timestamp: u64,
        pub msg_type: String,
        pub source_url: String,
        pub source_encrypted_json: String,
        pub width: u64,
        pub height: u64,
        pub file_url: String,
        pub file_encrypted_json: String,
        pub file_name: String,
        pub file_size: u64,
        pub file_filename: String,
        pub image_filename: String,
        pub image_mime: String,
        pub file_mime: String,
        pub audio_url: String,
        pub audio_encrypted_json: String,
        pub audio_duration_ms: u64,
        pub audio_waveform: Vec<u16>,
        pub audio_mime: String,
        pub video_thumbnail_url: String,
        pub video_thumbnail_encrypted_json: String,
        pub image_thumbnail_url: String,
        pub image_thumbnail_encrypted_json: String,
        pub video_duration_ms: u64,
        pub video_mime: String,
        pub video_autoplay: bool,
        pub video_loop: bool,
        pub video_no_audio: bool,
        pub video_hide_controls: bool,
        pub video_gif: bool,
        pub bundled_url_previews: Vec<UrlPreviewFfi>,
        pub bundled_url_previews_present: bool,
        pub reactions: Vec<ReactionGroup>,
        pub read_receipts: Vec<ReadReceipt>,
        pub in_reply_to_id: String,
        pub in_reply_to_sender_name: String,
        pub in_reply_to_body: String,
        pub in_reply_to_formatted_body: String,
        pub in_reply_to_deleted: bool,
        pub in_reply_to_image_url: String,
        pub in_reply_to_image_encrypted_json: String,
        pub is_edited: bool,
        pub formatted_body: String,
        pub blurhash: String,
        pub sticker_info_json: String,
        pub image_animated: bool,
        pub pending_state: String,
        pub pending_error: String,
        pub pending_recoverable: bool,
        pub pending_txn_id: String,
        pub pending_error_users: Vec<String>,
        pub location_lat: f64,
        pub location_lon: f64,
        pub location_description: String,
        pub location_live_share: bool,
        pub location_live: bool,
        pub location_live_expires_ms: u64,
        pub location_updated_ms: u64,
        pub location_awaiting_fix: bool,
        pub poll_answers: Vec<PollAnswerFfi>,
        pub poll_max_selections: u32,
        pub poll_ended: bool,
        pub poll_results_visible: bool,
        pub poll_total_votes: u32,
        pub thread_root_id: String,
        pub is_thread_root: bool,
        pub thread_reply_count: u64,
        pub thread_latest_sender_name: String,
        pub thread_latest_body: String,
        pub thread_latest_ts: u64,
        pub membership_action: String,
        pub membership_target_user_id: String,
        pub membership_target_name: String,
        pub membership_target_old_name: String,
        pub membership_target_avatar_url: String,
        pub membership_reason: String,
        pub room_name_new: String,
        pub room_name_old: String,
        pub replacement_room_id: String,
        pub gallery_items: Vec<GalleryItemFfi>,
        pub forwarded: bool,
        pub forwarded_sender: String,
        pub forwarded_sender_name: String,
        pub forwarded_room_id: String,
        pub forwarded_event_id: String,
        pub forwarded_origin_ts: i64,
        /// MSC4391 invocation carried by the message (empty when none) and its
        /// `arguments` object as JSON.
        pub bot_command: String,
        pub bot_command_arguments_json: String,
        pub profile_id: String,
        pub profile_name: String,
        pub profile_avatar_set: bool,
        pub profile_avatar_url: String,
        pub profile_avatar_encrypted_json: String,
        pub state_type: String,
        pub state_key: String,
        pub state_change: String,
        pub state_params: Vec<String>,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct OpResult {
        pub ok: bool,
        pub message: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct RtcStartResult {
        pub ok: bool,
        pub message: String,
        pub session_id: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct UpdateResult {
        pub has_update: bool,
        pub version: String,
        pub url: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ServerListEntryFfi {
        pub name: String,
        pub client_domain: String,
        pub homepage: String,
        pub description: String,
        pub jurisdiction: String,
        pub languages: Vec<String>,
        pub software: String,
        pub reg_method: String,
        pub reg_link: String,
        pub rules: String,
        pub privacy: String,
        pub longstanding: bool,
        pub online: bool,
        pub is_public: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ServerListFfi {
        pub entries: Vec<ServerListEntryFfi>,
        pub ok: bool,
        pub from_cache: bool,
        pub source_name: String,
        pub source_url: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct PaginateResult {
        pub ok: bool,
        pub message: String,
        pub reached_start: bool,
        pub reached_end: bool,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct RoomExportOptionsFfi {
        pub out_path: String,
        pub format: String,
        pub include_images: bool,
        pub zip_output: bool,
        pub stop_at_ts_ms: u64,
        pub window_events: u32,
        pub labels: Vec<String>,
        pub resume_from_event_id: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct RoomExportProgressFfi {
        pub request_id: u64,
        pub room_id: String,
        pub events_written: u64,
        pub bytes_written: u64,
        pub oldest_ts_ms: u64,
        pub newest_ts_ms: u64,
        pub room_created_ts_ms: u64,
        pub stop_at_ts_ms: u64,
        pub images_downloaded: u64,
        pub images_skipped: u64,
        pub images_failed: u64,
        pub reached_start: bool,
        pub finalizing: bool,
        pub assembly_done: u64,
        pub assembly_total: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct RoomExportCheckpointFfi {
        pub exists: bool,
        pub room_id: String,
        pub out_path: String,
        pub format: String,
        pub oldest_event_id: String,
        pub oldest_ts_ms: u64,
        pub events_written: u64,
        pub updated_at_secs: i64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct OAuthBegin {
        pub ok: bool,
        pub message: String,
        pub auth_url: String,
        pub redirect_uri: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct BackupProgress {
        pub state: u8,
        pub imported_keys: u64,
        pub total_keys: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ImagePackFfi {
        pub id: String,
        pub display_name: String,
        pub avatar_url: String,
        pub attribution: String,
        pub usage_mask: u8,
        pub source_kind: String,
        pub source_room: String,
        pub source_state_key: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ImageEntryFfi {
        pub pack_id: String,
        pub shortcode: String,
        pub url: String,
        pub body: String,
        pub info_json: String,
        pub usage_mask: u8,
        pub favorite: bool,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct PackImageInputFfi {
        pub shortcode: String,
        pub url: String,
        pub body: String,
        pub info_json: String,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct CommandParameterFfi {
        pub key: String,
        pub schema_json: String,
        pub description_text: String,
        pub optional: bool,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct CommandDescriptionFfi {
        pub command: String,
        pub sender: String,
        pub sender_display_name: String,
        pub state_key: String,
        pub room_id: String,
        pub parameters: Vec<CommandParameterFfi>,
        pub description_text: String,
        pub valid: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct DeviceFfi {
        pub device_id: String,
        pub display_name: String,
        pub last_seen_ip: String,
        pub last_seen_ts: u64,
        pub verification_state: u8,
        pub is_current: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct PresenceFfi {
        pub user_id: String,
        pub state: u8,
        pub last_active_ts: u64,
        pub currently_active: bool,
        pub status_msg: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct DeleteDeviceBegin {
        pub ok: bool,
        pub message: String,
        pub needs_uia: bool,
        pub fallback_url: String,
        pub session: String,
        pub needs_password: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct MediaPreviewConfigFfi {
        pub media_previews: u8,
        pub invite_avatars: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct MediaPreviewOverrideFfi {
        pub has_media_previews: bool,
        pub media_previews: u8,
        pub join_rule: String,
    }

    #[derive(Debug, PartialEq, Default, Clone, Copy)]
    pub struct RoomPowerLevelsFfi {
        pub default_role: i64,
        pub send_messages: i64,
        pub invite_users: i64,
        pub change_settings: i64,
        pub kick_users: i64,
        pub ban_users: i64,
        pub remove_messages: i64,
        pub notify_everyone: i64,
        pub change_permissions: i64,
        pub start_calls: i64,
        pub join_calls: i64,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct RoomCreateOptionsFfi {
        pub name: String,
        pub topic: String,
        pub room_alias_local_part: String,
        pub visibility: String,
        pub encrypted: bool,
        pub is_space: bool,
        pub is_call_room: bool,
        pub invite: Vec<String>,
        pub invite_reason: String,
    }

    #[derive(Debug, PartialEq, Default, Clone, Copy)]
    pub struct RoomOwnPowerLevelFfi {
        pub level: i64,
        pub has_explicit_override: bool,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct FullyReadMarkerFfi {
        pub event_id: String,
        pub ts_ms: u64,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct RoomSecurityStateFfi {
        pub is_encrypted: bool,
        pub join_rule: String,
        pub guest_access: bool,
        pub history_visibility: String,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct SpecVersionFfi {
        pub major: u32,
        pub minor: u32,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ServerInfoFfi {
        pub ok: bool,
        pub homeserver_url: String,
        pub spec_versions: Vec<SpecVersionFfi>,
        pub supports_msc3030: bool,
        pub can_change_password: bool,
        pub can_set_displayname: bool,
        pub can_set_avatar: bool,
        pub supports_profile_fields: bool,
        pub profile_fields_enabled: bool,
        pub preview_url_enabled: bool,
        pub supports_qr_grant: bool,
        pub supports_calls: bool,
        pub default_room_version: String,
        pub profile_fields_stable: bool,
        pub supports_invite_reason: bool,
        pub supports_mutual_rooms: bool,
        pub server_name: String,
        pub server_version: String,
        pub upload_size_limit: u64,
        pub login_flows: Vec<String>,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct ThreadInfo {
        pub root_event_id: String,
        pub root_sender_name: String,
        pub root_body: String,
        pub root_timestamp: u64,
        pub latest_event_id: String,
        pub latest_sender_name: String,
        pub latest_body: String,
        pub latest_timestamp: u64,
        pub num_replies: u64,
        pub unread: bool,
        pub mentions_me: bool,
        pub subscribed: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct MatrixLinkResult {
        pub kind: u8,
        pub primary: String,
        pub event_id: String,
        pub via: Vec<String>,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct UrlSpan {
        pub start: usize,
        pub end: usize,
        pub url: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct MapsLinkResult {
        pub matched: bool,
        pub needs_resolve: bool,
        pub lat: f64,
        pub lon: f64,
        pub shortlink_url: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct QrGrantBitmap {
        pub ok: bool,
        pub message: String,
        pub pixels: Vec<u8>,
        pub side: u32,
        pub pending: bool,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct QrGrantAuth {
        pub ok: bool,
        pub message: String,
        pub verification_uri: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct QrWaitStep {
        pub pending: bool,
        pub ok: bool,
        pub message: String,
        pub verification_uri: String,
    }

    #[derive(Debug, PartialEq, Default)]
    pub struct OAuthWaitStep {
        pub pending: bool,
        pub ok: bool,
        pub message: String,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct VerificationEmoji {
        pub symbol: String,
        pub description: String,
    }

    #[derive(Debug, PartialEq, Default, Clone)]
    pub struct VerificationSas {
        pub emojis: Vec<VerificationEmoji>,
        pub decimals: [u16; 3],
    }

    pub struct EventHandlerBridge;
    impl EventHandlerBridge {
        pub fn on_timeline_reset(&self, _room_id: &str, _snapshot: &Vec<TimelineEvent>) {}
        pub fn on_message_inserted(&self, _room_id: &str, _index: u64, _event: &TimelineEvent) {}
        pub fn on_message_updated(&self, _room_id: &str, _index: u64, _event: &TimelineEvent) {}
        pub fn on_message_removed(&self, _room_id: &str, _index: u64) {}
        pub fn on_thread_reset(
            &self,
            _room_id: &str,
            _thread_root: &str,
            _snapshot: &Vec<TimelineEvent>,
        ) {
        }
        pub fn on_thread_inserted(
            &self,
            _room_id: &str,
            _thread_root: &str,
            _index: u64,
            _event: &TimelineEvent,
        ) {
        }
        pub fn on_thread_updated(
            &self,
            _room_id: &str,
            _thread_root: &str,
            _index: u64,
            _event: &TimelineEvent,
        ) {
        }
        pub fn on_thread_removed(&self, _room_id: &str, _thread_root: &str, _index: u64) {}
        pub fn on_rooms_updated(&self, _rooms: &Vec<RoomInfo>) {}
        pub fn on_invites_updated(&self, _invites: &Vec<InviteInfo>) {}
        pub fn on_my_knocks_updated(&self, _knocks: &Vec<KnockedRoomInfo>) {}
        pub fn on_knock_requests_updated(&self, _room_id: &str) {}
        pub fn on_error(&self, _ctx: &str, _msg: &str, _soft_logout: bool) {}
        pub fn on_session_refreshed(&self, _json: &str) {}
        pub fn on_backup_progress(&self, _progress: &BackupProgress) {}
        pub fn on_enable_recovery_progress(
            &self,
            _step: u8,
            _recovery_key: &str,
            _backed_up: u32,
            _total: u32,
        ) {
        }
        pub fn on_image_packs_updated(&self) {}
        pub fn on_account_prefs_updated(&self, _json: &str) {}
        pub fn on_media_preview_config_updated(&self, _json: &str) {}
        pub fn on_upload_progress(&self, _request_id: u64, _current_bytes: u64, _total_bytes: u64) {
        }
        pub fn on_threads_updated(&self, _room_id: &str) {}
        pub fn on_bot_commands_updated(&self, _room_id: &str) {}
        pub fn on_room_world_changed(&self, _room_id: &str) {}
        pub fn on_notification(
            &self,
            _room_id: &str,
            _room_name: &str,
            _sender: &str,
            _body: &str,
            _is_mention: bool,
            _avatar_bytes: &[u8],
            _image_bytes: &[u8],
            _event_id: &str,
        ) {
        }
        pub fn on_rtc_invitation(
            &self,
            _room_id: &str,
            _slot_id: &str,
            _caller_user_id: &str,
            _call_intent: &str,
            _lifetime_ms: u64,
            _notification_event_id: &str,
        ) {
        }
        pub fn on_rtc_participant_joined(&self, _session_id: u64, _info: &RtcParticipantInfo) {}
        pub fn on_rtc_participant_left(&self, _session_id: u64, _participant_id: &str) {}
        pub fn on_rtc_participant_updated(&self, _session_id: u64, _info: &RtcParticipantInfo) {}
        pub fn on_rtc_session_ended(&self, _session_id: u64, _reason: &str) {}
        pub fn on_rtc_video_frame(
            &self,
            _session_id: u64,
            _participant_id: &str,
            _width: u32,
            _height: u32,
            _rgba: &[u8],
        ) {
        }
        pub fn on_rtc_world_frame(&self, _session_id: u64, _participant_id: &str, _payload: &[u8]) {
        }
        pub fn on_rtc_audio_frame(
            &self,
            _session_id: u64,
            _participant_id: &str,
            _samples: &[i16],
            _sample_rate: u32,
            _num_channels: u32,
        ) {
        }
    }

    pub fn persist_session(_user_id: &str, _session_json: &str) {}
}
