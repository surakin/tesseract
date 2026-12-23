#pragma once
/// This header is included by the cxx-generated Rust bridge (see sdk/src/lib.rs).
/// It maps the Rust extern "C++" type EventHandlerBridge to the concrete C++ type
/// that wraps tesseract::IEventHandler.

#include "rust/cxx.h"
#include "event_handler.h"
#include "types.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>

// Forward declarations for cxx-generated types.
namespace tesseract_ffi
{
struct TimelineEvent;
struct RoomInfo;
struct InviteInfo;
struct KnockedRoomInfo;
struct BackupProgress;
struct VerificationEmoji;
struct VerificationSas;
struct GifResult;
struct SearchHit;
struct RoomDirectoryEntryFfi;
struct MediaIndexRowFfi;
struct RtcParticipantInfo;
struct RoomSecurityStateFfi;
struct ServerInfoFfi;
struct PresenceFfi;
struct RoomExportProgressFfi;
} // namespace tesseract_ffi

namespace tesseract_ffi
{

/// Thread-safe slot holding the non-owning IEventHandler pointer the bridge
/// dispatches to. The bridge reads the handler through this slot under a mutex,
/// so detach() (called during sync teardown) is observed atomically by any
/// callback already executing on a worker thread.
///
/// Why this exists: the Rust sync loop's stop_sync() aborts its tasks, but
/// tokio abort() only *requests* cancellation — a task already running a
/// synchronous C++ callback through this bridge runs to its next await point
/// before it actually stops, so a late callback can still fire after stop_sync
/// returns (see sdk/src/client/sync.rs::stop_sync). The shell tears the
/// IEventHandler down shortly after stop_sync(); without this slot, that late
/// callback would dereference a dangling handler. Detaching the slot inside
/// Client::stop_sync() (before the handler dies) makes the null check in every
/// callback below live, so the stray callback drops cleanly instead.
class HandlerSlot
{
public:
    explicit HandlerSlot(tesseract::IEventHandler* handler) : handler_(handler)
    {
    }

    /// Sever the link to the IEventHandler. Waits for any callback running
    /// through with_handler() to return, so the shell can destroy the handler
    /// as soon as this returns. After it returns, with_handler() is a no-op.
    /// Idempotent; safe to call from any thread.
    void detach() noexcept
    {
        std::unique_lock<std::shared_mutex> lk(mutex_);
        handler_ = nullptr;
    }

    /// True while the slot still routes to `handler` (false once detached).
    bool routes_to(const tesseract::IEventHandler* handler) const
    {
        std::shared_lock<std::shared_mutex> lk(mutex_);
        return handler_ == handler;
    }

    /// Call `fn` with the handler, holding the slot shared for the whole call,
    /// so detach() cannot finish while `fn` is still using the handler. Returns
    /// false without calling `fn` once detached.
    template <class F>
    bool with_handler(F&& fn) const
    {
        std::shared_lock<std::shared_mutex> lk(mutex_);
        if (!handler_)
        {
            return false;
        }
        fn(handler_);
        return true;
    }

private:
    mutable std::shared_mutex mutex_;
    tesseract::IEventHandler* handler_; // non-owning
};

/// Concrete bridge object whose pointer is handed to the Rust sync loop.
/// Rust holds a UniquePtr<EventHandlerBridge> and calls the methods below.
class EventHandlerBridge
{
public:
    explicit EventHandlerBridge(std::shared_ptr<HandlerSlot> slot) : slot_(std::move(slot))
    {
    }

    /// Atomically reset the room's timeline to `snapshot` (oldest-first).
    void on_timeline_reset(rust::Str room_id, const rust::Vec<TimelineEvent>& snapshot) const;

    /// Insert `event` at visible-index `index` in `room_id`'s timeline.
    void on_message_inserted(rust::Str room_id, std::uint64_t index,
                             const TimelineEvent& event) const;

    /// Replace the event currently at visible-index `index` with `event`.
    void on_message_updated(rust::Str room_id, std::uint64_t index,
                            const TimelineEvent& event) const;

    /// Remove the event at visible-index `index`.
    void on_message_removed(rust::Str room_id, std::uint64_t index) const;

    /// Batch prepend: N events added at front (back-pagination). Oldest-first.
    void on_messages_prepended(rust::Str room_id, const rust::Vec<TimelineEvent>& events) const;
    /// Batch append: N events added at end. Oldest-first.
    void on_messages_appended(rust::Str room_id, const rust::Vec<TimelineEvent>& events) const;
    /// Batch update: parallel arrays of visible-indices and replacement events.
    void on_messages_updated_batch(rust::Str room_id, const rust::Vec<std::uint64_t>& indices,
                                   const rust::Vec<TimelineEvent>& events) const;

    void on_rooms_updated(const rust::Vec<RoomInfo>& rooms) const;
    void on_invites_updated(const rust::Vec<InviteInfo>& invites) const;
    void on_my_knocks_updated(const rust::Vec<KnockedRoomInfo>& knocks) const;
    void on_error(rust::Str context, rust::Str message, bool soft_logout) const;
    void on_server_reachability(bool reachable) const;
    void on_session_refreshed(rust::Str session_json) const;
    void on_backup_progress(const BackupProgress& progress) const;
    void on_enable_recovery_progress(std::uint8_t step, rust::Str recovery_key,
                                     std::uint32_t backed_up, std::uint32_t total) const;
    void on_crypto_reset_result(bool ok, rust::Str message) const;
    void on_room_list_state(std::uint8_t state) const;
    void on_inflight_changed(std::uint32_t count) const;
    void on_inflight_changed_debug(std::uint32_t count, rust::Str urls) const;
    void on_image_packs_updated() const;
    void on_threads_updated(rust::Str room_id) const;
    void on_knock_requests_updated(rust::Str room_id) const;
    void on_bot_commands_updated(rust::Str room_id) const;
    void on_room_world_changed(rust::Str room_id) const;
    void on_media_ready(std::uint64_t request_id, rust::Slice<const uint8_t> bytes) const;
    void on_media_chunk(std::uint64_t request_id, rust::Slice<const uint8_t> chunk,
                        std::uint8_t status, std::uint64_t total_size) const;
    void on_url_preview_ready(std::uint64_t request_id, rust::Str preview_json) const;
    void on_gif_results(std::uint64_t request_id, const rust::Vec<GifResult>& results) const;
    void on_gif_search_failed(std::uint64_t request_id, rust::Str message) const;
    void on_forward_done(std::uint64_t request_id) const;
    void on_forward_failed(std::uint64_t request_id, rust::Str message) const;
    void on_space_child_summary_ready(std::uint64_t request_id, rust::Str summary_json) const;
    void on_server_info_ready(std::uint64_t request_id, const ServerInfoFfi& info) const;
    void on_media_preview_config_ready(std::uint64_t request_id, rust::Str config_json) const;
    void on_room_preview_override_ready(std::uint64_t request_id, rust::Str override_json) const;
    void on_room_security_state_ready(std::uint64_t request_id,
                                      const RoomSecurityStateFfi& state) const;
    void on_search_results(std::uint64_t request_id, const rust::Vec<SearchHit>& results) const;
    void on_search_failed(std::uint64_t request_id, rust::Str message) const;
    void on_room_directory_search_results(std::uint64_t request_id,
                                          const rust::Vec<RoomDirectoryEntryFfi>& entries,
                                          bool reached_end) const;
    void on_room_directory_search_failed(std::uint64_t request_id, rust::Str message) const;
    void on_paginate_result(std::uint64_t request_id, bool ok, bool reached_start, bool reached_end,
                            rust::Str message) const;
    void on_media_view_paginate_result(std::uint64_t request_id, bool ok, bool reached_start,
                                       std::uint64_t media_count, rust::Str message) const;
    void on_room_media_page(std::uint64_t request_id, const rust::Vec<MediaIndexRowFfi>& rows,
                            bool reached_db_end, std::uint64_t total) const;
    void on_room_export_progress(const RoomExportProgressFfi& progress) const;
    void on_room_export_complete(std::uint64_t request_id, bool ok, bool cancelled,
                                 bool reached_start, rust::Str out_path,
                                 std::uint64_t events_written, std::uint64_t bytes_written,
                                 rust::Str message) const;
    void on_room_action_complete(std::uint64_t request_id, bool ok, rust::Str joined_room_id,
                                 rust::Str message) const;
    void on_upload_complete(std::uint64_t request_id, bool ok, rust::Str message) const;
    void on_upload_progress(std::uint64_t request_id, std::uint64_t current_bytes,
                            std::uint64_t total_bytes) const;
    void on_profile_field_result(std::uint64_t request_id, rust::Str key, bool ok,
                                 rust::Str message) const;
    void on_extended_profile_ready(std::uint64_t request_id, rust::Str profile_json) const;
    void on_mutual_rooms_ready(std::uint64_t request_id, rust::Str json) const;
    void on_account_prefs_updated(rust::Str json) const;
    void on_media_preview_config_updated(rust::Str json) const;
    void on_own_profile_changed(bool has_display_name, rust::Str display_name, bool has_avatar_url,
                                rust::Str avatar_url) const;
    void on_room_media_preview_override_updated(rust::Str room_id, rust::Str json) const;
    void on_notification(rust::Str room_id, rust::Str room_name, rust::Str sender, rust::Str body,
                         bool is_mention, rust::Slice<const uint8_t> avatar_bytes,
                         rust::Slice<const uint8_t> image_bytes, rust::Str event_id) const;

    void on_verification_request(rust::Str flow_id, rust::Str user_id, rust::Str device_id,
                                 bool incoming) const;
    void on_sas_ready(rust::Str flow_id, const VerificationSas& sas) const;
    void on_verification_done(rust::Str flow_id) const;
    void on_verification_cancelled(rust::Str flow_id, rust::Str cancel_code) const;
    void on_verification_state_changed(bool verified) const;
    void on_recovery_state_changed(std::uint8_t state) const;

    void on_typing_changed(rust::Str room_id, const rust::Vec<rust::String>& user_ids) const;

    void on_user_identities_changed(const rust::Vec<rust::String>& user_ids) const;

    void on_identity_status_changed(rust::Str room_id, const rust::Vec<rust::String>& user_ids,
                                    const rust::Vec<rust::String>& display_names,
                                    const rust::Vec<std::uint8_t>& kinds) const;

    void on_presence_changed(const tesseract_ffi::PresenceFfi& presence) const;

    /// Thread-timeline callbacks — mirror of the four room-timeline callbacks
    /// above with an additional `thread_root` parameter.
    void on_thread_reset(rust::Str room_id, rust::Str thread_root,
                         const rust::Vec<TimelineEvent>& snapshot) const;
    void on_thread_inserted(rust::Str room_id, rust::Str thread_root, std::uint64_t index,
                            const TimelineEvent& ev) const;
    void on_thread_updated(rust::Str room_id, rust::Str thread_root, std::uint64_t index,
                           const TimelineEvent& ev) const;
    void on_thread_removed(rust::Str room_id, rust::Str thread_root, std::uint64_t index) const;
    void on_thread_messages_prepended(rust::Str room_id, rust::Str thread_root,
                                      const rust::Vec<TimelineEvent>& events) const;
    void on_thread_messages_appended(rust::Str room_id, rust::Str thread_root,
                                     const rust::Vec<TimelineEvent>& events) const;

    // MatrixRTC call event callbacks.
    void on_rtc_invitation(rust::Str room_id, rust::Str slot_id, rust::Str caller_user_id,
                           rust::Str call_intent, std::uint64_t lifetime_ms,
                           rust::Str notification_event_id) const;
    void on_rtc_participant_joined(std::uint64_t session_id, const RtcParticipantInfo& info) const;
    void on_rtc_participant_left(std::uint64_t session_id, rust::Str participant_id) const;
    void on_rtc_participant_updated(std::uint64_t session_id, const RtcParticipantInfo& info) const;
    void on_rtc_session_ended(std::uint64_t session_id, rust::Str reason) const;
    void on_rtc_video_frame(std::uint64_t session_id, rust::Str participant_id, std::uint32_t width,
                            std::uint32_t height, rust::Slice<const uint8_t> rgba) const;
    void on_rtc_world_frame(std::uint64_t session_id, rust::Str participant_id,
                            rust::Slice<const uint8_t> payload) const;
    void on_rtc_screen_frame(std::uint64_t session_id, rust::Str participant_id,
                             std::uint32_t width, std::uint32_t height,
                             rust::Slice<const uint8_t> rgba) const;
    void on_rtc_audio_frame(std::uint64_t session_id, rust::Str participant_id,
                            rust::Slice<const int16_t> samples, std::uint32_t sample_rate,
                            std::uint32_t num_channels) const;

private:
    // Shared, mutex-guarded handler slot. `const`: the shared_ptr is set once
    // and never reassigned, so the worker-thread reads of it are data-race-free
    // by construction. The handler *value* is loaded under the slot's mutex via
    // slot_->load(), so detach() (run during teardown) is observed atomically
    // and the callbacks below drop cleanly afterwards. Client::Impl holds the
    // other shared_ptr to this same slot, so a single detach() severs every
    // live bridge at once.
    const std::shared_ptr<HandlerSlot> slot_;
};

/// Synchronously persist a refreshed OAuth session blob to the platform
/// secret store (see SessionStore::save_account). Invoked by matrix-sdk's
/// save_session_callback through the cxx bridge on a worker thread; `user_id`
/// is the full MXID the session belongs to. Unlike the EventHandlerBridge
/// callbacks this is a free function: it has no dependence on a live
/// IEventHandler, so it stays valid across sync start/stop and during the
/// runtime teardown the synchronous callback exists to survive.
void persist_session(rust::Str user_id, rust::Str session_json);

} // namespace tesseract_ffi
