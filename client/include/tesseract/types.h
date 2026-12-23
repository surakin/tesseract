#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "tesseract/media_source.h"

namespace tesseract
{

enum class EventType
{
    Text,
    Image,
    File,
    Sticker,
    Audio,
    Voice,
    Video,
    Redacted,
    Notice,
    Emote,
    Unhandled,
    DaySeparator,
    ReadMarker,
    TimelineStart,
    Location,
    Utd,              // appended (not slotted near Redacted) so existing enum-int
                      // pinned tests stay valid
    PinnedEvent,      // m.room.pinned_events state-event timeline row
    CallNotification, // org.matrix.msc4075.rtc.notification
    Membership,       // m.room.member state-event row (join/leave/kick/ban/invite/knock/…)
    RoomName,         // m.room.name state-event timeline row
    RoomTombstone,    // m.room.tombstone: this room was upgraded to another
    Poll,             // MSC3381 poll start (appended: enum ints are pinned by tests)
    Gallery,          // m.gallery, MSC4274 inline media gallery
    DevUnhandled,     // developer "show unhandled events" row; `body` is the event type
    RoomTopic,        // m.room.topic state-event row; `body` is the new topic
    StateEvent,       // generic "m.state" row: see `StateEvent` (appended: enum ints are pinned)
};

/// One `m.room.member` membership transition, computed server-side by
/// matrix-sdk-ui from a state-event diff. Mirrors the discriminant strings
/// produced by the Rust `membership_action_str` helper (see
/// sdk/src/client/timeline_convert.rs) — never English prose; C++ owns all
/// phrase composition via tk::tr()/tk::trn()/tk::trf() per this repo's
/// i18n rule.
enum class MembershipAction
{
    Joined,
    Left,
    Banned,
    Unbanned,
    Kicked,
    Invited,
    KickedAndBanned,
    InvitationAccepted,
    InvitationRejected,
    InvitationRevoked,
    Knocked,
    KnockAccepted,
    KnockRetracted,
    KnockDenied,
    // Profile-only changes by an already-joined member (display name / avatar).
    AvatarChanged,
    AvatarRemoved,
    DisplayNameChanged,
    DisplayNameRemoved,
    ProfileChanged, ///< display name and avatar changed together
};

/// User presence state. Wire encoding (matches sdk/src/bridge.rs on_presence_changed):
///   1 = Online  2 = Unavailable  3 = Offline (also used as "unknown/no data received").
enum class PresenceState : uint8_t
{
    Online,
    Unavailable,
    Offline,
};

/// One user's presence snapshot, delivered by
/// `IEventHandler::on_presence_changed`. Mirrors the Rust `PresenceFfi`.
/// `last_active_ts` is unix milliseconds (derived from the server's
/// `last_active_ago`), or 0 when the homeserver reported no activity time —
/// the UI hides the "last seen" line in that case. `currently_active` is the
/// server's own "active right now" flag (false when absent), and `status_msg`
/// is the user's free-form status text (empty when unset).
struct PresenceInfo
{
    std::string user_id;
    PresenceState state = PresenceState::Offline;
    uint64_t last_active_ts = 0;
    bool currently_active = false;
    std::string status_msg;

    bool operator==(const PresenceInfo& o) const
    {
        return user_id == o.user_id && state == o.state && last_active_ts == o.last_active_ts &&
               currently_active == o.currently_active && status_msg == o.status_msg;
    }
};

/// One aggregated reaction key attached to a timeline event.
/// `senders.size() == count`. The UI uses `senders` to populate the chip's
/// tooltip (e.g. "Reacted by:\n  Alice\n  Bob"). Each sender entry is the
/// member's display name when resolvable from the room state, otherwise the
/// bare Matrix ID.
struct Reaction
{
    std::string key;
    uint64_t count = 0;
    bool reacted_by_me = false;
    /// MediaSource for MSC4027 custom-image reactions; nullptr for plain
    /// Unicode reactions. Always a plain mxc:// source (reactions reference
    /// existing pack images). Pass fetch_token() to fetch_source_bytes.
    MediaSourceRef source;
    std::vector<std::string> senders;
};

/// One user's most recent read receipt landing on a timeline event.
/// `display_name` is the room member's resolved name (falls back to the
/// bare Matrix ID when membership isn't yet hydrated); `avatar_url` is the
/// member's mxc:// URI, empty when unset. Receipts for the *current* user
/// are filtered on the SDK side — the UI never has to render its own
/// avatar on every message it has read. `timestamp_ms` is the Unix
/// timestamp in milliseconds the receipt was sent, or 0 when the
/// homeserver omitted it.
struct ReadReceipt
{
    std::string user_id;
    std::string display_name;
    std::string avatar_url;
    uint64_t timestamp_ms = 0;
};

/// A joined member of a room. `display_name` resolves to the user's
/// localpart when no display name is set. `avatar_url` is the mxc://
/// URI of the member's avatar, or empty when unset. `power_level` is the
/// member's effective power level (INT64_MAX marks a room v12+ privileged
/// creator's "infinite" power level).
struct RoomMember
{
    std::string user_id;
    std::string display_name; ///< resolves to user_id localpart when unset
    std::string avatar_url;   ///< mxc:// or empty
    int64_t power_level = 0;
    bool is_service_member = false; ///< listed in the room's service-member hints (MSC4171)
};

/// A banned member of a room (Room Settings → Moderation). `reason` and
/// `banned_by` (mxid of whoever issued the ban) come from the ban event and
/// may be empty. `can_unban` = the current user may lift this ban.
struct BannedMember
{
    std::string user_id;
    std::string display_name; ///< resolves to user_id localpart when unset
    std::string avatar_url;   ///< mxc:// or empty
    std::string reason;
    std::string banned_by;
    bool can_unban = false;
};

/// A room's banned users. `complete` is false when the member sync timed out
/// or failed, so `members` may be missing bans.
struct BannedMemberList
{
    std::vector<BannedMember> members;
    bool complete = true;
};

/// One `m.pronouns` (MSC4247) entry: a language-tagged pronoun summary plus
/// an optional grammatical gender. `language` is a BCP-47 tag (empty only for
/// the legacy plain-string fallback shape). `grammatical_gender` is empty
/// when the entry doesn't specify one.
struct PronounEntry
{
    std::string language;
    std::string summary;
    std::string grammatical_gender;

    bool operator==(const PronounEntry&) const = default;
};

/// Result of Client::resolve_user_profile. `exists` is true only when the
/// homeserver returned a profile for the requested mxid (i.e. the user exists).
/// When `exists` is false the other fields are empty.
struct UserProfile
{
    bool exists = false;
    std::string user_id;
    std::string display_name;           ///< resolves to user_id localpart when unset
    std::string avatar_url;             ///< mxc:// or empty
    std::vector<PronounEntry> pronouns; ///< MSC4247 entries, one per language; empty if not set
    std::string tz;                     ///< MSC4175 IANA timezone string, empty if not set
    std::string biography;              ///< MSC4440 plain-text body, empty if not set
    std::string status_emoji;           ///< MSC4426 m.status emoji, empty if not set
    std::string status_text;            ///< MSC4426 m.status text, empty if not set
    std::uint64_t call_joined_ts = 0;   ///< MSC4426 m.call join time (unix s); 0 = not in a call
    /// Deserialise the JSON produced by `get_extended_profile_async` /
    /// `resolve_user_profile_async`. Returns `exists=false` on parse failure.
    static UserProfile from_json(const std::string& json);
};

/// One MSC4095 bundled URL preview carried inline on a message event
/// (`com.beeper.linkpreviews` / `m.url_previews`). The sender generated this
/// metadata; the client renders it without contacting the homeserver preview
/// endpoint. `matched_url` is the URL from the message body this entry previews
/// and is guaranteed (SDK-side filter) to appear verbatim in the body. An entry
/// with empty `title`/`description` and a null `image` is the MSC's "ask your
/// homeserver to preview this URL instead" signal.
struct UrlPreview
{
    std::string matched_url;
    std::string title;         ///< og:title, or empty
    std::string description;   ///< og:description, or empty
    std::string canonical_url; ///< og:url for display, or empty
    /// Preview image source (plain mxc:// or encrypted). nullptr when the
    /// sender bundled no image. Pass fetch_token() to the media pipeline.
    MediaSourceRef image;
    int image_w = 0;
    int image_h = 0;
    /// True when this entry carries something worth rendering as a card.
    bool has_content() const
    {
        return !title.empty() || !description.empty() || static_cast<bool>(image);
    }
};

struct Event
{
    std::string event_id;
    std::string room_id;
    std::string sender;
    std::string sender_name;
    /// Another room member shares `sender_name`; show the Matrix ID beside it.
    bool sender_name_ambiguous = false;
    std::string sender_avatar_url;
    /// MSC4426 status of the sender (global profile); empty when unset.
    std::string sender_status_emoji;
    std::string sender_status_text;
    std::string body;
    /// HTML body when format == "org.matrix.custom.html"; empty for all other event types.
    std::string formatted_body;
    uint64_t timestamp = 0;
    EventType type = EventType::Unhandled;
    std::vector<Reaction> reactions;
    std::vector<ReadReceipt> read_receipts;
    /// MSC4095 bundled URL previews (`m.text` events only). Each entry's
    /// `matched_url` is verified to appear in `body`.
    std::vector<UrlPreview> bundled_url_previews;
    /// True when the event content carried a `com.beeper.linkpreviews` /
    /// `m.url_previews` field at all — even an empty array or one whose entries
    /// were all filtered out. When true the UI must NOT fall back to a
    /// homeserver preview for this message (an empty array is the sender opting
    /// out). When false the field was absent and the legacy path applies.
    bool bundled_url_previews_present = false;
    /// Event ID being replied to. Empty when this event is not a reply.
    std::string in_reply_to_id;
    /// Resolved display name of the replied-to sender (bare Matrix ID as fallback).
    std::string in_reply_to_sender_name;
    /// Short body snippet of the replied-to message. "(image)" / "(file)" /
    /// "(audio)" / "(voice)" / "(sticker)" / "(deleted)" for non-text / redacted originals.
    std::string in_reply_to_body;
    /// Sanitized HTML formatted_body of the replied-to message (text originals
    /// with an HTML body only). Empty otherwise. Lets the quote card render
    /// inline formatting instead of raw markdown syntax.
    std::string in_reply_to_formatted_body;
    /// True when the replied-to message was redacted (deleted).
    bool in_reply_to_deleted = false;
    /// mxc:// URI of the replied-to image thumbnail (full-res when no thumbnail).
    /// Non-empty only when the reply target is an m.image event in the local cache.
    std::string in_reply_to_image_url;
    /// JSON-serialised EncryptedFile for in_reply_to_image_url when E2EE. Empty otherwise.
    std::string in_reply_to_image_encrypted_json;
    /// True when the body/caption has been superseded by an m.replace edit.
    /// Set for any event kind that supports edits (text bodies and media captions).
    bool is_edited = false;
    /// MSC4553 forwarded message. When set, the body, media and kind describe
    /// the forwarded (original) content, never an edit of it, and `is_edited`
    /// is false. The ids are empty when the forward gives none (or an invalid
    /// one); `forwarded_sender_name` is empty unless this room's member cache
    /// knows the sender, so the UI falls back to `forwarded_sender`.
    bool forwarded = false;
    std::string forwarded_sender;
    std::string forwarded_sender_name;
    std::string forwarded_room_id;
    std::string forwarded_event_id;
    /// Original `origin_server_ts` in Unix milliseconds; 0 when absent.
    std::int64_t forwarded_origin_ts = 0;
    /// MSC4391 invocation the message carries: the command name and its
    /// `arguments` object as JSON. Both empty when the message has none.
    std::string bot_command;
    std::string bot_command_arguments_json;
    /// MSC4144 per-message profile (a bridge or relay account speaking as
    /// someone else). `profile_id` is empty when the event has none. The name
    /// is empty when the profile gives none (show the member's). With
    /// `profile_avatar_set` the avatar is the profile's: both avatar fields
    /// empty means it was cleared (initials of the profile name); otherwise
    /// see `profile_avatar_token()`. Not set: show the member's avatar.
    std::string profile_id;
    std::string profile_name;
    bool profile_avatar_set = false;
    std::string profile_avatar_url;
    /// MediaSource JSON of an encrypted profile avatar. Empty otherwise.
    std::string profile_avatar_encrypted_json;
    /// The key to fetch the profile avatar by: the MediaSource JSON when
    /// encrypted, else the mxc:// URI. Empty when there is none to fetch.
    const std::string& profile_avatar_token() const
    {
        return profile_avatar_encrypted_json.empty() ? profile_avatar_url
                                                     : profile_avatar_encrypted_json;
    }
    /// MSC3440 threads. Non-empty when this event is an in-thread reply.
    std::string thread_root_id;
    /// True when this event roots a thread.
    bool is_thread_root = false;
    /// Replies in the thread excluding the root; 0 when not a root.
    uint64_t thread_reply_count = 0;
    /// Latest thread reply preview (for a "N replies" affordance on the root).
    std::string thread_latest_sender_name;
    std::string thread_latest_body;
    uint64_t thread_latest_ts = 0;
    /// Local-echo send state. "" = server event; "sending" = in-flight;
    /// "failed" = delivery failed.
    std::string pending_state;
    std::string pending_error;
    bool pending_recoverable = false;
    std::string pending_txn_id;
    /// Users named by an encryption check when `pending_error` is
    /// "identity_violation" or "insecure_devices".
    std::vector<std::string> pending_error_users;
    virtual ~Event() = default;
};

struct TextEvent : public Event
{
    TextEvent()
    {
        type = EventType::Text;
    }
};

struct NoticeEvent : public Event
{
    NoticeEvent()
    {
        type = EventType::Notice;
    }
};

struct EmoteEvent : public Event
{
    EmoteEvent()
    {
        type = EventType::Emote;
    }
};

struct ImageEvent : public Event
{
    MediaSourceRef source;    // full-resolution media
    MediaSourceRef thumbnail; // nullptr when absent
    uint64_t width = 0;
    uint64_t height = 0;
    /// Non-empty only when the sender supplied an MSC2530 `filename` field.
    /// When set, `body` is a user caption and should be displayed below the image.
    std::string filename;
    /// Sender-declared `info.mimetype`; empty when absent.
    std::string mime_type;
    std::string blurhash;  // MSC2448: xyz.amorgan.blurhash; empty when absent
    bool animated = false; // MSC4230: is_animated hint from sender

    ImageEvent()
    {
        type = EventType::Image;
    }
};

struct StickerEvent : public Event
{
    MediaSourceRef source;    // full-resolution media
    MediaSourceRef thumbnail; // nullptr when absent
    uint64_t width = 0;
    uint64_t height = 0;
    std::string blurhash;  // MSC2448: xyz.amorgan.blurhash; empty when absent
    std::string info_json; // JSON-serialised ImageInfo from sender
    bool animated = false; // MSC4230: is_animated hint from sender

    StickerEvent()
    {
        type = EventType::Sticker;
    }
};

/// Tombstone placeholder for a redacted (deleted) event. `body` is empty;
/// UIs render an italic "Message deleted" line in its place.
struct RedactedEvent : public Event
{
    RedactedEvent()
    {
        type = EventType::Redacted;
    }
};

/// Placeholder for an event the local crypto store can't decrypt. `body`
/// carries the human-readable single-line reason (e.g. "🔒 Unable to
/// decrypt"). No content fields are populated — UIs paint `body` muted,
/// like the redacted tombstone.
struct UtdEvent : public Event
{
    UtdEvent()
    {
        type = EventType::Utd;
    }
};

struct FileEvent : public Event
{
    MediaSourceRef source; // file attachment source
    uint64_t file_size = 0;
    /// Non-empty only when the sender supplied an MSC2530 `filename` field.
    /// When set, `body` is a user caption and should be displayed below the card.
    /// When empty, `body` is the fallback display name (legacy behaviour).
    std::string filename;
    /// Sender-declared `info.mimetype`; empty when absent.
    std::string mime_type;

    FileEvent()
    {
        type = EventType::File;
    }
};

/// Plain `m.audio` event (no MSC3245 voice marker). Rendered as an inline
/// audio player card (play/pause + linear scrub track) rather than a download
/// file card.
struct AudioEvent : public Event
{
    MediaSourceRef source; // audio clip source
    std::string mime_type; // e.g. "audio/mpeg"; may be empty
    uint64_t duration_ms = 0;
    std::string filename; // from m.audio body / filename field
    uint64_t file_size = 0;

    AudioEvent()
    {
        type = EventType::Audio;
    }
};

/// MSC3245 voice message. `waveform` holds the sender-supplied MSC1767
/// samples (each clamped to 0..=1024); when empty the UI renders flat
/// placeholder bars.
struct VoiceEvent : public Event
{
    MediaSourceRef source; // voice clip source
    std::string mime_type; // e.g. "audio/ogg"; may be empty
    uint64_t duration_ms = 0;
    std::vector<uint16_t> waveform; // MSC1767 amplitudes, 0..=1024

    VoiceEvent()
    {
        type = EventType::Voice;
    }
};

/// `m.video` message. `filename` is the MSC2530 caption filename;
/// empty → no caption below the card.
struct VideoEvent : public Event
{
    MediaSourceRef source;    // video source
    MediaSourceRef thumbnail; // nullptr when absent
    std::string mime_type;    // e.g. "video/mp4"
    uint64_t width = 0;
    uint64_t height = 0;
    uint64_t duration_ms = 0;
    std::string filename; // MSC2530 caption filename; empty → no caption
    std::string blurhash; // MSC2448: xyz.amorgan.blurhash; empty when absent

    // fi.mau.* vendor hints — each false when absent in content.info.
    bool autoplay = false;      // start playback immediately on load
    bool loop = false;          // restart at end-of-stream
    bool no_audio = false;      // mute the audio track
    bool hide_controls = false; // suppress player controls bar
    bool gif = false;           // composite: implies all four above

    VideoEvent()
    {
        type = EventType::Video;
    }
};

struct LocationEvent : public Event
{
    double lat = 0.0;
    double lon = 0.0;
    std::string description;
    bool live_share = false;   // came from a live location share (MSC3489)
    bool live = false;         // SDK says the share is still active
    bool awaiting_fix = false; // no usable beacon received yet
    std::uint64_t live_expires_ms = 0;
    std::uint64_t updated_ms = 0;

    LocationEvent()
    {
        type = EventType::Location;
    }
};

/// One option of a poll with its current tally.
struct PollAnswer
{
    std::string id;
    std::string text;
    std::uint32_t votes = 0;
    bool mine = false;
};

/// An MSC3381 poll start with live results. `body` carries the question;
/// vote counts are zeroed while an undisclosed poll is open
/// (`results_visible == false`), but `mine` is always accurate.
struct PollEvent : public Event
{
    std::vector<PollAnswer> answers;
    std::uint32_t max_selections = 1;
    bool ended = false;
    bool results_visible = false;
    std::uint32_t total_votes = 0;

    PollEvent()
    {
        type = EventType::Poll;
    }
};

/// Fallback for message types we don't handle yet (reactions, polls, etc.)
struct UnhandledEvent : public Event
{
    std::string msg_type;

    UnhandledEvent()
    {
        type = EventType::Unhandled;
    }
    explicit UnhandledEvent(const std::string& t) : msg_type(t)
    {
        type = EventType::Unhandled;
    }
};

/// Developer-mode row for an event the timeline does not render (the "Show
/// unhandled events" setting). `body` carries the Matrix event type, with the
/// state key appended in brackets for state events. Distinct from
/// `UnhandledEvent`, which the shells drop.
struct DevUnhandledEvent : public Event
{
    DevUnhandledEvent()
    {
        type = EventType::DevUnhandled;
    }
};

// Virtual timeline items forwarded from matrix-sdk-ui.
// DaySeparatorEvent: `timestamp` = day epoch in ms (local midnight per SDK).
// ReadMarkerEvent:   marks the user's last-read position in the room.
// TimelineStartEvent: no earlier history to paginate (back-pagination complete).
struct DaySeparatorEvent : public Event
{
    DaySeparatorEvent()
    {
        type = EventType::DaySeparator;
    }
};
struct ReadMarkerEvent : public Event
{
    ReadMarkerEvent()
    {
        type = EventType::ReadMarker;
    }
};
struct TimelineStartEvent : public Event
{
    TimelineStartEvent()
    {
        type = EventType::TimelineStart;
    }
};

/// m.room.pinned_events state event surfaced as a timeline row.
/// `sender_name` and `body` (the action: "pinned a message" etc.) come from
/// the base `Event` fields; no additional payload is needed.
struct PinnedStateEvent : public Event
{
    PinnedStateEvent()
    {
        type = EventType::PinnedEvent;
    }
};

/// m.room.name state event surfaced as a timeline row. `sender`/`sender_name`
/// (base Event fields) identify who changed the name.
struct RoomNameStateEvent : public Event
{
    RoomNameStateEvent()
    {
        type = EventType::RoomName;
    }
    std::string new_name; ///< empty if the name was removed
    std::string old_name; ///< empty if the room had no prior name
};

/// m.room.tombstone state event surfaced as a timeline row ("X upgraded this
/// room"). `sender`/`sender_name` (base Event fields) identify who upgraded it;
/// `body` carries the optional free-text reason.
struct RoomTombstoneStateEvent : public Event
{
    RoomTombstoneStateEvent()
    {
        type = EventType::RoomTombstone;
    }
    std::string replacement_room_id;
};

/// m.room.topic state event surfaced as a timeline row. `sender`/`sender_name`
/// identify who changed the topic; `body` is the new plain-text topic, empty
/// when it was removed.
struct RoomTopicStateEvent : public Event
{
    RoomTopicStateEvent()
    {
        type = EventType::RoomTopic;
    }
};

/// Generic state-event row (wire msg_type "m.state"), built by the Rust side from a
/// registry of state types. `sender`/`sender_name` identify who made the change. No
/// English prose crosses the FFI: the UI derives the wording from these fields.
///   `state_type`  the Matrix event type, e.g. "m.room.join_rules"
///   `state_key`   the event's state key (the other room id for m.space.child/parent)
///   `change`      "set" (no previous content), "changed", "removed" or "added"
///   `params`      per-type values, "new" first and "old" second where noted:
///     m.room.join_rules          [new, old] public|invite|knock|restricted|knock_restricted|private
///     m.room.history_visibility  [new, old] world_readable|shared|invited|joined
///     m.room.guest_access        [new, old] can_join|forbidden
///     m.room.encryption          [algorithm]
///     m.room.avatar              []
///     m.room.canonical_alias     [alias, old_alias]
///     m.room.create              [room_version, predecessor_room_id]
///     m.room.power_levels        one "scope|key|old|new" per difference; scope is `user`
///                                (key = user id), `event` (key = event type) or `field`
///                                (users_default, events_default, state_default, ban, kick,
///                                redact, invite); capped at 50, then a final
///                                "more|||N" entry
///     m.room.third_party_invite  [display_name]
///     m.space.child / m.space.parent  [] (added/removed; removed when `via` is empty)
///     m.policy.rule.room/server/user  [entity, recommendation, reason]
///     m.room.server_acl          one change count per entry: deny+N, deny-N, allow+N,
///                                allow-N (N hosts added/removed), ip+/ip- (IP literals now
///                                allowed/denied); never the host lists themselves
/// Absent values are empty strings.
struct StateEvent : public Event
{
    StateEvent()
    {
        type = EventType::StateEvent;
    }
    std::string state_type;
    std::string state_key;
    std::string change;
    std::vector<std::string> params;
};

/// org.matrix.msc4075.rtc.notification — MatrixRTC call ring/notification event.
/// `body` carries the m.call.intent value: "audio" | "video" | "" (unknown/absent).
struct CallNotificationEvent : public Event
{
    CallNotificationEvent()
    {
        type = EventType::CallNotification;
    }
};

/// m.room.member state event representing a real membership transition
/// (join/leave/kick/ban/invite/knock and their accept/reject/revoke
/// counterparts). `sender`/`sender_name`/`sender_avatar_url` (base Event
/// fields) identify who performed the action; the fields below identify
/// whose membership changed — the *target*, which may differ from the
/// sender (e.g. an admin kicking/banning/inviting a different user).
struct MembershipStateEvent : public Event
{
    MembershipStateEvent()
    {
        type = EventType::Membership;
    }
    MembershipAction action = MembershipAction::Joined;
    std::string target_user_id;
    std::string target_display_name;     ///< as recorded in this state event; may be empty
    std::string target_old_display_name; ///< before a display-name change; may be empty
    std::string target_avatar_url;       ///< mxc:// or empty
    std::string reason;                  ///< free-text reason from the event content; may be empty
};

/// Ordered list of timeline events (oldest-first), as passed to
/// IEventHandler::on_timeline_reset and the handle_*_ui_ virtuals.
using EventList = std::vector<std::unique_ptr<Event>>;

/// One item to upload as part of a Client::send_gallery_async call (MSC4274
/// `m.gallery`). Input-side only — engine-agnostic, distinct from the
/// inbound GalleryItem (below) received on already-sent gallery events.
/// Shaped like ComposeBar::PendingAttachment but without any UI/paint state.
struct GalleryItemOut
{
    enum class Kind
    {
        Image,
        Video,
        Audio,
        File
    };
    Kind kind = Kind::Image;
    std::vector<std::uint8_t> bytes;
    std::string mime_type;
    std::string filename;
    std::uint32_t width = 0, height = 0;       ///< Image/video only.
    bool is_animated = false;                  ///< Image only (MSC4230).
    std::vector<std::uint8_t> thumbnail_bytes; ///< Video only: JPEG first frame.
    std::uint32_t thumb_width = 0, thumb_height = 0;
    std::uint64_t duration_ms = 0; ///< Video/audio only.
};

/// One item inside an inbound m.gallery (MSC4274) event. Field vocabulary
/// deliberately mirrors ImageEvent/FileEvent/AudioEvent/VideoEvent above
/// rather than inventing new names, since a gallery item is one of those
/// four kinds — keeps ffi_convert.h and MessageListView's per-item handling
/// a mechanical translation of the equivalent singular-event code.
struct GalleryItem
{
    enum class Kind
    {
        Image,
        Video,
        Audio,
        File
    };
    Kind kind = Kind::Image;
    std::string body; // per-item caption/filename fallback (MSC2530-style)
    MediaSourceRef source;
    MediaSourceRef thumbnail; // nullptr when absent (video only)
    uint64_t width = 0;
    uint64_t height = 0;
    std::string mime_type;
    std::string filename; // explicit MSC2530 filename, may differ from body
    uint64_t file_size = 0;
    uint64_t duration_ms = 0;       // video/audio only
    std::vector<uint16_t> waveform; // MSC1767, audio only
    std::string blurhash;           // MSC2448, image/video only
    bool animated = false;          // MSC4230, image only
};

/// `m.gallery` message (MSC4274): a single timeline event grouping multiple
/// media items with one shared caption (`body`, inherited from Event).
struct GalleryEvent : public Event
{
    std::vector<GalleryItem> items;

    GalleryEvent()
    {
        type = EventType::Gallery;
    }
};

/// One thread in a room. `latest_*` fields are empty/0 when no reply summary
/// is available. Mirror of the FFI ThreadInfo.
struct ThreadInfo
{
    std::string root_event_id;
    std::string root_sender_name;
    std::string root_body;
    uint64_t root_timestamp = 0;
    std::string latest_event_id;
    std::string latest_sender_name;
    std::string latest_body;
    uint64_t latest_timestamp = 0;
    uint64_t num_replies = 0;
    /// The latest reply is newer than the user's threaded read receipt
    /// (MSC3771) for this thread. False when the user sent the latest reply
    /// or there are no replies.
    bool unread = false;
    /// Best-effort: the latest reply carries an `m.mentions` naming the user
    /// (or a room ping). Checks the latest reply only — see the FFI doc.
    bool mentions_me = false;
    /// The user follows this thread (MSC4306). False when the homeserver
    /// doesn't support thread subscriptions; while supported, an unfollowed
    /// thread never reports `unread` / `mentions_me`.
    bool subscribed = false;
};

/// One entry from `m.room.pinned_events` resolved against the local event
/// cache for the pinned-events banner. `body_preview` falls back to
/// `(unavailable)` when the id cannot be resolved without a network
/// round-trip — in that case `sender_name` is empty and `timestamp` is 0,
/// but click-to-jump still works for events present in loaded history.
struct PinnedEvent
{
    std::string event_id;
    std::string sender_name;
    std::string body_preview;
    std::uint64_t timestamp = 0;

    bool operator==(const PinnedEvent& other) const
    {
        return event_id == other.event_id && sender_name == other.sender_name &&
               body_preview == other.body_preview && timestamp == other.timestamp;
    }
    bool operator!=(const PinnedEvent& other) const
    {
        return !(*this == other);
    }
};

/// Features a bridge advertises through the undocumented
/// `com.beeper.room_features` state event. `threads` is true when the bridge
/// supports threads at least partially.
struct BridgeCapabilities
{
    bool threads = false;

    bool operator==(const BridgeCapabilities&) const = default;
};

struct RoomInfo
{
    std::string id;
    std::string name;
    std::string topic;
    /// Messages matching a notify push-rule action (server-side count).
    uint64_t notification_count = 0;
    /// Subset of notification_count that matched a highlight/mention action.
    uint64_t highlight_count = 0;
    /// Total unread messages (client-side, regardless of push rules). A
    /// superset of notification_count; drives the room-list "quiet unread" dot
    /// for rooms whose activity doesn't notify (e.g. "mentions only").
    uint64_t unread_count = 0;
    /// True when this room's notification mode is Mute. Muted rooms are excluded
    /// from the quiet-unread dot (the user silenced them on purpose).
    bool muted = false;
    bool is_direct = false;
    std::string avatar_url;
    /// Fallback avatar mxc for an avatar-less DM: the other participant's
    /// avatar (with bridge bots filtered out via MSC4171). Empty when the
    /// room is not a DM, when it already has its own avatar, or when no
    /// real counterpart could be identified. Render sites should prefer
    /// `effective_avatar_url()` rather than reading either field directly.
    std::string dm_avatar_url;
    /// Bare Matrix ID of the DM counterpart (e.g. "@alice:server").
    /// Empty when not a 1:1 DM or no real counterpart was identified.
    /// Use as the key for presence lookups.
    std::string dm_counterpart_user_id;
    std::string last_message_body;
    /// Display name of the last-message sender; empty when the sender is the
    /// current user (render as "You"), or when there is no last message.
    std::string last_message_sender_name;
    /// Kind of the latest event for preview rendering: "text" | "image" |
    /// "video" | "gif" | "file" | "audio" | "sticker" | "" (nothing to preview).
    std::string last_message_kind;
    /// mxc:// URI of the sticker image when last_message_kind == "sticker".
    std::string last_message_sticker_url;
    /// mxc:// URI for the room-list thumbnail chip: set for "image" (the image
    /// mxc) and "sticker" (same as last_message_sticker_url); empty otherwise.
    std::string last_message_thumbnail_url;
    uint64_t last_activity_ts = 0;
    bool is_space = false;
    /// True when creation_content.type is the MSC3417 call-room type
    /// (org.matrix.msc3417.call, or the eventual stable m.call).
    bool is_call_room = false;
    bool is_favorite = false;
    bool is_low_priority = false;
    /// HTML body from the MSC3765 m.topic block; empty when absent.
    std::string topic_html;
    /// BCP 47 tag from the MSC4334 room-language event; empty when absent.
    std::string language;
    /// True when the room has encryption enabled.
    bool is_encrypted = false;
    /// True when any participant has an active MatrixRTC call in this room
    /// (`m.call.member` state events with non-empty content).
    bool has_active_call = false;
    /// Distinct users (oldest join first) with a live call membership,
    /// excluding this device. Drives the room's call banner: empty means
    /// nobody else is in a call.
    std::vector<std::string> call_members;
    /// "video", "audio" or empty: the intent of the room's live call.
    std::string call_intent;
    /// True when the room has a `uk.half-shot.bridge` state event (MSC2346).
    /// This is the raw detection result, unaffected by the local override
    /// below — kept around so room settings can still offer the override
    /// checkbox for a room the user has already overridden. Consumers that
    /// want to know whether the room should currently be *treated* as
    /// bridged (call button, threads, the info-panel badge) must check
    /// `is_bridged && !bridge_overridden`.
    bool is_bridged = false;
    /// True when the user has locally marked this room "not actually
    /// bridged" (room settings checkbox), overriding `is_bridged` for display
    /// / feature-gating purposes. Not part of the Rust FFI struct — set by
    /// `ShellBase` from the account's `im.gnomos.tesseract` prefs after every
    /// FFI conversion (see `ShellBase::apply_bridge_overrides_`).
    bool bridge_overridden = false;
    /// Display name of the bridged network/protocol (e.g. "WhatsApp"), parsed
    /// from the bridge event's `network`/`protocol` content. Empty when not
    /// bridged or the event has no displayname.
    std::string bridge_network_name;
    /// `mxc://` avatar URI of the bridged network/protocol. Empty when unavailable.
    std::string bridge_network_avatar_url;
    /// Features the bridge advertises (parsed from `com.beeper.room_features`).
    /// Only meaningful when `is_bridged`; consumers gate a feature as
    /// `!bridged || bridge_capabilities.<cap>`.
    BridgeCapabilities bridge_capabilities;
    /// Room history visibility: "world_readable" | "shared" | "invited" | "joined".
    std::string history_visibility;
    /// Room join rule: "public" | "invite" | "knock" | "restricted" |
    /// "knock_restricted" | "private" | "" (unknown/absent). "restricted"
    /// and "knock_restricted" are rendered read-only in Security & Privacy
    /// — that UI never edits an allow-list it doesn't manage.
    std::string join_rule;
    /// True when guests may join without a Matrix account
    /// (GuestAccess::CanJoin); false for GuestAccess::Forbidden.
    bool guest_access = false;
    /// Snapshot of `m.room.pinned_events` resolved against the local event
    /// cache (sender + body snippet + timestamp), sorted newest-first so the
    /// pinned-events banner can render without a separate fetch.
    std::vector<PinnedEvent> pinned_events;
    /// Canonical alias of the room (`#alias:server`), empty when none is set.
    /// Read from local state — no network round-trip.
    std::string canonical_alias;
    /// Room upgrade: id of the room this one replaces (`m.room.create`
    /// `predecessor`), empty when this room is not an upgrade.
    std::string predecessor_room_id;
    /// Candidate servers to join `predecessor_room_id` through.
    std::vector<std::string> predecessor_via;
    /// Room upgrade: id of the room that replaces this one (`m.room.tombstone`
    /// `replacement_room`), empty when this room has not been replaced.
    std::string successor_room_id;
    /// Free-text reason given with the tombstone; may be empty.
    std::string successor_reason;
    /// Candidate servers to join `successor_room_id` through.
    std::vector<std::string> successor_via;
    /// True when the successor room is one the user has already joined.
    bool successor_joined = false;

    /// Effective avatar mxc to render for this room: the room's own avatar
    /// when set, otherwise the DM-counterpart fallback. May be empty (caller
    /// should draw an initials disc in that case).
    const std::string& effective_avatar_url() const
    {
        return avatar_url.empty() ? dm_avatar_url : avatar_url;
    }

    bool operator==(const RoomInfo& other) const
    {
        return id == other.id && name == other.name && topic == other.topic &&
               notification_count == other.notification_count &&
               highlight_count == other.highlight_count && unread_count == other.unread_count &&
               muted == other.muted && is_direct == other.is_direct &&
               avatar_url == other.avatar_url && dm_avatar_url == other.dm_avatar_url &&
               dm_counterpart_user_id == other.dm_counterpart_user_id &&
               last_message_body == other.last_message_body &&
               last_message_sender_name == other.last_message_sender_name &&
               last_message_kind == other.last_message_kind &&
               last_message_sticker_url == other.last_message_sticker_url &&
               last_message_thumbnail_url == other.last_message_thumbnail_url &&
               last_activity_ts == other.last_activity_ts && is_space == other.is_space &&
               is_call_room == other.is_call_room && is_favorite == other.is_favorite &&
               is_low_priority == other.is_low_priority && topic_html == other.topic_html &&
               language == other.language && is_encrypted == other.is_encrypted &&
               has_active_call == other.has_active_call && call_members == other.call_members &&
               call_intent == other.call_intent && is_bridged == other.is_bridged &&
               bridge_overridden == other.bridge_overridden &&
               bridge_network_name == other.bridge_network_name &&
               bridge_network_avatar_url == other.bridge_network_avatar_url &&
               bridge_capabilities == other.bridge_capabilities &&
               history_visibility == other.history_visibility && join_rule == other.join_rule &&
               guest_access == other.guest_access && pinned_events == other.pinned_events &&
               canonical_alias == other.canonical_alias &&
               predecessor_room_id == other.predecessor_room_id &&
               predecessor_via == other.predecessor_via &&
               successor_room_id == other.successor_room_id &&
               successor_reason == other.successor_reason && successor_via == other.successor_via &&
               successor_joined == other.successor_joined;
    }
    bool operator!=(const RoomInfo& other) const
    {
        return !(*this == other);
    }
};

/// Lightweight descriptor for a pending room invitation, returned by
/// `Client::list_invites()` and carried by `IEventHandler::on_invites_updated()`.
/// `invited_at_ts` is the Unix timestamp in milliseconds of the invite event;
/// 0 when unavailable (stripped-state events omit the timestamp unless the
/// homeserver implements MSC4319).
struct InviteInfo
{
    std::string room_id;
    std::string room_name;
    std::string room_avatar_url;
    std::string room_topic;
    bool is_direct = false;
    std::string inviter_user_id;
    std::string inviter_display_name;
    std::string inviter_avatar_url;
    uint64_t invited_at_ts = 0;
    /// From the invitee's own m.room.member event content; empty when
    /// absent. Sent unencrypted by the inviter, even in encrypted rooms.
    std::string reason;
};

/// A room the current user has knocked on (MSC2403) and is awaiting a
/// decision for, returned by `Client::list_my_knocks()` and carried by
/// `IEventHandler::on_my_knocks_updated()`. `knocked_at_ts` is the Unix
/// timestamp in milliseconds of the local knock membership event; 0 when
/// unavailable.
struct KnockedRoomInfo
{
    std::string room_id;
    std::string room_name;
    std::string room_avatar_url;
    std::string room_topic;
    uint64_t knocked_at_ts = 0;
    /// The reason supplied when knocking, if any. Empty when absent.
    std::string reason;
};

/// One pending knock request (MSC2403) on a room the current user
/// moderates, returned by `Client::list_knock_requests()`; refreshed on
/// every `IEventHandler::on_knock_requests_updated()` poke for that room.
/// `timestamp_ts` is the Unix timestamp in milliseconds of the knock event;
/// 0 when unavailable.
struct KnockRequestInfo
{
    std::string room_id;
    std::string user_id;
    std::string display_name;
    std::string avatar_url;
    /// The reason the requester supplied, if any. Empty when absent.
    std::string reason;
    uint64_t timestamp_ts = 0;
};

/// MSC3266 room summary — metadata about a room fetched without joining.
/// `room_id` is empty when the lookup failed (check before using).
struct RoomSummary
{
    std::string room_id;
    std::string canonical_alias; ///< `#alias:server` or empty
    std::string name;
    std::string topic;
    std::string avatar_url; ///< mxc:// URI or empty
    uint32_t num_joined_members = 0;
    /// "public", "invite", "knock", "knock_restricted",
    /// "restricted", "private", or "unknown"
    std::string join_rule;
    bool world_readable = false;
    bool guest_can_join = false;
    std::string encryption; ///< encryption algorithm or empty when not encrypted
    bool is_space = false;
    /// True when creation_content.type is the MSC3417 call-room type.
    bool is_call_room = false;
    /// Current user's membership in this room: "join", "invite",
    /// "leave", "ban", "knock", or empty when unknown / unauthenticated.
    std::string membership;

    bool ok() const
    {
        return !room_id.empty();
    }
    /// True only for rules that allow joining without prior membership in
    /// another room. "restricted" / "knock_restricted" require belonging to
    /// a specific room and are therefore not freely open.
    bool is_join_open() const
    {
        return join_rule == "public" || join_rule == "knock";
    }
    /// Deserialise a JSON string produced by the Rust `get_space_child_summary_async`
    /// callback. Returns an empty (ok()==false) summary on parse failure or empty input.
    static RoomSummary from_json(const std::string& json);
};

/// MSC4278 media-preview controls, stored in the global
/// `m.media_preview_config` account-data event so they follow the user
/// across devices and clients.
struct MediaPreviewConfig
{
    /// Auto-load policy for media (images/videos/stickers/file thumbnails).
    /// Mirrors the `u8` carried over the FFI: 0 = off, 1 = private, 2 = on.
    enum class Mode : uint8_t
    {
        Off = 0,     ///< never auto-load media
        Private = 1, ///< only in non-public rooms
        On = 2,      ///< always (the MSC default)
    };
    Mode media_previews = Mode::On;
    bool invite_avatars = true; ///< show room/inviter avatars on pending invites
    /// Deserialise `{"media_previews":N,"invite_avatars":bool}` produced by
    /// the Rust `media_preview_config_async` callback. Returns MSC defaults on
    /// parse failure.
    static MediaPreviewConfig from_json(const std::string& json);
};

/// Per-room MSC4278 context for the open room, returned by
/// `Client::room_media_preview_override`.
struct MediaPreviewOverride
{
    /// True when the room's own account-data overrides `media_previews`;
    /// otherwise the caller falls back to the global value.
    bool has_media_previews = false;
    MediaPreviewConfig::Mode media_previews = MediaPreviewConfig::Mode::On;
    /// The room's local join rule ("public", "invite", "knock", "restricted",
    /// "knock_restricted", "private"), or "" when indeterminate. Used to
    /// evaluate `Mode::Private`; empty / unknown is treated as public.
    std::string join_rule;
    /// Deserialise `{"has_media_previews":bool,"media_previews":N,"join_rule":"..."}`.
    static MediaPreviewOverride from_json(const std::string& json);
};

/// A parsed Matrix spec version string (e.g. "v1.6" → {1, 6}).
struct SpecVersion
{
    int major = 0;
    int minor = 0;

    bool at_least(int maj, int min) const noexcept
    {
        return major > maj || (major == maj && minor >= min);
    }
};

/// Information about the connected homeserver fetched after login.
/// Delivered via `Client::get_server_info()` / `IEventHandler::on_server_info_ready`
/// (a typed mirror of the FFI's `ServerInfoFfi`). A default-constructed value
/// means "not fetched": bool capability fields default to `true` (permissive)
/// because old servers omit capabilities they support.
struct ServerInfo
{
    std::string homeserver_url;
    std::vector<SpecVersion> spec_versions; ///< e.g. v1.1, v1.6
    bool supports_msc3030 =
        false; ///< Jump-to-Date; true if server advertises MSC3030 or spec >= v1.6
    bool can_change_password = true;
    bool can_set_displayname = true;
    bool can_set_avatar = true;
    bool supports_profile_fields = false; ///< server advertises uk.tcpip.msc4133
    bool profile_fields_enabled = true;   ///< m.profile_fields.enabled capability
    bool preview_url_enabled = true;      ///< MSC4452 m.preview_url.enabled capability
    bool supports_qr_grant = false;       ///< server advertises org.matrix.msc4108 (QR grant login)
    bool supports_calls =
        false; ///< server has a livekit RTC transport (MSC4195/MSC4143/well-known)
    std::string default_room_version;    ///< e.g. "10"; empty when absent
    bool profile_fields_stable = false;  ///< MSC4133 advertised under its stable key
    bool supports_invite_reason = false; ///< server advertises MSC4491 invite reasons
    bool supports_mutual_rooms =
        false; ///< server supports MSC2666 mutual rooms (unstable or stable)
    std::string
        server_name; ///< e.g. "Synapse"; empty when the federation version endpoint is unreachable
    std::string server_version;     ///< e.g. "1.120.0"; empty when unknown
    uint64_t upload_size_limit = 0; ///< max upload bytes from the media config; 0 when unknown
    std::vector<std::string>
        login_flows; ///< `m.login.*` types without the prefix ("password", "sso", "token"); empty when unknown
};

/// A direct GET /state read of the four Security & Privacy tab fields,
/// delivered via `IEventHandler::on_room_security_state_ready` (a direct
/// typed mirror of the FFI's `RoomSecurityStateFfi` — no JSON round-trip).
/// Bypasses sliding sync entirely: `guest_access` is absent from
/// matrix-sdk-ui's hardcoded required_state lists (never delivered live at
/// all), and the other three fields are subject to a separate
/// room_list_fingerprint staleness issue — see docs/CHANGES.md for both
/// root causes.
struct RoomSecurityState
{
    bool is_encrypted = false;
    /// "public", "invite", "knock", "restricted", "knock_restricted", or ""
    /// when indeterminate.
    std::string join_rule;
    bool guest_access = false;
    /// "world_readable", "shared", "invited", or "joined".
    std::string history_visibility = "shared";
};

/// A room's m.room.power_levels event, narrowed to the fields the
/// Permissions room-settings tab edits — returned by
/// `Client::room_power_levels` and passed to `Client::set_room_power_levels`.
/// Field names describe the UI action they gate rather than the raw Matrix
/// field name (noted in comments). Unlike `RoomSecurityState`, this is read
/// and written synchronously — `Client::room_power_levels` is a cached
/// local read with no network round-trip, so there is no JSON/async-fetch
/// step; it's a direct typed mirror of the FFI's `RoomPowerLevelsFfi`.
struct RoomPermissions
{
    int64_t default_role = 0;        // users_default
    int64_t send_messages = 0;       // events_default
    int64_t invite_users = 0;        // invite
    int64_t change_settings = 50;    // state_default
    int64_t kick_users = 50;         // kick
    int64_t ban_users = 50;          // ban
    int64_t remove_messages = 50;    // redact
    int64_t notify_everyone = 50;    // notifications.room
    int64_t change_permissions = 50; // events["m.room.power_levels"], falls back to state_default
    // events["org.matrix.msc3401.call"], falling back to state_default.
    // Gates opening the call slot (Element's "Start Element Call calls").
    int64_t start_calls = 50;
    // events["org.matrix.msc4143.rtc.member"], falling back to
    // events["org.matrix.msc3401.call.member"], falling back to
    // state_default. Gates the call-member state events sent when joining
    // a call (Element's "Join Element Call calls"); written to both
    // event-type keys together on save.
    int64_t join_calls = 50;

    bool operator==(const RoomPermissions&) const = default;
};

/// Options for creating a new room via `Client::create_room`/
/// `create_room_async`. A minimal v1 surface matching what the combined
/// Join/Create "Add Room" dialog exposes — no power-level overrides, no
/// room-version pinning, no knock/restricted join rules (those can be
/// applied post-creation via the existing set_room_join_rule, same as
/// RoomSettingsView's edit flow).
struct RoomCreateOptions
{
    std::string name;                  // m.room.name; empty = server default
    std::string topic;                 // m.room.topic; empty = omitted
    std::string room_alias_local_part; // desired alias local part; empty = no published alias
    /// "public" or "private". Maps to both the create_room `visibility`
    /// field (room-directory listing) and a PublicChat/TrustedPrivateChat
    /// preset (join_rule + history_visibility defaults).
    std::string visibility = "private";
    bool encrypted = false;    // adds an m.room.encryption initial_state event
    bool is_space = false;     // sets creation_content.type = "m.space"
    bool is_call_room = false; // sets creation_content.type = "org.matrix.msc3417.call" (MSC3417)
    std::vector<std::string> invite; // initial invitee Matrix user IDs
    /// Reason shown to invitees, e.g. "Invited to discuss project updates"
    /// (MSC4491). Empty = no reason. Sent unencrypted even in encrypted
    /// rooms — same "may be empty" convention as redact_event's reason.
    std::string invite_reason;
};

/// Options for `Client::start_room_export_async`. `out_path` is the
/// destination folder the user picked (or the parent folder for the
/// eventual `.zip` when `zip_output` is set) — the SDK decides the exact
/// filename(s) within it.
struct RoomExportOptions
{
    std::string out_path;
    /// "txt" | "html" — anything else is rejected.
    std::string format = "html";
    /// HTML only; ignored for "txt".
    bool include_images = false;
    /// Package the document (and any images) directly into a single
    /// `.zip` under `out_path` — no loose folder is ever left behind.
    bool zip_output = false;
    /// Oldest event to include, Unix ms. 0 = walk all the way back to the
    /// room's creation.
    uint64_t stop_at_ts_ms = 0;
    /// Events per window before the SDK's isolated timeline is dropped and
    /// rebuilt further back. 0 = the SDK's default.
    uint32_t window_events = 0;
    /// Fixed-order `tk::tr`/`tk::trf` templates — see
    /// `HistoryExportController::build_labels_()`. The SDK only
    /// substitutes `{0}`/`{1}` placeholders in these; it never composes
    /// English prose itself.
    std::vector<std::string> labels;
    /// Resume from a prior checkpoint's `oldest_event_id`. Empty = start
    /// from the room's newest event.
    std::string resume_from_event_id;
};

/// Progress payload for `IEventHandler::on_room_export_progress`.
struct RoomExportProgress
{
    uint64_t request_id = 0;
    std::string room_id;
    uint64_t events_written = 0;
    uint64_t bytes_written = 0;
    /// Oldest event timestamp written so far, Unix ms (0 before the first
    /// window completes).
    uint64_t oldest_ts_ms = 0;
    /// Newest event's timestamp, captured once at the start of the walk.
    uint64_t newest_ts_ms = 0;
    /// The room's `m.room.create` timestamp, Unix ms (0 if unresolvable —
    /// the UI should treat this export as indeterminate in that case,
    /// since there's no time-range to estimate a fraction against).
    uint64_t room_created_ts_ms = 0;
    /// The effective time-range cutoff this run is walking to, Unix ms; 0 =
    /// none (all the way to the room's creation). On a resumed export this
    /// reflects the checkpoint's persisted original value, not whatever
    /// the resume request sent — so the UI shows the true target
    /// regardless of how it came to be displaying this export.
    uint64_t stop_at_ts_ms = 0;
    uint64_t images_downloaded = 0;
    uint64_t images_skipped = 0;
    uint64_t images_failed = 0;
    bool reached_start = false;
    /// True for every tick fired once the walk finishes and local assembly
    /// (concatenating segments, then zipping if requested) has begun — a
    /// distinct phase from both "still paginating" and "done".
    bool finalizing = false;
    /// Assembly-phase progress: segments concatenated so far, then (if
    /// zipping) continuing into files written to the zip. Only meaningful
    /// while `finalizing` is true; 0/0 otherwise.
    uint64_t assembly_done = 0;
    uint64_t assembly_total = 0;
};

/// A persisted export checkpoint, returned by
/// `Client::room_export_checkpoint`. `exists == false` means no checkpoint
/// is on record for the room (either it was never started, or it already
/// completed and was cleared).
struct RoomExportCheckpoint
{
    bool exists = false;
    std::string room_id;
    std::string out_path;
    std::string format;
    /// Feed back as `RoomExportOptions::resume_from_event_id`.
    std::string oldest_event_id;
    uint64_t oldest_ts_ms = 0;
    uint64_t events_written = 0;
    int64_t updated_at_secs = 0;
};

/// The current user's own effective power level in a room, via ruma's
/// `RoomPowerLevels::for_user` on the Rust side — NOT a hand-rolled
/// `users`/`users_default` lookup, because room versions 12+ give room
/// creators an "infinite" power level that never appears in the `users`
/// map at all; reading `users`/`users_default` directly would misreport a
/// creator as having only `users_default`'s (often 0) power.
/// `has_explicit_override` is true when this level is fixed regardless of
/// a staged `default_role` change (an explicit per-user override, or a
/// privileged creator); `level` is `INT64_MAX` for the "infinite" creator
/// case, which sorts above any valid Matrix power level. Used to determine
/// whether a staged `RoomPermissions` change (specifically to
/// `default_role` or `change_permissions`) would lock the user out of ever
/// editing permissions again. Returned by `Client::room_own_power_level`.
struct RoomOwnPowerLevel
{
    int64_t level = 0;
    bool has_explicit_override = false;
};

/// A room's `m.fully_read` marker. `event_id` is empty when there is none;
/// `ts_ms` is that event's timestamp when the local event cache holds it,
/// else 0. Returned by `Client::fully_read_marker`.
struct FullyReadMarker
{
    std::string event_id;
    uint64_t ts_ms = 0;
};

/// Server-side key-backup state. Mirrors the encoding of the `u8`-typed
/// `state` field carried over the FFI in `BackupProgress` (see
/// `sdk/src/bridge.rs`).
enum class BackupState : uint8_t
{
    Unknown = 0,
    Disabled = 1,
    Enabled = 2,
    Downloading = 3,
    Creating = 4,
};

/// Snapshot of server-side key-backup status plus a running count of room
/// keys imported into this device. Carried by `IEventHandler::on_backup_progress`
/// and returned by `Client::backup_state()`.
struct BackupProgress
{
    BackupState state = BackupState::Unknown;
    /// Room keys imported into the local store since `start_sync` began.
    uint64_t imported_keys = 0;
    /// Best-effort total of room keys present on the server-side backup,
    /// or 0 when unknown (currently always 0 — matrix-sdk does not expose
    /// a cheap way to query this).
    uint64_t total_keys = 0;
};

/// One emoji from the 7-emoji Short Authentication String (SAS) used for
/// device cross-signing verification. Mirrors `VerificationEmoji` in the
/// Rust FFI bridge.
struct VerificationEmoji
{
    std::string symbol;      // UTF-8 emoji glyph, e.g. "🐶"
    std::string description; // English label, e.g. "Dog"
};

/// The short authentication string for one SAS flow, delivered via
/// `IEventHandler::on_sas_ready`. Mirrors `VerificationSas` in the Rust FFI
/// bridge. `decimals` (the spec's `decimal` method, three numbers in
/// 1000..=9191) is always set. `emojis` holds the 7 emoji when the `emoji`
/// method was also agreed and is empty when the other device offered decimal
/// only (MSC4405 deprecates emoji SAS).
struct VerificationSas
{
    std::vector<VerificationEmoji> emojis;
    std::array<uint16_t, 3> decimals{};
};

/// One GIF search result, surfaced via `IEventHandler::on_gif_results`. URLs
/// point at the provider CDN: `preview_url` is a small static JPEG for the
/// inline result strip; `image_url` is the animated form (MP4 preferred, WebP
/// fallback, GIF last resort, per `image_mime`) fetched at send time.
/// Mirrors the `GifResult` cxx bridge struct.
struct GifResult
{
    std::string id;
    std::string preview_url;
    std::uint32_t preview_w = 0;
    std::uint32_t preview_h = 0;
    /// Animated *send* form (MP4 preferred). Uploaded when the user picks a GIF.
    std::string image_url;
    std::uint32_t image_w = 0;
    std::uint32_t image_h = 0;
    std::string image_mime;
    /// Animated form the *strip* displays — WebP/GIF decoded natively (no video
    /// pipeline); falls back to image_url for MP4-only entries.
    std::string strip_url;
    std::string strip_mime;
};

/// One full-text message-search hit, surfaced via
/// `IEventHandler::on_search_results`. Comes from the local FTS5 index (covers
/// encrypted rooms — the bodies are already decrypted). `room_name` is resolved
/// at query time so the UI can render a result row without a lookup; jump to the
/// message via `room_id` + `event_id`. Mirrors the `SearchHit` cxx bridge struct.
struct SearchHit
{
    std::string event_id;
    std::string room_id;
    std::string room_name;
    std::string sender;
    std::string sender_name;
    std::string body;
    std::uint64_t timestamp_ms = 0;
};

/// One room from a public-room-directory search page, surfaced via
/// `IEventHandler::on_room_directory_search_results`. Mirrors the
/// `RoomDirectoryEntryFfi` cxx bridge struct; string fields are empty when
/// the server omitted the corresponding value. `join_rule` is one of
/// "public" | "knock" | "invite" | "restricted" | "knock_restricted" |
/// "private" | "unknown".
struct RoomDirectoryEntry
{
    std::string room_id;
    std::string name;
    std::string topic;
    std::string alias;
    std::string avatar_url;
    std::string join_rule;
    bool is_world_readable = false;
    std::uint64_t joined_members = 0;
};

/// One row of the per-room media index (`room_media` in `app_cache.db`),
/// surfaced via `IEventHandler::on_room_media_page`. Carries exactly what
/// `RoomMediaView` needs to render a gallery cell and open the viewer, so the
/// gallery paints without the SDK timeline being subscribed. Mirrors the
/// `MediaIndexRowFfi` cxx bridge struct. `kind`: 0 = image, 1 = video.
struct MediaIndexRow
{
    std::string event_id;
    std::uint64_t ts_ms = 0;
    std::string sender;
    std::string sender_name;
    std::string sender_avatar_mxc;
    std::uint8_t kind = 0;
    std::string caption;
    std::string src_mxc;
    bool src_encrypted = false;
    std::string src_json;
    std::string thumb_mxc;
    bool thumb_encrypted = false;
    std::string thumb_json;
    std::uint32_t media_w = 0;
    std::uint32_t media_h = 0;
    std::string blurhash;
    std::uint64_t duration_ms = 0;
    std::string video_mime;
    bool video_autoplay = false;
    bool video_loop = false;
    bool video_no_audio = false;
    bool video_hide_controls = false;
    bool video_gif = false;
    bool image_animated = false;
};

/// Summary of the local full-text search index, for the Settings panel.
/// Mirrors the `SearchIndexStats` cxx bridge struct. `backfill_done` is true
/// once the one-time history crawl has finished; `oldest_ts_ms` is 0 when the
/// index is empty.
struct SearchIndexStats
{
    std::uint64_t message_count = 0;
    std::uint64_t room_count = 0;
    std::uint64_t oldest_ts_ms = 0;
    bool backfill_done = false;
    /// On-disk size from `dbstat`; populated C++-side once per panel open (not
    /// carried through the FFI struct to avoid an O(pages) walk on every poll).
    std::uint64_t index_bytes = 0;
};

/// One persisted room-summary-backoff entry loaded from `app_cache.db` at sync-start.
/// Mirrors the `RoomSummaryBackoffEntry` cxx bridge struct.
struct RoomSummaryBackoffEntry
{
    std::string room_id;
    std::uint32_t attempts = 0;
    std::int64_t deadline_secs = 0;
};

enum class ActivityState : std::uint8_t
{
    Idle = 0,
    Running = 1,
    Error = 2,
};

/// One background job shown in the Activity Monitor. Rust-side jobs come from
/// the `ActivityEntry` cxx bridge struct; C++ jobs are added by ShellBase.
struct ActivityEntry
{
    std::string name;
    std::string group;
    /// "loop", "periodic" or "one-shot".
    std::string kind;
    ActivityState state = ActivityState::Idle;
    std::uint64_t run_count = 0;
    /// Unix epoch milliseconds; 0 if it has never run.
    std::int64_t last_started_ms = 0;
    std::int64_t last_finished_ms = 0;
    /// Last error, else a short status string; may be empty.
    std::string detail;
};

/// One persisted media-backoff entry loaded from `app_cache.db` at sync-start.
/// Mirrors the `MediaBackoffEntry` cxx bridge struct.
struct MediaBackoffEntry
{
    /// MXC URI or HTTP URL that previously failed to fetch.
    std::string url;
    /// Clamped attempt count (1–7); determines the next backoff window on
    /// subsequent failure.
    std::uint32_t attempts = 0;
    /// Unix epoch seconds (UTC) after which the URL may be retried.
    std::int64_t deadline_secs = 0;
};

/// Plain-data descriptor for a MatrixRTC call participant.
struct RtcParticipantInfo
{
    std::string participant_id;
    std::string user_id;
    std::string device_id;
    bool is_audio_muted = false;
    bool is_video_muted = false;
    bool is_screen_sharing = false;
    /// Connected to the media server without having joined the call in the room.
    bool is_unverified = false;
    /// Unverified in an unencrypted call: they receive our audio and video.
    bool hears_us = false;
    /// The member advertises the 3D call world capability.
    bool world_capable = false;
    /// This is our own participant; `participant_id` is our LiveKit identity.
    bool is_local = false;
};

/// High-level phases of the sliding-sync `RoomListService`. Surfaced via
/// `IEventHandler::on_room_list_state` so UIs can render a "Syncing
/// rooms…" indicator while the joined-room set is still being hydrated.
/// Mirrors the u8 codes in `sdk/src/client.rs` (`ROOM_LIST_STATE_*`).
enum class RoomListState : uint8_t
{
    /// Initial state — no sync has run yet.
    Init = 0,
    /// First sync is in flight; the joined-room set is filling in.
    SettingUp = 1,
    /// Recovering after Error/Terminated or a stale session window.
    Recovering = 2,
    /// Steady-state — all rooms are syncing.
    Running = 3,
    /// Sync stopped due to an error (the SDK will normally retry).
    Error = 4,
    /// Sync stopped intentionally (e.g. shutdown).
    Terminated = 5,
};

/// How far another user's cross-signing identity is trusted
/// (`Client::get_user_trust`). Mirrors the u8 codes in sdk/src/client/identity.rs.
enum class UserTrust : uint8_t
{
    Unknown = 0, ///< no cross-signing identity known
    NotVerified = 1,
    Verified = 2,
    VerificationViolation = 3, ///< was verified; identity reset since
};

/// A room member whose cryptographic identity changed (MSC4153 identity
/// pinning). Delivered as a room's full current set via
/// `IEventHandler::on_identity_status_changed`.
struct IdentityWarning
{
    enum class Kind : uint8_t
    {
        /// The identity differs from the one first seen for this user.
        /// Acknowledge with `Client::pin_user_identity`.
        Changed = 1,
        /// The identity changed after this user was verified. Blocks
        /// sending in exclude-insecure-devices mode until resolved with
        /// `Client::withdraw_user_verification`.
        VerificationBroken = 2,
    };

    std::string user_id;
    std::string display_name; // may be empty
    Kind kind = Kind::Changed;
};

} // namespace tesseract