#include "app/EventHandlerBase.h"
#include "app/ShellBase.h"
#include <tesseract/session_store.h>

#include <string>

namespace tesseract
{

// Every callback posted to the UI thread runs its handler inside an
// EventAccountScope naming this bridge's account: every account's Client
// reports through the same shell, and a room shared by two accounts has one
// room_id, so the handlers use the scope to update the main window only for
// the active account and each pop-out only for the account that opened it
// (including results of requests a pop-out made on its own account).
void EventHandlerBase::on_timeline_reset(const std::string& room_id, EventList snapshot)
{
    // Wrap in shared_ptr so the move-only lambda is copy-constructible
    // (std::function requires a copyable target).
    struct Payload
    {
        std::string rid;
        EventList snap;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, std::move(snapshot)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_timeline_reset_ui_(std::move(p->rid), std::move(p->snap));
        });
}

void EventHandlerBase::on_message_inserted(const std::string& room_id, std::size_t index,
                                           std::unique_ptr<Event> event)
{
    struct Payload
    {
        std::string rid;
        std::size_t idx;
        std::unique_ptr<Event> ev;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, index, std::move(event)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_message_inserted_ui_(std::move(p->rid), p->idx, std::move(p->ev));
        });
}

void EventHandlerBase::on_message_updated(const std::string& room_id, std::size_t index,
                                          std::unique_ptr<Event> event)
{
    struct Payload
    {
        std::string rid;
        std::size_t idx;
        std::unique_ptr<Event> ev;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, index, std::move(event)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_message_updated_ui_(std::move(p->rid), p->idx, std::move(p->ev));
        });
}

void EventHandlerBase::on_message_removed(const std::string& room_id, std::size_t index)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id, idx = index]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_message_removed_ui_(std::move(rid), idx);
        });
}

void EventHandlerBase::on_thread_reset(const std::string& room_id, const std::string& thread_root,
                                       EventList snapshot)
{
    struct Payload
    {
        std::string rid;
        std::string root;
        EventList snap;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, thread_root, std::move(snapshot)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_thread_reset_ui_(std::move(p->rid), std::move(p->root),
                                           std::move(p->snap));
        });
}

void EventHandlerBase::on_thread_inserted(const std::string& room_id,
                                          const std::string& thread_root, std::size_t index,
                                          std::unique_ptr<Event> event)
{
    struct Payload
    {
        std::string rid;
        std::string root;
        std::size_t idx;
        std::unique_ptr<Event> ev;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, thread_root, index, std::move(event)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_thread_inserted_ui_(std::move(p->rid), std::move(p->root), p->idx,
                                              std::move(p->ev));
        });
}

void EventHandlerBase::on_thread_updated(const std::string& room_id, const std::string& thread_root,
                                         std::size_t index, std::unique_ptr<Event> event)
{
    struct Payload
    {
        std::string rid;
        std::string root;
        std::size_t idx;
        std::unique_ptr<Event> ev;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, thread_root, index, std::move(event)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_thread_updated_ui_(std::move(p->rid), std::move(p->root), p->idx,
                                             std::move(p->ev));
        });
}

void EventHandlerBase::on_thread_removed(const std::string& room_id, const std::string& thread_root,
                                         std::size_t index)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id, root = thread_root, idx = index]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_thread_removed_ui_(std::move(rid), std::move(root), idx);
        });
}

void EventHandlerBase::on_messages_prepended(const std::string& room_id, EventList events)
{
    struct Payload
    {
        std::string rid;
        EventList evs;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, std::move(events)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_messages_prepended_ui_(std::move(p->rid), std::move(p->evs));
        });
}

void EventHandlerBase::on_messages_appended(const std::string& room_id, EventList events)
{
    struct Payload
    {
        std::string rid;
        EventList evs;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, std::move(events)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_messages_appended_ui_(std::move(p->rid), std::move(p->evs));
        });
}

void EventHandlerBase::on_messages_updated_batch(const std::string& room_id,
                                                 std::vector<std::size_t> indices, EventList events)
{
    struct Payload
    {
        std::string rid;
        std::vector<std::size_t> idxs;
        EventList evs;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, std::move(indices), std::move(events)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_messages_updated_batch_ui_(std::move(p->rid), std::move(p->idxs),
                                                     std::move(p->evs));
        });
}

void EventHandlerBase::on_thread_messages_prepended(const std::string& room_id,
                                                    const std::string& thread_root,
                                                    EventList events)
{
    struct Payload
    {
        std::string rid;
        std::string root;
        EventList evs;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, thread_root, std::move(events)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_thread_messages_prepended_ui_(std::move(p->rid), std::move(p->root),
                                                        std::move(p->evs));
        });
}

void EventHandlerBase::on_thread_messages_appended(const std::string& room_id,
                                                   const std::string& thread_root, EventList events)
{
    struct Payload
    {
        std::string rid;
        std::string root;
        EventList evs;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, thread_root, std::move(events)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_thread_messages_appended_ui_(std::move(p->rid), std::move(p->root),
                                                       std::move(p->evs));
        });
}

void EventHandlerBase::on_threads_updated(const std::string& room_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_threads_updated_ui_(std::move(rid));
        });
}

void EventHandlerBase::on_knock_requests_updated(const std::string& room_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_knock_requests_updated_ui_(std::move(rid));
        });
}

void EventHandlerBase::on_room_world_changed(const std::string& room_id)
{
    shell()->post_to_ui_(
        [shell = shell(), uid = user_id_, rid = room_id]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_world_changed_ui_(std::move(rid));
        });
}

void EventHandlerBase::on_media_ready(std::uint64_t request_id,
                                      const std::vector<std::uint8_t>& bytes)
{
    auto b = std::make_shared<std::vector<std::uint8_t>>(bytes);
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, b]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_media_ready_ui_(request_id, std::move(*b));
        });
}

void EventHandlerBase::on_media_chunk(std::uint64_t request_id,
                                      const std::vector<std::uint8_t>& chunk, std::uint8_t status,
                                      std::uint64_t total_size)
{
    auto c = std::make_shared<std::vector<std::uint8_t>>(chunk);
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, c, status, total_size]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_media_chunk_ui_(request_id, std::move(*c), status, total_size);
        });
}

void EventHandlerBase::on_url_preview_ready(std::uint64_t request_id,
                                            const std::string& preview_json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, json = preview_json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_url_preview_ready_ui_(request_id, std::move(json));
        });
}

void EventHandlerBase::on_gif_results(std::uint64_t request_id,
                                      const std::vector<GifResult>& results)
{
    auto r = std::make_shared<std::vector<GifResult>>(results);
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, r]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            // A new result set is a fresh popup session: retry failed strips.
            shell->reset_gif_failures_();
            // Fan out to every open pop-out first (copy), then the main window's
            // own controller (move). request_ids are process-global, so only the
            // composer that issued the search matches.
            shell->dispatch_gif_to_secondary_windows_(request_id, *r);
            shell->handle_gif_results_ui_(request_id, std::move(*r));
        });
}

void EventHandlerBase::on_gif_search_failed(std::uint64_t request_id, const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->dispatch_gif_failed_to_secondary_windows_(request_id, msg);
            shell->handle_gif_search_failed_ui_(request_id, std::move(msg));
        });
}

void EventHandlerBase::on_forward_done(std::uint64_t request_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_forward_done_ui_(request_id);
        });
}

void EventHandlerBase::on_forward_failed(std::uint64_t request_id, const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_forward_failed_ui_(request_id, std::move(msg));
        });
}

void EventHandlerBase::on_space_child_summary_ready(std::uint64_t request_id,
                                                    const std::string& summary_json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, json = summary_json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_space_child_summary_ready_ui_(request_id, std::move(json));
        });
}

void EventHandlerBase::on_server_info_ready(std::uint64_t request_id, const ServerInfo& info)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, info]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_server_info_async_ready_ui_(request_id, std::move(info));
        });
}

void EventHandlerBase::on_search_results(std::uint64_t request_id,
                                         const std::vector<SearchHit>& results)
{
    auto r = std::make_shared<std::vector<SearchHit>>(results);
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, r]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            // Route by which pending map owns this id.
            if (shell->in_room_search_pending_.contains(request_id))
            {
                shell->handle_in_room_search_results_ui_(request_id, std::move(*r));
            }
            else if (shell->thread_search_pending_.contains(request_id))
            {
                shell->handle_thread_search_results_ui_(request_id, std::move(*r));
            }
            else
            {
                shell->handle_search_results_ui_(request_id, std::move(*r));
            }
        });
}

void EventHandlerBase::on_search_failed(std::uint64_t request_id, const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            if (shell->in_room_search_pending_.contains(request_id))
            {
                shell->handle_in_room_search_failed_ui_(request_id, std::move(msg));
            }
            else if (shell->thread_search_pending_.contains(request_id))
            {
                shell->handle_thread_search_failed_ui_(request_id, std::move(msg));
            }
            else
            {
                shell->handle_search_failed_ui_(request_id, std::move(msg));
            }
        });
}

void EventHandlerBase::on_paginate_result(std::uint64_t request_id, bool ok, bool reached_start,
                                          bool reached_end, const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, ok, reached_start, reached_end,
         msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_paginate_result_ui_(request_id, ok, reached_start, reached_end,
                                              std::move(msg));
        });
}

void EventHandlerBase::on_media_view_paginate_result(std::uint64_t request_id, bool ok,
                                                     bool reached_start, std::uint64_t media_count,
                                                     const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, ok, reached_start, media_count,
         msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_media_view_paginate_result_ui_(request_id, ok, reached_start, media_count,
                                                         std::move(msg));
        });
}

void EventHandlerBase::on_room_media_page(std::uint64_t request_id,
                                          const std::vector<tesseract::MediaIndexRow>& rows,
                                          bool reached_db_end, std::uint64_t total)
{
    auto r = std::make_shared<std::vector<tesseract::MediaIndexRow>>(rows);
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, r, reached_db_end, total]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_media_page_ui_(request_id, std::move(*r), reached_db_end, total);
        });
}

void EventHandlerBase::on_room_export_progress(const tesseract::RoomExportProgress& progress)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, progress]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_export_progress_ui_(progress);
        });
}

void EventHandlerBase::on_room_export_complete(std::uint64_t request_id, bool ok, bool cancelled,
                                               bool reached_start, const std::string& out_path,
                                               std::uint64_t events_written,
                                               std::uint64_t bytes_written,
                                               const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, ok, cancelled, reached_start,
         out_path = out_path, events_written, bytes_written, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_export_complete_ui_(request_id, ok, cancelled, reached_start,
                                                   std::move(out_path), events_written,
                                                   bytes_written, std::move(msg));
        });
}

void EventHandlerBase::on_rooms_updated(const std::vector<RoomInfo>& rooms)
{
    auto rs = rooms; // one copy; moved into the lambda below
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rs = std::move(rs)]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->push_rooms_(std::move(uid), std::move(rs));
        });
}

void EventHandlerBase::on_invites_updated(const std::vector<InviteInfo>& invites)
{
    auto inv = invites; // one copy; moved into the lambda below
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, inv = std::move(inv)]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->push_invites_(std::move(uid), std::move(inv));
        });
}

void EventHandlerBase::on_my_knocks_updated(const std::vector<KnockedRoomInfo>& knocks)
{
    auto k = knocks; // one copy; moved into the lambda below
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, k = std::move(k)]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->push_my_knocks_(std::move(uid), std::move(k));
        });
}

void EventHandlerBase::on_sync_error(const std::string& context, const std::string& description,
                                     bool soft_logout)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, ctx = context, desc = description,
         sl = soft_logout]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_sync_error_ui_(std::move(ctx), std::move(uid), std::move(desc), sl);
        });
}

void EventHandlerBase::on_server_reachability(bool reachable)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, reachable]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            if (!reachable)
            {
                shell->handle_offline_ui_();
                shell->mark_server_info_stale_();
            }
            else if (shell->event_account_offline_())
            {
                shell->handle_online_ui_();
            }
        });
}

void EventHandlerBase::on_session_saved(const std::string& session_json)
{
    if (!user_id_.empty())
    {
        // Through the same ordered queue as matrix-sdk's save callback
        // (persist_session), never a direct write: a direct write could be
        // overtaken by an older queued one and roll the token back. The
        // queue's writer uses save_session_update, so a store-encryption key
        // persisted at login time is kept. Not flushed here: draining would
        // block this SDK callback on every queued write, keyring prompts
        // included. The shell flushes once in ~ShellBase().
        SessionStore::queue_session_update(user_id_, session_json);
    }
}

void EventHandlerBase::on_backup_progress(const BackupProgress& progress)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p = progress]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_backup_progress_ui_(p);
        });
}

void EventHandlerBase::on_enable_recovery_progress(uint8_t step, const std::string& recovery_key,
                                                   uint32_t backed_up, uint32_t total)
{
    auto* s = shell();
    std::string key = recovery_key;
    s->post_to_ui_(
        [s, uid = user_id_, step, key, backed_up, total]()
        {
            ShellBase::EventAccountScope scope(*s, uid);
            s->handle_enable_recovery_progress_ui_(step, key, backed_up, total);
        });
}

void EventHandlerBase::on_crypto_reset_result(bool ok, const std::string& message)
{
    auto* s = shell();
    std::string msg = message;
    s->post_to_ui_(
        [s, uid = user_id_, ok, msg]()
        {
            ShellBase::EventAccountScope scope(*s, uid);
            s->handle_crypto_reset_result_ui_(ok, msg);
        });
}

void EventHandlerBase::on_room_list_state(RoomListState state)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, s = state]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->push_room_list_state_(s);
            shell->on_room_list_state_ui_();
            shell->on_inflight_ui_();
            if (s == RoomListState::Running)
            {
                shell->handle_room_list_running_ui_();
                shell->refresh_server_info_after_reconnect_();
                shell->begin_server_info_fetch_();
                if (shell->event_account_offline_())
                {
                    shell->handle_online_ui_();
                }
            }
        });
}

void EventHandlerBase::on_inflight_changed(uint32_t count)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, n = count]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            // Use the count that Rust passed at callback time.  A live re-read
            // via in_flight_count() (SH_FFI) would block the UI thread whenever
            // a MUT_FFI caller is queued, causing visible freezes.  Out-of-order
            // delivery is possible in theory but self-corrects on the next
            // callback; a briefly stale spinner is far preferable to a freeze.
            shell->note_inflight_(n);
            if (shell->inflight_needs_anim_())
            {
                shell->start_inflight_tick_();
            }
            else
            {
                shell->stop_inflight_tick_();
            }
            shell->on_inflight_ui_();
        });
}

#ifndef NDEBUG
void EventHandlerBase::on_inflight_changed_debug(uint32_t count, std::string urls)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, n = count, u = std::move(urls)]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->note_inflight_(n);
            shell->last_inflight_urls_ = std::move(u);
            if (shell->inflight_needs_anim_())
            {
                shell->start_inflight_tick_();
            }
            else
            {
                shell->stop_inflight_tick_();
            }
            shell->on_inflight_ui_();
        });
}
#endif

void EventHandlerBase::on_image_packs_updated()
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_image_packs_updated_ui_();
        });
}

void EventHandlerBase::on_account_prefs_updated(const std::string& json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, j = json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_account_prefs_updated_ui_(std::move(uid), std::move(j));
        });
}

void EventHandlerBase::on_media_preview_config_updated(const std::string& json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, j = json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_media_preview_config_updated_ui_(std::move(uid), std::move(j));
        });
}

void EventHandlerBase::on_own_profile_changed(const std::optional<std::string>& display_name,
                                              const std::optional<std::string>& avatar_url)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, n = display_name, a = avatar_url]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_own_profile_changed_ui_(std::move(uid), std::move(n), std::move(a));
        });
}

void EventHandlerBase::on_room_media_preview_override_updated(const std::string& room_id,
                                                              const std::string& override_json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id, j = override_json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_media_preview_override_updated_ui_(std::move(uid), std::move(rid),
                                                                  std::move(j));
        });
}

void EventHandlerBase::on_media_preview_config_ready(std::uint64_t request_id,
                                                     const std::string& config_json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, j = config_json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_media_preview_config_fetched_ui_(request_id, std::move(j));
        });
}

void EventHandlerBase::on_room_preview_override_ready(std::uint64_t request_id,
                                                      const std::string& override_json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, j = override_json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_preview_override_ready_ui_(request_id, std::move(j));
        });
}

void EventHandlerBase::on_room_security_state_ready(std::uint64_t request_id,
                                                    const RoomSecurityState& state)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, s = state]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_security_state_ready_ui_(request_id, std::move(s));
        });
}

void EventHandlerBase::on_notification(const std::string& room_id, const std::string& room_name,
                                       const std::string& sender, const std::string& body,
                                       bool is_mention, const std::vector<uint8_t>& avatar_bytes,
                                       const std::vector<uint8_t>& image_bytes,
                                       const std::string& event_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id, rn = room_name, s = sender, b = body,
         im = is_mention, av = avatar_bytes, img = image_bytes, eid = event_id]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_notification_ui_(std::move(uid), std::move(rid), std::move(rn),
                                           std::move(s), std::move(b), im, std::move(av),
                                           std::move(img), std::move(eid));
        });
}

void EventHandlerBase::on_verification_request(const std::string& flow_id,
                                               const std::string& user_id,
                                               const std::string& device_id, bool incoming)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, account = user_id_, fid = flow_id, uid = user_id, did = device_id,
         inc = incoming]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, account);
            shell->handle_verification_request_ui_(std::move(account), std::move(fid),
                                                   std::move(uid), std::move(did), inc);
        });
}

void EventHandlerBase::on_sas_ready(const std::string& flow_id, VerificationSas sas)
{
    struct Payload
    {
        std::string fid;
        VerificationSas sas;
    };
    auto p = std::make_shared<Payload>(Payload{flow_id, std::move(sas)});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_sas_ready_ui_(std::move(p->fid), std::move(p->sas));
        });
}

void EventHandlerBase::on_verification_done(const std::string& flow_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, fid = flow_id]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_verification_done_ui_(std::move(fid));
        });
}

void EventHandlerBase::on_verification_cancelled(const std::string& flow_id,
                                                 const std::string& cancel_code)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, fid = flow_id, r = cancel_code]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_verification_cancelled_ui_(std::move(fid), std::move(r));
        });
}

void EventHandlerBase::on_verification_state_changed(bool is_verified)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, v = is_verified]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            // Always persist the state so switch_active_account can restore it.
            for (const auto& a : shell->account_manager_.accounts())
            {
                if (a->user_id == uid)
                {
                    a->unverified = !v;
                    break;
                }
            }
            // Only touch the live UI when this is the active account.
            if (shell->active_account_ && shell->active_account_->user_id == uid)
            {
                shell->handle_verification_state_ui_(v);
            }
        });
}

void EventHandlerBase::on_recovery_state_changed(std::uint8_t /*state*/)
{
    // The shell re-reads the live state itself; this is just the nudge.
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            if (shell->active_account_ && shell->active_account_->user_id == uid)
            {
                shell->handle_recovery_state_changed_ui_();
            }
        });
}

void EventHandlerBase::on_typing_changed(const std::string& room_id,
                                         const std::vector<std::string>& names)
{
    struct Payload
    {
        std::string rid;
        std::vector<std::string> ns;
    };
    auto p = std::make_shared<Payload>(Payload{room_id, names});
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, p]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_typing_changed_ui_(std::move(p->rid), std::move(p->ns));
        });
}

void EventHandlerBase::on_user_identities_changed(const std::vector<std::string>& user_ids)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, ids = user_ids]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_user_identities_changed_ui_(std::move(ids));
        });
}

void EventHandlerBase::on_identity_status_changed(const std::string& room_id,
                                                  const std::vector<IdentityWarning>& warnings)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id, ws = warnings]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_identity_status_changed_ui_(std::move(rid), std::move(ws));
        });
}

void EventHandlerBase::on_upload_complete(std::uint64_t request_id, bool ok,
                                          const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, ok, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_upload_complete_ui_(request_id, ok, std::move(msg));
        });
}

void EventHandlerBase::on_upload_progress(std::uint64_t request_id, std::uint64_t current_bytes,
                                          std::uint64_t total_bytes)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, current_bytes, total_bytes]
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_upload_progress_ui_(request_id, current_bytes, total_bytes);
        });
}

void EventHandlerBase::on_profile_field_result(std::uint64_t request_id, const std::string& key,
                                               bool ok, const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, k = key, ok, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_profile_field_result_ui_(request_id, std::move(k), ok, std::move(msg));
        });
}

void EventHandlerBase::on_extended_profile_ready(std::uint64_t request_id,
                                                 const std::string& profile_json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, j = profile_json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_extended_profile_ready_ui_(request_id, std::move(j));
        });
}

void EventHandlerBase::on_mutual_rooms_ready(std::uint64_t request_id, const std::string& json)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, j = json]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_mutual_rooms_ready_ui_(request_id, std::move(j));
        });
}

void EventHandlerBase::on_room_directory_search_results(
    std::uint64_t request_id, const std::vector<RoomDirectoryEntry>& entries, bool reached_end)
{
    auto e = std::make_shared<std::vector<RoomDirectoryEntry>>(entries);
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, e, reached_end]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_directory_search_results_ui_(request_id, std::move(*e), reached_end);
        });
}

void EventHandlerBase::on_room_directory_search_failed(std::uint64_t request_id,
                                                       const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_directory_search_failed_ui_(request_id, std::move(msg));
        });
}

void EventHandlerBase::on_room_action_complete(std::uint64_t request_id, bool ok,
                                               const std::string& joined_room_id,
                                               const std::string& message)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, request_id, ok, rid = joined_room_id,
         msg = message]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_room_action_complete_ui_(request_id, ok, std::move(rid), std::move(msg));
        });
}

void EventHandlerBase::on_presence_changed(const PresenceInfo& info)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, account = user_id_, presence = info]()
        {
            ShellBase::EventAccountScope scope(*shell, account);
            shell->handle_presence_changed_ui_(presence);
        });
}

void EventHandlerBase::on_call_invitation(const std::string& room_id, const std::string& slot_id,
                                          const std::string& caller_user_id,
                                          const std::string& call_intent, std::uint64_t lifetime_ms,
                                          const std::string& notification_event_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, rid = room_id, sid = slot_id, caller = caller_user_id,
         intent = call_intent, lms = lifetime_ms, notif_id = notification_event_id]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_rtc_invitation_ui_(rid, sid, caller, intent, lms, notif_id);
        });
}

void EventHandlerBase::on_call_participant_joined(std::uint64_t session_id,
                                                  const RtcParticipantInfo& info)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, session_id, p = info]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_rtc_participant_joined_ui_(session_id, p);
        });
}

void EventHandlerBase::on_call_participant_left(std::uint64_t session_id,
                                                const std::string& participant_id)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, session_id, pid = participant_id]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_rtc_participant_left_ui_(session_id, pid);
        });
}

void EventHandlerBase::on_call_participant_updated(std::uint64_t session_id,
                                                   const RtcParticipantInfo& info)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, session_id, p = info]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_rtc_participant_updated_ui_(session_id, p);
        });
}

void EventHandlerBase::on_call_ended(std::uint64_t session_id, const std::string& reason)
{
    auto* const target = shell();
    target->post_to_ui_(
        [shell = target, uid = user_id_, session_id, r = reason]()
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_rtc_session_ended_ui_(session_id, r);
        });
}

namespace
{
// Premultiplied BGRA of one RGBA frame, or null when the size reported with it
// does not fit the bytes given. The conversion indexes n_px * 4 bytes, so an
// inconsistent (width, height, size) triple must not reach it.
std::shared_ptr<std::vector<std::uint8_t>> frame_to_bgra(const std::uint8_t* rgba,
                                                         std::size_t rgba_size, std::uint32_t width,
                                                         std::uint32_t height)
{
    const std::uint64_t n_px = static_cast<std::uint64_t>(width) * height;
    if (!rgba || n_px == 0 || n_px * 4 > rgba_size)
    {
        return nullptr;
    }
    const auto n = static_cast<std::size_t>(n_px);
    auto bgra = std::make_shared<std::vector<std::uint8_t>>(n * 4);
    // Video frames are always fully opaque (α=255 from the I420 decoder), so
    // premultiplication is an identity and we only need a channel swap.
    const bool opaque = rgba[3] == 255;
    if (opaque)
    {
        for (std::size_t i = 0; i < n; ++i)
        {
            (*bgra)[i * 4 + 0] = rgba[i * 4 + 2]; // B
            (*bgra)[i * 4 + 1] = rgba[i * 4 + 1]; // G
            (*bgra)[i * 4 + 2] = rgba[i * 4 + 0]; // R
            (*bgra)[i * 4 + 3] = 255u;
        }
    }
    else
    {
        for (std::size_t i = 0; i < n; ++i)
        {
            const unsigned a = rgba[i * 4 + 3];
            (*bgra)[i * 4 + 0] = static_cast<std::uint8_t>((rgba[i * 4 + 2] * a + 127u) / 255u);
            (*bgra)[i * 4 + 1] = static_cast<std::uint8_t>((rgba[i * 4 + 1] * a + 127u) / 255u);
            (*bgra)[i * 4 + 2] = static_cast<std::uint8_t>((rgba[i * 4 + 0] * a + 127u) / 255u);
            (*bgra)[i * 4 + 3] = static_cast<std::uint8_t>(a);
        }
    }
    return bgra;
}
} // namespace

bool FrameMailbox::put(const std::string& key, std::function<void()> deliver)
{
    std::lock_guard<std::mutex> lk(mu_);
    pending_[key] = std::move(deliver);
    return queued_.insert(key).second;
}

std::function<void()> FrameMailbox::take(const std::string& key)
{
    std::lock_guard<std::mutex> lk(mu_);
    queued_.erase(key);
    auto it = pending_.find(key);
    if (it == pending_.end())
    {
        return {};
    }
    auto deliver = std::move(it->second);
    pending_.erase(it);
    return deliver;
}

void EventHandlerBase::post_latest_frame_(ShellBase* target, const std::string& key,
                                          std::function<void()> deliver)
{
    if (!frames_->put(key, std::move(deliver)))
    {
        return; // a UI task for this key is already queued; it will pick this up
    }
    target->post_to_ui_(
        [frames = frames_, key]
        {
            if (auto fn = frames->take(key))
            {
                fn();
            }
        });
}

void EventHandlerBase::on_call_video_frame(std::uint64_t session_id,
                                           const std::string& participant_id, std::uint32_t width,
                                           std::uint32_t height, const std::uint8_t* rgba,
                                           std::size_t rgba_size)
{
    // Convert RGBA → premultiplied BGRA on this worker thread, then hand the
    // shared_ptr to the UI thread — no second memcpy in push_video_frame().
    auto bgra = frame_to_bgra(rgba, rgba_size, width, height);
    if (!bgra)
    {
        return;
    }
    auto* const target = shell();
    post_latest_frame_(target, "video/" + std::to_string(session_id) + "/" + participant_id,
                       [shell = target, uid = user_id_, session_id, participant_id, width, height,
                        bgra = std::move(bgra)]
                       {
                           ShellBase::EventAccountScope scope(*shell, uid);
                           shell->handle_rtc_video_frame_ui_(session_id, participant_id, width,
                                                             height, bgra);
                       });
}

void EventHandlerBase::on_call_world_frame(std::uint64_t session_id,
                                           const std::string& participant_id,
                                           const std::uint8_t* payload, std::size_t size)
{
    // Not coalesced: every frame carries its own sequence number.
    shell()->post_to_ui_(
        [shell = shell(), uid = user_id_, session_id, participant_id,
         bytes = std::vector<std::uint8_t>(payload, payload + size)]() mutable
        {
            ShellBase::EventAccountScope scope(*shell, uid);
            shell->handle_rtc_world_frame_ui_(session_id, participant_id, std::move(bytes));
        });
}

void EventHandlerBase::on_call_screen_frame(std::uint64_t session_id,
                                            const std::string& participant_id, std::uint32_t width,
                                            std::uint32_t height, const std::uint8_t* rgba,
                                            std::size_t rgba_size)
{
    auto bgra = frame_to_bgra(rgba, rgba_size, width, height);
    if (!bgra)
    {
        return;
    }
    auto* const target = shell();
    post_latest_frame_(target, "screen/" + std::to_string(session_id) + "/" + participant_id,
                       [shell = target, uid = user_id_, session_id, participant_id, width, height,
                        bgra = std::move(bgra)]
                       {
                           ShellBase::EventAccountScope scope(*shell, uid);
                           shell->handle_rtc_screen_frame_ui_(session_id, participant_id, width,
                                                              height, bgra);
                       });
}

void EventHandlerBase::on_call_audio_frame(std::uint64_t session_id,
                                           const std::string& /*participant_id*/,
                                           const std::int16_t* samples, std::size_t sample_count,
                                           std::uint32_t sample_rate, std::uint32_t num_channels)
{
    // AudioPlayback::push_frame() is documented thread-safe (audio_playback.h).
    // Call it directly on this worker thread — no post_to_ui_() overhead.
    // The mutex in push_call_audio_bgnd_() ensures the output object is not
    // destroyed while we are inside push_frame().
    // The shell drops frames of any session but the current call's.
    shell()->push_call_audio_bgnd_(session_id, samples, sample_count, sample_rate, num_channels);
}

} // namespace tesseract
