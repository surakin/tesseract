#pragma once
#include "tesseract/sdk_localizer.h"
#include "tesseract/client.h"
#include "tesseract/image_pack.h"
#include "tesseract_sdk_bridge_cxx/bridge.h"
#include "tesseract/types.h"
#include "tesseract/utf8.h"
#include <nlohmann/json.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tesseract
{

inline Result from_ffi(const tesseract_ffi::OpResult& r)
{
    return {r.ok, tesseract::localize_sdk_message(std::string(r.message))};
}

inline RtcStartResult from_ffi(const tesseract_ffi::RtcStartResult& r)
{
    return {r.ok, tesseract::localize_sdk_message(std::string(r.message)), r.session_id};
}

inline PaginateResult from_ffi(const tesseract_ffi::PaginateResult& r)
{
    return {r.ok, tesseract::localize_sdk_message(std::string(r.message)), r.reached_start,
            r.reached_end};
}

inline Client::QrGrantBitmap from_ffi(const tesseract_ffi::QrGrantBitmap& r)
{
    return {
        .ok = r.ok,
        .message = tesseract::localize_sdk_message(std::string(r.message)),
        .pixels = std::vector<uint8_t>(r.pixels.begin(), r.pixels.end()),
        .side = r.side,
    };
}

inline Client::QrGrantAuth from_ffi(const tesseract_ffi::QrGrantAuth& r)
{
    return {
        .ok = r.ok,
        .message = tesseract::localize_sdk_message(std::string(r.message)),
        .verification_uri = std::string(r.verification_uri),
    };
}

inline VerificationSas from_ffi(const tesseract_ffi::VerificationSas& s)
{
    VerificationSas out;
    out.emojis.reserve(s.emojis.size());
    for (const auto& e : s.emojis)
    {
        out.emojis.push_back({std::string(e.symbol), std::string(e.description)});
    }
    for (size_t i = 0; i < out.decimals.size(); ++i)
    {
        out.decimals[i] = s.decimals[i];
    }
    return out;
}

inline SearchIndexStats from_ffi(const tesseract_ffi::SearchIndexStats& s)
{
    return {s.message_count, s.room_count, s.oldest_ts_ms, s.backfill_done, 0};
}

inline ActivityEntry from_ffi(const tesseract_ffi::ActivityEntry& e)
{
    return {
        .name = std::string(e.name),
        .group = std::string(e.group),
        .kind = std::string(e.kind),
        .state = e.state == 1   ? ActivityState::Running
                 : e.state == 2 ? ActivityState::Error
                                : ActivityState::Idle,
        .run_count = e.run_count,
        .last_started_ms = e.last_started_ms,
        .last_finished_ms = e.last_finished_ms,
        .detail = std::string(e.detail),
    };
}

inline MediaBackoffEntry from_ffi(const tesseract_ffi::MediaBackoffEntry& e)
{
    return {std::string(e.url), e.attempts, e.deadline_secs};
}

inline RtcParticipantInfo from_ffi(const tesseract_ffi::RtcParticipantInfo& p)
{
    return {
        std::string(p.participant_id),
        std::string(p.user_id),
        std::string(p.device_id),
        p.is_audio_muted,
        p.is_video_muted,
        p.is_screen_sharing,
        p.is_unverified,
        p.hears_us,
        p.world_capable,
        p.is_local,
    };
}

inline RoomSummaryBackoffEntry from_ffi(const tesseract_ffi::RoomSummaryBackoffEntry& e)
{
    return {std::string(e.room_id), e.attempts, e.deadline_secs};
}

inline BackupProgress from_ffi(const tesseract_ffi::BackupProgress& p)
{
    BackupState state = BackupState::Unknown;
    switch (p.state)
    {
    case 1:
        state = BackupState::Disabled;
        break;
    case 2:
        state = BackupState::Enabled;
        break;
    case 3:
        state = BackupState::Downloading;
        break;
    case 4:
        state = BackupState::Creating;
        break;
    default:
        state = BackupState::Unknown;
        break;
    }
    return {
        .state = state,
        .imported_keys = p.imported_keys,
        .total_keys = p.total_keys,
    };
}

inline ImagePack from_ffi(const tesseract_ffi::ImagePackFfi& p)
{
    std::vector<std::string> covered_by;
    covered_by.reserve(p.covered_by.size());
    for (const auto& id : p.covered_by)
    {
        covered_by.emplace_back(id);
    }
    PackSourceKind kind =
        (std::string(p.source_kind) == "room") ? PackSourceKind::Room : PackSourceKind::User;
    return {
        .id = std::string(p.id),
        .display_name = std::string(p.display_name),
        .avatar_url = std::string(p.avatar_url),
        .attribution = std::string(p.attribution),
        // Mask to the defined bits (Sticker|Emoticon) so an out-of-range
        // value from a future Rust extension can't produce an unnamed enum
        // that silently matches no picker tab.
        .usage = static_cast<PackUsage>(p.usage_mask & 0x03),
        .source_kind = kind,
        .source_room = std::string(p.source_room),
        .source_state_key = std::string(p.source_state_key),
        .is_subscribed = p.is_subscribed,
        .covered_by = std::move(covered_by),
    };
}

inline ImagePackImage from_ffi(const tesseract_ffi::ImageEntryFfi& e)
{
    return {
        .pack_id = std::string(e.pack_id),
        .shortcode = std::string(e.shortcode),
        .url = std::string(e.url),
        .body = std::string(e.body),
        .info_json = std::string(e.info_json),
        .usage = static_cast<PackUsage>(e.usage_mask & 0x03),
        .favorite = e.favorite,
    };
}

/// Recursively decode a `ParamSchema` (see `bot_command.h`) from its MSC4391
/// JSON wire shape (`{"schema_type": ..., ...}`). Used for both a
/// parameter's top-level schema and the nested `items`/`variants` schemas an
/// `array`/`union` schema carries. Any structural problem (not an object,
/// unrecognized `schema_type`, wrong-typed `type`/`literal_type`) yields
/// `ParamSchemaKind::Invalid` rather than throwing — callers skip invalid
/// parameters rather than crash on a malformed bot-authored event.
inline ParamSchema parse_param_schema(const nlohmann::json& j)
{
    ParamSchema out;
    if (!j.is_object())
    {
        return out;
    }
    const auto schema_type = j.value("schema_type", std::string());

    // Legacy MSC4391 drafts spelled room/event references as schema_type
    // "object"; they are primitives in the current draft.
    if (schema_type == "primitive" || schema_type == "object")
    {
        out.kind = ParamSchemaKind::Primitive;
        const auto t = j.value("type", std::string());
        if (t == "string")
        {
            out.primitive_type = ParamPrimitiveType::String;
        }
        else if (t == "integer")
        {
            out.primitive_type = ParamPrimitiveType::Integer;
        }
        else if (t == "boolean")
        {
            out.primitive_type = ParamPrimitiveType::Boolean;
        }
        else if (t == "user_id")
        {
            out.primitive_type = ParamPrimitiveType::UserId;
        }
        else if (t == "server_name")
        {
            out.primitive_type = ParamPrimitiveType::ServerName;
        }
        else if (t == "room_alias")
        {
            out.primitive_type = ParamPrimitiveType::RoomAlias;
        }
        else if (t == "room_id")
        {
            out.primitive_type = ParamPrimitiveType::RoomId;
        }
        else if (t == "event_id")
        {
            out.primitive_type = ParamPrimitiveType::EventId;
        }
        else
        {
            out.kind = ParamSchemaKind::Invalid;
        }
    }
    else if (schema_type == "array")
    {
        out.kind = ParamSchemaKind::Array;
        out.array_item = std::make_shared<ParamSchema>(
            j.contains("items") ? parse_param_schema(j["items"]) : ParamSchema{});
        if (out.array_item->kind == ParamSchemaKind::Invalid)
        {
            out.kind = ParamSchemaKind::Invalid;
        }
    }
    else if (schema_type == "union")
    {
        out.kind = ParamSchemaKind::Union;
        if (j.contains("variants") && j["variants"].is_array())
        {
            for (const auto& v : j["variants"])
            {
                out.union_variants.push_back(parse_param_schema(v));
            }
        }
    }
    else if (schema_type == "literal")
    {
        out.kind = ParamSchemaKind::Literal;
        out.literal_value_json = j.contains("value") ? j["value"].dump() : std::string("null");
        const auto t = j.value("literal_type", std::string());
        if (t == "string")
        {
            out.literal_type = ParamLiteralType::String;
        }
        else if (t == "integer")
        {
            out.literal_type = ParamLiteralType::Integer;
        }
        else if (t == "boolean")
        {
            out.literal_type = ParamLiteralType::Boolean;
        }
        else
        {
            out.kind = ParamSchemaKind::Invalid;
        }
    }
    else
    {
        out.kind = ParamSchemaKind::Invalid;
    }
    return out;
}

inline CommandParameter from_ffi(const tesseract_ffi::CommandParameterFfi& p)
{
    CommandParameter out;
    out.key = std::string(p.key);
    out.description = std::string(p.description_text);
    out.optional = p.optional;
    try
    {
        out.schema = parse_param_schema(nlohmann::json::parse(std::string(p.schema_json)));
    }
    catch (const nlohmann::json::exception&)
    {
        out.schema = ParamSchema{}; // kind stays Invalid
    }
    return out;
}

inline CommandDescription from_ffi(const tesseract_ffi::CommandDescriptionFfi& d)
{
    CommandDescription out;
    out.command = std::string(d.command);
    out.sender = std::string(d.sender);
    out.sender_display_name = std::string(d.sender_display_name);
    out.state_key = std::string(d.state_key);
    out.room_id = std::string(d.room_id);
    out.description = std::string(d.description_text);
    out.valid = d.valid;
    out.parameters.reserve(d.parameters.size());
    for (const auto& p : d.parameters)
    {
        out.parameters.push_back(from_ffi(p));
    }
    return out;
}

inline tesseract::ThreadInfo from_ffi(const tesseract_ffi::ThreadInfo& t)
{
    tesseract::ThreadInfo out;
    out.root_event_id = std::string(t.root_event_id);
    out.root_sender_name = std::string(t.root_sender_name);
    out.root_body = std::string(t.root_body);
    out.root_timestamp = t.root_timestamp;
    out.latest_event_id = std::string(t.latest_event_id);
    out.latest_sender_name = std::string(t.latest_sender_name);
    out.latest_body = std::string(t.latest_body);
    out.latest_timestamp = t.latest_timestamp;
    out.num_replies = t.num_replies;
    out.unread = t.unread;
    out.mentions_me = t.mentions_me;
    out.subscribed = t.subscribed;
    return out;
}

inline PinnedEvent from_ffi(const tesseract_ffi::PinnedEvent& p)
{
    return PinnedEvent{
        std::string(p.event_id),
        std::string(p.sender_name),
        std::string(p.body_preview),
        p.timestamp,
    };
}

inline RoomPermissions from_ffi(const tesseract_ffi::RoomPowerLevelsFfi& p)
{
    return RoomPermissions{
        .default_role = p.default_role,
        .send_messages = p.send_messages,
        .invite_users = p.invite_users,
        .change_settings = p.change_settings,
        .kick_users = p.kick_users,
        .ban_users = p.ban_users,
        .remove_messages = p.remove_messages,
        .notify_everyone = p.notify_everyone,
        .change_permissions = p.change_permissions,
        .start_calls = p.start_calls,
        .join_calls = p.join_calls,
    };
}

inline tesseract_ffi::RoomPowerLevelsFfi to_ffi(const RoomPermissions& p)
{
    return tesseract_ffi::RoomPowerLevelsFfi{
        .default_role = p.default_role,
        .send_messages = p.send_messages,
        .invite_users = p.invite_users,
        .change_settings = p.change_settings,
        .kick_users = p.kick_users,
        .ban_users = p.ban_users,
        .remove_messages = p.remove_messages,
        .notify_everyone = p.notify_everyone,
        .change_permissions = p.change_permissions,
        .start_calls = p.start_calls,
        .join_calls = p.join_calls,
    };
}

inline tesseract_ffi::RoomCreateOptionsFfi to_ffi(const RoomCreateOptions& o)
{
    rust::Vec<rust::String> invite;
    invite.reserve(o.invite.size());
    for (const auto& id : o.invite)
    {
        invite.push_back(id);
    }

    return tesseract_ffi::RoomCreateOptionsFfi{
        .name = o.name,
        .topic = o.topic,
        .room_alias_local_part = o.room_alias_local_part,
        .visibility = o.visibility,
        .encrypted = o.encrypted,
        .is_space = o.is_space,
        .is_call_room = o.is_call_room,
        .invite = std::move(invite),
        .invite_reason = o.invite_reason,
    };
}

inline tesseract_ffi::RoomExportOptionsFfi to_ffi(const RoomExportOptions& o)
{
    rust::Vec<rust::String> labels;
    labels.reserve(o.labels.size());
    for (const auto& l : o.labels)
    {
        labels.push_back(l);
    }

    return tesseract_ffi::RoomExportOptionsFfi{
        .out_path = utf8_lossy(o.out_path), // a folder name can be arbitrary bytes
        .format = o.format,
        .include_images = o.include_images,
        .zip_output = o.zip_output,
        .stop_at_ts_ms = o.stop_at_ts_ms,
        .window_events = o.window_events,
        .labels = std::move(labels),
        .resume_from_event_id = o.resume_from_event_id,
    };
}

inline RoomExportProgress from_ffi(const tesseract_ffi::RoomExportProgressFfi& p)
{
    return RoomExportProgress{
        .request_id = p.request_id,
        .room_id = std::string(p.room_id),
        .events_written = p.events_written,
        .bytes_written = p.bytes_written,
        .oldest_ts_ms = p.oldest_ts_ms,
        .newest_ts_ms = p.newest_ts_ms,
        .room_created_ts_ms = p.room_created_ts_ms,
        .stop_at_ts_ms = p.stop_at_ts_ms,
        .images_downloaded = p.images_downloaded,
        .images_skipped = p.images_skipped,
        .images_failed = p.images_failed,
        .reached_start = p.reached_start,
        .finalizing = p.finalizing,
        .assembly_done = p.assembly_done,
        .assembly_total = p.assembly_total,
    };
}

inline RoomExportCheckpoint from_ffi(const tesseract_ffi::RoomExportCheckpointFfi& c)
{
    return RoomExportCheckpoint{
        .exists = c.exists,
        .room_id = std::string(c.room_id),
        .out_path = std::string(c.out_path),
        .format = std::string(c.format),
        .oldest_event_id = std::string(c.oldest_event_id),
        .oldest_ts_ms = c.oldest_ts_ms,
        .events_written = c.events_written,
        .updated_at_secs = c.updated_at_secs,
    };
}

inline RoomOwnPowerLevel from_ffi(const tesseract_ffi::RoomOwnPowerLevelFfi& p)
{
    return RoomOwnPowerLevel{
        .level = p.level,
        .has_explicit_override = p.has_explicit_override,
    };
}

inline RoomSecurityState from_ffi(const tesseract_ffi::RoomSecurityStateFfi& s)
{
    return RoomSecurityState{
        .is_encrypted = s.is_encrypted,
        .join_rule = std::string(s.join_rule),
        .guest_access = s.guest_access,
        .history_visibility = std::string(s.history_visibility),
    };
}

inline ServerInfo from_ffi(const tesseract_ffi::ServerInfoFfi& s)
{
    ServerInfo out; // defaults stand in for "not fetched" when !s.ok
    if (!s.ok)
    {
        return out;
    }
    out.homeserver_url = std::string(s.homeserver_url);
    for (const auto& v : s.spec_versions)
    {
        out.spec_versions.push_back({static_cast<int>(v.major), static_cast<int>(v.minor)});
    }
    out.supports_msc3030 = s.supports_msc3030;
    // MSC3030 (Jump to Date) was stabilised in spec v1.6.
    for (const auto& sv : out.spec_versions)
    {
        if (sv.at_least(1, 6))
        {
            out.supports_msc3030 = true;
            break;
        }
    }
    out.can_change_password = s.can_change_password;
    out.can_set_displayname = s.can_set_displayname;
    out.can_set_avatar = s.can_set_avatar;
    out.supports_profile_fields = s.supports_profile_fields;
    out.profile_fields_enabled = s.profile_fields_enabled;
    out.preview_url_enabled = s.preview_url_enabled;
    out.supports_qr_grant = s.supports_qr_grant;
    out.supports_calls = s.supports_calls;
    out.default_room_version = std::string(s.default_room_version);
    out.profile_fields_stable = s.profile_fields_stable;
    out.supports_invite_reason = s.supports_invite_reason;
    out.supports_mutual_rooms = s.supports_mutual_rooms;
    out.server_name = std::string(s.server_name);
    out.server_version = std::string(s.server_version);
    out.upload_size_limit = s.upload_size_limit;
    for (const auto& f : s.login_flows)
    {
        out.login_flows.emplace_back(std::string(f));
    }
    return out;
}

inline RoomInfo from_ffi(const tesseract_ffi::RoomInfo& r)
{
    RoomInfo out{
        .id = std::string(r.id),
        .name = std::string(r.name),
        .topic = std::string(r.topic),
        .notification_count = r.notification_count,
        .highlight_count = r.highlight_count,
        .unread_count = r.unread_count,
        .muted = r.muted,
        .is_direct = r.is_direct,
        .avatar_url = std::string(r.avatar_url),
        .dm_avatar_url = std::string(r.dm_avatar_url),
        .dm_counterpart_user_id = std::string(r.dm_counterpart_user_id),
        .last_message_body = std::string(r.last_message_body),
        .last_message_sender_name = std::string(r.last_message_sender_name),
        .last_message_kind = std::string(r.last_message_kind),
        .last_message_sticker_url = std::string(r.last_message_sticker_url),
        .last_message_thumbnail_url = std::string(r.last_message_thumbnail_url),
        .last_activity_ts = r.last_activity_ts,
        .is_space = r.is_space,
        .is_call_room = r.is_call_room,
        .is_favorite = r.is_favorite,
        .is_low_priority = r.is_low_priority,
        .topic_html = std::string(r.topic_html),
        .language = std::string(r.language),
        .is_encrypted = r.is_encrypted,
        .has_active_call = r.has_active_call,
        .is_bridged = r.is_bridged,
        .bridge_network_name = std::string(r.bridge_network_name),
        .bridge_network_avatar_url = std::string(r.bridge_network_avatar_url),
        .bridge_capabilities = {.threads = r.bridge_capabilities.threads},
        .history_visibility = std::string(r.history_visibility),
        .join_rule = std::string(r.join_rule),
        .guest_access = r.guest_access,
    };
    out.pinned_events.reserve(r.pinned_events.size());
    for (const auto& p : r.pinned_events)
    {
        out.pinned_events.push_back(from_ffi(p));
    }
    out.canonical_alias = std::string(r.canonical_alias);
    out.predecessor_room_id = std::string(r.predecessor_room_id);
    for (const auto& s : r.predecessor_via)
    {
        out.predecessor_via.emplace_back(std::string(s));
    }
    out.successor_room_id = std::string(r.successor_room_id);
    out.successor_reason = std::string(r.successor_reason);
    for (const auto& s : r.successor_via)
    {
        out.successor_via.emplace_back(std::string(s));
    }
    out.successor_joined = r.successor_joined;
    out.call_members.reserve(r.call_members.size());
    for (const auto& m : r.call_members)
    {
        out.call_members.emplace_back(std::string(m));
    }
    out.call_intent = std::string(r.call_intent);
    return out;
}

inline InviteInfo from_ffi(const tesseract_ffi::InviteInfo& i)
{
    return {
        .room_id = std::string(i.room_id),
        .room_name = std::string(i.room_name),
        .room_avatar_url = std::string(i.room_avatar_url),
        .room_topic = std::string(i.room_topic),
        .is_direct = i.is_direct,
        .inviter_user_id = std::string(i.inviter_user_id),
        .inviter_display_name = std::string(i.inviter_display_name),
        .inviter_avatar_url = std::string(i.inviter_avatar_url),
        .invited_at_ts = i.invited_at_ts,
        .reason = std::string(i.reason),
    };
}

inline KnockedRoomInfo from_ffi(const tesseract_ffi::KnockedRoomInfo& i)
{
    return {
        .room_id = std::string(i.room_id),
        .room_name = std::string(i.room_name),
        .room_avatar_url = std::string(i.room_avatar_url),
        .room_topic = std::string(i.room_topic),
        .knocked_at_ts = i.knocked_at_ts,
        .reason = std::string(i.reason),
    };
}

inline KnockRequestInfo from_ffi(const tesseract_ffi::KnockRequestInfo& i)
{
    return {
        .room_id = std::string(i.room_id),
        .user_id = std::string(i.user_id),
        .display_name = std::string(i.display_name),
        .avatar_url = std::string(i.avatar_url),
        .reason = std::string(i.reason),
        .timestamp_ts = i.timestamp_ts,
    };
}

/// Build a MediaSource from the split url/encrypted_json pair carried over
/// the FFI.  Returns nullptr when url is empty (= absent source).
inline MediaSourceRef make_source(rust::Str url, rust::Str enc_json)
{
    if (url.empty())
    {
        return nullptr;
    }
    if (enc_json.empty())
    {
        return MediaSource::plain(std::string(url));
    }
    return MediaSource::encrypted(std::string(url), std::string(enc_json));
}

/// Copy every base-`Event` field (including `reactions`) from an FFI
/// `TimelineEvent` onto a freshly allocated subtype. Each branch in
/// `make_event` calls this before filling in its subtype-specific fields,
/// so adding a new base field (like `reactions`) only needs to be wired up
/// here once.
inline void assign_base(Event& ev, const tesseract_ffi::TimelineEvent& e)
{
    ev.event_id = std::string(e.event_id);
    ev.room_id = std::string(e.room_id);
    ev.sender = std::string(e.sender);
    ev.sender_name = std::string(e.sender_name);
    ev.sender_name_ambiguous = e.sender_name_ambiguous;
    ev.sender_avatar_url = std::string(e.sender_avatar_url);
    ev.sender_status_emoji = std::string(e.sender_status_emoji);
    ev.sender_status_text = std::string(e.sender_status_text);
    ev.body = std::string(e.body);
    ev.formatted_body = std::string(e.formatted_body);
    ev.timestamp = e.timestamp;

    ev.reactions.clear();
    ev.reactions.reserve(e.reactions.size());
    for (const auto& r : e.reactions)
    {
        Reaction out;
        out.key = std::string(r.key);
        out.count = r.count;
        out.reacted_by_me = r.reacted_by_me;
        if (!r.source_url.empty())
        {
            out.source = MediaSource::plain(std::string(r.source_url));
        }
        out.senders.reserve(r.senders.size());
        for (const auto& s : r.senders)
        {
            out.senders.emplace_back(std::string(s));
        }
        ev.reactions.push_back(std::move(out));
    }

    ev.read_receipts.clear();
    ev.read_receipts.reserve(e.read_receipts.size());
    for (const auto& rr : e.read_receipts)
    {
        ev.read_receipts.push_back(ReadReceipt{
            std::string(rr.user_id),
            std::string(rr.display_name),
            std::string(rr.avatar_url),
            rr.timestamp_ms,
        });
    }

    ev.bundled_url_previews_present = e.bundled_url_previews_present;
    ev.bundled_url_previews.clear();
    ev.bundled_url_previews.reserve(e.bundled_url_previews.size());
    for (const auto& p : e.bundled_url_previews)
    {
        UrlPreview out;
        out.matched_url = std::string(p.matched_url);
        out.title = std::string(p.title);
        out.description = std::string(p.description);
        out.canonical_url = std::string(p.canonical_url);
        out.image = make_source(p.image_url, p.image_encrypted_json);
        out.image_w = static_cast<int>(p.image_width);
        out.image_h = static_cast<int>(p.image_height);
        ev.bundled_url_previews.push_back(std::move(out));
    }

    ev.in_reply_to_id = std::string(e.in_reply_to_id);
    ev.in_reply_to_sender_name = std::string(e.in_reply_to_sender_name);
    ev.in_reply_to_body = std::string(e.in_reply_to_body);
    ev.in_reply_to_formatted_body = std::string(e.in_reply_to_formatted_body);
    ev.in_reply_to_deleted = e.in_reply_to_deleted;
    ev.in_reply_to_image_url = std::string(e.in_reply_to_image_url);
    ev.in_reply_to_image_encrypted_json = std::string(e.in_reply_to_image_encrypted_json);
    ev.is_edited = e.is_edited;
    ev.forwarded = e.forwarded;
    ev.forwarded_sender = std::string(e.forwarded_sender);
    ev.forwarded_sender_name = std::string(e.forwarded_sender_name);
    ev.forwarded_room_id = std::string(e.forwarded_room_id);
    ev.forwarded_event_id = std::string(e.forwarded_event_id);
    ev.forwarded_origin_ts = e.forwarded_origin_ts;
    ev.bot_command = std::string(e.bot_command);
    ev.bot_command_arguments_json = std::string(e.bot_command_arguments_json);
    ev.profile_id = std::string(e.profile_id);
    ev.profile_name = std::string(e.profile_name);
    ev.profile_avatar_set = e.profile_avatar_set;
    ev.profile_avatar_url = std::string(e.profile_avatar_url);
    ev.profile_avatar_encrypted_json = std::string(e.profile_avatar_encrypted_json);
    ev.thread_root_id = std::string(e.thread_root_id);
    ev.is_thread_root = e.is_thread_root;
    ev.thread_reply_count = e.thread_reply_count;
    ev.thread_latest_sender_name = std::string(e.thread_latest_sender_name);
    ev.thread_latest_body = std::string(e.thread_latest_body);
    ev.thread_latest_ts = e.thread_latest_ts;
    ev.pending_state = std::string(e.pending_state);
    ev.pending_error = std::string(e.pending_error);
    ev.pending_recoverable = e.pending_recoverable;
    ev.pending_txn_id = std::string(e.pending_txn_id);
    for (const auto& u : e.pending_error_users)
    {
        ev.pending_error_users.emplace_back(std::string(u));
    }
}

/// Map the stable discriminant produced by Rust's `membership_action_str`
/// (see sdk/src/client/timeline_convert.rs) to `MembershipAction`. The
/// fallback (unreachable in practice, since Rust only ever emits one of the
/// 19 known strings) is `Joined` — a safe default rather than a crash.
inline MembershipAction parse_membership_action(const std::string& s)
{
    if (s == "joined")
    {
        return MembershipAction::Joined;
    }
    if (s == "left")
    {
        return MembershipAction::Left;
    }
    if (s == "banned")
    {
        return MembershipAction::Banned;
    }
    if (s == "unbanned")
    {
        return MembershipAction::Unbanned;
    }
    if (s == "kicked")
    {
        return MembershipAction::Kicked;
    }
    if (s == "invited")
    {
        return MembershipAction::Invited;
    }
    if (s == "kicked_and_banned")
    {
        return MembershipAction::KickedAndBanned;
    }
    if (s == "invitation_accepted")
    {
        return MembershipAction::InvitationAccepted;
    }
    if (s == "invitation_rejected")
    {
        return MembershipAction::InvitationRejected;
    }
    if (s == "invitation_revoked")
    {
        return MembershipAction::InvitationRevoked;
    }
    if (s == "knocked")
    {
        return MembershipAction::Knocked;
    }
    if (s == "knock_accepted")
    {
        return MembershipAction::KnockAccepted;
    }
    if (s == "knock_retracted")
    {
        return MembershipAction::KnockRetracted;
    }
    if (s == "knock_denied")
    {
        return MembershipAction::KnockDenied;
    }
    if (s == "avatar_changed")
    {
        return MembershipAction::AvatarChanged;
    }
    if (s == "avatar_removed")
    {
        return MembershipAction::AvatarRemoved;
    }
    if (s == "display_name_changed")
    {
        return MembershipAction::DisplayNameChanged;
    }
    if (s == "display_name_removed")
    {
        return MembershipAction::DisplayNameRemoved;
    }
    if (s == "profile_changed")
    {
        return MembershipAction::ProfileChanged;
    }
    return MembershipAction::Joined;
}

/// Map the `itemtype` string carried on an FFI `GalleryItemFfi` (see
/// `sdk/src/client/timeline_convert.rs::gallery_item_ffi_from_type`) to
/// `GalleryItem::Kind`. Falls back to `File` for anything unrecognized
/// (matches the Rust-side fallback for unknown/custom MSC4274 itemtypes).
inline GalleryItem::Kind parse_gallery_item_kind(const std::string& s)
{
    if (s == "m.image")
    {
        return GalleryItem::Kind::Image;
    }
    if (s == "m.video")
    {
        return GalleryItem::Kind::Video;
    }
    if (s == "m.audio")
    {
        return GalleryItem::Kind::Audio;
    }
    return GalleryItem::Kind::File;
}

inline std::unique_ptr<Event> make_event(const tesseract_ffi::TimelineEvent& e)
{
    std::string msg_type(e.msg_type);

    if (msg_type == "m.text")
    {
        auto ev = std::make_unique<TextEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.notice")
    {
        auto ev = std::make_unique<NoticeEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.emote")
    {
        auto ev = std::make_unique<EmoteEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.image")
    {
        auto ev = std::make_unique<ImageEvent>();
        assign_base(*ev, e);
        ev->source = make_source(e.source_url, e.source_encrypted_json);
        ev->thumbnail = make_source(e.image_thumbnail_url, e.image_thumbnail_encrypted_json);
        ev->width = e.width;
        ev->height = e.height;
        ev->filename = std::string(e.image_filename);
        ev->mime_type = std::string(e.image_mime);
        ev->blurhash = std::string(e.blurhash);
        ev->animated = e.image_animated;
        return ev;
    }

    if (msg_type == "m.sticker")
    {
        auto ev = std::make_unique<StickerEvent>();
        assign_base(*ev, e);
        ev->source = make_source(e.source_url, e.source_encrypted_json);
        ev->thumbnail = make_source(e.image_thumbnail_url, e.image_thumbnail_encrypted_json);
        ev->width = e.width;
        ev->height = e.height;
        ev->blurhash = std::string(e.blurhash);
        ev->info_json = std::string(e.sticker_info_json);
        ev->animated = e.image_animated;
        return ev;
    }

    if (msg_type == "m.redacted")
    {
        auto ev = std::make_unique<RedactedEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.utd")
    {
        auto ev = std::make_unique<UtdEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.file")
    {
        auto ev = std::make_unique<FileEvent>();
        assign_base(*ev, e);
        ev->source = make_source(e.file_url, e.file_encrypted_json);
        ev->filename = std::string(e.file_filename);
        ev->mime_type = std::string(e.file_mime);
        ev->file_size = e.file_size;
        return ev;
    }

    if (msg_type == "m.audio")
    {
        auto ev = std::make_unique<AudioEvent>();
        assign_base(*ev, e);
        ev->source = make_source(e.audio_url, e.audio_encrypted_json);
        ev->mime_type = std::string(e.audio_mime);
        ev->duration_ms = e.audio_duration_ms;
        ev->filename = std::string(e.file_name);
        ev->file_size = e.file_size;
        return ev;
    }

    if (msg_type == "m.voice")
    {
        auto ev = std::make_unique<VoiceEvent>();
        assign_base(*ev, e);
        ev->source = make_source(e.audio_url, e.audio_encrypted_json);
        ev->mime_type = std::string(e.audio_mime);
        ev->duration_ms = e.audio_duration_ms;
        ev->waveform.reserve(e.audio_waveform.size());
        for (uint16_t amp : e.audio_waveform)
        {
            ev->waveform.push_back(amp);
        }
        return ev;
    }

    if (msg_type == "m.video")
    {
        auto ev = std::make_unique<VideoEvent>();
        assign_base(*ev, e);
        ev->source = make_source(e.source_url, e.source_encrypted_json);
        ev->thumbnail = make_source(e.video_thumbnail_url, e.video_thumbnail_encrypted_json);
        ev->mime_type = std::string(e.video_mime);
        ev->width = e.width;
        ev->height = e.height;
        ev->duration_ms = e.video_duration_ms;
        ev->filename = std::string(e.image_filename);
        ev->autoplay = e.video_autoplay;
        ev->loop = e.video_loop;
        ev->no_audio = e.video_no_audio;
        ev->hide_controls = e.video_hide_controls;
        ev->gif = e.video_gif;
        ev->blurhash = std::string(e.blurhash);
        return ev;
    }

    if (msg_type == "virtual.date_divider")
    {
        auto ev = std::make_unique<DaySeparatorEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "virtual.read_marker")
    {
        auto ev = std::make_unique<ReadMarkerEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "virtual.timeline_start")
    {
        auto ev = std::make_unique<TimelineStartEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.location")
    {
        auto ev = std::make_unique<LocationEvent>();
        assign_base(*ev, e);
        ev->lat = e.location_lat;
        ev->lon = e.location_lon;
        ev->description = std::string(e.location_description);
        ev->live_share = e.location_live_share;
        ev->live = e.location_live;
        ev->awaiting_fix = e.location_awaiting_fix;
        ev->live_expires_ms = e.location_live_expires_ms;
        ev->updated_ms = e.location_updated_ms;
        return ev;
    }

    if (msg_type == "m.poll")
    {
        auto ev = std::make_unique<PollEvent>();
        assign_base(*ev, e);
        ev->max_selections = e.poll_max_selections;
        ev->ended = e.poll_ended;
        ev->results_visible = e.poll_results_visible;
        ev->total_votes = e.poll_total_votes;
        for (const auto& a : e.poll_answers)
        {
            PollAnswer pa;
            pa.id = std::string(a.id);
            pa.text = std::string(a.text);
            pa.votes = a.votes;
            pa.mine = a.mine;
            ev->answers.push_back(std::move(pa));
        }
        return ev;
    }

    if (msg_type == "m.room.pinned_events")
    {
        auto ev = std::make_unique<PinnedStateEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.room.name")
    {
        auto ev = std::make_unique<RoomNameStateEvent>();
        assign_base(*ev, e);
        ev->new_name = std::string(e.room_name_new);
        ev->old_name = std::string(e.room_name_old);
        return ev;
    }

    if (msg_type == "m.room.topic")
    {
        auto ev = std::make_unique<RoomTopicStateEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.room.tombstone")
    {
        auto ev = std::make_unique<RoomTombstoneStateEvent>();
        assign_base(*ev, e);
        ev->replacement_room_id = std::string(e.replacement_room_id);
        return ev;
    }

    if (msg_type == "m.state")
    {
        auto ev = std::make_unique<StateEvent>();
        assign_base(*ev, e);
        ev->state_type = std::string(e.state_type);
        ev->state_key = std::string(e.state_key);
        ev->change = std::string(e.state_change);
        ev->params.reserve(e.state_params.size());
        for (const auto& p : e.state_params)
        {
            ev->params.emplace_back(std::string(p));
        }
        return ev;
    }

    if (msg_type == "org.matrix.msc4075.rtc.notification")
    {
        auto ev = std::make_unique<CallNotificationEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.room.member")
    {
        auto ev = std::make_unique<MembershipStateEvent>();
        assign_base(*ev, e);
        ev->action = parse_membership_action(std::string(e.membership_action));
        ev->target_user_id = std::string(e.membership_target_user_id);
        ev->target_display_name = std::string(e.membership_target_name);
        ev->target_old_display_name = std::string(e.membership_target_old_name);
        ev->target_avatar_url = std::string(e.membership_target_avatar_url);
        ev->reason = std::string(e.membership_reason);
        return ev;
    }

    if (msg_type == "dev.unhandled")
    {
        auto ev = std::make_unique<DevUnhandledEvent>();
        assign_base(*ev, e);
        return ev;
    }

    if (msg_type == "m.gallery")
    {
        auto ev = std::make_unique<GalleryEvent>();
        assign_base(*ev, e);
        ev->items.reserve(e.gallery_items.size());
        for (const auto& gi : e.gallery_items)
        {
            GalleryItem item;
            item.kind = parse_gallery_item_kind(std::string(gi.itemtype));
            item.body = std::string(gi.body);
            item.source = make_source(gi.source_url, gi.source_encrypted_json);
            item.thumbnail = make_source(gi.thumbnail_url, gi.thumbnail_encrypted_json);
            item.width = gi.width;
            item.height = gi.height;
            item.mime_type = std::string(gi.mime);
            item.filename = std::string(gi.filename);
            item.file_size = gi.file_size;
            item.duration_ms = gi.duration_ms;
            item.waveform.reserve(gi.waveform.size());
            for (uint16_t amp : gi.waveform)
            {
                item.waveform.push_back(amp);
            }
            item.blurhash = std::string(gi.blurhash);
            item.animated = gi.animated;
            ev->items.push_back(std::move(item));
        }
        return ev;
    }

    // Fallback for unhandled message types
    auto ev = std::make_unique<UnhandledEvent>(msg_type);
    assign_base(*ev, e);
    return ev;
}

template <typename T, typename U>
std::vector<T> ffi_vec(const rust::Vec<U>& src)
{
    std::vector<T> out;
    out.reserve(src.size());
    for (const auto& x : src)
    {
        out.push_back(from_ffi(x));
    }
    return out;
}

} // namespace tesseract