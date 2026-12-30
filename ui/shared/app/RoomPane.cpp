#include "app/RoomPane.h"
#include "views/image_pack_order.h"
#include "app/image_send.h"
#include "app/ShellBase.h"
#include "app/shell_helpers.h"
#include "views/SlashCommands.h"
#include "views/ForwardRoomPicker.h"
#include "views/MediaViewerOverlay.h"
#include "views/PopoutRoomWidget.h"
#include "views/media_viewer_items.h"
#include "views/RoomMediaView.h"
#include "views/send_block.h"
#include "views/media_drop.h"
#include "views/presence_text.h"
#include "views/text_util.h"
#include "tk/i18n.h"
#include <tesseract/client.h>
#include <tesseract/image_meta.h>
#include <tesseract/mentions.h>
#include <tesseract/open_media.h>
#include <tesseract/settings.h>
#include <tesseract/visual.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

namespace tesseract
{

std::function<void(std::function<void()>)> RoomPane::shell_poster(ShellBase* shell)
{
    return [shell](std::function<void()> fn)
    {
        if (shell)
        {
            shell->post_to_ui_(std::move(fn));
        }
    };
}

RoomPane::RoomPane(Deps deps, std::string room_id)
    : deps_(std::move(deps)), shell_(deps_.shell), room_id_(std::move(room_id)),
      owner_(deps_.owner), has_owner_(!deps_.owner.expired())
{
    viewer_fetch_group_ = shell_ ? shell_->alloc_media_group_() : 0;

    // Fetch this room's own MSC2545 pack (and every ancestor space's) once,
    // the same way ShellBase does on a main-window room switch — see
    // Client::set_active_room's doc comment. Harmless/idempotent to repeat
    // for the main window's own initial room; ShellBase's existing switch
    // path already re-issues this on every subsequent retarget().
    if (shell_ && pane_client_())
    {
        pane_client_()->set_active_room(room_id_);
        for (const auto& space_id : shell_->parent_spaces_for_room_(room_id_))
        {
            pane_client_()->set_active_room(space_id);
        }
    }
}

RoomPane::~RoomPane()
{
    invalidate_weak_self();
    *media_extract_alive_ = false; // signal any in-flight background lambdas to abort
    // A gallery page request still in flight would call back into this pane
    // when it completes (H8: use-after-free after a pop-out closes). Drop this
    // pane's entries, so that callback finds no owner and returns.
    if (shell_)
    {
        // Replies still on their way would reach a panel that is gone.
        shell_->forget_profile_panel_(profile_panel_);
        if (shell_->thread_search_pane_ == this)
        {
            shell_->thread_search_clear_();
            shell_->thread_search_pane_ = nullptr;
        }
        auto& owners = shell_->media_view_paginate_owners_;
        for (auto it = owners.begin(); it != owners.end();)
        {
            if (it->second == this)
            {
                it = owners.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
}

void RoomPane::attach(Widgets w)
{
    widgets_ = std::move(w);
    room_view_ = widgets_.room_view;
    media_viewer_ = widgets_.media_viewer;
    // A pop-out's RoomView is a child of its PopoutRoomWidget root.
    popout_ = room_view_ ? dynamic_cast<views::PopoutRoomWidget*>(room_view_->parent()) : nullptr;
    wire_room_view_();
}

void RoomPane::retarget(const std::string& new_room_id)
{
    if (new_room_id == room_id_)
    {
        return;
    }
    // Deliberately minimal: wire_room_view_()'s installed callbacks all read
    // room_id_ live through `this` (not a captured snapshot), so no
    // re-wiring is needed — only the room-scoped caches below and the id
    // itself. Everything else a room switch needs (RoomView's own in-place
    // reset via RoomView::set_room(), pinned-events refresh, thread-panel
    // transition, subscription/warm-LRU bookkeeping, nav history) stays the
    // caller's responsibility, run immediately after this returns.
    cached_room_members_.clear();
    cached_members_room_.clear();
    visible_media_prepped_.clear();
    displayed_once_ = false;
    // The new room's watcher only reports when it has warnings to show.
    if (room_view_)
    {
        room_view_->set_identity_warnings({});
        // Another room's last-content day and shown month must not carry
        // over into this room's picker.
        if (auto* h = room_view_->header())
        {
            h->reset_jump_to_date();
        }
    }
    room_id_ = new_room_id;
    // The send-button spinner tracks the room this pane shows, not the
    // composer: a link sent in the previous room must not spin here.
    if (shell_)
    {
        shell_->refresh_send_busy_ui_();
    }
}

void RoomPane::save_compose_draft_(const std::string& room_id)
{
    if (room_id.empty() || !room_view_)
    {
        return;
    }
    auto* bar = room_view_->compose_bar();
    if (!bar)
    {
        return;
    }
    std::string text = bar->text_area() ? bar->text_area()->text() : bar->current_text();
    int cursor_pos = bar->text_area() ? bar->text_area()->cursor_byte_pos() : 0;
    // Structured segments (mention/emoticon pills + plain-text runs, in
    // order) alongside the plain `text` above — apply_compose_draft_
    // replays these instead of round-tripping through set_text(text), which
    // would otherwise degrade every pill to a bare, unrebuildable
    // placeholder character.
    std::vector<tesseract::MentionSeg> segments = bar->text_area()
                                                      ? bar->text_area()->composer_draft()
                                                      : std::vector<tesseract::MentionSeg>{};
    // Kick each mention's avatar fetch now rather than waiting for
    // apply_compose_draft_ to do it at restore time: that call happens
    // synchronously during replay, so its own peek is essentially always a
    // miss (the fetch it just kicked hasn't landed yet) and the pill gets
    // rebuilt with no avatar. Starting the fetch here instead gives it the
    // whole time the user spends away from this room to land in
    // thumbnail_cache before a restore ever asks for it.
    for (const auto& seg : segments)
    {
        if (seg.kind != tesseract::MentionSeg::Kind::Mention)
        {
            continue;
        }
        if (seg.is_room)
        {
            room_self_avatar_();
        }
        else
        {
            mention_avatar_for_user_(seg.user_id);
        }
    }
    auto pending = bar->take_pending();
    if (text.empty() && pending.empty())
    {
        room_compose_drafts_.erase(room_id); // keep the map bounded
        return;
    }
    room_compose_drafts_[room_id] =
        RoomComposeDraft{std::move(text), cursor_pos, std::move(pending), std::move(segments)};
}

bool RoomPane::restore_unsent_text_(const std::string& text)
{
    if (text.empty() || !room_view_)
    {
        return false;
    }
    auto* bar = room_view_->compose_bar();
    if (!bar)
    {
        return false;
    }
    auto* ta = bar->text_area();
    const std::string current = ta ? ta->text() : bar->current_text();
    if (!current.empty())
    {
        return false;
    }
    if (ta)
    {
        ta->set_text(text);
        ta->set_cursor_byte_pos(static_cast<int>(text.size()));
    }
    bar->set_current_text(text);
    return true;
}

namespace
{
// The attachments of an upload draft, copied (the draft may be restored from
// more than once, and keeps what the SDK send was made from).
std::vector<views::ComposeBar::PendingAttachment>
copy_attachments(const std::vector<views::ComposeBar::PendingAttachment>& in)
{
    std::vector<views::ComposeBar::PendingAttachment> out;
    out.reserve(in.size());
    for (const auto& it : in)
    {
        views::ComposeBar::PendingAttachment c;
        c.kind = it.kind;
        c.bytes = it.bytes;
        c.mime = it.mime;
        c.filename = it.filename;
        c.width = it.width;
        c.height = it.height;
        c.is_animated = it.is_animated;
        c.thumb_bytes_raw = it.thumb_bytes_raw;
        c.thumb_width = it.thumb_width;
        c.thumb_height = it.thumb_height;
        c.duration_ms = it.duration_ms;
        out.push_back(std::move(c));
    }
    return out;
}
} // namespace

bool RoomPane::restore_upload_draft_(const UploadDraft& draft)
{
    if (!room_view_ || room_id_ != draft.room_id)
    {
        return false;
    }
    auto* bar = room_view_->compose_bar();
    if (!bar || bar->has_pending())
    {
        return false; // the user has started a new attachment
    }
    if (!draft.items.empty())
    {
        bar->restore_pending(copy_attachments(draft.items));
    }
    restore_unsent_text_(draft.caption); // keeps newer text if there is any
    return true;
}

void RoomPane::stash_upload_draft_(const UploadDraft& draft)
{
    if (draft.room_id.empty() || room_compose_drafts_.contains(draft.room_id))
    {
        return;
    }
    room_compose_drafts_[draft.room_id] = RoomComposeDraft{
        draft.caption, static_cast<int>(draft.caption.size()), copy_attachments(draft.items), {}};
}

void RoomPane::stash_unsent_draft_(const std::string& room_id, const std::string& text)
{
    if (room_id.empty() || text.empty() || room_compose_drafts_.contains(room_id))
    {
        return;
    }
    room_compose_drafts_[room_id] =
        RoomComposeDraft{text,
                         static_cast<int>(text.size()),
                         std::vector<views::ComposeBar::PendingAttachment>{},
                         {}};
}

void RoomPane::apply_compose_draft_(const std::string& room_id)
{
    if (!room_view_)
    {
        return;
    }
    auto* bar = room_view_->compose_bar();
    if (!bar)
    {
        return;
    }
    auto it = room_compose_drafts_.find(room_id);
    if (it == room_compose_drafts_.end())
    {
        return; // caller already cleared to the empty state
    }
    if (auto* ta = bar->text_area())
    {
        if (!it->second.segments.empty())
        {
            // Replay each segment through the same insertion API a live
            // mention-popup accept()/emoji-picker pick would use, instead
            // of set_text(it->second.text) — that path can't rebuild a
            // pill at all (see save_compose_draft_'s comment), it would
            // just show the bare placeholder character. start==end at the
            // live cursor position is a pure insert for both
            // insert_mention()/insert_emoticon() (mirrors RoomView.cpp's
            // emoji-picker call site), so no pre-existing text needs
            // inserting first. Leaves the cursor at the end, which is
            // where it naturally lands after the last insert — no separate
            // set_cursor_byte_pos() needed on this path.
            for (const auto& seg : it->second.segments)
            {
                const int pos = ta->cursor_byte_pos();
                switch (seg.kind)
                {
                case tesseract::MentionSeg::Kind::Text:
                    ta->insert_at_cursor(seg.text);
                    break;
                case tesseract::MentionSeg::Kind::Mention:
                {
                    const tk::Image* avatar = seg.is_room ? room_self_avatar_for_compose_()
                                                          : mention_avatar_for_user_(seg.user_id);
                    ta->insert_mention(pos, pos, seg.user_id, seg.display_name, seg.is_room,
                                       avatar);
                    // Not cached yet (the fetch save_compose_draft_ already
                    // kicked hasn't landed) — patched in place once
                    // notify_avatar_media_ready_() reports it has, rather
                    // than leaving this pill avatar-less all session.
                    // room_self_avatar_for_compose_() above already marked
                    // its own pending state for the is_room case.
                    if (!seg.is_room && !avatar)
                    {
                        pending_mention_avatars_.push_back({room_id, seg.user_id});
                    }
                    break;
                }
                case tesseract::MentionSeg::Kind::Emoticon:
                    ta->insert_emoticon(pos, pos, seg.shortcode, seg.mxc_url,
                                        shell_image_(seg.mxc_url));
                    break;
                }
            }
        }
        else
        {
            ta->set_text(it->second.text);
            ta->set_cursor_byte_pos(it->second.cursor_byte_pos);
        }
    }
    bar->set_current_text(it->second.text);
    if (!it->second.pending.empty())
    {
        bar->restore_pending(std::move(it->second.pending));
        it->second.pending.clear(); // moved-from; next save_ repopulates it
    }
    // It lives in the composer now; leaving the room stores it again.
    room_compose_drafts_.erase(it);
}

void RoomPane::finish_init()
{
    // NOTE: registry registration (ShellBase::register_room_window_) and
    // subscription acquisition (ShellBase::acquire_room_subscription_) are
    // NOT done here — those are pop-out-only concepts that stay on
    // RoomWindowBase's own construction path (Phase 2 wires them around the
    // call to this method). This intentionally mirrors only the
    // per-room-*display* seeding half of the old RoomWindowBase::finish_init_.
    for (const auto& r : pane_rooms_())
    {
        if (r.id == room_id_)
        {
            if (room_view_)
            {
                room_view_->set_room(r);
                // set_room() clears the pinned-messages banner, so seed it
                // from the cached room info right after.
                refresh_pinned_(r);
                refresh_presence_subtitle_();
            }
            deps_.update_window_title(r.name);
            break;
        }
    }
    if (room_view_)
    {
        // Apply header button states that the main window receives via
        // on_server_info_ready_ui_() / apply_threads_list_() but that
        // pop-out windows must seed themselves at construction time.
        if (auto* h = room_view_->header())
        {
            h->set_jump_to_date_enabled(pane_server_info_().supports_msc3030);
        }
        if (pane_client_())
        {
            room_view_->set_show_threads_button(
                !pane_client_()->list_room_threads(room_id_).empty());
        }
    }
    if (room_view_)
    {
        room_view_->set_current_room_parent_spaces(shell_parent_spaces_for_room_());
        room_view_->add_message_list_setup(
            [this](views::MessageListView& ml)
            {
                ml.on_tile_needed = [this](int z, int x, int y)
                {
                    shell_->ensure_tile_async(z, x, y);
                };
            });
    }
    // Pasting an image attaches it to the composer rather than inserting the
    // bitmap as text. Wired here (not in wire_room_view_) because the caller
    // creates its native text area after wire_room_view_ runs; by finish_init
    // (called after that) compose_text_area_() is ready.
    if (auto* ta = compose_text_area_())
    {
        ta->set_on_image_paste(
            [this](std::vector<std::uint8_t> bytes, std::string mime)
            {
                if (room_view_)
                {
                    room_view_->compose_bar()->add_pending_image(std::move(bytes), std::move(mime));
                }
            });
        // Up-arrow in an empty composer re-edits the user's last own message.
        ta->set_on_edit_last(
            [this]
            {
                return room_view_ && room_view_->edit_last_own();
            });
        // Inline pill-image resolution while composing (e.g. custom-emoji
        // inserts on Windows' BetterText control). make_static_image_provider_with_fetch_
        // is a ShellBase method, not MainWindow-specific, so this benefits
        // every platform; harmless no-op wherever insert_emoticon doesn't
        // need a resolver.
        ta->set_image_resolver(shell_->make_static_image_provider_with_fetch_(28, 28));
    }
}

void RoomPane::wire_room_view_()
{
    auto* rv = room_view_;

    // Pop-out windows share the shell's singleton capture_ but don't wire
    // voice recording — the main window owns that interaction. Hide the mic
    // button so pop-outs present a clean compose bar. The main window's own
    // wire_voice_capture_ call (ShellBase::wire_room_view_services_, run after
    // main_room_pane_->attach()) re-enables it there when a capture device is
    // available.
    rv->compose_bar()->set_mic_available(false);
    // Large queued photos are decoded on a worker rather than during layout.
    rv->compose_bar()->decode_preview_async =
        [weak = weak_self<RoomPane>()](std::vector<std::uint8_t> bytes, int max_px,
                                       std::function<void(std::unique_ptr<tk::Image>)> done)
    {
        const auto pane = weak.lock();
        if (!pane)
        {
            return;
        }
        ShellBase* shell = pane->shell_;
        auto ui = pane->ui_poster(RoomPane::shell_poster(shell));
        pane->run_async_(
            [shell, bytes = std::move(bytes), max_px, done = std::move(done), ui]
            {
                if (!ui.owner_alive())
                {
                    return;
                }
                // Shared: the UI task must be copyable.
                auto decoded =
                    std::make_shared<DecodedImage>(shell->decode_image_(bytes, max_px, max_px));
                ui(
                    [decoded, done]
                    {
                        auto img = std::move(decoded->still);
                        if (!img && !decoded->frames.empty())
                        {
                            img = std::move(decoded->frames.front());
                        }
                        done(std::move(img));
                    });
            });
    };
    rv->on_bridge_avatar_needed = [this](const std::string& mxc)
    {
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_media_thumbnail_(mxc, 64, 64, false);
    };
    // A probe can finish after its attachment went into a room's draft.
    rv->compose_bar()->on_parked_attachment_info = [this](const views::MediaInfo& info)
    {
        for (auto& [_, draft] : room_compose_drafts_)
        {
            views::ComposeBar::apply_media_info(draft.pending, info);
        }
    };

    // Failed-send hover actions and the identity-change banner: wired here
    // (not in finish_init, which only pop-outs call) so the main window gets
    // them too.
    rv->add_message_list_setup(
        [this](views::MessageListView& ml)
        {
            ml.on_retry_send = [this](const std::string& txn_id)
            {
                retry_send_(txn_id);
            };
            ml.on_abort_send = [this](const std::string& txn_id)
            {
                abort_send_(txn_id);
            };
            ml.on_retry_blocked_send = [this](const std::string& txn_id, const std::string& code,
                                              const std::vector<std::string>& users)
            {
                retry_blocked_send_(txn_id, code, users);
            };
            ml.user_name_for = [this](const std::string& uid)
            {
                return member_label_(uid);
            };
        });
    rv->on_resolve_identity_warning = [this](const tesseract::IdentityWarning& w)
    {
        resolve_identity_warning_(w);
    };

    // Room upgrades: the "View older messages" link and the "replaced" strip.
    // Wired here so pop-outs get them too; navigation always happens in the
    // main window's active account.
    rv->on_open_room_version =
        [this](const std::string& room_id, const std::vector<std::string>& via)
    {
        if (session_() != shell_->active_account_)
        {
            shell_show_status_message_(tk::tr("Switch to this account to open this room."));
            return;
        }
        shell_->open_room_version_(room_id, via);
    };

    // Encryption trust row on the profile panel (user verification). Wired
    // per pane so pop-outs get it too, each on its own account.
    if (auto* panel = rv->user_profile_panel())
    {
        // The big avatar uses its own widget-sized thumbnail, not the shared
        // list-size avatar provider RoomView hands the other panels.
        panel->set_avatar_provider(
            [this](const std::string& mxc) -> const tk::Image*
            {
                return shell_->profile_avatar_image_(mxc);
            });
        panel->on_avatar_needed = [this](const std::string& mxc)
        {
            const ShellBase::MediaAccountScope media_scope(*shell_, session_());
            shell_->ensure_profile_avatar_(mxc);
        };
        profile_panel_ = panel;
        panel->on_extended_profile_requested = [this, panel](std::string user_id)
        {
            shell_->fetch_user_extended_profile_async_(user_id, panel, session_());
        };
        panel->on_common_rooms_requested = [this, panel](std::string user_id)
        {
            shell_->fetch_mutual_rooms_async_(user_id, panel, false, session_());
        };
        panel->on_common_rooms_near_end = [this, panel]()
        {
            shell_->fetch_mutual_rooms_async_(panel->user_id(), panel, true, session_());
        };
        // Row avatars use the shared thumbnail cache + lazy fetch, like the
        // forward picker.
        panel->set_common_room_avatar_provider(
            [this](const std::string& mxc) -> const tk::Image*
            {
                return shell_avatar_(mxc);
            });
        panel->on_common_room_avatar_needed = [this](std::string room_id)
        {
            if (const auto* room = shell_->room_by_id_(room_id))
            {
                const ShellBase::MediaAccountScope media_scope(*shell_, session_());
                shell_->ensure_room_avatar_(*room);
            }
        };
        panel->on_common_room_clicked = [this](std::string room_id)
        {
            if (!pane_is_active_account_())
            {
                shell_show_status_message_(tk::tr("Switch to this account to open this room."));
                return;
            }
            if (room_view_)
            {
                room_view_->close_user_profile();
            }
            shell_->navigate_to_room_(room_id);
        };
        // Hidden only when presence is turned off in Settings; while polling
        // is paused (unfocused window, low power) the last known value stays.
        // Only DM counterparts are polled, so other users simply have no data.
        panel->set_presence_provider(
            [this](const std::string& user_id) -> std::optional<tesseract::PresenceInfo>
            {
                if (!tesseract::Settings::instance().send_presence)
                {
                    return std::nullopt;
                }
                return shell_->presence_info_for_(user_id);
            });
        panel->on_trust_requested = [this](std::string user_id)
        {
            refresh_profile_trust_(user_id);
        };
        panel->on_verify_user = [this](std::string user_id, std::string name)
        {
            // The encryption dialog and its flow belong to the active account.
            if (session_() != shell_->active_account_)
            {
                shell_show_status_message_(tk::tr("Switch to this account to verify users."));
                return;
            }
            shell_->start_user_verification_(user_id, name);
        };
        panel->on_withdraw_verification = [this](std::string user_id)
        {
            run_async_mut_(
                [this, shell = shell_, sess = session_(), user_id, alive = weak_flag()]
                {
                    if (!sess || !sess->client)
                    {
                        return;
                    }
                    auto r = sess->client->withdraw_user_verification(user_id);
                    shell->post_to_ui_(
                        [this, alive, user_id, ok = r.ok, msg = r.message]
                        {
                            if (!alive.lock())
                            {
                                return;
                            }
                            if (!ok)
                            {
                                shell_show_status_message_(tk::trf(
                                    tk::tr("Couldn't update the digital identity: {0}"), {msg}));
                            }
                            refresh_profile_trust_(user_id);
                        });
                });
        };
    }

    // ── RoomView providers ────────────────────────────────────────────────
    rv->set_avatar_provider(
        [this](const std::string& mxc) -> const tk::Image*
        {
            return shell_avatar_(mxc);
        });
    rv->on_room_avatar_needed = [this](const tesseract::RoomInfo& r)
    {
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_room_avatar_(r);
    };
    rv->room_info_panel()->set_presence_provider(
        [this](const std::string& uid) -> tesseract::PresenceState
        {
            return shell_->presence_for_(uid);
        });
    // Lazy avatar fetching: set_avatar_provider above (shell_avatar_) is a
    // pure cache peek, so the panel requests a member's avatar only when
    // their row is actually visible in the open panel.
    rv->room_info_panel()->on_member_avatar_needed = [this](const tesseract::RoomMember& m)
    {
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_user_avatar_(m.avatar_url, shell_->media_group_for_room_(room_id_));
    };
    rv->set_media_failed_provider(
        [this](const std::string& key)
        {
            return shell_->media_dep_known_failed_(key, room_id_);
        });
    rv->set_image_provider(
        [this](const std::string& mxc, bool hovered) -> const tk::Image*
        {
            // "thumb::"-prefixed keys are the client-generated video-
            // thumbnail sentinel, never a real mxc:///JSON MediaSource —
            // on_video_thumbnail_needed below handles regenerating those.
            if (mxc.starts_with("thumb::"))
            {
                return shell_->account_manager_.image_cache().peek(
                    tk::CacheKey::video_thumbnail(mxc.substr(7)));
            }
            // "tile:"-prefixed keys are OSM map tiles, shared through this
            // same provider by LocationMapPanner.
            if (mxc.starts_with("tile:"))
            {
                return shell_->account_manager_.image_cache().peek(
                    tk::CacheKey{tk::CacheUsage::Tile, mxc.substr(5)});
            }
            // "blurhash::"-prefixed keys are the synthetic decoded-blurhash
            // placeholder (see ShellBase::ensure_blurhash_image_).
            if (mxc.starts_with("blurhash::"))
            {
                return shell_->account_manager_.image_cache().peek(
                    tk::CacheKey::blurhash(mxc.substr(10)));
            }
            const tk::CacheKey key = tk::CacheKey::media(mxc);
            shell_->gate_anim_playback_(key, hovered);
            if (const auto* f = shell_->account_manager_.anim_cache().current_frame(key))
            {
                shell_->start_anim_tick_();
                return f;
            }
            if (const auto* img = shell_->account_manager_.image_cache().peek(key))
            {
                return img;
            }
            if (const auto* img = shell_->account_manager_.thumbnail_cache().peek(key))
            {
                return img;
            }
            const ShellBase::MediaAccountScope media_scope(*shell_, session_());
            shell_->ensure_media_image_(mxc, visual::kMaxInlineImageWidth,
                                        visual::kMaxInlineImageHeight,
                                        shell_->media_group_for_room_(room_id_));
            return nullptr;
        });
    // MSC4278, for this pane's room. (The main window's shell wiring then
    // installs its own, equivalent, pair.)
    rv->add_message_list_setup(
        [this](views::MessageListView& ml)
        {
            ml.set_media_hidden_predicate(
                [this](const std::string& event_id, bool is_own)
                {
                    return shell_->media_preview_hidden_(room_id_, event_id, is_own);
                });
            ml.on_reveal_media = [this, list = &ml](const std::string& event_id)
            {
                shell_->revealed_events_.insert(event_id);
                for (const auto& row : list->messages())
                {
                    if (row.event_id == event_id)
                    {
                        shell_->reveal_media_fetch_(row, room_id_);
                        break;
                    }
                }
                if (deps_.relayout)
                {
                    deps_.relayout();
                }
            };
        });
    shell_->ensure_room_preview_override_(room_id_);
    rv->add_message_list_setup(
        [this](views::MessageListView& ml)
        {
            ml.on_video_thumbnail_needed =
                [this](const std::string& event_id, const std::string& source_token)
            {
                const ShellBase::MediaAccountScope media_scope(*shell_, session_());
                shell_->request_video_thumbnail_(event_id, source_token);
            };
        });
    rv->set_shortcode_provider(
        [this](const std::string& mxc) -> std::string
        {
            return shortcode_for_mxc_(mxc);
        });
    // Avatar inside received mention pills: resolve user id -> member avatar
    // mxc -> cached image, kicking a fetch on miss (room-scoped, so it
    // cancels along with the rest of this room's media on switch/close). The
    // row repaints when the bytes arrive.
    rv->set_mention_avatar_provider(
        [this](const std::string& user_id) -> const tk::Image*
        {
            return mention_avatar_for_user_(user_id);
        });
    // Label of received user mention pills: the member's own display name,
    // never the sender's anchor text.
    rv->set_own_identity_provider(
        [this]
        {
            tesseract::views::ComposeBar::PreviewContext who;
            if (auto sess = session_())
            {
                who.sender_id = sess->user_id;
                who.sender_name = sess->display_name.empty() ? sess->user_id : sess->display_name;
                who.avatar_url = sess->avatar_url;
            }
            return who;
        });
    rv->set_mention_name_provider(
        [this](const std::string& user_id) -> std::string
        {
            for (const auto& m : cached_room_members_)
            {
                if (m.user_id == user_id)
                {
                    return m.display_name;
                }
            }
            return {};
        });
    // Label and avatar of received room/event mention pills: the joined
    // room's own, else from its room summary (fetched once per link target).
    rv->set_mention_room_name_provider(
        [this](const std::string& url) -> std::string
        {
            return linked_room_name_(tesseract::Client::parse_matrix_link(url));
        });
    rv->set_mention_room_avatar_provider(
        [this](const std::string& url) -> const tk::Image*
        {
            return linked_room_avatar_(tesseract::Client::parse_matrix_link(url));
        });
    // Avatar inside received @room mention pills: this room's own avatar,
    // cache-peeked and fetched-on-miss exactly like the header's avatar.
    rv->set_room_avatar_provider(
        [this]() -> const tk::Image*
        {
            return room_self_avatar_();
        });
    rv->set_preview_provider(
        [this](const std::string& url) -> const tesseract::views::UrlPreviewData*
        {
            return preview_lookup_(url);
        });
    {
        // The provider is invoked on the UI thread (during pointer handling in
        // MessageListView), so it uses the non-blocking voice_bytes_or_fetch_:
        // warmed bytes or empty + an async warm that repaints on arrival. The
        // on_ready closure can outlive this pane's owner, so guard it (the
        // window/pane may close while a voice clip is still downloading).
        rv->set_voice_bytes_provider(
            [this](const std::string& source_json) -> std::vector<std::uint8_t>
            {
                const ShellBase::MediaAccountScope media_scope(*shell_, session_());
                return shell_->voice_bytes_or_fetch_(source_json, guarded(
                                                                      [this]
                                                                      {
                                                                          // A pending
                                                                          // play is retried
                                                                          // by arrange().
                                                                          deps_.relayout();
                                                                          deps_.repaint();
                                                                      }));
            });
    }

    // ── Repaint ──────────────────────────────────────────────────────────
    rv->set_repaint_requester(
        [this]
        {
            deps_.repaint();
        });

    // ── Per-room notification mode ────────────────────────────────────────
    rv->on_fetch_notification_mode = [this, rv](std::string room_id)
    {
        if (!pane_client_())
        {
            return;
        }
        auto sess = session_();
        run_async_(
            [rv, sess, room_id = std::move(room_id), ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                auto mode = sess->client->get_room_notification_mode(room_id);
                ui(
                    [rv, mode = std::move(mode)]() mutable
                    {
                        rv->room_info_panel()->set_notification_mode(std::move(mode));
                    });
            });
    };
    rv->on_notification_mode_changed = [this](std::string room_id, std::string mode)
    {
        shell_->set_room_notification_mode_(room_id, mode, session_());
    };
    rv->on_favourite_changed = [this](std::string room_id, bool on)
    {
        shell_->set_room_favourite_(room_id, on, session_());
    };
    rv->on_low_priority_changed = [this](std::string room_id, bool on)
    {
        shell_->set_room_low_priority_(room_id, on, session_());
    };

    // ── Room info panel: members + topic / leave / ignore ─────────────────
    // The room info panel (and the mention-pill avatar provider above) fetch
    // their member list lazily through this callback. Only names/avatar_urls
    // are cached here — no avatar bytes are fetched until a mention pill or
    // the info panel actually needs one, via set_mention_avatar_provider /
    // shell_avatar_'s own on-miss fetch.
    rv->on_fetch_room_members = [this, rv](std::string room_id)
    {
        if (!pane_client_())
        {
            return;
        }
        auto sess = session_();
        run_async_(
            [this, rv, sess, room_id = std::move(room_id),
             ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                auto members = sess->client->get_room_members(room_id);
                const std::int64_t users_default =
                    sess->client->room_power_levels(room_id).default_role;
                ui(
                    [this, rv, room_id, users_default, members = std::move(members)]() mutable
                    {
                        if (room_id != room_id_)
                        {
                            return; // the view has moved on to another room
                        }
                        cached_room_members_ = members;
                        cached_members_room_ = room_id;
                        if (auto* panel = rv->room_info_panel())
                        {
                            panel->set_default_power_level(users_default);
                        }
                        rv->set_room_members(std::move(members));
                    });
            });
    };
    rv->on_save_topic = [this](std::string room_id, std::string topic)
    {
        if (!pane_client_())
        {
            return;
        }
        auto sess = session_();
        run_async_mut_(
            [this, sess, room_id = std::move(room_id), topic = std::move(topic),
             ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                auto res = sess->client->set_room_topic(room_id, topic);
                if (res.ok)
                {
                    return;
                }
                ui(
                    [this, topic, message = res.message]() mutable
                    {
                        if (room_view_)
                        {
                            room_view_->topic_save_failed(topic);
                        }
                        shell_show_status_message_(
                            tk::trf(tk::tr("Failed to set topic: {0}"), {message}));
                    });
            });
    };
    rv->on_leave_room = [this](std::string room_id)
    {
        if (!pane_client_())
        {
            return;
        }
        auto sess = session_();
        run_async_mut_(
            [this, sess, room_id = std::move(room_id),
             ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                auto res = sess->client->leave_room(room_id);
                ui(
                    [this, ok = res.ok, room_id = std::move(room_id)]() mutable
                    {
                        if (!ok)
                        {
                            return;
                        }
                        deps_.on_left_room(room_id);
                    });
            });
    };
    rv->on_ignore_user = [this](std::string user_id)
    {
        if (!pane_client_())
        {
            return;
        }
        pane_client_()->ignore_user_async(std::move(user_id));
    };
    // Every pane needs these, or its room settings show the packs empty.
    if (auto* v = rv->room_settings_view())
    {
        v->on_image_pack_images_needed = [this, v](std::string pack_id)
        {
            shell_->handle_image_pack_images_needed_(pack_id, v, session_());
        };
        v->on_image_pack_pending_image_added = [this, v](std::uint64_t local_id,
                                                         const std::vector<std::uint8_t>& bytes,
                                                         const std::string& mime)
        {
            shell_->handle_image_pack_pending_image_added_(local_id, bytes, mime, v);
        };
    }
    rv->on_room_settings_opened = [this, rv](std::string room_id)
    {
        auto* v = rv->room_settings_view();
        if (!v)
        {
            return;
        }
        if (!pane_client_())
        {
            v->set_field_permissions(false, false, false);
            v->set_security_field_permissions(false, false, false, false);
            v->set_permissions_field_permissions(false);
            v->set_calls_supported(false);
            v->set_image_pack_field_permissions(false);
            v->set_own_power_level({});
            v->set_best_other_power_level({});
            shell_->seed_room_media_section_(room_id);
            return;
        }
        // Each permission read asks the store for the room's power levels, so
        // they run on a worker. The view is updated on the UI thread, and only
        // if it still shows this room.
        v->set_calls_supported(pane_server_info_().supports_calls);
        auto sess = session_();
        run_async_(
            [rv, sess, room_id, ui = ui_poster(shell_poster(shell_))]()
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                tesseract::Client& c = *sess->client;
                const bool can_name = c.can_set_room_name(room_id);
                const bool can_topic = c.can_set_room_topic(room_id);
                const bool can_avatar = c.can_set_room_avatar(room_id);
                const bool can_encryption = c.can_set_room_encryption(room_id);
                const bool can_join_rule = c.can_set_room_join_rules(room_id);
                const bool can_guest = c.can_set_room_guest_access(room_id);
                const bool can_history = c.can_set_room_history_visibility(room_id);
                const bool can_power = c.can_set_room_power_levels(room_id);
                const auto levels = c.room_power_levels(room_id);
                const auto own = c.room_own_power_level(room_id);
                const auto best = c.room_best_other_power_level(room_id);
                ui(
                    [rv, room_id, can_name, can_topic, can_avatar, can_encryption, can_join_rule,
                     can_guest, can_history, can_power, levels, own, best]()
                    {
                        auto* v = rv->room_settings_view();
                        if (!v || !v->is_open() || v->room_id() != room_id)
                        {
                            return;
                        }
                        v->set_field_permissions(can_name, can_topic, can_avatar);
                        v->set_security_field_permissions(can_encryption, can_join_rule, can_guest,
                                                          can_history);
                        v->set_permissions_field_permissions(can_power);
                        v->set_permissions_state(levels);
                        v->set_own_power_level(own);
                        v->set_best_other_power_level(best);
                    });
            });
        fetch_banned_members_(rv, room_id);
        if (pane_is_active_account_())
        {
            shell_->ensure_room_preview_override_(room_id);
        }
        shell_->seed_room_media_section_(room_id);
        shell_->fetch_room_security_state_(room_id, session_());
        shell_->seed_image_pack_tab_(room_id, v, session_());
    };
    rv->on_room_settings_avatar_upload_requested = [this, rv](std::string room_id)
    {
        shell_->stage_room_settings_avatar_upload_(room_id, rv->room_settings_view(), session_());
    };
    rv->on_bridge_override_changed = [this](std::string room_id, bool not_bridged)
    {
        shell_->set_bridge_override_(room_id, not_bridged, session_());
    };
    rv->emoji_skin_tone_provider = [this]
    {
        return shell_->emoji_skin_tone_();
    };
    rv->on_emoji_skin_tone_changed = [this](tesseract::emoji::SkinTone tone)
    {
        shell_->set_emoji_skin_tone_(tone);
    };

    // ── Requests to join (MSC2403, admin side) ──────────────────────────────
    // ShellBase's knock_requests_panel_room_id_/current_room_knock_requests_
    // are single (not per-RoomPane) state, and on_knock_requests_panel_updated_
    // only pushes into main_app_'s own RoomView — so this only works reliably
    // for the main window. A popout's KnockRequestsPanel can still be opened
    // (subscribe/accept/decline/ban all work by room_id) but won't receive
    // live updates unless the main window happens to show the same room.
    rv->on_room_info_opened = [this](std::string room_id)
    {
        auto* v = room_view_->room_info_panel();
        if (!v)
        {
            return;
        }
        if (!pane_client_())
        {
            v->set_knock_requests_visible(false);
            v->set_invite_visible(false);
            return;
        }
        v->set_invite_visible(pane_client_()->can_invite_users(room_id));
        v->set_member_actions_provider(
            [this, room_id](const std::string& user_id)
            {
                views::RoomInfoPanel::MemberActions a;
                if (pane_client_())
                {
                    a.can_kick = pane_client_()->can_kick_user(room_id, user_id);
                    a.can_ban = pane_client_()->can_ban_user(room_id, user_id);
                    a.can_change_power_level =
                        pane_client_()->can_change_user_power_level(room_id, user_id);
                    a.own_power_level = pane_client_()->room_own_power_level(room_id).level;
                }
                return a;
            });
        const tesseract::RoomInfo* info = pane_room_by_id_(room_id);
        const bool knockable =
            info && (info->join_rule == "knock" || info->join_rule == "knock_restricted");
        const bool can_moderate = knockable && (pane_client_()->can_invite_users(room_id) ||
                                                pane_client_()->can_kick_users(room_id));
        v->set_knock_requests_visible(can_moderate);
    };
    rv->on_knock_requests_opened = [this](std::string room_id)
    {
        shell_->subscribe_knock_requests_panel_(room_id, session_());
        if (auto* v = room_view_->knock_requests_panel())
        {
            v->set_can_ban(pane_client_() && pane_client_()->can_ban_users(room_id));
        }
    };
    rv->on_knock_requests_closed = [this]()
    {
        shell_->unsubscribe_knock_requests_panel_();
    };

    // ── Invite dialog ───────────────────────────────────────────────────────
    // Candidates come from the shell-wide known-users roster (shared with the
    // quick switcher); unknown mxids are resolved through the shell, which
    // broadcasts the outcome to every open dialog.
    if (auto* inv = rv->invite_dialog())
    {
        using Entry = views::InviteDialog::UserEntry;
        inv->set_users_filter(
            [this](const std::string& needle)
            {
                std::vector<Entry> out;
                // The shell's roster is the active account's contacts.
                for (auto& u : pane_is_active_account_()
                                   ? shell_->filter_known_users_(needle)
                                   : decltype(shell_->filter_known_users_(needle)){})
                {
                    out.push_back(
                        {std::move(u.user_id), std::move(u.display_name), std::move(u.avatar_url)});
                }
                return out;
            });
        inv->set_user_lookup(
            [this](const std::string& id) -> std::optional<Entry>
            {
                auto it = shell_->known_users_.find(id);
                if (!pane_is_active_account_() || it == shell_->known_users_.end())
                {
                    return std::nullopt;
                }
                return Entry{it->second.user_id, it->second.display_name, it->second.avatar_url};
            });
        inv->set_avatar_provider(
            [this](const std::string& mxc)
            {
                return shell_avatar_(mxc);
            });
        inv->on_user_avatar_needed = [this](const std::string&, const std::string& mxc)
        {
            const ShellBase::MediaAccountScope media_scope(*shell_, session_());
            shell_->ensure_user_avatar_(mxc);
        };
        inv->on_resolve_user = [this](const std::string& id, bool debounce)
        {
            shell_->resolve_invite_user_(id, debounce, session_());
        };
        inv->on_invite_confirmed = [this, inv](std::vector<std::string> ids)
        {
            const std::string room_id = inv->room_id();
            inv->set_inviting(static_cast<int>(ids.size()));
            auto remaining = std::make_shared<std::size_t>(ids.size());
            shell_->invite_users_(
                room_id, ids,
                guarded(
                    [this, inv, remaining, room_id](const std::string& user_id, bool ok,
                                                    const std::string& message)
                    {
                        // The dialog may have been dismissed or reopened for
                        // another room meanwhile — only report into the batch
                        // that started this.
                        const bool live =
                            inv->is_open() && inv->is_inviting() && inv->room_id() == room_id;
                        if (live && !ok)
                        {
                            inv->add_invite_error(user_id, message);
                        }
                        if (--*remaining == 0 && live)
                        {
                            inv->mark_complete();
                        }
                        shell_->request_repaint_();
                    }),
                session_());
        };
    }
    rv->on_invite_dialog_opened = [this, rv](std::string room_id)
    {
        auto* inv = rv->invite_dialog();
        if (!inv)
        {
            return;
        }
        shell_->ensure_known_users_roster_();
        auto push_members = [inv](const std::vector<tesseract::RoomMember>& members)
        {
            std::vector<std::string> ids;
            ids.reserve(members.size());
            for (const auto& m : members)
            {
                ids.push_back(m.user_id);
            }
            inv->set_existing_members(ids);
        };
        if (cached_members_room_ == room_id)
        {
            push_members(cached_room_members_);
        }
        inv->refresh_candidates();
        // Refresh the member list — the cache may be stale or another room's.
        auto sess = session_();
        run_async_(
            [this, inv, sess, room_id, push_members, ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                auto members = sess->client->get_room_members(room_id);
                ui(
                    [this, inv, room_id, push_members, members = std::move(members)]() mutable
                    {
                        if (!inv->is_open() || inv->room_id() != room_id)
                        {
                            return;
                        }
                        push_members(members);
                        cached_room_members_ = std::move(members);
                        cached_members_room_ = room_id;
                        shell_->request_repaint_();
                    });
            });
    };
    if (auto* krp = rv->knock_requests_panel())
    {
        krp->set_avatar_provider(
            [this](const std::string& mxc) -> const tk::Image*
            {
                return shell_avatar_(mxc);
            });
        krp->on_accept = [this](std::string user_id)
        {
            shell_->accept_knock_request_async_(shell_->knock_requests_panel_room_id_, user_id,
                                                session_());
        };
        krp->on_decline = [this](std::string user_id)
        {
            shell_->decline_knock_request_async_(shell_->knock_requests_panel_room_id_, user_id,
                                                 session_());
        };
    }
    // Deny & Ban is destructive (irreversible from the target's perspective)
    // and gated on a confirm dialog — see RoomView's own wiring of
    // knock_requests_panel_->on_decline_and_ban, which forwards here only
    // after the user confirms.
    rv->on_decline_and_ban_knock_request =
        [this](std::string room_id, std::string user_id, std::string reason)
    {
        shell_->decline_and_ban_knock_request_async_(room_id, user_id, reason, session_());
    };
    // Member context menu Kick / Ban — RoomView has already confirmed.
    rv->on_kick_member = [this](std::string room_id, std::string user_id, std::string display_name,
                                std::string reason)
    {
        shell_->moderate_member_(ShellBase::ModerationAction::Kick, room_id, user_id, display_name,
                                 reason, {}, session_());
    };
    rv->on_ban_member = [this](std::string room_id, std::string user_id, std::string display_name,
                               std::string reason)
    {
        shell_->moderate_member_(ShellBase::ModerationAction::Ban, room_id, user_id, display_name,
                                 reason, {}, session_());
    };
    // Member context menu "Change power level…" — the dialog capped the level
    // at the cached own level; the server is authoritative, and a rejection
    // surfaces on the status line.
    rv->on_set_member_power_level = [this](std::string room_id, std::string user_id,
                                           std::string display_name, std::int64_t level)
    {
        shell_->set_member_power_level_(room_id, user_id, display_name, level, session_());
    };
    // Room Settings → Moderation: Unban applies immediately; the row is
    // disabled while in flight and removed on success (not refetched — the
    // store still lists the ban until sync delivers the membership change).
    // A failed unban re-enables the row; the shell's status line says why.
    rv->on_unban_member =
        [this, rv](std::string room_id, std::string user_id, std::string display_name)
    {
        if (auto* v = rv->room_settings_view())
        {
            v->set_unban_pending(user_id, true);
        }
        shell_->moderate_member_(ShellBase::ModerationAction::Unban, room_id, user_id, display_name,
                                 "",
                                 guarded(
                                     [rv, room_id, user_id](bool ok)
                                     {
                                         auto* v = rv->room_settings_view();
                                         if (!v || !v->is_open() || v->room_id() != room_id)
                                         {
                                             return;
                                         }
                                         if (ok)
                                         {
                                             v->remove_banned_member(user_id);
                                         }
                                         else
                                         {
                                             v->set_unban_pending(user_id, false);
                                         }
                                     }),
                                 session_());
    };
    rv->room_settings_view()->on_accept =
        [this, rv](std::string room_id, views::RoomSettingsChanges changes)
    {
        if (!pane_client_())
        {
            return;
        }
        auto sess = session_();
        run_async_mut_(
            [this, rv, sess, room_id = std::move(room_id), changes = std::move(changes),
             ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                ShellBase::RoomSettingsCommitOutcome outcome;
                if (!sess || !sess->client)
                {
                    outcome.error = tk::tr("not logged in");
                }
                else
                {
                    outcome = ShellBase::apply_room_settings_(sess->client.get(), room_id, changes);
                }
                ui(
                    [this, rv, outcome, room_id, media_override = changes.media_override]() mutable
                    {
                        if (auto* v = rv->room_settings_view())
                        {
                            // The dialog may be showing another room by now.
                            if (v->room_id() == room_id)
                            {
                                v->set_commit_result(outcome.ok, outcome.error);
                            }
                        }
                        if (outcome.ok && media_override)
                        {
                            shell_->commit_room_media_preview_override_(
                                room_id, media_override->has_override, media_override->mode);
                        }
                    });
            });
    };

    // ── Compose callbacks ────────────────────────────────────────────────
    rv->on_send = [this](const std::string& body)
    {
        // Build from the composer's mention draft when a native text area is
        // present so inline pills become matrix.to links + m.mentions; fall
        // back to the plain body otherwise.
        std::string out_body = body;
        std::string formatted;
        std::string command_text;
        bool has_mention = false;
        if (auto* ta = compose_text_area_())
        {
            auto draft = ta->composer_draft();
            for (const auto& seg : draft)
            {
                if (seg.kind == tesseract::MentionSeg::Kind::Mention)
                {
                    has_mention = true;
                }
            }
            if (!draft.empty())
            {
                auto msg = tesseract::build_mention_message(draft);
                out_body = msg.body;
                formatted = msg.formatted_body;
                command_text = tesseract::plain_composer_text(draft);
            }
        }
        std::string trimmed = tesseract::text::trim(out_body);
        if (trimmed.empty() && !has_mention)
        {
            return;
        }
        // Clear before dispatching: a command like /dm switches rooms, and the
        // switch would otherwise save the still-typed command as this room's
        // draft. A send that fails puts its text back (report_unsent_message_).
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        room_view_->set_current_text({});
        send_message_(out_body, formatted, command_text);
    };
    rv->on_send_reply = [this](const std::string& reply_id, const std::string& body)
    {
        if (tesseract::text::trim(body).empty())
        {
            return;
        }
        send_reply_(reply_id, body);
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        room_view_->set_current_text({});
    };
    rv->on_send_edit =
        [this](const std::string& event_id, const std::string& new_body, bool is_caption)
    {
        // A caption may be cleared; a message body may not be blanked.
        if (!is_caption && tesseract::text::trim(new_body).empty())
        {
            return;
        }
        send_edit_(event_id, new_body, is_caption);
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        room_view_->set_current_text({});
    };
    rv->on_delete_requested = [this](const std::string& event_id)
    {
        delete_event_(event_id);
    };
    rv->on_report_requested = [this](const std::string& event_id, const std::string& reason)
    {
        report_event_(event_id, reason);
    };
    rv->on_copy_event_source_requested = [this](const std::string& event_id)
    {
        copy_event_source_to_clipboard_(event_id);
    };
    rv->account_id_provider = [weak = weak_self<RoomPane>()]
    {
        const auto pane = weak.lock();
        const auto sess = pane ? pane->session_() : nullptr;
        return sess ? sess->user_id : std::string{};
    };
    rv->on_save_sticker_requested =
        [this](const std::string& mxc, const std::string& body, const std::string& info)
    {
        save_sticker_(mxc, body, info);
    };
    rv->on_copy_image_requested = [this](const std::string& token)
    {
        copy_source_to_clipboard_(token);
    };
    rv->is_sticker_saved = [this](const std::string& mxc, const std::string& info)
    {
        auto* c = pane_client_();
        return c && c->user_pack_has_sticker(mxc, info);
    };
    rv->on_reaction_toggled =
        [this](const std::string& event_id, const std::string& key, const std::string& source_mxc)
    {
        toggle_reaction_(event_id, key, source_mxc);
    };
    rv->on_poll_vote = [this](const std::string& event_id, std::vector<std::string> ids)
    {
        vote_poll_(event_id, std::move(ids));
    };
    rv->on_poll_end_requested = [this](const std::string& event_id)
    {
        end_poll_(event_id);
    };
    rv->on_receipt_needed = [this](const std::string& event_id)
    {
        send_receipt_(event_id);
    };
    rv->on_thread_receipt_needed = [this](const std::string& event_id)
    {
        shell_->maybe_send_thread_read_receipt_(room_id_, thread_root_, event_id, session_());
    };
    rv->on_member_pronoun_needed = [this](const std::string& user_id)
    {
        shell_->request_member_pronoun_ui_(user_id);
    };
    rv->on_sender_timezone_needed = [this](const std::string& user_id)
    {
        shell_->request_sender_timezone_ui_(user_id);
    };
    rv->on_link_clicked = [this](const std::string& url)
    {
        if (tesseract::Client::parse_matrix_link(url).kind !=
            tesseract::Client::MatrixLink::Kind::Unknown)
        {
            // The link would open under whichever account is active.
            if (!pane_is_active_account_())
            {
                shell_show_status_message_(tk::tr("Switch to this account to open this room."));
                return;
            }
            shell_->open_matrix_link(url);
        }
        else
        {
            tesseract::Client::open_in_browser(url);
        }
    };
    rv->on_near_top = [this]
    {
        request_pagination_back_();
    };
    // Forward pagination / return-to-live so scrolling up into history then
    // back down re-attaches this pane's timeline to the live edge.
    rv->on_near_bottom = [this]
    {
        if (!room_id_.empty())
        {
            request_forward_history_(room_id_);
        }
    };
    rv->on_return_to_live = [this]
    {
        if (!room_id_.empty())
        {
            return_to_live_(room_id_);
        }
    };
    // Jump from a reply/edit preview back to the original event — same
    // begin_focused_subscription_/subscribe_room_at pattern used by
    // apply_thread_transition_ below for thread-root jumps.
    rv->on_scroll_to_original = [this](const std::string& original_event_id)
    {
        if (room_id_.empty() || !pane_client_())
        {
            return;
        }
        const std::string eid = original_event_id;
        const std::string rid = room_id_;
        begin_focused_subscription_(rid, eid);
        subscribe_focused_(session_(), rid, eid);
    };
    rv->on_forward_origin_clicked = [this](const std::string& room_id, const std::string& event_id)
    {
        shell_->open_room_event_(room_id, event_id, {});
    };
    rv->on_jump_to_unread = [this](const std::string& fully_read_event_id)
    {
        jump_to_unread_(fully_read_event_id);
    };
    rv->on_pin_requested = [this](const std::string& event_id)
    {
        pin_event_(event_id);
    };
    rv->on_unpin_requested = [this](const std::string& event_id)
    {
        unpin_event_(event_id);
    };
    // Lazy media/avatar fetch for rows newly scrolled into view. Skips the
    // main window's active_media_group_/prioritize_media reordering (that's
    // a single main-window-wide optimization not worth generalizing here) —
    // just the "fetch it now instead of waiting for the next prefetch pass"
    // half, scoped to this pane's own room/messages.
    rv->on_visible_range_changed = [this](const std::vector<std::string>&)
    {
        if (!room_view_ || !room_view_->message_list())
        {
            return;
        }
        auto* ml = room_view_->message_list();
        auto [first, last] = ml->visible_range();
        if (first < 0)
        {
            return;
        }
        const auto& msgs = ml->messages();
        for (int i = first; i <= last && std::cmp_less(i, msgs.size()); ++i)
        {
            const auto& row = msgs[static_cast<std::size_t>(i)];
            if (visible_media_prepped_.insert(row.event_id).second)
            {
                const ShellBase::MediaAccountScope media_scope(*shell_, session_());
                shell_->ensure_row_media_(row, /*fetch_avatars=*/true, room_id_);
            }
        }
    };
    rv->on_visible_avatars_changed = [this](const std::vector<std::string>& urls)
    {
        auto group = shell_->media_group_for_room_(room_id_);
        for (const auto& url : urls)
        {
            const ShellBase::MediaAccountScope media_scope(*shell_, session_());
            shell_->ensure_user_avatar_(url, group);
        }
    };
    rv->on_has_dm = [this](const std::string& user_id)
    {
        return !shell_helpers::find_existing_dm(pane_rooms_(), user_id).empty();
    };
    rv->on_open_dm = [this](std::string user_id)
    {
        open_dm_(std::move(user_id));
    };

    // Answering the incoming-call banner (or starting a call) opens the
    // pre-call lobby rather than joining directly — request_call_ is a
    // singleton (one call process-wide), so this is safe to wire
    // identically for every pane; ShellBase resolves the lobby/banner/
    // dismiss target per-room via room_view_for_room_.
    rv->on_start_call =
        [this](const std::string& room_id, const std::string& slot_id, views::CallType type)
    {
        // Calls run on the active account.
        if (session_() != shell_->active_account_)
        {
            shell_show_status_message_(tk::tr("Switch to this account to start a call."));
            return;
        }
        shell_->request_call_(room_id, slot_id, type);
    };

    // Forward picker: stable providers wired once so open() always has rooms.
    if (auto* fp = forward_picker_())
    {
        fp->set_rooms_provider(
            [this]() -> std::vector<tesseract::RoomInfo>
            {
                return pane_rooms_();
            });
        fp->set_avatar_provider(
            [this](const std::string& mxc)
            {
                return shell_avatar_(mxc);
            });
        fp->on_room_avatar_needed = [this](const tesseract::RoomInfo& r)
        {
            const ShellBase::MediaAccountScope media_scope(*shell_, session_());
            shell_->ensure_room_avatar_(r);
        };
        fp->on_close = [this]
        {
            hide_forward_picker_field_();
            deps_.relayout();
        };
    }
    rv->on_forward_requested = [this](const std::string& event_id)
    {
        auto* fp = forward_picker_();
        if (!fp || room_id_.empty() || fp->is_open())
        {
            return;
        }
        fp->on_confirmed =
            [this, source_room = room_id_, event_id](std::vector<std::string> room_ids)
        {
            if (!pane_client_())
            {
                return;
            }
            auto* fp_ptr = forward_picker_();
            if (!fp_ptr)
            {
                return;
            }
            fp_ptr->set_forwarding(static_cast<int>(room_ids.size()));
            for (const auto& rid : room_ids)
            {
                const auto req_id = shell_->next_request_id_++;
                pending_forwards_[req_id] = rid;
                pane_client_()->forward_event(req_id, source_room, event_id, rid);
            }
        };
        fp->open(room_id_);
        focus_forward_picker_field_();
        deps_.relayout();
    };

    // Room media gallery: opening/closing/pagination need no per-shell
    // platform specifics (unlike on_image_clicked/on_video_clicked below,
    // which restore native keyboard focus per shell), so they live here.
    rv->on_media_view_requested = [this](std::string /*room_id*/)
    {
        open_room_media_view_();
    };
    if (auto* rmv = room_media_view_())
    {
        rmv->on_close = [this]
        {
            close_room_media_view_();
        };
        rmv->on_load_older_media = [this](std::string room_id)
        {
            on_media_view_load_older_(room_id);
        };
        rmv->set_hidden_predicate(
            [this](const std::string& event_id, bool is_own)
            {
                return shell_->media_preview_hidden_(room_id_, event_id, is_own);
            });
        rmv->on_reveal = [this](const std::string& event_id)
        {
            shell_->revealed_events_.insert(event_id);
            if (deps_.relayout)
            {
                deps_.relayout();
            }
        };
        rmv->set_image_provider(
            [this](const std::string& key) -> const tk::Image*
            {
                // "thumb::"-prefixed keys are the client-generated video-
                // thumbnail sentinel (encrypted videos with no embedded
                // thumbnail) — not a real mxc:// / JSON MediaSource. The
                // gallery has no first-frame generator, so there's nothing to
                // fetch; the cell shows the play badge alone.
                if (key.starts_with("thumb::"))
                {
                    return shell_->account_manager_.image_cache().peek(
                        tk::CacheKey::video_thumbnail(key.substr(7)));
                }
                const tk::CacheKey mem_key = tk::CacheKey::media(key);
                if (const auto* f = shell_->account_manager_.anim_cache().current_frame(mem_key))
                {
                    shell_->start_anim_tick_();
                    return f;
                }
                if (const auto* img = shell_->account_manager_.image_cache().peek(mem_key))
                {
                    return img;
                }
                if (const auto* img = shell_->account_manager_.thumbnail_cache().peek(mem_key))
                {
                    return img;
                }
                if (shell_->media_fetches_in_flight_.size() < ShellBase::kMaxConcurrentMediaFetches)
                {
                    const ShellBase::MediaAccountScope media_scope(*shell_, session_());
                    shell_->ensure_media_thumbnail_(
                        key, static_cast<int>(views::RoomMediaView::kCellSize),
                        static_cast<int>(views::RoomMediaView::kCellSize), false,
                        media_view_group_);
                }
                return nullptr;
            });
    }

    // ── Media send (attachments) ──────────────────────────────────────────
    // Without these the compose bar drops a pending attachment on send. Clears
    // the composer on success via compose_text_area_() + room_view_. on_send_
    // image normalises/compresses via the surface-bound encode_for_send.
    auto clear_composer = [this]
    {
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        if (room_view_)
        {
            room_view_->set_current_text({});
        }
    };
    // An attachment send starts with the composer emptied, so what it held is
    // kept (UploadDraft) until the upload's outcome is known: a failure, here
    // or later, puts it back instead of losing the attachment and caption.
    using PendingAttachment = tesseract::views::ComposeBar::PendingAttachment;
    auto new_draft = [this](std::string caption)
    {
        auto d = std::make_shared<UploadDraft>();
        d->user_id = session_() ? session_()->user_id : std::string{};
        d->room_id = room_id_;
        d->caption = std::move(caption);
        return d;
    };
    // The send was refused before it started. The compose bar clears its
    // attachments once the handler returns, so restore after that.
    auto refuse = [this](std::shared_ptr<UploadDraft> d)
    {
        shell_->post_to_ui_alive_(
            [this, d]
            {
                shell_->restore_failed_upload_(d);
            });
    };
    // Attachment sends go through the shell's send queue: in the order they
    // were made, on the &mut worker, with any slow preparation on the read
    // pool first. `send` runs on a worker, possibly after this pane is gone.
    auto queue = [this](std::function<void()> prepare, std::function<void(tesseract::Client&)> send)
    {
        SendPipeline::Prepare step;
        if (prepare)
        {
            step = [prepare = std::move(prepare)]
            {
                prepare();
                return std::string{};
            };
        }
        shell_->send_pipeline_.submit(
            room_id_, std::move(step),
            [sess = session_(), client = pane_client_(), send = std::move(send)](const std::string&)
            {
                send(*client);
            });
    };
    // A send given up on after the composer was cleared: give its contents
    // back and say why (nothing to say when `why` is empty).
    auto abandon = [shell = shell_, ui = ui_poster(shell_poster(shell_))](
                       std::uint64_t request_id, std::shared_ptr<UploadDraft> d, std::string why)
    {
        ui(
            [shell, request_id, d = std::move(d), why = std::move(why)]
            {
                if (!why.empty())
                {
                    shell->show_status_message_(why);
                }
                shell->upload_drafts_.erase(request_id);
                shell->restore_failed_upload_(d);
            });
    };
    // Photo preparation settings and encoder, taken on the UI thread.
    auto prepare_photo = [this](std::vector<std::uint8_t> bytes, std::string mime,
                                std::string filename, std::uint32_t w, std::uint32_t h,
                                bool is_animated)
    {
        return std::make_shared<ImagePreparation>(
            std::move(bytes), std::move(mime), std::move(filename), w, h, is_animated,
            tesseract::Settings::instance().recompress_images_on_send,
            deps_.host ? deps_.host->image_encoder() : EncodeForSendFn{},
            [](std::span<const std::uint8_t> b, std::string_view m)
            {
                return tesseract::image_metadata_strippable(b, m);
            });
    };
    rv->on_send_image = [this, clear_composer, new_draft, refuse, queue, abandon,
                         prepare_photo](std::vector<std::uint8_t> bytes, std::string mime,
                                        std::string filename, std::string caption, int w, int h,
                                        bool is_animated, std::string reply_event_id)
    {
        if (bytes.empty())
        {
            return;
        }
        auto draft = new_draft(caption);
        {
            PendingAttachment pa;
            pa.kind = PendingAttachment::Kind::Image;
            pa.bytes = bytes;
            pa.mime = mime;
            pa.filename = filename;
            pa.width = static_cast<std::uint32_t>(w < 0 ? 0 : w);
            pa.height = static_cast<std::uint32_t>(h < 0 ? 0 : h);
            pa.is_animated = is_animated;
            draft->items.push_back(std::move(pa));
        }
        if (room_id_.empty() || !pane_client_())
        {
            refuse(draft);
            return;
        }
        // Animated images go out untouched (and flagged); stills are
        // recompressed only when enabled and only if that is smaller.
        auto job = prepare_photo(std::move(bytes), std::move(mime), std::move(filename),
                                 static_cast<std::uint32_t>(w < 0 ? 0 : w),
                                 static_cast<std::uint32_t>(h < 0 ? 0 : h), is_animated);

        // Read the composer's mention draft before it is cleared.
        const auto cap = composed_caption_(caption);
        clear_composer();
        const auto request_id = shell_->account_manager_.next_upload_request_id();
        shell_->remember_upload_draft_(request_id, draft);
        queue(
            [job]
            {
                job->get();
            },
            [job, abandon, draft, request_id, rid = room_id_, cap, reply_event_id,
             root = active_thread_root_for_send_()](tesseract::Client& client)
            {
                const auto& prepared = job->get();
                if (prepared.refused)
                {
                    abandon(request_id, draft,
                            tk::tr("This image can't be sent because its metadata can't be "
                                   "removed."));
                    return;
                }
                client.send_image_async(request_id, rid, prepared.bytes, prepared.mime,
                                        prepared.filename, cap.body, cap.formatted, prepared.width,
                                        prepared.height, prepared.is_animated, reply_event_id,
                                        root);
            });
    };
    rv->on_send_video = [this, clear_composer, new_draft, queue,
                         refuse](std::vector<std::uint8_t> bytes, std::string mime,
                                 std::string filename, std::string caption, int w, int h,
                                 std::vector<std::uint8_t> thumb_bytes, int thumb_w, int thumb_h,
                                 std::uint64_t duration_ms, std::string reply_event_id)
    {
        auto draft = new_draft(caption);
        PendingAttachment pa;
        pa.kind = PendingAttachment::Kind::Video;
        pa.bytes = std::move(bytes);
        pa.mime = std::move(mime);
        pa.filename = std::move(filename);
        pa.width = static_cast<std::uint32_t>(w < 0 ? 0 : w);
        pa.height = static_cast<std::uint32_t>(h < 0 ? 0 : h);
        pa.thumb_bytes_raw = std::move(thumb_bytes);
        pa.thumb_width = static_cast<std::uint32_t>(thumb_w < 0 ? 0 : thumb_w);
        pa.thumb_height = static_cast<std::uint32_t>(thumb_h < 0 ? 0 : thumb_h);
        pa.duration_ms = duration_ms;
        draft->items.push_back(std::move(pa));
        if (room_id_.empty() || !pane_client_())
        {
            refuse(draft);
            return;
        }
        const auto cap = composed_caption_(caption);
        clear_composer();
        const auto request_id = shell_->account_manager_.next_upload_request_id();
        shell_->remember_upload_draft_(request_id, draft);
        // Sent from the draft's own bytes: no second copy of a large attachment.
        queue({},
              [draft, request_id, rid = room_id_, cap, reply_event_id,
               root = active_thread_root_for_send_()](tesseract::Client& client)
              {
                  const auto& it = draft->items.front();
                  client.send_video_async(request_id, rid, it.bytes, it.mime, it.filename, cap.body,
                                          cap.formatted, it.width, it.height, it.thumb_bytes_raw,
                                          it.thumb_width, it.thumb_height, it.duration_ms,
                                          reply_event_id, root);
              });
    };
    rv->on_send_audio = [this, clear_composer, new_draft, queue,
                         refuse](std::vector<std::uint8_t> bytes, std::string mime,
                                 std::string filename, std::string caption,
                                 std::uint64_t duration_ms, std::string reply_event_id)
    {
        auto draft = new_draft(caption);
        PendingAttachment pa;
        pa.kind = PendingAttachment::Kind::Audio;
        pa.bytes = std::move(bytes);
        pa.mime = std::move(mime);
        pa.filename = std::move(filename);
        pa.duration_ms = duration_ms;
        draft->items.push_back(std::move(pa));
        if (room_id_.empty() || !pane_client_())
        {
            refuse(draft);
            return;
        }
        const auto cap = composed_caption_(caption);
        clear_composer();
        const auto request_id = shell_->account_manager_.next_upload_request_id();
        shell_->remember_upload_draft_(request_id, draft);
        // Sent from the draft's own bytes: no second copy of a large attachment.
        queue({},
              [draft, request_id, rid = room_id_, cap, reply_event_id,
               root = active_thread_root_for_send_()](tesseract::Client& client)
              {
                  const auto& it = draft->items.front();
                  client.send_audio_async(request_id, rid, it.bytes, it.mime, it.filename, cap.body,
                                          cap.formatted, it.duration_ms, reply_event_id, root);
              });
    };
    rv->on_send_file = [this, clear_composer, new_draft, queue, refuse](
                           std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                           std::string caption, std::string reply_event_id)
    {
        auto draft = new_draft(caption);
        PendingAttachment pa;
        pa.kind = PendingAttachment::Kind::File;
        pa.bytes = std::move(bytes);
        pa.mime = std::move(mime);
        pa.filename = std::move(filename);
        draft->items.push_back(std::move(pa));
        if (room_id_.empty() || !pane_client_())
        {
            refuse(draft);
            return;
        }
        const auto cap = composed_caption_(caption);
        clear_composer();
        const auto request_id = shell_->account_manager_.next_upload_request_id();
        shell_->remember_upload_draft_(request_id, draft);
        // Sent from the draft's own bytes: no second copy of a large attachment.
        queue({},
              [draft, request_id, rid = room_id_, cap, reply_event_id,
               root = active_thread_root_for_send_()](tesseract::Client& client)
              {
                  const auto& it = draft->items.front();
                  client.send_file_async(request_id, rid, it.bytes, it.mime, it.filename, cap.body,
                                         cap.formatted, reply_event_id, root);
              });
    };
    rv->on_send_gallery = [this, clear_composer, new_draft, refuse, queue, abandon,
                           prepare_photo](std::vector<PendingAttachment> items, std::string caption,
                                          std::string reply_event_id)
    {
        auto draft = new_draft(caption);
        if (room_id_.empty() || !pane_client_())
        {
            draft->items = std::move(items);
            refuse(draft);
            return;
        }

        // One preparation per photo, at its item's index (null for the rest).
        using Kind = PendingAttachment::Kind;
        std::vector<std::shared_ptr<ImagePreparation>> jobs;
        jobs.reserve(items.size());
        for (const auto& pa : items)
        {
            jobs.push_back(pa.kind == Kind::Image
                               ? prepare_photo(pa.bytes, pa.mime, pa.filename, pa.width, pa.height,
                                               pa.is_animated)
                               : nullptr);
        }
        draft->items = std::move(items);

        const auto cap = composed_caption_(caption);
        clear_composer();
        const auto request_id = shell_->account_manager_.next_upload_request_id();
        shell_->remember_upload_draft_(request_id, draft);
        queue(
            [jobs]
            {
                for (const auto& job : jobs)
                {
                    if (job)
                    {
                        job->get();
                    }
                }
            },
            [jobs, abandon, draft, request_id, rid = room_id_, cap, reply_event_id,
             root = active_thread_root_for_send_()](tesseract::Client& client)
            {
                std::vector<tesseract::GalleryItemOut> out_items;
                out_items.reserve(draft->items.size());
                int refused_count = 0;
                for (std::size_t i = 0; i < draft->items.size(); ++i)
                {
                    const auto& pa = draft->items[i];
                    tesseract::GalleryItemOut item;
                    item.width = pa.width;
                    item.height = pa.height;
                    item.is_animated = pa.is_animated;
                    item.thumbnail_bytes =
                        pa.thumb_bytes_raw; // small; the draft keeps the original
                    item.thumb_width = pa.thumb_width;
                    item.thumb_height = pa.thumb_height;
                    item.duration_ms = pa.duration_ms;

                    if (jobs[i])
                    {
                        const auto& prepared = jobs[i]->get();
                        if (prepared.refused)
                        {
                            ++refused_count; // never sent: its metadata cannot be stripped
                            continue;
                        }
                        if (prepared.bytes.empty())
                        {
                            continue; // skip an empty item
                        }
                        item.bytes = prepared.bytes;
                        item.mime_type = prepared.mime;
                        item.width = prepared.width;
                        item.height = prepared.height;
                        item.filename = prepared.filename;
                        item.is_animated = prepared.is_animated;
                    }
                    else
                    {
                        item.bytes = pa.bytes;
                        item.mime_type = pa.mime;
                        item.filename = pa.filename;
                    }

                    switch (pa.kind)
                    {
                    case Kind::Image:
                        item.kind = tesseract::GalleryItemOut::Kind::Image;
                        break;
                    case Kind::Video:
                        item.kind = tesseract::GalleryItemOut::Kind::Video;
                        break;
                    case Kind::Audio:
                        item.kind = tesseract::GalleryItemOut::Kind::Audio;
                        break;
                    case Kind::File:
                        item.kind = tesseract::GalleryItemOut::Kind::File;
                        break;
                    }
                    out_items.push_back(std::move(item));
                }

                // One refused image aborts the whole send; the attachments go
                // back to the composer so nothing is silently dropped and the
                // user can remove it.
                if (refused_count > 0)
                {
                    abandon(request_id, draft,
                            tk::trf(tk::trn("{0} image can't be sent because its metadata can't be "
                                            "removed. Remove it to send the rest.",
                                            "{0} images can't be sent because their metadata can't "
                                            "be removed. Remove them to send the rest.",
                                            static_cast<long>(refused_count)),
                                    {std::to_string(refused_count)}));
                    return;
                }
                if (out_items.empty())
                {
                    abandon(request_id, draft, {});
                    return;
                }
                // The synthesized "Sent N items" fallback stays plain
                // (`cap.formatted` is empty whenever `cap.body` is).
                client.send_gallery_async(
                    request_id, rid, out_items,
                    shell_helpers::gallery_caption_or_fallback(cap.body, out_items.size()),
                    cap.formatted, reply_event_id, root);
            });
    };

    // ── Local media viewer ───────────────────────────────────────────────
    // media_viewer_ is set via attach() (from Widgets) when the caller wants
    // local media playback.
    if (media_viewer_)
    {
        media_viewer_->set_image_provider(
            [this](const std::string& url) -> const tk::Image*
            {
                return shell_image_(url);
            });
        media_viewer_->set_image_failure_probe(
            [this](const std::string& url)
            {
                return shell_ && shell_->viewer_image_failed_(url);
            });
        media_viewer_->set_repaint_requester(
            [this]
            {
                deps_.repaint();
            });
        media_viewer_->on_request_fullscreen = [this](bool on)
        {
            deps_.set_window_fullscreen(on);
        };
        // Do NOT call close() here — close() fires on_close(), causing
        // recursion. The overlay has already done its close work before
        // calling on_close.
        media_viewer_->on_close = [this]
        {
            if (media_viewer_)
            {
                media_viewer_->set_visible(false);
            }
            // Drop any still-in-flight fetch for the item that was just
            // closed, so its bytes can't arrive later and start playback
            // (with audio) against a hidden overlay.
            if (shell_)
            {
                shell_->cancel_media_group_(viewer_fetch_group_);
            }
            deps_.relayout();
            if (auto* ta = compose_text_area_())
            {
                ta->set_focused(true);
            }
        };
        // Viewer playback (video or audio) takes over from any voice / audio
        // clip the timeline is playing.
        media_viewer_->on_playback_started = [this]
        {
            if (auto* mlv = room_view_ ? room_view_->message_list() : nullptr)
            {
                mlv->playback_controller().stop_active_playback();
            }
        };
        // Copy-to-clipboard: fetch the original encoded bytes (shared)
        // and hand them to the surface host via
        // copy_source_to_clipboard_.
        media_viewer_->on_copy = [this](const views::MediaViewerItem& item)
        {
            copy_source_to_clipboard_(item.source);
        };
        media_viewer_->on_open_external = [this](const views::MediaViewerItem& item)
        {
            open_media_externally_(item);
        };
        // The single place a fetch starts: whenever an item becomes current.
        media_viewer_->on_item_shown =
            [this](const views::MediaViewerItem& item, std::uint64_t token)
        {
            if (shell_)
            {
                shell_->cancel_media_group_(viewer_fetch_group_);
            }
            start_viewer_fetch_(item, token);
            // Warm the neighbouring images so stepping through a gallery shows
            // them straight away (cheap: cached / in-flight sources are skipped).
            const std::size_t n = media_viewer_->count();
            if (n > 1)
            {
                const std::size_t i = media_viewer_->index();
                for (std::size_t neighbour : {(i + 1) % n, (i + n - 1) % n})
                {
                    const auto* nb = media_viewer_->item_at(neighbour);
                    if (nb && nb->kind == views::MediaViewerItem::Kind::Image)
                    {
                        ensure_viewer_image_(nb->source);
                    }
                }
            }
        };

        rv->on_image_clicked = [this](const views::MessageListView::ImageHit& hit)
        {
            open_media_viewer_({views::item_from_image_hit(hit)}, 0);
        };

        rv->on_gallery_item_clicked = [this](const views::MessageListView::GalleryHit& hit)
        {
            std::vector<views::MediaViewerItem> items = views::items_from_gallery(hit);
            if (hit.index >= items.size())
            {
                return;
            }
            open_media_viewer_(std::move(items), hit.index);
        };

        rv->on_avatar_clicked = [this](std::string url, std::string name)
        {
            if (url.empty())
            {
                return;
            }
            // The avatar mxc URL is both source and display key so the
            // already-cached small avatar shows immediately while a full-res
            // fetch runs; unknown dimensions let the viewer pick a placeholder
            // size until bytes arrive.
            open_media_viewer_({views::item_from_avatar(url, name)}, 0);
        };

        rv->on_video_clicked = [this](const views::MessageListView::VideoHit& hit)
        {
            open_media_viewer_({views::item_from_video_hit(hit)}, 0);
        };

        // File cards have no preview: open them in the OS default app when
        // that setting is on, otherwise ask where to save them.
        rv->on_file_clicked = [this](const views::MessageListView::FileHit& hit)
        {
            const views::MediaViewerItem item = views::item_from_file_hit(hit);
            if (tesseract::Settings::instance().open_media_externally)
            {
                open_media_externally_(item);
            }
            else
            {
                prompt_save_(item);
            }
        };
    }
    // The gallery opens the same viewer on click — reuse the exact handlers
    // just installed above rather than duplicating them.
    if (auto* rmv = room_media_view_())
    {
        rmv->on_image_clicked = rv->on_image_clicked;
        rmv->on_video_clicked = rv->on_video_clicked;
    }

    // ── Jump-to-date (MSC3030) ────────────────────────────────────────────
    rv->on_date_jump = [this](std::uint64_t ts_ms)
    {
        handle_date_jump_(ts_ms);
    };
    rv->on_date_picker_opened = [this]
    {
        refresh_jump_to_date_cap_();
    };

    // ── In-room search ────────────────────────────────────────────────────
    rv->on_room_search_query = [this, rv](const std::string& q)
    {
        shell_->in_room_search_active_rv_ = rv;
        deps_.on_search_activated();
        shell_->in_room_search_room_id_ = room_id_;
        shell_->handle_in_room_search_query_(q, session_());
    };
    rv->on_room_search_navigate = [this](int delta)
    {
        shell_->in_room_search_navigate_(delta);
    };
    rv->on_room_search_paginate_toggled = [this](bool enabled)
    {
        shell_->set_in_room_search_paginate_(enabled);
    };
    rv->on_room_search_closed = [this]()
    {
        shell_->in_room_search_clear_();
        deps_.relayout(); // hides the native search text field via layout cb
    };

    // Find-in-thread: ThreadView's own search bar.
    rv->on_thread_search_query = [this](const std::string& q)
    {
        shell_->handle_thread_search_query_(q, this);
    };
    rv->on_thread_search_navigate = [this](int delta)
    {
        shell_->thread_search_navigate_(delta);
    };

    // ── Thread panel ──────────────────────────────────────────────────────
    rv->on_threads_button_clicked = [this]()
    {
        auto t = ShellBase::compute_thread_transition_(thread_panel_, thread_panel_prev_,
                                                       thread_root_, ThreadTrigger::ToggleList, {});
        apply_thread_transition_(t);
    };
    rv->on_thread_open_requested = [this](const std::string& root_event_id)
    {
        const auto trigger = (thread_panel_ == ThreadPanel::List) ? ThreadTrigger::OpenFromList
                                                                  : ThreadTrigger::OpenFromMain;
        auto t = ShellBase::compute_thread_transition_(thread_panel_, thread_panel_prev_,
                                                       thread_root_, trigger, root_event_id);
        apply_thread_transition_(t);
    };
    rv->on_thread_close_requested = [this]()
    {
        auto t = ShellBase::compute_thread_transition_(
            thread_panel_, thread_panel_prev_, thread_root_, ThreadTrigger::CloseThread, {});
        apply_thread_transition_(t);
    };
    rv->on_mark_all_read = [this]()
    {
        shell_->mark_all_threads_read_(room_id_, session_());
    };
    rv->on_thread_follow_toggled = [this](const std::string& root, bool follow)
    {
        shell_->set_thread_followed_(room_id_, root, follow, session_());
    };
    rv->on_thread_send = [this, rv](const std::string& body, const std::string& /*formatted*/)
    {
        if (!pane_client_() || room_id_.empty() || thread_root_.empty())
        {
            return;
        }
        // /poll has no thread form: open the create-poll dialog (the poll posts
        // to the room's main timeline) instead of sending the literal text.
        if (const auto cmd = tesseract::parse_slash_command(body, body, {});
            cmd && cmd->name == "poll")
        {
            shell_->open_create_poll_dialog_(room_id_, session_(),
                                             popout_ ? popout_->create_poll_dialog() : nullptr);
            if (auto* ta = compose_text_area_())
            {
                ta->set_text("");
            }
            rv->set_current_text({});
            return;
        }
        // RoomView passes an always-empty `formatted` (it has no access to the
        // native text area's draft) — rebuild it here the same way on_send
        // does, so thread sends keep mentions and MSC2545 custom emoji.
        if (refuse_command_in_thread_(body))
        {
            return;
        }
        auto msg = draft_outgoing_message_(body);
        auto sess = session_();
        auto rid = room_id_;
        auto root = thread_root_;
        shell_->submit_room_send_(
            sess, rid, msg.body,
            [shell = shell_, sess, rid, root, msg, body](const std::string& previews) mutable
            {
                if (!sess || !sess->client)
                {
                    return;
                }
                shell->report_unsent_message_(sess->user_id, rid, body,
                                              sess->client->send_thread_message(rid, root, msg.body,
                                                                                msg.formatted_body,
                                                                                previews));
            });
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        rv->set_current_text({});
    };
    rv->on_thread_send_reply = [this, rv](const std::string& reply_id, const std::string& body,
                                          const std::string& /*formatted*/)
    {
        if (!pane_client_() || room_id_.empty() || thread_root_.empty() || reply_id.empty())
        {
            return;
        }
        if (refuse_command_in_thread_(body))
        {
            return;
        }
        auto msg = draft_outgoing_message_(body);
        auto sess = session_();
        auto rid = room_id_;
        auto root = thread_root_;
        shell_->submit_room_send_(
            sess, rid, msg.body,
            [shell = shell_, sess, rid, root, reply_id, msg,
             body](const std::string& previews) mutable
            {
                if (!sess || !sess->client)
                {
                    return;
                }
                shell->report_unsent_message_(
                    sess->user_id, rid, body,
                    sess->client->send_thread_reply(rid, root, reply_id, msg.body,
                                                    msg.formatted_body, previews));
            });
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        rv->set_current_text({});
    };

    // ── Drop-into-compose-bar wiring ────────────────────────────────────────
    // RoomView::on_file_drop (the tree-dispatched catch-all reached when a
    // drop doesn't land on anything more specific) routes through these.
    rv->media_upload_limit_provider = [this]() -> std::uint64_t
    {
        if (auto* c = shell_client_())
        {
            return c->media_upload_limit();
        }
        return 0;
    };
    rv->media_info_extractor =
        [this, rv](std::uint32_t gen, std::vector<std::uint8_t> b, std::string m)
    {
        shell_->extract_drop_media_(gen, std::move(b), std::move(m), rv->compose_bar(),
                                    media_extract_alive_);
    };
    rv->on_file_drop_outcome = [this](views::FileDropOutcome outcome)
    {
        if (outcome == views::FileDropOutcome::TooLarge)
        {
            shell_->show_status_message_(tk::tr("File exceeds the upload limit"));
        }
    };

    // ── Emoji/sticker pickers ────────────────────────────────────────────
    // RoomView owns and hosts both pickers itself (register_popup, not a
    // per-platform native window) — the only piece that still needs to leave
    // RoomView is the sticker send, which needs Client access.
    rv->set_client(pane_client_());
    if (rv->emoji_picker())
    {
        rv->emoji_picker()->set_image_provider(shell_->make_picker_image_provider_(false));
    }
    if (rv->sticker_picker())
    {
        rv->sticker_picker()->set_image_provider(shell_->make_picker_image_provider_(true));
    }
    if (rv->sticker_picker())
    {
        rv->sticker_picker()->cache_key_resolver = [sh = shell_](const std::string& url)
        {
            return sh->picker_sticker_key_(url);
        };
    }
    rv->on_sticker_picked = [this](const tesseract::ImagePackImage& img)
    {
        send_sticker_(img.body.empty() ? img.shortcode : img.body, img.url, img.info_json);
    };
}

void RoomPane::apply_thread_transition_(const ThreadPanelController::ThreadTransition& t)
{
    if (pane_client_())
    {
        // The main pane's active room keeps a background thread-list subscription
        // for the threads button (ShellBase_navigation). Closing the list must not
        // release it, or the button stops tracking threads until the room changes.
        const bool background_room = !has_owner_ && shell_ && room_id_ == shell_->current_room_id_;
        const bool unsubscribe_list =
            t.unsubscribe_room_threads_ && !(t.closes_list_ && background_room);
        // subscribe_thread and subscribe_room_threads build a timeline with a
        // blocking call, so the transition runs on the mutable pool. That pool
        // has one thread, so the calls still run in this order.
        run_async_mut_(
            [sess = session_(), rid = room_id_, unsubscribe_roots = t.threads_to_unsubscribe,
             unsubscribe_list, subscribe_list = t.subscribe_room_threads_,
             subscribe_roots = t.threads_to_subscribe]
            {
                if (!sess || !sess->client)
                {
                    return;
                }
                for (const auto& root : unsubscribe_roots)
                {
                    sess->client->unsubscribe_thread(rid, root);
                }
                if (unsubscribe_list)
                {
                    sess->client->unsubscribe_room_threads(rid);
                }
                if (subscribe_list)
                {
                    sess->client->subscribe_room_threads(rid);
                }
                for (const auto& root : subscribe_roots)
                {
                    sess->client->subscribe_thread(rid, root);
                }
            });
    }

    // Drop any in-progress find-in-thread search before the root changes
    // under it — a stale query's highlights/matches must never carry over
    // into a different thread (or linger after the panel closes).
    if (t.new_state != ThreadPanel::Open || t.new_root != thread_root_)
    {
        if (shell_->thread_search_target_() == this)
        {
            shell_->thread_search_clear_();
        }
        if (room_view_ && room_view_->thread_view())
        {
            room_view_->thread_view()->reset_search();
        }
    }

    // Whether the panel's on-screen state is actually transitioning. A
    // RoomSwitch trigger always requests Closed (see compute_transition's
    // RoomSwitch case) even when the panel was already closed — gating on
    // this avoids re-running set_thread_panel's unconditional relayout for
    // the overwhelmingly common "no panel open" switch.
    const bool panel_display_changed =
        (t.new_state != thread_panel_) || (t.new_root != thread_root_);

    thread_panel_ = t.new_state;
    thread_panel_prev_ = t.new_prev;
    thread_root_ = t.new_root;
    // A new thread_root_ always means a freshly-built subscribe_thread
    // timeline (or none at all) — any prior backfill guard state is stale.
    thread_msg_ctl_.reset_backfill();

    // Cancel any in-progress scroll-to-event when the thread panel closes or
    // switches rooms; a new scroll will be requested below if opening a thread.
    if (t.new_state != ThreadPanel::Open)
    {
        if (room_view_ && room_view_->message_list())
        {
            room_view_->message_list()->set_pending_scroll_event_id({});
        }
    }

    if (room_view_ && panel_display_changed)
    {
        using S = views::RoomView::ThreadPanelState;
        const S vs = (t.new_state == ThreadPanel::Closed) ? S::Closed
                     : (t.new_state == ThreadPanel::List) ? S::List
                                                          : S::Open;
        room_view_->set_thread_panel(vs, t.new_root);

        if (auto* tlv = room_view_->thread_list_view())
        {
            tlv->on_near_top = [this]
            {
                paginate_threads_();
            };
        }
        if (auto* tv = room_view_->thread_view())
        {
            if (auto* tml = tv->message_list())
            {
                tml->on_near_top = [this]
                {
                    paginate_thread_back_();
                };
            }
        }

        // When opening a thread, scroll the main message list to the root so
        // the user can see which thread they opened.
        if (t.new_state == ThreadPanel::Open && !t.new_root.empty())
        {
            if (auto* ml = room_view_->message_list())
            {
                ml->set_pending_scroll_event_id(t.new_root);
            }
            deps_.repaint();
        }

        deps_.relayout();
    }

    // MSC4306: a freshly opened thread may not be in the list snapshot yet, so
    // look its follow state up directly (cheap store read) for the header toggle.
    if (t.new_state == ThreadPanel::Open && !t.new_root.empty() && panel_display_changed &&
        pane_client_())
    {
        auto sess = session_();
        run_async_mut_(
            [this, sess, rid = room_id_, root = t.new_root, ui = ui_poster(shell_poster(shell_))]
            {
                if (!ui.owner_alive() || !sess || !sess->client)
                {
                    return;
                }
                const bool followed = sess->client->is_thread_followed(rid, root);
                ui(
                    [this, rid, root, followed]
                    {
                        if (rid != room_id_ || !room_view_)
                        {
                            return;
                        }
                        room_view_->set_thread_followed(root, followed);
                    });
            });
    }

    // If the thread root event isn't in the loaded timeline, subscribe_room_at
    // to fetch the surrounding context so the scroll can resolve.
    if (t.new_state == ThreadPanel::Open && !t.new_root.empty() && pane_client_())
    {
        auto* ml = room_view_ ? room_view_->message_list() : nullptr;
        bool found = false;
        if (ml)
        {
            for (const auto& m : ml->messages())
            {
                if (m.event_id == t.new_root)
                {
                    found = true;
                    break;
                }
            }
        }
        if (!found)
        {
            const std::string eid = t.new_root;
            const std::string rid = room_id_;
            begin_focused_subscription_(rid, eid);
            if (ml)
            {
                ml->begin_nav_loading();
            }
            subscribe_focused_(session_(), rid, eid);
        }
    }

    if (pane_client_() && t.new_state == ThreadPanel::List)
    {
        auto threads = pane_client_()->list_room_threads(room_id_);
        if (room_view_ && room_view_->thread_list_view())
        {
            room_view_->thread_list_view()->set_threads(std::move(threads));
            room_view_->thread_list_view()->scroll_to_bottom();
        }
        thread_ctl_.rearm_backfill();
        paginate_threads_();
    }
}

void RoomPane::paginate_threads_()
{
    auto* c = pane_client_();
    auto sess = session_();
    thread_ctl_.set_run_paginate(guarded(
        [this, c, sess, room_id = room_id_]
        {
            run_async_mut_(
                [this, c, sess, room_id, ui = ui_poster(shell_poster(shell_))]
                {
                    if (!ui.owner_alive()) // owner gone before the job started
                    {
                        return;
                    }
                    if (!sess || !sess->client)
                    {
                        return;
                    }
                    auto r = sess->client->paginate_room_threads(room_id);
                    ui(
                        [this, c, room_id, reached = r.reached_start]
                        {
                            // room_id_ can change under us via retarget() (main_room_pane_
                            // is retargeted on every tab switch) while this pagination
                            // pass was in flight — a stale continuation must not touch
                            // the wrong room's thread-list view.
                            if (pane_client_() != c || room_id != room_id_)
                            {
                                return;
                            }
                            const bool want_more = (thread_panel_ == ThreadPanel::List);
                            if (thread_ctl_.on_paginate_result(reached, want_more))
                            {
                                paginate_threads_();
                            }
                            if (room_view_ && room_view_->thread_list_view() && pane_client_())
                            {
                                auto threads = pane_client_()->list_room_threads(room_id);
                                room_view_->thread_list_view()->set_threads(std::move(threads));
                                deps_.relayout();
                            }
                        });
                });
        }));
    thread_ctl_.begin_paginate(thread_panel_ == ThreadPanel::List);
}

void RoomPane::paginate_thread_back_()
{
    if (room_id_.empty() || thread_root_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    thread_msg_ctl_.set_run_paginate(guarded(
        [this, sess, room_id = room_id_, root = thread_root_]
        {
            run_async_mut_(
                [this, sess, room_id, root, ui = ui_poster(shell_poster(shell_))]
                {
                    if (!ui.owner_alive()) // owner gone before the job started
                    {
                        return;
                    }
                    if (!sess || !sess->client)
                    {
                        return;
                    }
                    auto pr = sess->client->paginate_thread_back(room_id, root,
                                                                 ShellBase::kPaginationBatch);
                    ui(
                        [this, room_id, root, reached = pr.reached_start]
                        {
                            // The panel can switch rooms/threads while this pass was
                            // in flight — a stale continuation must not touch a
                            // thread that isn't open here anymore.
                            if (room_id != room_id_ || root != thread_root_)
                            {
                                return;
                            }
                            // One batch per near-top trigger (not the thread-list
                            // panel's eager auto-loop) — the reset_near_top_latch()
                            // below lets the next scroll-to-top ask for the next one.
                            thread_msg_ctl_.on_paginate_result(reached, /*want_more=*/false);
                            if (room_view_)
                            {
                                if (auto* tv = room_view_->thread_view())
                                {
                                    if (auto* tml = tv->message_list())
                                    {
                                        tml->reset_near_top_latch();
                                    }
                                }
                            }
                        });
                });
        }));
    thread_msg_ctl_.begin_paginate(thread_panel_ == ThreadPanel::Open);
}

void RoomPane::begin_focused_subscription_(const std::string& room_id, const std::string& event_id)
{
    auto& state = shell_->pagination_for_(pane_user_id_(), room_id);
    state.is_focused = true;
    state.focus_event_id = event_id;
    state.fwd_in_flight = false;
    state.reached_end = false;
}

void RoomPane::subscribe_focused_(std::shared_ptr<AccountSession> sess, std::string room_id,
                                  std::string event_id)
{
    run_async_mut_(
        [this, sess = std::move(sess), room_id = std::move(room_id), event_id = std::move(event_id),
         ui = ui_poster(shell_poster(shell_))]
        {
            if (!sess || !sess->client)
            {
                return;
            }
            if (sess->client->subscribe_room_at(room_id, event_id).ok)
            {
                return;
            }
            ui(
                [this, room_id, event_id, uid = sess->user_id]
                {
                    auto& state = shell_->pagination_for_(uid, room_id);
                    if (state.focus_event_id != event_id)
                    {
                        return; // a later jump took over
                    }
                    state.is_focused = false;
                    state.focus_event_id.clear();
                    if (shell_->room_view_ && shell_->current_room_id_ == room_id &&
                        shell_->room_view_->message_list())
                    {
                        shell_->room_view_->message_list()->end_nav_loading();
                    }
                    if (room_id == room_id_ && room_view_ && room_view_->message_list())
                    {
                        room_view_->message_list()->end_nav_loading();
                    }
                    shell_show_status_message_(tk::tr("Couldn't open that message"), 4000);
                });
        });
}

void RoomPane::handle_date_jump_(std::uint64_t ts_ms)
{
    handle_date_jump_(room_id_, ts_ms);
}

void RoomPane::handle_date_jump_(const std::string& room_id, std::uint64_t ts_ms)
{
    // This pane's account, taken on the UI thread and held by both worker
    // jobs so logout can't destroy its Client under them.
    auto sess = session_();
    if (room_id.empty() || !sess || !sess->client)
    {
        return;
    }
    run_async_mut_(
        [this, room_id, ts_ms, sess, ui = ui_poster(shell_poster(shell_))]
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto res = sess->client->timestamp_to_event(room_id, ts_ms, "f");
            if (!res.ok)
            {
                const std::string err = res.message;
                ui(
                    [this, err]
                    {
                        shell_show_status_message_(
                            tk::trf(tk::tr("Jump to date failed: {0}"), {err}), 4000);
                    });
                return;
            }
            const std::string event_id = res.message;
            // Weak in the UI callback: a strong reference queued on the UI
            // thread would stall logout's drain, which waits there for these
            // references to drop.
            ui(
                [this, room_id, event_id, weak_sess = std::weak_ptr<AccountSession>(sess)]
                {
                    auto sess = weak_sess.lock();
                    if (!sess || !sess->client)
                    {
                        return; // logged out meanwhile
                    }
                    begin_focused_subscription_(room_id, event_id);
                    if (room_id == room_id_ && room_view_)
                    {
                        if (auto* ml = room_view_->message_list())
                        {
                            ml->begin_nav_loading();
                        }
                    }
                    subscribe_focused_(sess, room_id, event_id);
                });
        });
}

void RoomPane::request_forward_history_(const std::string& room_id)
{
    auto& state = shell_->pagination_for_(pane_user_id_(), room_id);
    if (state.fwd_in_flight || state.reached_end)
    {
        return;
    }
    if (!state.is_focused)
    {
        return;
    }
    // Logged out: there is no client to page with, so nothing is in flight.
    auto* client = pane_client_();
    if (!client)
    {
        return;
    }
    state.fwd_in_flight = true;

    auto req_id = shell_->next_paginate_id_++;
    shell_->pending_paginates_[req_id] = {room_id, false};
    shell_->paginate_live_callbacks_[req_id] = guarded(
        [this, room_id]
        {
            return_to_live_(room_id);
        });
    client->paginate_forward_async(req_id, room_id, ShellBase::kPaginationBatch);
}

void RoomPane::return_to_live_(const std::string& room_id)
{
    auto& state = shell_->pagination_for_(pane_user_id_(), room_id);
    state.is_focused = false;
    state.focus_event_id.clear();
    state.reached_end = false;
    state.fwd_in_flight = false;
    state.in_flight = true;
    state.returning_to_live = true;

    // Clear stale pending-scroll-to-event on this pane's own list so
    // handle_timeline_reset_ui_/on_timeline_reset don't re-arm a jump to
    // the historical event on the live timeline.
    if (room_view_ && room_view_->message_list())
    {
        room_view_->message_list()->set_pending_scroll_event_id({});
    }
    // ShellBase's own pending_scroll_room_event_id_ is main-window-singular
    // (handle_timeline_reset_ui_ only reads it for the main window's
    // current_room_id_) — only clear it when this call is scoped to the
    // main window's own room.
    if (room_id == shell_->current_room_id_)
    {
        shell_->pending_scroll_room_event_id_.clear();
    }

    // subscribe_room is CPU-bound (&mut); keep it on mut_pool_.
    // paginate_back_async fires a tokio task and returns immediately so
    // mut_pool_ is freed before the HTTP round-trip begins.
    auto sess = session_();
    run_async_mut_(
        [this, sess, room_id, ui = ui_poster(shell_poster(shell_))]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            if (!sess || !sess->client)
            {
                return;
            }
            sess->client->subscribe_room(room_id);
            ui(
                [this, room_id, sess]()
                {
                    // The session can change while subscribe_room runs (sign-out,
                    // or an account switch on the main pane). Paginating then would
                    // use another account's client and file its result against
                    // this one, so give up and clear the return instead.
                    if (!sess->client || sess != session_())
                    {
                        auto& st = shell_->pagination_for_(pane_user_id_(), room_id);
                        st.in_flight = false;
                        st.returning_to_live = false;
                        return;
                    }
                    auto req_id = shell_->next_paginate_id_++;
                    shell_->pending_paginates_[req_id] = {room_id, true};
                    sess->client->paginate_back_async(req_id, room_id, ShellBase::kPaginationBatch);
                });
        });
}

void RoomPane::ensure_reply_details_(const std::string& event_id)
{
    ensure_reply_details_(room_id_, event_id, std::string());
}

void RoomPane::ensure_reply_details_(const std::string& room_id, const std::string& event_id,
                                     const std::string& thread_root)
{
    if (event_id.empty() || room_id.empty())
    {
        return;
    }
    // Keyed by event_id (not room_id), so unlike ShellBase::pagination_/
    // last_sent_receipt_ this can't be pruned when a room ages out of the
    // warm-subscription LRU — a heavy user could accumulate one entry per
    // reply-referenced message seen across every room visited this session.
    // Bound it the same way voice_bytes_cache_ bounds itself: drop the lot
    // once it gets large rather than tracking per-entry order for what's
    // just a dedup guard (a missing entry only costs one redundant
    // fetch_reply_details call, never wrong behavior). Keyed by account as
    // well as event id: two accounts can show the same room (main window
    // plus another account's pop-out), each fetching through its own client,
    // and one account's result only reaches its own windows.
    constexpr std::size_t kReplyDetailsRequestedMax = 2000;
    if (shell_->reply_details_requested_.size() >= kReplyDetailsRequestedMax)
    {
        shell_->reply_details_requested_.clear();
    }
    if (!shell_->reply_details_requested_
             .insert(ShellBase::reply_details_key_(pane_user_id_(), event_id))
             .second)
    {
        return;
    }
    pane_client_()->fetch_reply_details(room_id, event_id, thread_root);
}

void RoomPane::retry_stale_reply_previews_(const std::vector<std::string>& new_event_ids)
{
    retry_stale_reply_previews_(room_view_ ? room_view_->message_list() : nullptr, room_id_,
                                std::string(), new_event_ids);
}

void RoomPane::retry_stale_reply_previews_(views::MessageListView* list, const std::string& room_id,
                                           const std::string& thread_root,
                                           const std::vector<std::string>& new_event_ids)
{
    if (!list || new_event_ids.empty())
    {
        return;
    }
    std::unordered_set<std::string> targets(new_event_ids.begin(), new_event_ids.end());
    for (const auto& row : list->messages())
    {
        if (row.has_reply() && row.in_reply_to_sender_name.empty() &&
            targets.contains(row.in_reply_to_id))
        {
            shell_->reply_details_requested_.erase(
                ShellBase::reply_details_key_(pane_user_id_(), row.event_id));
            ensure_reply_details_(room_id, row.event_id, thread_root);
        }
    }
}

void RoomPane::ensure_thread_reply_details_(const std::string& event_id)
{
    if (thread_root_.empty() || !pane_client_())
    {
        return;
    }
    if (event_id == thread_root_)
    {
        // The root's own m.in_reply_to target (if any) predates the thread
        // and isn't part of the thread's own timeline — matrix-sdk-ui's
        // thread-focused fetch_details_for_event can't resolve it there.
        // Try copying an already-resolved copy from the main list first
        // (very likely to exist — the root stays visible in the main
        // timeline too); only fall back to a fresh main-room fetch if the
        // main list doesn't have it resolved either.
        if (sync_thread_root_reply_from_main_list_())
        {
            return;
        }
        ensure_reply_details_(room_id_, event_id, std::string());
        return;
    }
    ensure_reply_details_(room_id_, event_id, thread_root_);
}

bool RoomPane::sync_thread_root_reply_from_main_list_()
{
    if (thread_root_.empty() || !room_view_ || !room_view_->message_list())
    {
        return false;
    }
    auto* tv = room_view_->thread_view();
    if (!tv || !tv->message_list())
    {
        return false;
    }

    const auto& main_rows = room_view_->message_list()->messages();
    auto src = std::find_if(main_rows.begin(), main_rows.end(),
                            [this](const views::MessageRowData& r)
                            {
                                return r.event_id == thread_root_;
                            });
    if (src == main_rows.end() || src->in_reply_to_sender_name.empty())
    {
        return false; // not loaded in the main list, or unresolved there too
    }

    const auto& thread_rows = tv->message_list()->messages();
    auto dst = std::find_if(thread_rows.begin(), thread_rows.end(),
                            [this](const views::MessageRowData& r)
                            {
                                return r.event_id == thread_root_;
                            });
    if (dst == thread_rows.end() || !dst->in_reply_to_sender_name.empty())
    {
        return false; // root not in the thread list yet, or already resolved
    }

    views::MessageRowData updated = *dst;
    updated.in_reply_to_sender_name = src->in_reply_to_sender_name;
    updated.in_reply_to_body = src->in_reply_to_body;
    updated.in_reply_to_formatted_body = src->in_reply_to_formatted_body;
    updated.in_reply_to_image_source = src->in_reply_to_image_source;
    const auto idx = static_cast<std::size_t>(dst - thread_rows.begin());
    tv->message_list()->update_message(idx, std::move(updated));
    return true;
}

void RoomPane::retry_stale_thread_reply_previews_(const std::vector<std::string>& new_event_ids)
{
    if (thread_root_.empty() || !room_view_)
    {
        return;
    }
    auto* tv = room_view_->thread_view();
    if (!tv)
    {
        return;
    }
    retry_stale_reply_previews_(tv->message_list(), room_id_, thread_root_, new_event_ids);
}

void RoomPane::apply_thread_reset_(std::vector<views::MessageRowData> rows)
{
    if (!room_view_)
    {
        return;
    }
    auto* tl = room_view_->thread_view();
    if (!tl)
    {
        return;
    }
    tl->set_messages(std::move(rows), /*room_switch=*/true);
    deps_.relayout();
}

void RoomPane::apply_thread_prepend_(std::vector<views::MessageRowData> rows)
{
    if (!room_view_)
    {
        return;
    }
    auto* tl = room_view_->thread_view();
    if (!tl || rows.empty())
    {
        return;
    }
    tl->prepend_messages(std::move(rows));
    deps_.relayout();
}

void RoomPane::apply_thread_append_(std::vector<views::MessageRowData> rows)
{
    if (!room_view_)
    {
        return;
    }
    auto* tl = room_view_->thread_view();
    if (!tl || rows.empty())
    {
        return;
    }
    tl->append_messages(std::move(rows));
    deps_.relayout();
}

void RoomPane::apply_thread_insert_(std::size_t index, views::MessageRowData row)
{
    if (!room_view_)
    {
        return;
    }
    auto* tl = room_view_->thread_view();
    if (!tl)
    {
        return;
    }
    tl->insert_message(index, std::move(row));
    deps_.relayout();
}

void RoomPane::apply_thread_update_(std::size_t index, views::MessageRowData row)
{
    if (!room_view_)
    {
        return;
    }
    auto* tl = room_view_->thread_view();
    if (!tl)
    {
        return;
    }
    tl->update_message(index, std::move(row));
    deps_.relayout();
}

void RoomPane::apply_thread_remove_(std::size_t index)
{
    if (!room_view_)
    {
        return;
    }
    auto* tl = room_view_->thread_view();
    if (!tl)
    {
        return;
    }
    tl->remove_message(index);
    deps_.relayout();
}

void RoomPane::on_room_info_updated(const RoomInfo& r)
{
    if (room_view_)
    {
        room_view_->set_room(r);
        // set_room() clears the pinned-messages banner, so re-seed it from
        // the fresh room info (mirrors finish_init's initial seed).
        refresh_pinned_(r);
        refresh_presence_subtitle_();
    }
    deps_.update_window_title(r.name);
    deps_.relayout();
}

void RoomPane::refresh_pinned_(const RoomInfo& r)
{
    if (!room_view_)
    {
        return;
    }
    room_view_->set_pinned(r.pinned_events);
    // can_pin_in_room/can_redact_in_room each do a real
    // self.rt.block_on(room.power_levels()) on the Rust side — cheap once a
    // room's power levels are cached, but on a cold-start restore (the
    // first-ever check for this room this process lifetime) they can
    // genuinely wait on the SDK settling. Dispatch off the UI thread so a
    // slow first check never blocks this pane's first paint; the room-id
    // check on return guards against a fast subsequent retarget/switch
    // applying a now-stale result. guarded() additionally covers this pane
    // itself being destroyed (e.g. a pop-out closed) while the check is
    // still in flight.
    if (pane_client_())
    {
        auto sess = session_();
        const std::string room_id = room_id_;
        run_async_(
            [this, sess, room_id, ui = ui_poster(shell_poster(shell_))]()
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                if (!sess || !sess->client)
                {
                    return;
                }
                const bool can_pin = sess->client->can_pin_in_room(room_id);
                const bool can_redact = sess->client->can_redact_in_room(room_id);
                ui(
                    [this, room_id, can_pin, can_redact]()
                    {
                        if (!room_view_ || room_id_ != room_id)
                        {
                            return;
                        }
                        room_view_->set_can_pin(can_pin);
                        room_view_->set_can_redact_others(can_redact);
                    });
            });
    }
    else
    {
        room_view_->set_can_pin(false);
        room_view_->set_can_redact_others(false);
    }
}

void RoomPane::refresh_pinned_for_current_room_()
{
    if (!room_view_)
    {
        return;
    }
    if (room_id_.empty())
    {
        room_view_->set_pinned({});
        room_view_->set_can_pin(false);
        room_view_->set_can_redact_others(false);
        return;
    }
    for (const auto& r : pane_rooms_())
    {
        if (r.id == room_id_)
        {
            refresh_pinned_(r);
            return;
        }
    }
    // Room not in cache (rare — e.g. mid-switch before push_rooms_ runs).
    // Clear so the previous room's banner doesn't bleed through.
    room_view_->set_pinned({});
    room_view_->set_can_pin(false);
    room_view_->set_can_redact_others(false);
}

bool RoomPane::on_timeline_reset(std::vector<views::MessageRowData> rows)
{
    // A genuine first display, OR a re-population of an emptied view (e.g.
    // logout -> login -> same room): both warrant the display gate.
    auto* ml = room_view_ ? room_view_->message_list() : nullptr;
    const bool room_switch = !displayed_once_ || (ml && ml->messages().empty());
    // retarget() clears displayed_once_, so this is a different room — not a
    // focused jump or a refresh, which keep the unread pill's dismissal.
    if (!displayed_once_ && ml)
    {
        ml->reset_unread_pill();
    }
    displayed_once_ = true;

    // Never let a previous room's withheld tail leak into this one, switch
    // or not. `rows` is oldest-first (see on_message_inserted's doc comment
    // on backward-pagination ordering) — on a genuine switch with more rows
    // than comfortably fills a viewport, hold the oldest excess back rather
    // than handing tk::ListView the whole snapshot to measure synchronously
    // on first paint. request_pagination_back_() drains this buffer (via the
    // ordinary single-row insert path) before ever issuing a real SDK
    // pagination call, so scrolling up still reveals real history with no
    // gap at the cap boundary.
    withheld_older_rows_.clear();
    if (room_switch && rows.size() > ShellBase::kSwitchDisplayCap)
    {
        const auto split =
            rows.begin() + static_cast<std::ptrdiff_t>(rows.size() - ShellBase::kSwitchDisplayCap);
        withheld_older_rows_.assign(std::make_move_iterator(rows.begin()),
                                    std::make_move_iterator(split));
        rows.erase(rows.begin(), split);
    }

    if (room_view_)
    {
        room_view_->set_messages(std::move(rows), room_switch);
    }
    deps_.relayout();
    // Re-assert this pane's own focused-timeline/return-to-live scroll
    // state, keyed by this pane's own room_id_ — so a pop-out jumping to a
    // permalink/thread-root/date gets the same historical-mode gate and
    // scroll-to-focus-event restore the main window already got here.
    // Ordering matches begin_focused_gate's own doc comment: right after
    // set_messages(.., true) + relayout, before set_historical_mode.
    if (room_view_)
    {
        if (auto* list = room_view_->message_list())
        {
            auto& pstate = shell_->pagination_for_(pane_user_id_(), room_id_);
            if (room_switch && pstate.is_focused)
            {
                list->begin_focused_gate(pstate.focus_event_id);
            }
            list->set_historical_mode(pstate.is_focused);
            if (pstate.is_focused)
            {
                list->scroll_to_event_id(pstate.focus_event_id);
            }
            if (pstate.returning_to_live)
            {
                pstate.returning_to_live = false;
                list->scroll_to_bottom();
            }
            if (!pstate.is_focused)
            {
                refresh_unread_marker_();
                refresh_jump_to_date_cap_();
            }
        }
    }
    return room_switch;
}

void RoomPane::on_fully_read_moved()
{
    if (room_view_)
    {
        if (auto* ml = room_view_->message_list())
        {
            ml->set_unread_marker_event_id({});
        }
    }
}

void RoomPane::refresh_unread_marker_()
{
    auto sess = session_();
    if (room_id_.empty() || !sess || !sess->client)
    {
        return;
    }
    const std::string room_id = room_id_;
    run_async_(
        [this, sess, room_id, ui = ui_poster(shell_poster(shell_))]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            tesseract::FullyReadMarker m = sess->client->fully_read_marker(room_id);
            ui(
                [this, room_id, m = std::move(m)]() mutable
                {
                    if (!room_view_ || room_id_ != room_id)
                    {
                        return;
                    }
                    if (auto* ml = room_view_->message_list())
                    {
                        ml->set_unread_marker_event_id(std::move(m.event_id), m.ts_ms);
                    }
                });
        });
}

void RoomPane::refresh_jump_to_date_cap_()
{
    auto sess = session_();
    if (room_id_.empty() || !sess || !sess->client)
    {
        return;
    }
    const std::string room_id = room_id_;
    run_async_(
        [this, sess, room_id, ui = ui_poster(shell_poster(shell_))]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const std::uint64_t ts = sess->client->last_content_event_ts(room_id);
            ui(
                [this, room_id, ts]()
                {
                    if (!room_view_ || room_id_ != room_id)
                    {
                        return;
                    }
                    if (auto* h = room_view_->header())
                    {
                        h->set_jump_to_date_max_ts(ts);
                    }
                });
        });
}

void RoomPane::jump_to_unread_(const std::string& fully_read_event_id)
{
    auto* ml = room_view_ ? room_view_->message_list() : nullptr;
    if (!ml)
    {
        return;
    }
    // The divider may only be held back by the room-switch display cap
    // (see withheld_older_rows_): reveal the withheld rows from it onward
    // instead of rebuilding the timeline around the event.
    using Kind = views::MessageRowData::Kind;
    const auto marker = std::find_if(withheld_older_rows_.begin(), withheld_older_rows_.end(),
                                     [](const views::MessageRowData& r)
                                     {
                                         return r.kind == Kind::ReadMarker;
                                     });
    if (marker != withheld_older_rows_.end())
    {
        // Start one row earlier so the divider has its last-read message
        // above it, as in the live timeline.
        const auto start = static_cast<std::size_t>(
            std::max<std::ptrdiff_t>(0, (marker - withheld_older_rows_.begin()) - 1));
        reveal_withheld_from_(start);
        ml->reset_near_top_latch();
        deps_.relayout();
        ml->jump_to_first_unread();
        return;
    }
    if (fully_read_event_id.empty() || room_view_->on_scroll_to_original == nullptr)
    {
        return;
    }
    // Same focused-timeline path as a reply-quote or pinned-message jump.
    ml->set_highlighted_event(fully_read_event_id);
    room_view_->on_scroll_to_original(fully_read_event_id);
}

void RoomPane::on_message_inserted(std::size_t idx, views::MessageRowData row)
{
    // idx is a genuine live single-Insert diff index, relative to the SDK's
    // full, untrimmed timeline exactly like
    // ShellBase::handle_message_inserted_ui_'s main-window equivalent, so
    // it must be translated past any rows this pane is currently
    // withholding (see withheld_count()) — or dropped if it targets one of
    // those not-yet-displayed rows directly. feed_gallery_live_ checks
    // room_id_ == media_view_room_id_ itself (always true for pop-outs) and
    // self-filters to Image/Video.
    if (row.kind == views::MessageRowData::Kind::Image ||
        row.kind == views::MessageRowData::Kind::Video ||
        row.kind == views::MessageRowData::Kind::Gallery)
    {
        feed_gallery_live_(room_id_, row, /*prepend=*/false);
    }
    if (withheld_insert(idx, row))
    {
        return;
    }
    if (room_view_)
    {
        room_view_->insert_message(idx - withheld_count(), std::move(row));
    }
    deps_.relayout();
}

bool RoomPane::withheld_insert(std::size_t idx, views::MessageRowData& row)
{
    if (idx >= withheld_count())
    {
        return false;
    }
    withheld_older_rows_.insert(withheld_older_rows_.begin() + static_cast<std::ptrdiff_t>(idx),
                                std::move(row));
    return true;
}

bool RoomPane::withheld_prepend(std::vector<views::MessageRowData>& rows)
{
    if (withheld_older_rows_.empty())
    {
        return false;
    }
    withheld_older_rows_.insert(withheld_older_rows_.begin(), std::make_move_iterator(rows.begin()),
                                std::make_move_iterator(rows.end()));
    rows.clear();
    return true;
}

void RoomPane::reveal_withheld_from_(std::size_t start)
{
    const std::size_t count = withheld_older_rows_.size() - start;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (room_view_)
        {
            room_view_->insert_message(i, std::move(withheld_older_rows_[start + i]));
        }
    }
    withheld_older_rows_.resize(start);
}

bool RoomPane::reveal_withheld_event(const std::string& event_id)
{
    const auto it = std::find_if(withheld_older_rows_.begin(), withheld_older_rows_.end(),
                                 [&](const views::MessageRowData& r)
                                 {
                                     return r.event_id == event_id;
                                 });
    if (event_id.empty() || it == withheld_older_rows_.end())
    {
        return false;
    }
    reveal_withheld_from_(static_cast<std::size_t>(it - withheld_older_rows_.begin()));
    deps_.relayout();
    return true;
}

bool RoomPane::refuse_command_in_thread_(const std::string& body)
{
    if (thread_panel_ != ThreadPanel::Open || thread_root_.empty() ||
        !tesseract::parse_slash_command(body, body, std::string{}))
    {
        return false;
    }
    shell_show_status_message_(tk::tr("Commands can't be used in a thread"), 4000);
    return true;
}

bool RoomPane::withheld_update(std::size_t idx, views::MessageRowData& row)
{
    if (idx == views::MessageListView::kRowByEventId)
    {
        for (auto& withheld : withheld_older_rows_)
        {
            if (withheld.event_id == row.event_id)
            {
                withheld = std::move(row);
                return true;
            }
        }
        return false;
    }
    if (idx >= withheld_count())
    {
        return false;
    }
    withheld_older_rows_[idx] = std::move(row);
    return true;
}

bool RoomPane::withheld_remove(std::size_t idx)
{
    if (idx >= withheld_count())
    {
        return false;
    }
    withheld_older_rows_.erase(withheld_older_rows_.begin() + static_cast<std::ptrdiff_t>(idx));
    return true;
}

void RoomPane::on_message_prepended(views::MessageRowData row)
{
    // A backward-pagination batch, delivered one row at a time — always
    // relative to what this pane currently displays (position 0), not the
    // SDK's raw timeline, so there's no withheld tail to translate past.
    if (row.kind == views::MessageRowData::Kind::Image ||
        row.kind == views::MessageRowData::Kind::Video ||
        row.kind == views::MessageRowData::Kind::Gallery)
    {
        feed_gallery_live_(room_id_, row, /*prepend=*/true);
    }
    // Rows arrive newest first, so each one goes to the very front.
    if (!withheld_older_rows_.empty())
    {
        withheld_older_rows_.insert(withheld_older_rows_.begin(), std::move(row));
        return;
    }
    if (room_view_)
    {
        room_view_->insert_message(0, std::move(row));
    }
    deps_.relayout();
}

void RoomPane::on_message_appended(views::MessageRowData row)
{
    // A live tail-append batch, delivered one row at a time — always
    // relative to what this pane currently displays, not the SDK's raw
    // timeline, so there's no withheld tail to translate past.
    if (row.kind == views::MessageRowData::Kind::Image ||
        row.kind == views::MessageRowData::Kind::Video ||
        row.kind == views::MessageRowData::Kind::Gallery)
    {
        feed_gallery_live_(room_id_, row, /*prepend=*/false);
    }
    if (room_view_)
    {
        room_view_->append_message(std::move(row));
    }
    deps_.relayout();
}

void RoomPane::on_message_updated(std::size_t idx, views::MessageRowData row)
{
    // See on_message_inserted: idx is relative to the SDK's full timeline
    // and must be translated past any withheld tail.
    if (withheld_update(idx, row))
    {
        return;
    }
    if (auto* rmv = room_media_view_())
    {
        rmv->update_media(row);
    }
    if (room_view_)
    {
        room_view_->update_message(
            idx == views::MessageListView::kRowByEventId ? idx : idx - withheld_count(),
            std::move(row));
    }
    deps_.relayout();
}

void RoomPane::forget_gallery_row_(std::size_t display_idx)
{
    auto* rmv = room_media_view_();
    auto* list = room_view_ ? room_view_->message_list() : nullptr;
    if (rmv && list && display_idx < list->messages().size())
    {
        rmv->remove_media(list->messages()[display_idx].event_id);
    }
}

void RoomPane::on_message_removed(std::size_t idx)
{
    if (withheld_remove(idx))
    {
        return;
    }
    forget_gallery_row_(idx - withheld_count());
    if (room_view_)
    {
        room_view_->remove_message(idx - withheld_count());
    }
    deps_.relayout();
}

void RoomPane::on_typing_changed(const std::string& text, bool /*visible*/)
{
    if (room_view_)
    {
        room_view_->set_typing_text(text);
    }
    deps_.relayout();
}

tesseract::MarkdownResult RoomPane::draft_outgoing_message_(const std::string& fallback_body)
{
    if (auto* ta = compose_text_area_())
    {
        auto draft = ta->composer_draft();
        if (!draft.empty())
        {
            return tesseract::build_mention_message(draft);
        }
    }
    return {fallback_body, ""};
}

std::shared_ptr<AccountSession> RoomPane::session_() const
{
    // A pop-out's owner can only be null after its logout, which closes the
    // pop-out first; callers treat null like "not logged in". Shell helpers
    // that act on an account take this as their `on_behalf_of` argument
    // (see ShellBase::acting_session_).
    if (has_owner_)
    {
        return owner_.lock();
    }
    return shell_ ? shell_->active_account_ : nullptr;
}

tesseract::Client* RoomPane::pane_client_() const
{
    // The main window's pane uses the shell's client_ exactly as before (it
    // is the active account's client); only pop-outs resolve their owner's.
    if (!has_owner_)
    {
        return shell_ ? shell_->client_ : nullptr;
    }
    auto sess = session_();
    return sess ? sess->client.get() : nullptr;
}

std::string RoomPane::pane_user_id_() const
{
    auto sess = session_();
    return sess ? sess->user_id : std::string{};
}

const std::vector<tesseract::RoomInfo>& RoomPane::pane_rooms_() const
{
    return shell_->rooms_for_(pane_user_id_());
}

const tesseract::RoomInfo* RoomPane::pane_room_by_id_(const std::string& room_id) const
{
    if (!has_owner_)
    {
        return shell_->room_by_id_(room_id); // indexed lookup, active account
    }
    for (const auto& r : pane_rooms_())
    {
        if (r.id == room_id)
        {
            return &r;
        }
    }
    return nullptr;
}

void RoomPane::send_message_(const std::string& body)
{
    if (body.empty())
    {
        return;
    }
    send_message_(body, "");
}

void RoomPane::send_message_(const std::string& body, const std::string& formatted_body,
                             const std::string& command_text)
{
    // Slash-command ladder + normal send are centralized in ShellBase; the
    // on_send caller clears the compose bar after we return.
    shell_->dispatch_room_send_(room_id_, body, formatted_body, session_(), command_text, this);
}

void RoomPane::send_current_location_()
{
    shell_->send_current_location_(room_id_, session_());
}

void RoomPane::send_reply_(const std::string& reply_event_id, const std::string& body)
{
    if (body.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    auto reply_id = reply_event_id;
    // Rebuild from the composer's draft (as on_send does) so mention pills
    // become matrix.to links + m.mentions instead of flattened text.
    auto msg = draft_outgoing_message_(body);
    shell_->submit_room_send_(
        sess, rid, msg.body,
        [this, sess, rid, reply_id, msg, body,
         ui = ui_poster(shell_poster(shell_))](const std::string& previews) mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            if (!sess || !sess->client)
            {
                return;
            }
            shell_->report_unsent_message_(
                sess->user_id, rid, body,
                sess->client->send_reply(rid, reply_id, msg.body, msg.formatted_body, previews));
        });
}

void RoomPane::send_sticker_(const std::string& body, const std::string& image_url,
                             const std::string& info_json)
{
    if (room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto* cb = room_view_ ? room_view_->compose_bar() : nullptr;
    std::string reply_event_id;
    if (cb && cb->has_reply())
    {
        reply_event_id = cb->reply_event_id();
    }
    const std::string thread = thread_panel_ == ThreadPanel::Open ? thread_root_ : std::string{};
    // Through the pipeline: off this thread, and in order with other sends.
    shell_->submit_room_send_(
        sess, room_id_, {},
        [shell = shell_, sess, rid = room_id_, thread, body, image_url, info_json, reply_event_id,
         ui = ui_poster(shell_poster(shell_))](const std::string&)
        {
            if (!ui.owner_alive() || !sess || !sess->client)
            {
                return;
            }
            auto res =
                thread.empty()
                    ? sess->client->send_sticker(rid, body, image_url, info_json, reply_event_id)
                    : sess->client->send_thread_sticker(rid, thread, body, image_url, info_json,
                                                        reply_event_id);
            if (!res)
            {
                ui(
                    [shell, message = res.message]
                    {
                        shell->show_status_message_(
                            tk::trf(tk::tr("Failed to send the sticker: {0}"), {message}));
                    });
            }
        });
    if (cb)
    {
        cb->clear_reply();
    }
}

RoomPane::ComposedCaption RoomPane::composed_caption_(const std::string& fallback) const
{
    if (auto* ta = compose_text_area_())
    {
        const auto draft = ta->composer_draft();
        if (!draft.empty())
        {
            auto msg = tesseract::build_mention_message(draft);
            if (!msg.body.empty())
            {
                return {std::move(msg.body), std::move(msg.formatted_body)};
            }
        }
    }
    return {fallback, {}};
}

void RoomPane::send_edit_(const std::string& event_id, const std::string& new_body, bool is_caption)
{
    if ((new_body.empty() && !is_caption) || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    auto eid = event_id;
    // An edit is built from the composer's draft so that mentions and custom
    // emoji survive it; read it now, before the caller clears the composer.
    auto composed = composed_caption_(new_body);
    auto body_copy = std::move(composed.body);
    auto formatted_copy = std::move(composed.formatted);
    // Caption edits carry no text previews, so they skip the prepare step
    // (empty preview body) but still keep their place in the room's order.
    shell_->submit_room_send_(
        sess, rid, is_caption ? std::string{} : body_copy,
        [this, sess, rid, eid, body_copy, formatted_copy, is_caption,
         ui = ui_poster(shell_poster(shell_))](const std::string& previews) mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            if (!sess || !sess->client)
            {
                return;
            }
            auto res = is_caption
                           ? sess->client->send_caption_edit(rid, eid, body_copy, formatted_copy)
                           : sess->client->send_edit(rid, eid, body_copy, formatted_copy, previews);
            if (res)
            {
                return;
            }
            ui(
                [this, message = res.message]() mutable
                {
                    shell_show_status_message_(tk::trf(tk::tr("Edit failed: {0}"), {message}));
                });
        });
}

void RoomPane::delete_event_(const std::string& event_id)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    auto eid = event_id;
    run_async_mut_(
        [sess, rid, eid]() mutable
        {
            if (!sess || !sess->client)
            {
                return;
            }
            sess->client->redact_event(rid, eid);
        });
}

void RoomPane::report_event_(const std::string& event_id, const std::string& reason)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    auto eid = event_id;
    auto why = reason;
    run_async_mut_(
        [this, sess, rid, eid, why, ui = ui_poster(shell_poster(shell_))]() mutable
        {
            if (!ui.owner_alive() || !sess || !sess->client)
            {
                return;
            }
            auto res = sess->client->report_event(rid, eid, why);
            ui(
                [this, ok = static_cast<bool>(res), message = res.message]() mutable
                {
                    if (ok)
                    {
                        deps_.host->show_toast(tk::tr("Message reported"));
                    }
                    else
                    {
                        shell_show_status_message_(
                            tk::trf(tk::tr("Couldn't report message: {0}"), {message}));
                    }
                });
        });
}

void RoomPane::copy_event_source_to_clipboard_(std::string event_id)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    if (!sess || !sess->client)
    {
        return;
    }
    // Synchronous, local-cache-only — no network roundtrip (see
    // Client::get_event_source's own doc comment) — so unlike
    // delete_event_/toggle_reaction_ this doesn't need run_async_mut_.
    std::string json = sess->client->get_event_source(room_id_, event_id);
    if (json.empty())
    {
        return;
    }
    deps_.host->set_clipboard_text(json);
    deps_.host->show_toast(tk::tr("Copied to clipboard"));
}

void RoomPane::save_sticker_(const std::string& mxc_url, const std::string& body,
                             const std::string& info_json)
{
    if (mxc_url.empty())
    {
        return;
    }
    // The account asked about, not whichever is active when the answer comes.
    auto save = [this, asked = std::weak_ptr(session_()), mxc_url, body, info_json]
    {
        if (auto sess = asked.lock())
        {
            upload_sticker_to_pack_(sess, mxc_url, body, info_json);
        }
    };
    // A JSON source is an encrypted one, and packs can only hold clear media.
    if (mxc_url.front() != '{')
    {
        save();
        return;
    }
    views::ConfirmDialog::Options opts;
    opts.title = tk::tr("Save sticker?");
    opts.body = tk::tr("This sticker is from an encrypted room. Saving it stores an "
                       "unencrypted copy on your server.");
    opts.confirm_label = tk::tr("Save");
    // With nowhere to ask, nothing is uploaded.
    if (room_view_)
    {
        room_view_->request_confirm(std::move(opts), guarded(std::move(save)));
    }
}

void RoomPane::upload_sticker_to_pack_(const std::shared_ptr<AccountSession>& sess,
                                       const std::string& mxc_url, const std::string& body,
                                       const std::string& info_json)
{
    if (!sess || !sess->client)
    {
        return;
    }
    // A network and account-data write, so it runs on the mutable pool; the
    // session is held so a switch or sign-out mid-save can't free the client.
    run_async_mut_(
        // Not `this`: a pop-out's pane can go while the write runs.
        [shell = shell_, sess, mxc_url, body, info_json, ui = ui_poster(shell_poster(shell_))]()
        {
            auto res = sess->client->save_sticker_to_user_pack(body, body, mxc_url, info_json);
            if (!res.ok)
            {
                ui(
                    [shell, msg = res.message]
                    {
                        shell->show_status_message_(msg, 6000);
                    });
            }
        });
}

void RoomPane::toggle_reaction_(const std::string& event_id, const std::string& key,
                                const std::string& source_mxc)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    if (!source_mxc.empty())
    {
        // For MSC4027 chips matrix-sdk aggregates by the mxc:// key (so the
        // incoming `key` IS the mxc URI). Look up the shortcode locally so
        // the outgoing event carries `:shortcode:` rather than the URI; if
        // unknown, send an empty shortcode (MSC4027 allows omitting it).
        // shortcode_for_mxc_ reads a UI-thread cache — call it now, before
        // crossing to mut_pool_.
        std::string sc = shortcode_for_mxc_(source_mxc);
        std::string shortcode = sc.empty() ? std::string() : ":" + sc + ":";
        auto mxc = source_mxc;
        auto eid = event_id;
        run_async_mut_(
            [sess, rid, eid, mxc, shortcode]() mutable
            {
                if (!sess || !sess->client)
                {
                    return;
                }
                sess->client->send_reaction_custom(rid, eid, mxc, shortcode);
            });
        return;
    }
    auto eid = event_id;
    auto k = key;
    run_async_mut_(
        [sess, rid, eid, k]() mutable
        {
            if (!sess || !sess->client)
            {
                return;
            }
            sess->client->send_reaction(rid, eid, k);
        });
}

void RoomPane::vote_poll_(const std::string& event_id, std::vector<std::string> ids)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    auto eid = event_id;
    run_async_mut_(
        [sess, rid, eid, ids = std::move(ids)]() mutable
        {
            if (!sess || !sess->client)
            {
                return;
            }
            sess->client->send_poll_response(rid, eid, ids);
        });
}

void RoomPane::end_poll_(const std::string& event_id)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto sess = session_();
    auto rid = room_id_;
    auto eid = event_id;
    run_async_mut_(
        [sess, rid, eid]() mutable
        {
            if (!sess || !sess->client)
            {
                return;
            }
            sess->client->end_poll(rid, eid);
        });
}

void RoomPane::send_receipt_(const std::string& event_id)
{
    shell_->maybe_send_read_receipt_(room_id_, event_id, session_());
}

const tk::AnimImageCache* RoomPane::shell_anim_cache_() const
{
    return shell_ ? &shell_->account_manager_.anim_cache() : nullptr;
}

void RoomPane::send_typing_notice_(bool typing)
{
    // Also reached from ~ComposerPopups during window teardown: skip once the
    // shell is shutting down. pane_client_() is already null for a pop-out
    // whose owning account session is gone (logout) and for no active account.
    if (room_id_.empty() || !shell_ || shell_->tearing_down_ || !pane_client_())
    {
        return;
    }
    pane_client_()->send_typing_notice(room_id_, typing);
}

void RoomPane::retry_send_(const std::string& txn_id)
{
    if (room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto res = pane_client_()->retry_send(room_id_, txn_id);
    if (!res.ok)
    {
        shell_show_status_message_(tk::trf(tk::tr("Failed to retry sending: {0}"), {res.message}));
    }
}

std::string RoomPane::member_label_(const std::string& user_id) const
{
    for (const auto& m : cached_room_members_)
    {
        if (m.user_id == user_id)
        {
            return m.display_name;
        }
    }
    return {};
}

void RoomPane::retry_blocked_send_(const std::string& txn_id, const std::string& code,
                                   const std::vector<std::string>& users)
{
    if (!room_view_ || !shell_)
    {
        retry_send_(txn_id);
        return;
    }
    const auto action = views::send_block::retry_action(
        code, Settings::instance().block_sends_on_unverified_devices,
        Client::block_sends_on_unverified_devices_applied());
    if (action == views::send_block::RetryAction::RetryDirectly)
    {
        // The check is off in this run, so this send goes to every device.
        retry_send_(txn_id);
        return;
    }
    const auto name_of = [this](const std::string& uid)
    {
        return member_label_(uid);
    };
    views::ConfirmDialog::Options opts;
    opts.title = tk::tr("Message not sent");
    opts.body = views::send_block::explanation(code, users, name_of);
    opts.cancel_label = tk::tr("Close");
    if (action == views::send_block::RetryAction::NeedsRestart)
    {
        opts.body = tk::tr("The check that blocked this message is turned off, but the "
                           "change takes effect after you restart Tesseract.");
        opts.confirm_label = tk::tr("Cancel sending");
        opts.destructive = true;
        if (!room_view_->request_confirm(std::move(opts),
                                         [this, txn_id]
                                         {
                                             abort_send_(txn_id);
                                         }))
        {
            retry_send_(txn_id);
        }
        return;
    }

    std::function<void()> on_confirm = [this, txn_id]
    {
        retry_send_(txn_id);
    };
    if (views::send_block::can_remove_verification(code) && !users.empty())
    {
        opts.confirm_label = tk::tr("Withdraw verification and send");
        opts.destructive = true;
        opts.secondary_label = tk::tr("Show profile");
        opts.on_secondary = [this, uid = users.front()]
        {
            if (room_view_)
            {
                room_view_->open_user_profile(uid);
            }
        };
        on_confirm = [this, txn_id, users]
        {
            if (!pane_client_())
            {
                return;
            }
            // Stopping to trust the named users is what lets the send through;
            // the SDK checks again when the echo is unwedged.
            run_async_mut_(
                [this, shell = shell_, sess = session_(), room_id = room_id_, txn_id, users,
                 alive = weak_flag()]
                {
                    if (!sess || !sess->client)
                    {
                        return;
                    }
                    std::string error;
                    for (const auto& uid : users)
                    {
                        auto r = sess->client->withdraw_user_verification(uid);
                        if (!r.ok)
                        {
                            error = tk::trf(tk::tr("Couldn't update the digital identity: {0}"),
                                            {r.message});
                            break;
                        }
                    }
                    if (error.empty())
                    {
                        auto r = sess->client->retry_send(room_id, txn_id);
                        if (!r.ok)
                        {
                            error = tk::trf(tk::tr("Failed to retry sending: {0}"), {r.message});
                        }
                    }
                    if (error.empty())
                    {
                        return;
                    }
                    shell->post_to_ui_(
                        [this, alive, error]
                        {
                            if (!alive.lock())
                            {
                                return;
                            }
                            shell_show_status_message_(error);
                        });
                });
        };
    }
    else if (code == "insecure_devices")
    {
        // Our signature keeps them verified, so removing verification can't
        // clear this: only the device's owner can. Let the message go instead
        // of leaving it stuck.
        opts.confirm_label = tk::tr("Cancel sending");
        opts.destructive = true;
        if (!users.empty())
        {
            opts.secondary_label = tk::tr("Show profile");
            opts.on_secondary = [this, uid = users.front()]
            {
                if (room_view_)
                {
                    room_view_->open_user_profile(uid);
                }
            };
        }
        on_confirm = [this, txn_id]
        {
            abort_send_(txn_id);
        };
    }
    else
    {
        opts.confirm_label = tk::tr("Retry");
    }
    if (!room_view_->request_confirm(std::move(opts), std::move(on_confirm)))
    {
        retry_send_(txn_id);
    }
}

void RoomPane::on_identity_status_changed(const std::string& room_id,
                                          const std::vector<tesseract::IdentityWarning>& warnings)
{
    if (room_id != room_id_ || !room_view_)
    {
        return;
    }
    room_view_->set_identity_warnings(warnings);
}

void RoomPane::on_user_identities_changed(const std::vector<std::string>& user_ids)
{
    auto* panel = room_view_ ? room_view_->user_profile_panel() : nullptr;
    if (!panel || !panel->is_open())
    {
        return;
    }
    if (std::find(user_ids.begin(), user_ids.end(), panel->user_id()) != user_ids.end())
    {
        refresh_profile_trust_(panel->user_id());
    }
}

void RoomPane::refresh_profile_trust_(const std::string& user_id)
{
    if (!shell_ || user_id.empty())
    {
        return;
    }
    run_async_(
        [this, shell = shell_, sess = session_(), user_id, alive = weak_flag()]
        {
            if (!sess || !sess->client)
            {
                return;
            }
            const auto trust = sess->client->get_user_trust(user_id);
            const bool can_verify = sess->client->device_verified();
            shell->post_to_ui_(
                [this, alive, user_id, trust, can_verify]
                {
                    if (!alive.lock())
                    {
                        return;
                    }
                    // The panel may have moved on to another user (or closed)
                    // while the store was read.
                    auto* panel = room_view_ ? room_view_->user_profile_panel() : nullptr;
                    if (!panel || !panel->is_open() || panel->user_id() != user_id)
                    {
                        return;
                    }
                    panel->set_trust(trust, can_verify);
                    deps_.relayout();
                });
        });
}

void RoomPane::resolve_identity_warning_(const tesseract::IdentityWarning& w)
{
    if (!shell_ || !pane_client_())
    {
        return;
    }
    // The SDK then reports the warning gone via on_identity_status_changed,
    // which is what hides it; only a failure needs handling here.
    run_async_mut_(
        [this, shell = shell_, sess = session_(), w, alive = weak_flag()]
        {
            if (!sess || !sess->client)
            {
                return;
            }
            const bool withdraw = w.kind == tesseract::IdentityWarning::Kind::VerificationBroken;
            auto res = withdraw ? sess->client->withdraw_user_verification(w.user_id)
                                : sess->client->pin_user_identity(w.user_id);
            if (res.ok)
            {
                return;
            }
            shell->post_to_ui_(
                [this, alive, msg = res.message]
                {
                    if (!alive.lock())
                    {
                        return;
                    }
                    shell_show_status_message_(
                        tk::trf(tk::tr("Couldn't update the digital identity: {0}"), {msg}));
                });
        });
}

void RoomPane::abort_send_(const std::string& txn_id)
{
    if (txn_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto res = pane_client_()->abort_send(room_id_, txn_id);
    if (!res.ok)
    {
        shell_show_status_message_(tk::trf(tk::tr("Failed to cancel message: {0}"), {res.message}));
    }
}

void RoomPane::pin_event_(const std::string& event_id)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    run_async_mut_(
        [shell = shell_, sess = session_(), rid = room_id_, eid = event_id,
         ui = ui_poster(shell_poster(shell_))]()
        {
            if (!sess || !sess->client)
            {
                return;
            }
            auto r = sess->client->pin_event(rid, eid);
            if (!r.ok)
            {
                ui(
                    [shell, message = r.message]
                    {
                        shell->show_status_message_(
                            tk::trf(tk::tr("Could not pin the message: {0}"), {message}));
                    });
            }
        });
}

void RoomPane::unpin_event_(const std::string& event_id)
{
    if (event_id.empty() || room_id_.empty() || !pane_client_())
    {
        return;
    }
    run_async_mut_(
        [shell = shell_, sess = session_(), rid = room_id_, eid = event_id,
         ui = ui_poster(shell_poster(shell_))]()
        {
            if (!sess || !sess->client)
            {
                return;
            }
            auto r = sess->client->unpin_event(rid, eid);
            if (!r.ok)
            {
                ui(
                    [shell, message = r.message]
                    {
                        shell->show_status_message_(
                            tk::trf(tk::tr("Could not unpin the message: {0}"), {message}));
                    });
            }
        });
}

void RoomPane::open_dm_(std::string user_id)
{
    if (user_id.empty() || !pane_client_())
    {
        return;
    }

    // Fast path: DM already known — open (or focus) its own window.
    if (auto existing = shell_helpers::find_existing_dm(pane_rooms_(), user_id); !existing.empty())
    {
        if (room_view_)
        {
            room_view_->close_user_profile();
        }
        shell_->open_room_in_new_window(existing, session_());
        return;
    }

    if (shell_->dm_in_flight_user_ids_.contains(user_id))
    {
        return;
    }
    shell_->dm_in_flight_user_ids_.insert(user_id);

    if (room_view_)
    {
        room_view_->set_dm_button_state(views::UserProfilePanel::DmButtonState::Sending);
        deps_.relayout();
    }

    auto sess = session_();
    // The worker touches nothing of this pane: the liveness token and the
    // shell pointer are taken here, on the UI thread, and only checked /
    // used again once the result is back on the UI thread.
    run_async_mut_(
        [this, sess, user_id, shell = shell_, alive = weak_flag()]() mutable
        {
            if (!sess || !sess->client)
            {
                return;
            }
            auto dm_id = sess->client->get_or_create_dm(user_id);
            shell->post_to_ui_(
                [this, shell, user_id, alive, dm_id]() mutable
                {
                    // Always runs, even if this pane is gone by now — it clears
                    // shell_-owned bookkeeping, not this pane's own state.
                    shell->dm_in_flight_user_ids_.erase(user_id);
                    if (!alive.lock())
                    {
                        return;
                    }
                    if (!dm_id.empty())
                    {
                        if (room_view_)
                        {
                            room_view_->close_user_profile();
                        }
                        shell_->open_room_in_new_window(dm_id, session_());
                    }
                    else if (room_view_)
                    {
                        room_view_->set_dm_button_state(
                            views::UserProfilePanel::DmButtonState::Normal);
                        deps_.relayout();
                    }
                });
        });
}

namespace
{

// Rebuild the ~15-field subset RoomMediaView reads from a persistent
// media-index row. Mirrors the Image/Video arms of make_row_data()
// (MessageListView.cpp) — including its "thumb::<event_id>" sentinel for a
// video with no server thumbnail.
views::MessageRowData row_from_media_index(const tesseract::MediaIndexRow& r)
{
    views::MessageRowData row;
    row.kind =
        r.kind == 0 ? views::MessageRowData::Kind::Image : views::MessageRowData::Kind::Video;
    row.event_id = r.event_id;
    row.sender = r.sender;
    row.sender_name = r.sender_name;
    row.sender_avatar_url = r.sender_avatar_mxc;
    row.body = r.caption;
    row.has_filename_caption = !r.caption.empty();
    row.timestamp_ms = r.ts_ms;
    row.media_w = static_cast<int>(r.media_w);
    row.media_h = static_cast<int>(r.media_h);
    row.blurhash = r.blurhash;
    row.image_animated = r.image_animated;

    row.source = r.src_mxc.empty()
                     ? nullptr
                     : (r.src_encrypted ? tesseract::MediaSource::encrypted(r.src_mxc, r.src_json)
                                        : tesseract::MediaSource::plain(r.src_mxc));
    if (!r.thumb_mxc.empty())
    {
        row.thumbnail = r.thumb_encrypted
                            ? tesseract::MediaSource::encrypted(r.thumb_mxc, r.thumb_json)
                            : tesseract::MediaSource::plain(r.thumb_mxc);
    }

    if (row.kind == views::MessageRowData::Kind::Video)
    {
        row.video_has_server_thumbnail = static_cast<bool>(row.thumbnail);
        // No embedded thumbnail. For a plain source, leave thumbnail null so
        // paint_cell_ falls back to source->fetch_token() and the server
        // generates a thumbnail of the video. For an encrypted source the
        // server can't do that and downloading the whole file to grab a frame
        // isn't worth it for a grid cell — the "thumb::" sentinel makes the
        // gallery's image_provider_ yield nullptr (play badge, no poster).
        if (!row.thumbnail && r.src_encrypted)
        {
            row.thumbnail = tesseract::MediaSource::plain("thumb::" + r.event_id);
        }
        row.video_mime = r.video_mime;
        row.duration_ms = r.duration_ms;
        row.video_autoplay = r.video_autoplay;
        row.video_loop = r.video_loop;
        row.video_no_audio = r.video_no_audio;
        row.video_hide_controls = r.video_hide_controls;
        row.video_gif = r.video_gif;
    }
    return row;
}

} // namespace

void RoomPane::open_room_media_view_()
{
    auto* rmv = room_media_view_();
    if (!rmv || !room_view_ || room_id_.empty())
    {
        return;
    }
    // The gallery fully covers the chat panel, so the timeline underneath
    // is invisible for as long as it's open — stop paying for its relayout
    // work (which the gallery's own aggressive backward pagination would
    // otherwise keep triggering many times over, since every paginated
    // batch still lands in message_list_ too — there is only one shared
    // room Timeline subscription).
    room_view_->set_message_list_relayout_suppressed(true);

    media_view_room_id_ = room_id_;
    // Distinct salt from media_group_for_room_(room_id_) (the room's normal
    // inline-media group) so closing the gallery never cancels unrelated
    // fetches — mirrors ShellBase::open_room_media_view_'s own salt.
    if (media_view_group_ != 0)
    {
        shell_->active_media_view_groups_.erase(media_view_group_);
    }
    media_view_group_ = shell_->media_group_for_room_(room_id_) ^ 0x9E3779B97F4A7C15ull;
    // Register the gallery's group so fetch_media_pipeline_ delivers its
    // thumbnails instead of dropping them as "stale" (they're issued under
    // this salted group, not the active room's plain group).
    shell_->active_media_view_groups_.insert(media_view_group_);
    media_view_retries_left_ = ShellBase::kMediaViewMaxRetries;
    media_view_paginate_pending_ = false;
    media_view_known_media_count_ = 0;
    media_view_db_request_id_ = 0;
    media_view_db_oldest_ts_ = 0;
    media_view_db_oldest_id_.clear();
    media_view_db_exhausted_ = false;

    std::string room_name = room_id_;
    for (const auto& r : pane_rooms_())
    {
        if (r.id == room_id_ && !r.name.empty())
        {
            room_name = r.name;
            break;
        }
    }
    rmv->open(room_id_, room_name);
    // One-frame placeholder from whatever the live timeline already has, so
    // the gallery isn't blank for the round-trip to the DB page below. The
    // authoritative newest page (from the persistent media index) replaces
    // this in handle_room_media_page_.
    if (auto* ml = room_view_->message_list())
    {
        rmv->set_media(ml->messages());
    }
    const auto* pstate = shell_->find_pagination_(pane_user_id_(), room_id_);
    const bool reached_start = pstate && pstate->reached_start;
    rmv->set_reached_start(reached_start);

    // DB-first: ask the persistent per-room media index for the newest page.
    // It seeds itself from the SDK event-cache store on the first open of a
    // room (no network); every later open is an instant indexed read. The
    // network paginate_media_view_back_async retry loop only kicks in once
    // the index is drained (see request_media_view_next_page_).
    if (pane_client_())
    {
        media_view_db_request_id_ = shell_->next_paginate_id_++;
        shell_->media_view_paginate_owners_[media_view_db_request_id_] = this;
        pane_client_()->load_room_media_page(media_view_db_request_id_, media_view_room_id_, 0, "",
                                             kMediaViewDbPage);
    }
    deps_.relayout();
}

void RoomPane::close_room_media_view_()
{
    // Called from rmv->on_close (fired by the widget's own close button /
    // backdrop click), so this must NOT call rmv->close() itself — that
    // would re-fire on_close and recurse. Just clean up fetch state.
    if (media_view_group_ != 0)
    {
        shell_->active_media_view_groups_.erase(media_view_group_);
        shell_->cancel_media_group_(media_view_group_);
    }
    // Cancel the gallery's own in-flight backward pagination, if any,
    // rather than just abandoning it: the Rust-side tokio task otherwise
    // keeps running to completion, and a stale result landing after a
    // same-room reopen would be misattributed to the new session.
    if (media_view_pending_request_id_ != 0)
    {
        if (pane_client_())
        {
            pane_client_()->cancel_paginate_back(media_view_pending_request_id_);
        }
        shell_->pending_paginates_.erase(media_view_pending_request_id_);
        shell_->media_view_paginate_owners_.erase(media_view_pending_request_id_);
        if (shell_->find_pagination_(pane_user_id_(), media_view_room_id_))
        {
            shell_->pagination_for_(pane_user_id_(), media_view_room_id_).in_flight = false;
        }
        media_view_pending_request_id_ = 0;
    }
    // A DB-page request (persistent index, no network / no tokio task) just
    // needs its owner-map slot cleared; a late result is dropped by the
    // request_id guard in handle_room_media_page_.
    if (media_view_db_request_id_ != 0)
    {
        shell_->media_view_paginate_owners_.erase(media_view_db_request_id_);
        media_view_db_request_id_ = 0;
    }
    media_view_db_oldest_ts_ = 0;
    media_view_db_oldest_id_.clear();
    media_view_db_exhausted_ = false;
    media_view_room_id_.clear();
    media_view_group_ = 0;
    media_view_retries_left_ = 0;
    media_view_paginate_pending_ = false;
    // Lifting suppression leaves whatever dirty state accumulated from
    // mutations while hidden in place; deps_.relayout() below is what
    // actually consumes it, in a single catch-up pass.
    if (room_view_)
    {
        room_view_->set_message_list_relayout_suppressed(false);
    }
    deps_.relayout();
}

void RoomPane::request_media_view_pagination_back_()
{
    // Any fire attempt (manual scroll, the automatic chain, or the deferred
    // resume) accounts for whatever the pending flag was tracking — clear
    // it unconditionally so a stale pending state can never cause a
    // redundant extra fire later. Harmless if it was already false.
    media_view_paginate_pending_ = false;
    if (!pane_client_() || media_view_room_id_.empty())
    {
        return;
    }
    auto& state = shell_->pagination_for_(pane_user_id_(), media_view_room_id_);
    if (state.in_flight || state.reached_start)
    {
        return;
    }
    if (media_view_retries_left_ <= 0)
    {
        return;
    }
    state.in_flight = true;
    --media_view_retries_left_;
    const auto req_id = shell_->next_paginate_id_++;
    shell_->pending_paginates_[req_id] = {media_view_room_id_, /*is_backward=*/true};
    shell_->media_view_paginate_owners_[req_id] = this;
    media_view_pending_request_id_ = req_id;
    pane_client_()->paginate_media_view_back_async(req_id, media_view_room_id_,
                                                   ShellBase::kPaginationBatch);
}

void RoomPane::on_media_view_load_older_(const std::string& room_id)
{
    // tk::ListView's arrange-time autofill (list_view.cpp) fires on_near_top
    // whenever the loaded content doesn't fill the viewport, with no
    // visibility check — the widget tree keeps re-arranging the gallery
    // every app-wide relayout even after close() hides it. RoomMediaView::
    // close() clears its own room_id_ as defense in depth, but the gallery
    // can also be reopened for a DIFFERENT room before a stale call lands —
    // that arrives with a genuine (non-empty) room_id that just doesn't
    // match this pane's own media_view_room_id_ anymore, which close()'s
    // clear alone wouldn't catch. Bail unless it's still the actively-open
    // gallery's room; otherwise either case would re-arm
    // media_view_retries_left_ below and re-fire a real
    // paginate_media_view_back_async forever.
    if (room_id != media_view_room_id_)
    {
        return;
    }
    // A DB page is already in flight — its completion drives the next step.
    if (media_view_db_request_id_ != 0)
    {
        return;
    }
    // While the persistent index still has older rows, page it (instant,
    // offline) before ever touching the network.
    if (!media_view_db_exhausted_)
    {
        request_media_view_next_page_();
        return;
    }
    // A round for this room is already running — either the automatic
    // retry/accumulate chain in handle_media_view_paginate_result_, or an
    // earlier call to this same handler. Rearming the budget here too would
    // let a user who scrolls repeatedly while waiting (very natural when a
    // media-sparse room shows no visible progress yet) keep bumping
    // media_view_retries_left_ back up to kMediaViewMaxRetries on every
    // such gesture, so the chain never actually stops at its intended cap
    // — it just keeps finding a freshly-topped-up budget each time the
    // in-flight round completes. Let the in-flight round finish and
    // consult the *current* budget on its own instead of blindly resetting
    // it.
    if (shell_->pagination_for_(pane_user_id_(), room_id).in_flight)
    {
        return;
    }
    // No round is running: either the automatic chain never started (the
    // gallery already had enough media on open) or it ran out its budget
    // and stopped. Either way this is a genuine new scroll-to-top gesture,
    // so it gets its own fresh retry budget.
    media_view_retries_left_ = ShellBase::kMediaViewMaxRetries;
    request_media_view_pagination_back_();
}

void RoomPane::request_media_view_next_page_()
{
    if (media_view_db_request_id_ != 0 || media_view_room_id_.empty() || !pane_client_())
    {
        return;
    }
    if (!media_view_db_exhausted_)
    {
        media_view_db_request_id_ = shell_->next_paginate_id_++;
        shell_->media_view_paginate_owners_[media_view_db_request_id_] = this;
        pane_client_()->load_room_media_page(media_view_db_request_id_, media_view_room_id_,
                                             media_view_db_oldest_ts_, media_view_db_oldest_id_,
                                             kMediaViewDbPage);
        return;
    }
    // Index drained — fall through to the network retry/accumulate loop for
    // whatever history the SDK hasn't cached yet.
    auto& state = shell_->pagination_for_(pane_user_id_(), media_view_room_id_);
    if (state.in_flight || state.reached_start)
    {
        return;
    }
    media_view_retries_left_ = ShellBase::kMediaViewMaxRetries;
    request_media_view_pagination_back_();
}

void RoomPane::handle_room_media_page_(std::uint64_t request_id,
                                       std::vector<tesseract::MediaIndexRow> rows,
                                       bool reached_db_end, std::uint64_t total)
{
    // Late result for a gallery that's since been closed or reopened for a
    // different room: the owner-map slot is already cleared by
    // close_room_media_view_, and media_view_db_request_id_ no longer
    // matches. Drop it.
    if (request_id != media_view_db_request_id_)
    {
        shell_->media_view_paginate_owners_.erase(request_id);
        return;
    }
    shell_->media_view_paginate_owners_.erase(request_id);
    media_view_db_request_id_ = 0;

    auto* rmv = room_media_view_();
    if (!rmv || media_view_room_id_.empty())
    {
        return;
    }

    const bool first_page = (media_view_db_oldest_ts_ == 0);
    std::vector<views::MessageRowData> conv;
    conv.reserve(rows.size());
    for (const auto& r : rows)
    {
        conv.push_back(row_from_media_index(r));
    }

    auto* ml = room_view_ ? room_view_->message_list() : nullptr;
    if (first_page)
    {
        if (conv.empty())
        {
            // Index empty (seed found nothing, or failed) — keep whatever the
            // live timeline placeholder already showed rather than blanking.
            if (ml)
            {
                rmv->set_media(ml->messages());
            }
        }
        else
        {
            rmv->set_media(std::move(conv));
            // Fold in anything the live timeline has that's newer than the
            // index's newest page (RoomMediaView dedups by event id).
            if (ml)
            {
                rmv->prepend_media(ml->messages());
            }
        }
    }
    else if (!conv.empty())
    {
        rmv->prepend_media(std::move(conv));
    }

    if (!rows.empty())
    {
        media_view_db_oldest_ts_ = rows.back().ts_ms;
        media_view_db_oldest_id_ = rows.back().event_id;
    }
    media_view_db_exhausted_ = reached_db_end;

    const auto* pstate = shell_->find_pagination_(pane_user_id_(), media_view_room_id_);
    const bool net_reached_start = pstate && pstate->reached_start;
    rmv->set_reached_start(media_view_db_exhausted_ && net_reached_start);

    media_view_known_media_count_ =
        std::max<std::uint64_t>(total, static_cast<std::uint64_t>(rmv->item_count()));
    // The index just grew (seed / a paginated batch); if the Room Info panel
    // is open, let its "Media (N)" badge re-read the fresh COUNT(*).
    if (room_view_)
    {
        room_view_->refresh_media_count();
    }

    // Keep pulling pages until the viewport is covered (the widget can't
    // self-trigger on_near_top while it has nothing scrollable).
    const std::uint64_t target =
        std::max<std::uint64_t>(rmv->estimated_capacity(), ShellBase::kMediaViewMinTotal);
    if (static_cast<std::uint64_t>(rmv->item_count()) < target)
    {
        request_media_view_next_page_();
    }
}

void RoomPane::handle_media_view_paginate_result_(std::uint64_t request_id, bool ok,
                                                  bool reached_start, std::uint64_t media_count)
{
    // The router (ShellBase::handle_media_view_paginate_result_ui_) already
    // erased request_id from pending_paginates_/media_view_paginate_owners_
    // and updated shell_->pagination_for_(pane_user_id_(), media_view_room_id_).in_flight/
    // reached_start (which reached_start above already reflects) before
    // calling here.
    (void)ok;
    if (request_id == media_view_pending_request_id_)
    {
        media_view_pending_request_id_ = 0;
    }

    auto* rmv = room_media_view_();
    if (!rmv || media_view_room_id_.empty())
    {
        return;
    }

    rmv->set_reached_start(reached_start);
    media_view_known_media_count_ = media_count;
    // media_count is an authoritative snapshot read directly from the SDK's
    // timeline (see Client::paginate_media_view_back_async's doc comment)
    // — unlike a per-round yield count, it doesn't depend on the separate,
    // slower diff-streaming task having already delivered rows to this
    // widget, so the retry loop's stopping decision can't race ahead of
    // stale state. The target itself is the widget's real, geometry-derived
    // capacity (falling back to kMediaViewMinTotal only while that geometry
    // isn't known yet) so this actually keeps going until the visible area
    // is filled, not until some small fixed count is reached regardless of
    // how big the viewport really is.
    const std::uint64_t target =
        std::max<std::uint64_t>(rmv->estimated_capacity(), ShellBase::kMediaViewMinTotal);
    const bool need_more = !reached_start && media_count < target && media_view_retries_left_ > 0;
    if (!need_more)
    {
        return;
    }

    // Firing the next round immediately whenever need_more is true races
    // ahead of the separate, much slower diff-streaming task: dozens of
    // rounds can resolve (often local-store hits) before that task converts
    // and delivers even the first one's rows, so nothing appears to happen
    // and then everything lands in one big batch once it drains. Only fire
    // immediately if rendering is roughly caught up; otherwise defer and
    // let feed_gallery_live_/feed_gallery_prepend_batch_ resume this once
    // real rows land.
    const auto rendered = static_cast<std::uint64_t>(rmv->item_count());
    const auto gap = media_count > rendered ? media_count - rendered : 0;
    if (gap <= ShellBase::kMediaViewMaxRenderGap)
    {
        request_media_view_pagination_back_();
        return;
    }
    media_view_paginate_pending_ = true;
    std::string target_room = media_view_room_id_;
    shell_->post_to_ui_after_(ShellBase::kMediaViewPauseFallbackMs,
                              guarded(
                                  [this, target_room]
                                  {
                                      // The gallery may have been closed (or reopened for a
                                      // different room) while this was pending.
                                      if (target_room == media_view_room_id_)
                                      {
                                          maybe_resume_media_view_pagination_(/*force=*/true);
                                      }
                                  }));
}

void RoomPane::maybe_resume_media_view_pagination_(bool force)
{
    auto* rmv = room_media_view_();
    if (!media_view_paginate_pending_ || !rmv || media_view_room_id_.empty())
    {
        return;
    }

    const auto rendered = static_cast<std::uint64_t>(rmv->item_count());
    const auto gap =
        media_view_known_media_count_ > rendered ? media_view_known_media_count_ - rendered : 0;
    if (!force && gap > ShellBase::kMediaViewMaxRenderGap)
    {
        return; // still too far behind — wait for more rows, or the fallback timer
    }

    request_media_view_pagination_back_();
}

void RoomPane::feed_gallery_live_(const std::string& event_room_id, views::MessageRowData row,
                                  bool prepend)
{
    auto* rmv = room_media_view_();
    if (!rmv || !rmv->is_open() || event_room_id != media_view_room_id_)
    {
        return;
    }
    if (prepend)
    {
        std::vector<views::MessageRowData> batch{std::move(row)};
        rmv->prepend_media(std::move(batch));
    }
    else
    {
        rmv->append_live_media(std::move(row));
    }
    maybe_resume_media_view_pagination_(/*force=*/false);
}

void RoomPane::feed_gallery_prepend_batch_(const std::string& event_room_id,
                                           std::vector<views::MessageRowData> rows)
{
    auto* rmv = room_media_view_();
    if (!rmv || !rmv->is_open() || event_room_id != media_view_room_id_)
    {
        return;
    }
    std::vector<views::MessageRowData> media_rows;
    media_rows.reserve(rows.size());
    for (auto& row : rows)
    {
        if (row.kind == views::MessageRowData::Kind::Image ||
            row.kind == views::MessageRowData::Kind::Video ||
            row.kind == views::MessageRowData::Kind::Gallery)
        {
            media_rows.push_back(std::move(row));
        }
    }
    if (media_rows.empty())
    {
        return;
    }
    rmv->prepend_media(std::move(media_rows));
    maybe_resume_media_view_pagination_(/*force=*/false);
}

bool RoomPane::gallery_open_for_(const std::string& room_id) const
{
    return room_media_view_() && room_id == media_view_room_id_;
}

void RoomPane::feed_gallery_reset_(const std::string& event_room_id,
                                   std::vector<views::MessageRowData> rows)
{
    auto* rmv = room_media_view_();
    if (!rmv || event_room_id != media_view_room_id_)
    {
        return;
    }
    rmv->set_media(std::move(rows));
}

bool RoomPane::handle_forward_done_(std::uint64_t request_id)
{
    if (!pending_forwards_.contains(request_id))
    {
        return false;
    }
    pending_forwards_.erase(request_id);
    if (pending_forwards_.empty())
    {
        if (auto* fp = forward_picker_())
        {
            fp->mark_complete();
        }
    }
    return true;
}

bool RoomPane::handle_forward_failed_(std::uint64_t request_id, const std::string& message)
{
    auto it = pending_forwards_.find(request_id);
    if (it == pending_forwards_.end())
    {
        return false;
    }
    const std::string target_room = it->second;
    pending_forwards_.erase(it);
    if (auto* fp = forward_picker_())
    {
        std::string target_name = target_room;
        for (const auto& r : pane_rooms_())
        {
            if (r.id == target_room && !r.name.empty())
            {
                target_name = r.name;
                break;
            }
        }
        fp->add_forward_error(target_name, message);
        if (pending_forwards_.empty())
        {
            fp->mark_complete();
        }
    }
    return true;
}

void RoomPane::refresh_room_members_()
{
    if (room_view_ && room_view_->on_fetch_room_members && !room_id_.empty())
    {
        room_view_->on_fetch_room_members(room_id_);
    }
}

void RoomPane::refresh_presence_subtitle_()
{
    if (room_view_ && room_view_->user_profile_panel())
    {
        room_view_->user_profile_panel()->refresh_presence();
    }
    if (!room_view_ || !room_view_->header() || room_id_.empty())
    {
        return;
    }
    // The header shows a presence subtitle only for a 1:1 DM — the same
    // counterpart the Rust presence poller tracks. Everything else keeps its
    // topic there (or nothing).
    std::string subtitle;
    // Hidden only when presence is turned off in Settings. While polling is
    // paused (unfocused window, low power) the last known value stays: "last
    // seen" text is recomputed from its timestamp, and refocusing polls again.
    if (const auto* r = pane_room_by_id_(room_id_); tesseract::Settings::instance().send_presence &&
                                                    r && r->is_direct && !r->is_space &&
                                                    !r->dm_counterpart_user_id.empty())
    {
        const PresenceInfo info = shell_->presence_info_for_(r->dm_counterpart_user_id);
        subtitle = views::presence_line(info.state, info.last_active_ts, info.currently_active);
    }
    room_view_->header()->set_presence_text(std::move(subtitle));
}

const tk::Image* RoomPane::shell_avatar_(const std::string& mxc) const
{
    return shell_->avatar_image_(mxc);
}

std::vector<tesseract::ImagePackImage> RoomPane::shell_emoticons_() const
{
    if (pane_is_active_account_())
    {
        return shell_->emoticons_for_room_(room_id_);
    }
    // The shell holds the active account's packs; ask this one's client.
    auto* client = pane_client_();
    if (!client)
    {
        return {};
    }
    auto& cache = emoticon_cache_;
    if (cache.generation == shell_->image_packs_generation_ && cache.client == client &&
        cache.room_id == room_id_)
    {
        return cache.images;
    }
    std::vector<tesseract::ImagePackImage> out;
    const auto packs = client->list_image_packs();
    const auto visible = views::picker_visible_mask(packs, room_id_, {});
    for (std::size_t i = 0; i < packs.size(); ++i)
    {
        if (visible[i])
        {
            const auto images =
                client->list_pack_images(packs[i].id, tesseract::PackUsageFilter::Emoticon);
            out.insert(out.end(), images.begin(), images.end());
        }
    }
    cache = {shell_->image_packs_generation_, client, room_id_, out};
    return out;
}

std::vector<std::string> RoomPane::shell_parent_spaces_for_room_() const
{
    return shell_ && pane_is_active_account_() ? shell_->parent_spaces_for_room_(room_id_)
                                               : std::vector<std::string>{};
}

bool RoomPane::pane_is_active_account_() const
{
    return session_() == shell_->active_account_;
}

const tesseract::ServerInfo& RoomPane::pane_server_info_() const
{
    const auto sess = session_();
    return sess && sess != shell_->active_account_ ? sess->server_info : shell_->server_info_;
}

std::string RoomPane::shortcode_for_mxc_(const std::string& mxc) const
{
    if (pane_is_active_account_())
    {
        return shell_->shortcode_for_mxc_(mxc);
    }
    if (!mxc.empty())
    {
        for (const auto& img : shell_emoticons_())
        {
            if (img.url == mxc)
            {
                return img.shortcode;
            }
        }
    }
    return {};
}

void RoomPane::shell_ensure_media_image_(const std::string& url, int w, int h)
{
    const ShellBase::MediaAccountScope media_scope(*shell_, session_());
    shell_->ensure_media_image_(url, w, h);
}

const tk::Image* RoomPane::shell_gif_strip_image_(const GifResult& result,
                                                  const std::function<void()>& repaint)
{
    return shell_->gif_strip_image_(result, repaint);
}

const tk::Image* RoomPane::shell_sticker_strip_image_(const tesseract::ImagePackImage& sticker)
{
    return shell_->make_picker_image_provider_(true)(sticker.url, sticker.url, false);
}

tk::CacheKey RoomPane::shell_picker_sticker_key_(const std::string& url) const
{
    return shell_->picker_sticker_key_(url);
}

void RoomPane::shell_set_sticker_strip_repaint_(const void* owner, std::function<void()> fn)
{
    if (!shell_)
    {
        return;
    }
    if (fn)
    {
        shell_->sticker_strip_repaints_[owner] = std::move(fn);
    }
    else
    {
        shell_->sticker_strip_repaints_.erase(owner);
    }
}

std::vector<std::uint8_t> RoomPane::shell_cached_gif_bytes_(const std::string& url)
{
    return shell_->cached_gif_source_bytes_(url);
}

void RoomPane::shell_show_status_message_(std::string msg, int auto_clear_ms)
{
    shell_->show_status_message_(std::move(msg), auto_clear_ms);
}

void RoomPane::wire_mention_hooks_(views::MentionPopup* popup,
                                   views::MentionController::Hooks& hooks)
{
    if (popup)
    {
        popup->set_image_provider(
            [this](const std::string& mxc)
            {
                return shell_avatar_(mxc);
            });
    }
    hooks.room_id = [this]
    {
        return room_id_;
    };
    // Live client getter (robust against account switches while this pane is
    // open) and avatar prefetch into the shared cache.
    hooks.client = [this]
    {
        return shell_client_();
    };
    hooks.client_owner = [this]() -> std::shared_ptr<void>
    {
        return session_();
    };
    hooks.fetch_avatar = [this](const std::string& mxc)
    {
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_user_avatar_(mxc);
    };
    hooks.resolve_avatar = [this](const std::string& mxc)
    {
        return shell_avatar_(mxc);
    };
    hooks.resolve_room_avatar = [this]
    {
        return room_self_avatar_for_compose_();
    };
    hooks.run_async = [this](std::function<void()> fn)
    {
        run_async_(std::move(fn));
    };
    hooks.post_to_ui = [this](std::function<void()> fn)
    {
        post_to_ui_(std::move(fn));
    };
}

void RoomPane::wire_slash_hooks_(views::SlashCommandController::Hooks& hooks)
{
    hooks.room_id = [this]
    {
        return room_id_;
    };
    hooks.client = [this]
    {
        return shell_client_();
    };
    hooks.clear_composer = [this]
    {
        if (room_view_)
        {
            room_view_->clear_compose_text();
        }
    };
    hooks.on_command_failed = [this](std::string error)
    {
        shell_->show_status_message_(tk::trf(tk::tr("Command failed: {0}"), {std::move(error)}),
                                     8000);
    };
    hooks.run_send = [this](std::function<tesseract::Result(tesseract::Client&)> work,
                            std::function<void(tesseract::Result)> done)
    {
        run_async_mut_(
            [sess = session_(), work = std::move(work), done = std::move(done),
             ui = ui_poster(shell_poster(shell_))]() mutable
            {
                if (!ui.owner_alive() || !sess || !sess->client)
                {
                    return;
                }
                auto r = work(*sess->client);
                ui(
                    [done = std::move(done), r = std::move(r)]
                    {
                        done(r);
                    });
            });
    };
    // Arg-less commands accepted from the popup take the same path as a typed
    // and sent command (interception ladder + send pipeline + error report).
    hooks.suppressed = [this]
    {
        // A command from the popup would go to the room, not the thread.
        return thread_panel_ == ThreadPanel::Open;
    };
    hooks.send_command = [this](const std::string& body) -> tesseract::Result
    {
        if (refuse_command_in_thread_(body))
        {
            return {true, ""}; // already reported
        }
        const auto out =
            shell_->dispatch_room_send_(room_id_, body, std::string{}, session_(), {}, this);
        return out.handled_as_command ? tesseract::Result{true, ""} : out.send_result;
    };
    hooks.bot_commands = [this]() -> std::vector<tesseract::CommandDescription>
    {
        auto* c = shell_client_();
        return c ? c->list_room_bot_commands(room_id_)
                 : std::vector<tesseract::CommandDescription>{};
    };
}

void RoomPane::wire_shortcode_hooks_(views::ShortcodePopup* popup,
                                     views::ShortcodeController::Hooks& hooks)
{
    if (popup)
    {
        popup->set_image_provider(
            [this](const std::string& url) -> const tk::Image*
            {
                return shell_image_(url);
            });
    }
    hooks.emoticons = [this]()
    {
        return shell_emoticons_();
    };
    hooks.fetch_image = [this](const std::string& url)
    {
        shell_ensure_media_image_(url, 28, 28);
    };
    hooks.resolve_image = [this](const std::string& url) -> const tk::Image*
    {
        return shell_image_(url);
    };
    hooks.skin_tone = [this]
    {
        return shell_->emoji_skin_tone_();
    };
    hooks.emoticons_enabled = []
    {
        return tesseract::Settings::instance().auto_replace_emoticons;
    };
}

void RoomPane::fetch_banned_members_(views::RoomView* rv, const std::string& room_id)
{
    if (!pane_client_())
    {
        return;
    }
    auto sess = session_();
    run_async_(
        [rv, sess, room_id, ui = ui_poster(shell_poster(shell_))]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            if (!sess || !sess->client)
            {
                return;
            }
            auto banned = sess->client->get_banned_members(room_id);
            ui(
                [rv, room_id, banned = std::move(banned)]() mutable
                {
                    auto* v = rv->room_settings_view();
                    if (!v || !v->is_open() || v->room_id() != room_id)
                    {
                        return;
                    }
                    v->set_banned_members(std::move(banned.members), banned.complete);
                });
        });
}

void RoomPane::wire_gif_hooks_(views::GifController::Hooks& hooks)
{
    hooks.thread_root = [this]
    {
        return active_thread_root_for_send_();
    };
    hooks.reply_event_id = [this]() -> std::string
    {
        auto* cb = room_view_ ? room_view_->compose_bar() : nullptr;
        return cb && cb->has_reply() ? cb->reply_event_id() : std::string{};
    };
    hooks.clear_reply = [this]
    {
        if (auto* cb = room_view_ ? room_view_->compose_bar() : nullptr)
        {
            cb->clear_reply();
        }
    };
    hooks.room_id = [this]
    {
        return room_id_;
    };
    hooks.client = [this]
    {
        return shell_client_();
    };
    hooks.run_async = [this](std::function<void()> fn)
    {
        run_async_(std::move(fn));
    };
    hooks.post_to_ui = [this](std::function<void()> fn)
    {
        post_to_ui_(std::move(fn));
    };
    hooks.post_delayed = [this](int ms, std::function<void()> fn)
    {
        if (deps_.host)
        {
            deps_.host->post_delayed(ms, std::move(fn));
        }
    };
    hooks.api_key = []() -> std::string
    {
        return tesseract::Settings::instance().gif_api_key;
    };
    // Non-empty overrides Klipy's customer_id; empty means the hashed MXID.
    hooks.client_key = []() -> std::string
    {
#ifdef TESSERACT_MAC_APP_STORE_ENABLED
        return "tesseract-mac-app-store";
#else
        return {};
#endif
    };
    hooks.clear_composer = [this]
    {
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        if (room_view_)
        {
            room_view_->clear_compose_text();
        }
    };
    hooks.get_cached_gif_bytes = [this](const std::string& url) -> std::vector<std::uint8_t>
    {
        return shell_cached_gif_bytes_(url);
    };
}

void RoomPane::wire_sticker_hooks_(views::StickerController::Hooks& hooks)
{
    hooks.search = [this](const std::string& query) -> std::vector<tesseract::ImagePackImage>
    {
        auto* client = pane_client_();
        if (!client)
        {
            return {};
        }
        return views::search_room_stickers(*client, room_id_, shell_parent_spaces_for_room_(),
                                           query);
    };
    hooks.send = [this](const tesseract::ImagePackImage& img)
    {
        send_sticker_(img.body.empty() ? img.shortcode : img.body, img.url, img.info_json);
    };
    hooks.clear_composer = [this]
    {
        if (auto* ta = compose_text_area_())
        {
            ta->set_text("");
        }
        if (room_view_)
        {
            room_view_->clear_compose_text();
        }
    };
}

void RoomPane::position_dropdown_popup_(tk::PopupSurfaceHandle* popup, tk::Rect cursor_local,
                                        int rows, float row_height, float width)
{
    if (!popup)
    {
        return;
    }
    const float h = static_cast<float>(rows) * row_height;
    popup->set_rect(cursor_local, {width, h}, tk::PopupPlacement::PreferAbove);
    popup->set_visible(true);
}

const tk::Image* RoomPane::shell_image_(const std::string& mxc) const
{
    // Full-resolution lightbox cache first, then anim → image → thumbnail.
    // Shared with the main-window viewers. viewer_image_lookup_ is non-const
    // (a hit may restart the anim tick), but shell_ is a mutable pointer so
    // the const-ness of this accessor is preserved — only *shell_ is mutated.
    return shell_->viewer_image_lookup_(mxc);
}

const tk::Image* RoomPane::mention_avatar_for_user_(const std::string& user_id) const
{
    for (const auto& m : cached_room_members_)
    {
        if (m.user_id != user_id)
        {
            continue;
        }
        if (m.avatar_url.empty())
        {
            return nullptr;
        }
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_user_avatar_(m.avatar_url, shell_->media_group_for_room_(room_id_));
        return shell_->avatar_image_(m.avatar_url);
    }
    return nullptr;
}

const tesseract::RoomInfo*
RoomPane::linked_room_joined_(const tesseract::Client::MatrixLink& link) const
{
    if (link.primary.starts_with('!'))
    {
        return pane_room_by_id_(link.primary);
    }
    // An alias is joined only if its summary says which room it is.
    const auto it = linked_rooms_.find(link.primary);
    if (it == linked_rooms_.end() || !it->second.summary.ok())
    {
        return nullptr;
    }
    return pane_room_by_id_(it->second.summary.room_id);
}

const tesseract::RoomSummary*
RoomPane::linked_room_summary_(const tesseract::Client::MatrixLink& link) const
{
    auto it = linked_rooms_.find(link.primary);
    if (it == linked_rooms_.end())
    {
        // A joined room needs no summary; an alias always needs one to be
        // resolved to an id first.
        if (link.primary.starts_with('!') && pane_room_by_id_(link.primary))
        {
            return nullptr;
        }
        auto sess = session_();
        if (!sess || !sess->client)
        {
            return nullptr;
        }
        // Bound the cache: forget the answers (not the requests still out).
        if (linked_rooms_.size() >= 256)
        {
            std::erase_if(linked_rooms_,
                          [](const auto& entry)
                          {
                              return entry.second.settled;
                          });
        }
        it = linked_rooms_.emplace(link.primary, LinkedRoom{}).first;
        const std::string key = link.primary;
        std::vector<std::string> via = link.via;
        if (via.empty())
        {
            via = shell_helpers::alias_server_via(key);
        }
        auto done = guarded(
            [this, key](tesseract::RoomSummary summary)
            {
                linked_room_starts_.finished();
                auto found = linked_rooms_.find(key);
                if (found == linked_rooms_.end())
                {
                    return;
                }
                found->second.settled = true;
                found->second.summary = std::move(summary);
                deps_.repaint();
            });
        auto* self = const_cast<RoomPane*>(this);
        linked_room_starts_.add(
            [self, sess, key, via, done = std::move(done)]()
            {
                self->run_async_(
                    [sess, key, via, done,
                     ui = self->ui_poster(shell_poster(self->shell_))]() mutable
                    {
                        if (!ui.owner_alive())
                        {
                            return;
                        }
                        auto summary = sess->client->get_room_summary(key, via);
                        ui(
                            [done = std::move(done), summary = std::move(summary)]() mutable
                            {
                                done(std::move(summary));
                            });
                    });
            });
        // It may have been answered at once (and the map cleared) by now.
        it = linked_rooms_.find(key);
        if (it == linked_rooms_.end())
        {
            return nullptr;
        }
    }
    return it->second.settled && it->second.summary.ok() ? &it->second.summary : nullptr;
}

std::string RoomPane::linked_room_name_(const tesseract::Client::MatrixLink& link) const
{
    if (const auto* info = linked_room_joined_(link))
    {
        return info->name;
    }
    const auto* summary = linked_room_summary_(link);
    return summary ? summary->name : std::string{};
}

const tk::Image* RoomPane::linked_room_avatar_(const tesseract::Client::MatrixLink& link) const
{
    const std::uint64_t group = shell_->media_group_for_room_(room_id_);
    if (const auto* info = linked_room_joined_(link))
    {
        const std::string& mxc = !info->avatar_url.empty() ? info->avatar_url : info->dm_avatar_url;
        if (mxc.empty())
        {
            return nullptr;
        }
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_room_avatar_(*info);
        return shell_->avatar_image_(mxc);
    }
    const auto* summary = linked_room_summary_(link);
    if (!summary)
    {
        return nullptr;
    }
    // Summary of an alias for a room we are in: use the room's own avatar.
    if (const auto* info = pane_room_by_id_(summary->room_id))
    {
        return linked_room_avatar_(tesseract::Client::MatrixLink{
            .kind = tesseract::Client::MatrixLink::Kind::Room, .primary = info->id});
    }
    if (summary->avatar_url.empty())
    {
        return nullptr;
    }
    const ShellBase::MediaAccountScope media_scope(*shell_, session_());
    shell_->ensure_user_avatar_(summary->avatar_url, group);
    return shell_->avatar_image_(summary->avatar_url);
}

const tk::Image* RoomPane::room_self_avatar_() const
{
    const tesseract::RoomInfo* info = pane_room_by_id_(room_id_);
    if (!info)
    {
        return nullptr;
    }
    const std::string& mxc = !info->avatar_url.empty() ? info->avatar_url : info->dm_avatar_url;
    if (mxc.empty())
    {
        return nullptr;
    }
    const ShellBase::MediaAccountScope media_scope(*shell_, session_());
    shell_->ensure_room_avatar_(*info);
    return shell_->avatar_image_(mxc);
}

const tk::Image* RoomPane::room_self_avatar_for_compose_()
{
    const tk::Image* avatar = room_self_avatar_();
    if (!avatar)
    {
        pending_room_mention_avatar_ = true;
        pending_room_mention_avatar_room_id_ = room_id_;
    }
    return avatar;
}

void RoomPane::notify_avatar_media_ready_(tk::MediaKind kind)
{
    if (kind == tk::MediaKind::UserAvatar && room_view_)
    {
        if (auto* inv = room_view_->invite_dialog(); inv && inv->is_open())
        {
            inv->refresh_pill_avatars();
        }
    }

    auto* ta =
        room_view_ && room_view_->compose_bar() ? room_view_->compose_bar()->text_area() : nullptr;
    if (!ta)
    {
        return;
    }

    if (kind == tk::MediaKind::RoomAvatar && pending_room_mention_avatar_)
    {
        // Drop anything no longer for the room currently in the composer —
        // the user switched again before this landed;
        // room_self_avatar_for_compose_() redoes this from scratch if/when
        // they insert another @room mention in this room.
        if (pending_room_mention_avatar_room_id_ != room_id_)
        {
            pending_room_mention_avatar_ = false;
        }
        else if (const tk::Image* avatar = room_self_avatar_())
        {
            ta->refresh_room_mention_avatar(avatar);
            pending_room_mention_avatar_ = false;
        }
        // Else: this decode wasn't the room's own avatar (kind alone
        // doesn't distinguish which mxc resolved) — stay pending for the
        // next arrival.
    }

    if (kind == tk::MediaKind::UserAvatar && !pending_mention_avatars_.empty())
    {
        pending_mention_avatars_.erase(
            std::remove_if(pending_mention_avatars_.begin(), pending_mention_avatars_.end(),
                           [this, ta](const PendingMentionAvatar& p)
                           {
                               if (p.room_id != room_id_)
                               {
                                   return true; // switched rooms; drop
                               }
                               if (const tk::Image* avatar = mention_avatar_for_user_(p.user_id))
                               {
                                   ta->refresh_mention_avatar(p.user_id, avatar);
                                   return true;
                               }
                               return false; // not this one; stay pending
                           }),
            pending_mention_avatars_.end());
    }
}

const views::UrlPreviewData* RoomPane::preview_lookup_(const std::string& url)
{
    auto it = shell_->url_preview_data_.find(url);
    return it == shell_->url_preview_data_.end() ? nullptr : &it->second;
}

void RoomPane::request_pagination_back_()
{
    // Reveal rows a room switch withheld (see on_timeline_reset's
    // kSwitchDisplayCap comment) before ever asking the SDK for more —
    // they're already in memory, so this is synchronous and needs no
    // network round-trip. Mirrors how a real backward-pagination batch
    // lands: oldest-of-the-batch at index 0, each subsequent (newer) row at
    // the next index, so repeated increasing-index inserts land in the
    // correct final chronological order.
    if (!withheld_older_rows_.empty())
    {
        const std::size_t batch = std::min(withheld_older_rows_.size(),
                                           static_cast<std::size_t>(ShellBase::kPaginationBatch));
        const std::size_t start = withheld_older_rows_.size() - batch;
        for (std::size_t i = 0; i < batch; ++i)
        {
            if (room_view_)
            {
                room_view_->insert_message(i, std::move(withheld_older_rows_[start + i]));
            }
        }
        withheld_older_rows_.resize(start);
        if (room_view_)
        {
            if (auto* ml = room_view_->message_list())
            {
                ml->reset_near_top_latch();
            }
        }
        return;
    }

    if (room_id_.empty() || !pane_client_())
    {
        return;
    }
    auto& state = shell_->pagination_for_(pane_user_id_(), room_id_);
    if (state.in_flight || state.reached_start)
    {
        return;
    }
    state.in_flight = true;
    if (room_view_)
    {
        room_view_->set_paginating(true);
    }
    shell_->start_anim_tick_();
    // The worker touches nothing of this pane: the liveness token and the
    // shell pointer are taken here, on the UI thread, and only checked /
    // used again once the result is back on the UI thread.
    shell_->run_async_(
        [this, shell = shell_, sess = session_(), uid = pane_user_id_(), room_id = room_id_,
         alive = weak_flag()]
        {
            if (!sess || !sess->client)
            {
                // The session went away after the request was armed. Nothing
                // will come back to clear the in-flight latch, so clear it
                // here or back-pagination for this room stays stuck.
                shell->post_to_ui_(
                    [this, shell, room_id, uid, alive]()
                    {
                        shell->pagination_for_(uid, room_id).in_flight = false;
                        if (!alive.lock() || !room_view_)
                        {
                            return;
                        }
                        room_view_->set_paginating(false);
                    });
                return;
            }
            auto pr = sess->client->paginate_back_with_status(room_id, ShellBase::kPaginationBatch);
            shell->post_to_ui_(
                [this, shell, room_id, uid, pr, alive]() mutable
                {
                    // Always runs, even if this pane is gone by now — it's
                    // shell_-owned bookkeeping, not this pane's own state.
                    shell->push_paginate_result_(room_id, pr.reached_start, uid);
                    // push_paginate_result_ only clears set_paginating(false)
                    // for the main window's own currently-displayed room; do
                    // it here too so a pop-out (whose room_id_ is never
                    // current_room_id_) still un-latches its own spinner and
                    // near-top scroll trigger.
                    if (!alive.lock() || !room_view_)
                    {
                        return;
                    }
                    room_view_->set_paginating(false);
                    if (auto* ml = room_view_->message_list())
                    {
                        ml->reset_near_top_latch();
                    }
                });
        });
}

void RoomPane::run_async_(std::function<void()> fn)
{
    if (shell_)
    {
        shell_->run_async_(std::move(fn));
    }
}

void RoomPane::run_async_mut_(std::function<void()> fn)
{
    if (shell_)
    {
        shell_->run_async_mut_(std::move(fn));
    }
}

void RoomPane::post_to_ui_(std::function<void()> fn)
{
    if (shell_)
    {
        shell_->post_to_ui_(std::move(fn));
    }
}

namespace
{
// Writes `bytes` straight to `dest`, deleting it again if the write fails. No
// sibling temp file: a sandboxed Mac App Store build may only write the exact
// path picked in the save panel. The path is UTF-8 and is converted as such,
// which matters on Windows.
bool save_bytes_to_file_(const std::string& dest, const std::vector<std::uint8_t>& bytes)
{
    namespace fs = std::filesystem;
    const fs::path target(reinterpret_cast<const char8_t*>(dest.c_str()));
    std::ofstream f(target, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        return false; // never opened: leave any existing file alone
    }
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    f.close();
    if (!f)
    {
        std::error_code ec;
        fs::remove(target, ec);
        return false;
    }
    // Someone else's file: the OS should warn before running it.
    tesseract::mark_as_downloaded(target);
    return true;
}
// Removes a staging file together with the directory made for it.
void discard_staged(const std::filesystem::path& staged)
{
    std::error_code ec;
    std::filesystem::remove_all(staged.parent_path(), ec);
}

// Copies a staged download to the chosen file, a piece at a time.
bool copy_to_file_(const std::string& dest, const std::filesystem::path& staged)
{
    namespace fs = std::filesystem;
    const fs::path target(reinterpret_cast<const char8_t*>(dest.c_str()));
    std::ifstream in(staged, std::ios::binary);
    if (!in)
    {
        return false;
    }
    std::ofstream f(target, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        return false; // never opened: leave any existing file alone
    }
    f << in.rdbuf();
    f.close();
    if (!f)
    {
        std::error_code ec;
        fs::remove(target, ec);
        return false;
    }
    tesseract::mark_as_downloaded(target);
    return true;
}
} // namespace

void RoomPane::save_source_to_file_(std::string source_json, std::string dest_path)
{
    if (!pane_client_())
    {
        return;
    }
    // The write runs on a worker and the outcome is shown on the UI thread. The
    // completion touches only the shell, which outlives the pane, so a pane closed
    // mid-download still saves and reports.
    ShellBase* shell = shell_;
    fetch_whole_source_(
        shell, session_(), source_json,
        [shell, dest = std::move(dest_path)](FetchedSource fetched) mutable
        {
            shell->run_async_(
                [shell, dest = std::move(dest), fetched = std::move(fetched)]() mutable
                {
                    bool ok = false;
                    if (!fetched.file.empty())
                    {
                        ok = copy_to_file_(dest, fetched.file);
                        discard_staged(fetched.file);
                    }
                    else if (!fetched.bytes.empty())
                    {
                        ok = save_bytes_to_file_(dest, fetched.bytes);
                    }
                    shell->post_to_ui_(
                        [shell, dest, ok]
                        {
                            if (ok)
                            {
                                shell->show_status_message_(
                                    tk::trf(tk::tr("Saved to {0}"), {dest}));
                            }
                            else
                            {
                                shell->show_status_message_(tk::tr("Couldn't save the file."));
                            }
                        });
                });
        });
}

void RoomPane::fetch_whole_source_(ShellBase* shell, std::shared_ptr<AccountSession> session,
                                   const std::string& src,
                                   std::function<void(FetchedSource)> on_ready)
{
    if (!session || !session->client)
    {
        on_ready({});
        return;
    }
    auto req_id =
        shell->begin_media_req_(0,
                                [shell, session, src, on_ready](std::vector<std::uint8_t> bytes)
                                {
                                    if (!bytes.empty())
                                    {
                                        on_ready({std::move(bytes), {}});
                                        return;
                                    }
                                    // Over the one-shot cap a file can be any size: to disk as it arrives.
                                    const auto staged = tesseract::new_open_media_path("download");
                                    auto out = std::make_shared<std::ofstream>();
                                    if (staged)
                                    {
                                        out->open(*staged, std::ios::binary | std::ios::trunc);
                                    }
                                    if (!out->is_open())
                                    {
                                        on_ready({});
                                        return;
                                    }
                                    const auto fail = [out, path = *staged, on_ready]
                                    {
                                        out->close();
                                        discard_staged(path);
                                        on_ready({});
                                    };
                                    const auto stream_id = shell->begin_media_stream_req_(
                                        0,
                                        [out](std::vector<std::uint8_t>&& chunk, std::uint64_t)
                                        {
                                            out->write(reinterpret_cast<const char*>(chunk.data()),
                                                       static_cast<std::streamsize>(chunk.size()));
                                            out->flush();
                                        },
                                        [out, path = *staged, on_ready, fail]
                                        {
                                            const bool written = out->good() && out->tellp() > 0;
                                            out->close();
                                            if (!written || !*out)
                                            {
                                                fail();
                                                return;
                                            }
                                            on_ready({{}, path});
                                        },
                                        [fail](std::uint8_t)
                                        {
                                            fail();
                                        });
                                    session->client->fetch_source_stream_async(stream_id, src);
                                });
    session->client->fetch_source_bytes_async(req_id, src);
}

void RoomPane::install_media_viewer_save_(MediaSavePathPicker pick)
{
    if (!media_viewer_ || !pick)
    {
        return;
    }
    save_picker_ = std::move(pick);
    media_viewer_->on_save = [this](const views::MediaViewerItem& item)
    {
        prompt_save_(item);
    };
}

void RoomPane::prompt_save_(const views::MediaViewerItem& item)
{
    if (!save_picker_)
    {
        return;
    }
    // `done` may run after the dialog closes (async dialogs): guarded()
    // drops it if the pane has been destroyed meanwhile.
    save_picker_(views::media_save_spec(item), guarded(
                                                   [this, source = item.source](std::string dest)
                                                   {
                                                       if (!dest.empty())
                                                       {
                                                           save_source_to_file_(source,
                                                                                std::move(dest));
                                                       }
                                                   }));
}

void RoomPane::open_media_externally_(const views::MediaViewerItem& item)
{
    if (!pane_client_() || item.source.empty())
    {
        return;
    }
    using V = tesseract::Client::MediaTypeVerdict;
    auto toast = [this](std::string msg)
    {
        if (deps_.host)
        {
            deps_.host->show_toast(std::move(msg));
        }
    };

    fetch_whole_source_(
        shell_, session_(), item.source,
        guarded(
            [this, item, toast](FetchedSource fetched) mutable
            {
                if (fetched.empty())
                {
                    // Failed: previewable media falls back to the in-app viewer.
                    if (item.kind != views::MediaViewerItem::Kind::File && media_viewer_)
                    {
                        force_in_app_viewer_ = true;
                        open_media_viewer_({item}, 0);
                        force_in_app_viewer_ = false;
                        return;
                    }
                    toast(tk::tr("Couldn't download the file"));
                    return;
                }
                auto source = std::make_shared<FetchedSource>(std::move(fetched));

                const bool had_name = !item.filename.empty();
                std::vector<std::uint8_t> head;
                if (source->file.empty())
                {
                    head.assign(source->bytes.begin(),
                                source->bytes.begin() +
                                    static_cast<std::ptrdiff_t>(
                                        std::min<std::size_t>(source->bytes.size(), 8192)));
                }
                else
                {
                    head.resize(8192);
                    std::ifstream in(source->file, std::ios::binary);
                    in.read(reinterpret_cast<char*>(head.data()),
                            static_cast<std::streamsize>(head.size()));
                    head.resize(static_cast<std::size_t>(in.gcount()));
                }
                const auto chk = tesseract::Client::check_media_file(
                    had_name ? item.filename : std::string("attachment"), item.mime_type, head);

                // Puts the temp file under `name` and hands it to the OS.
                const std::function<void(std::string)> launch = guarded(
                    [source, toast](std::string name)
                    {
                        std::optional<std::filesystem::path> path;
                        if (source->file.empty())
                        {
                            path = tesseract::write_open_media_file(name, source->bytes);
                        }
                        else if ((path = tesseract::new_open_media_path(name)))
                        {
                            std::error_code ec;
                            std::filesystem::rename(source->file, *path, ec);
                            if (ec)
                            {
                                path.reset();
                            }
                            else
                            {
                                discard_staged(source->file);
                                source->file = *path;
                                tesseract::mark_as_downloaded(*path);
                            }
                        }
                        if (!path || !tesseract::open_local_file(*path))
                        {
                            toast(tk::tr("Couldn't open the file"));
                        }
                    });

                // No file name from the sender: name it after what it is, so the
                // OS has an extension to pick a viewer by.
                const std::string open_name = had_name ? chk.safe_filename : chk.renamed_filename;
                if (!had_name && chk.verdict == V::ExtMimeMismatch && !chk.suggested_ext.empty())
                {
                    // The sender gave no name, so the file is named after what it is,
                    // and that name must pass the same check; anything else falls
                    // through to the prompts below.
                    const auto renamed = tesseract::Client::check_media_file(chk.renamed_filename,
                                                                             item.mime_type, head);
                    if (renamed.verdict == V::Ok)
                    {
                        launch(renamed.safe_filename);
                        return;
                    }
                }
                if (chk.verdict == V::Ok)
                {
                    launch(open_name);
                    return;
                }
                if (!room_view_)
                {
                    return;
                }

                views::ConfirmDialog::Options opts;
                if (chk.verdict == V::NotMedia || (!had_name && chk.verdict == V::ExtMimeMismatch))
                {
                    opts.title = tk::tr("Open this file?");
                    opts.body =
                        tk::trf(tk::tr("“{0}” isn't an image, video, audio or text file ({1}). "
                                       "Files like this can contain macros or run code in the app "
                                       "that opens them. Only open it if you trust the sender."),
                                {open_name, chk.effective_mime.empty() ? tk::tr("unknown type")
                                                                       : chk.effective_mime});
                    opts.confirm_label = tk::tr("Open");
                    opts.destructive = true;
                    room_view_->request_confirm(std::move(opts),
                                                [launch, name = open_name]()
                                                {
                                                    launch(name);
                                                });
                    return;
                }
                if (chk.verdict == V::Executable)
                {
                    opts.title = tk::tr("Can't open this file");
                    opts.body = tk::trf(tk::tr("“{0}” can run programs on your computer, so "
                                               "Tesseract won't open it. You can save it instead."),
                                        {chk.safe_filename});
                    opts.confirm_label = tk::tr("Save as…");
                    room_view_->request_confirm(std::move(opts), guarded(
                                                                     [this, item]()
                                                                     {
                                                                         prompt_save_(item);
                                                                     }));
                    return;
                }

                opts.title = chk.verdict == V::ContentMismatch
                                 ? tk::tr("File contents don't match")
                                 : tk::tr("File type doesn't match its name");
                std::string body =
                    chk.verdict == V::ContentMismatch
                        ? tk::trf(tk::tr("“{0}” doesn't look like what it claims to be."),
                                  {chk.safe_filename})
                        : tk::trf(tk::tr("“{0}” has a file extension that doesn't "
                                         "match its type."),
                                  {chk.safe_filename});
                body += "\n\n";
                if (!chk.sniffed_mime.empty())
                {
                    body += tk::trf(tk::tr("Detected from its contents: {0}"), {chk.sniffed_mime}) +
                            "\n";
                }
                body +=
                    tk::trf(tk::tr("Declared by the sender: {0}"),
                            {chk.declared_mime.empty() ? tk::tr("unknown") : chk.declared_mime}) +
                    "\n";
                body += tk::trf(tk::tr("File name extension: {0}"),
                                {chk.ext.empty() ? tk::tr("none") : "." + chk.ext});
                body += "\n\n" + tk::tr("Only open it if you trust the sender.");
                opts.body = std::move(body);
                opts.confirm_label = tk::tr("Open anyway");
                opts.destructive = true;
                if (!chk.suggested_ext.empty() && chk.suggested_ext != chk.ext)
                {
                    opts.secondary_label =
                        tk::trf(tk::tr("Rename to .{0} and open"), {chk.suggested_ext});
                    opts.on_secondary = [launch, name = chk.renamed_filename]()
                    {
                        launch(name);
                    };
                }
                room_view_->request_confirm(std::move(opts),
                                            [launch, name = chk.safe_filename]()
                                            {
                                                launch(name);
                                            });
            }));
}

void RoomPane::fetch_source_bytes_(const std::string& src,
                                   std::function<void(std::vector<std::uint8_t>)> on_ready)
{
    if (!pane_client_())
    {
        return;
    }
    auto req_id = shell_->begin_media_req_(
        0, guarded(
               [on_ready = std::move(on_ready)](std::vector<std::uint8_t> bytes) mutable
               {
                   on_ready(std::move(bytes));
               }));
    pane_client_()->fetch_source_bytes_async(req_id, src);
}

namespace
{
// A distinct CacheUsage so a video's full-file cache entry never collides
// with any other media_disk_cache_ key.
tk::CacheKey video_cache_key_(const std::string& src)
{
    return tk::CacheKey::video_full(src);
}

// Cap on how large a video the streaming path will keep a second in-RAM
// copy of purely to write it to the disk cache once complete. Matches
// MAX_MEDIA_BYTES's existing 64 MiB rationale on the Rust side — streaming
// itself tolerates up to MAX_STREAM_BYTES (512 MiB) since it never buffers
// the whole thing, but caching deliberately doesn't extend that same
// tolerance to a second full copy held only for this purpose.
constexpr std::uint64_t kVideoCacheMaxBytes = 64ull * 1024 * 1024;

// Shared between a streaming fetch's on_chunk and on_done callbacks (see
// RoomPane::fetch_and_play_video_uncached_) — a shared_ptr so both closures
// observe the same accumulator/valid flag; independent per-lambda captures
// would each get their own copy and on_done would never see on_chunk's
// mutations.
struct VideoCacheAccum
{
    std::vector<std::uint8_t> bytes;
    bool valid = true;
    bool laid_out = false; // the first chunk has been arranged
};
} // namespace

void RoomPane::open_media_viewer_(std::vector<views::MediaViewerItem> items, std::size_t index)
{
    if (!media_viewer_)
    {
        return;
    }
    // "Open media in the system's default app": message media skips the
    // lightbox (an avatar has no event id, so it stays in-app).
    if (tesseract::Settings::instance().open_media_externally && !force_in_app_viewer_ &&
        index < items.size() && !items[index].event_id.empty())
    {
        open_media_externally_(items[index]);
        return;
    }
    // The audio backend is created on first use (most sessions never open an
    // audio item), before the page activates so it never shows a "not available"
    // flash. A host without one leaves the page in its message state.
    if (!media_viewer_->has_audio_player() && deps_.host &&
        std::any_of(items.begin(), items.end(),
                    [](const views::MediaViewerItem& it)
                    {
                        return it.kind == views::MediaViewerItem::Kind::Audio;
                    }))
    {
        if (auto player = deps_.host->make_audio_player())
        {
            media_viewer_->set_audio_player(std::move(player));
        }
    }
    media_viewer_->open_sequence(std::move(items), index);
    if (!media_viewer_->is_open())
    {
        return;
    }
    media_viewer_->set_visible(true);
    deps_.relayout();
    deps_.grab_surface_focus();
}

void RoomPane::start_viewer_fetch_(const views::MediaViewerItem& item, std::uint64_t token)
{
    switch (item.kind)
    {
    case views::MediaViewerItem::Kind::Image:
    {
        ensure_viewer_image_(item.source);
        break;
    }
    case views::MediaViewerItem::Kind::Video:
    {
        fetch_and_play_video_(item.source, token);
        break;
    }
    case views::MediaViewerItem::Kind::Audio:
    {
        fetch_viewer_audio_(item.source, token);
        break;
    }
    case views::MediaViewerItem::Kind::File:
    {
        break; // nothing to preview; Save fetches on demand
    }
    }
}

void RoomPane::fetch_viewer_audio_(const std::string& src, std::uint64_t token)
{
    if (!shell_ || !pane_client_() || !media_viewer_)
    {
        return;
    }
    // Tagged with viewer_fetch_group_ so stepping to another item or closing
    // the viewer cancels it; the token drops anything that still slips through.
    auto req_id = shell_->begin_media_req_(
        viewer_fetch_group_, guarded(
                                 [this, token](std::vector<std::uint8_t> bytes) mutable
                                 {
                                     if (media_viewer_)
                                     {
                                         media_viewer_->load_audio_bytes(token, std::move(bytes));
                                     }
                                     deps_.relayout();
                                 }));
    pane_client_()->fetch_source_bytes_async(req_id, src, viewer_fetch_group_);
}

bool RoomPane::viewer_token_current_(std::uint64_t token) const
{
    return media_viewer_ && media_viewer_->is_open() && media_viewer_->load_token() == token;
}

void RoomPane::fetch_and_play_video_(std::string src, std::uint64_t token)
{
    if (!shell_ || !media_viewer_)
    {
        return;
    }
    // Built on the UI thread (weak_self() must be) and only invoked later,
    // also on the UI thread, via post_to_ui_ below — copying the resulting
    // closure into the background lambda just copies a weak_ptr + function,
    // it never touches `this` off the UI thread.
    auto on_looked_up = guarded(
        [this, src, token](std::vector<std::uint8_t> cached) mutable
        {
            // The lookup is not in viewer_fetch_group_, so it can outlive the
            // item it was started for (user stepped on / closed the viewer).
            if (!viewer_token_current_(token))
            {
                return;
            }
            if (!cached.empty())
            {
                media_viewer_->load_bytes(token, cached.data(), cached.size());
                deps_.relayout();
                return;
            }
            fetch_and_play_video_uncached_(std::move(src), token);
        });
    auto* shell = shell_;
    const tk::CacheKey cache_key = video_cache_key_(src);
    shell->run_async_(
        [shell, cache_key, on_looked_up]() mutable
        {
            auto cached = shell->account_manager_.media_disk_cache().load(cache_key);
            shell->post_to_ui_(
                [on_looked_up, cached = std::move(cached)]() mutable
                {
                    on_looked_up(std::move(cached));
                });
        });
}

void RoomPane::fetch_and_play_video_uncached_(std::string src, std::uint64_t token)
{
    if (!shell_ || !pane_client_() || !viewer_token_current_(token))
    {
        return;
    }
    // No group cancel here: on_item_shown already cancelled viewer_fetch_group_
    // when this item became current, and cancelling again from a late cache
    // miss would kill the fetch of whichever item is current by now.
    const tk::CacheKey cache_key = video_cache_key_(src);

    auto play_buffered = [this, cache_key, token](std::string src)
    {
        if (!pane_client_() || !viewer_token_current_(token))
        {
            return;
        }
        auto req_id = shell_->begin_media_req_(
            viewer_fetch_group_,
            guarded(
                [this, cache_key, token](std::vector<std::uint8_t> bytes) mutable
                {
                    if (media_viewer_)
                    {
                        media_viewer_->load_bytes(token, bytes.data(), bytes.size());
                    }
                    deps_.relayout();
                    if (!bytes.empty() && bytes.size() <= kVideoCacheMaxBytes)
                    {
                        auto* shell = shell_;
                        shell->run_async_(
                            [shell, cache_key, bytes = std::move(bytes)]() mutable
                            {
                                shell->account_manager_.media_disk_cache().store(cache_key, bytes);
                            });
                    }
                }));
        pane_client_()->fetch_source_bytes_async(req_id, src, viewer_fetch_group_);
    };

    // Classify a small prefix first: streaming only works for a "fast-start"
    // MP4/MOV whose moov index box precedes mdat — a non-fast-start file (or
    // anything not MP4-family) would just stall waiting for data that
    // arrives last, so those keep using the classic full-buffer fetch.
    auto prefix_req_id = shell_->begin_media_req_(
        viewer_fetch_group_,
        guarded(
            [this, src, play_buffered, cache_key, token](std::vector<std::uint8_t> prefix) mutable
            {
                if (!viewer_token_current_(token) || !pane_client_())
                {
                    return;
                }
                const std::uint8_t classification =
                    pane_client_()->classify_media_container(prefix);
                if (classification != 1 /* CONTAINER_FAST_START, see sdk/src/client/media.rs */)
                {
                    play_buffered(std::move(src));
                    return;
                }
                media_viewer_->begin_stream_or_buffer(token);
                auto cache_accum = std::make_shared<VideoCacheAccum>();
                auto req_id = shell_->begin_media_stream_req_(
                    viewer_fetch_group_,
                    guarded(
                        [this, cache_accum, token](std::vector<std::uint8_t> chunk,
                                                   std::uint64_t total_size) mutable
                        {
                            if (media_viewer_)
                            {
                                // The real HTTP Content-Length, once known, lets the
                                // player report a true final length to its decoder
                                // instead of a growing partial size — see
                                // MediaViewerOverlay::set_stream_length's doc
                                // comment. Cheap/idempotent to call every chunk.
                                if (total_size > 0)
                                {
                                    media_viewer_->set_stream_length(token, total_size);
                                }
                                media_viewer_->feed_stream_chunk(token, chunk.data(), chunk.size());
                            }
                            if (cache_accum->valid)
                            {
                                if (total_size == 0 || total_size > kVideoCacheMaxBytes)
                                {
                                    // Unknown or too large to justify a second full
                                    // in-RAM copy purely for caching — give up on
                                    // caching this one, keep streaming normally.
                                    cache_accum->valid = false;
                                    cache_accum->bytes.clear();
                                    cache_accum->bytes.shrink_to_fit();
                                }
                                else
                                {
                                    cache_accum->bytes.insert(cache_accum->bytes.end(),
                                                              chunk.begin(), chunk.end());
                                }
                            }
                            // Nothing moves as later chunks arrive, and a
                            // relayout measures the whole window.
                            if (!cache_accum->laid_out)
                            {
                                cache_accum->laid_out = true;
                                deps_.relayout();
                            }
                            else
                            {
                                deps_.repaint();
                            }
                        }),
                    guarded(
                        [this, cache_key, cache_accum, token]() mutable
                        {
                            if (media_viewer_)
                            {
                                media_viewer_->end_stream(token);
                            }
                            if (cache_accum->valid && !cache_accum->bytes.empty())
                            {
                                auto* shell = shell_;
                                shell->run_async_(
                                    [shell, cache_key,
                                     bytes = std::move(cache_accum->bytes)]() mutable
                                    {
                                        shell->account_manager_.media_disk_cache().store(cache_key,
                                                                                         bytes);
                                    });
                            }
                            deps_.relayout();
                        }),
                    guarded(
                        [this, token](std::uint8_t /*status*/) mutable
                        {
                            if (media_viewer_)
                            {
                                media_viewer_->fail_stream(token);
                            }
                            deps_.relayout();
                        }));
                pane_client_()->fetch_source_stream_async(req_id, src, viewer_fetch_group_);
            }));
    pane_client_()->fetch_source_prefix_async(prefix_req_id, src,
                                              tesseract::visual::kVideoThumbnailPrefixBytes);
}

void RoomPane::copy_source_to_clipboard_(std::string source_json)
{
    if (!pane_client_())
    {
        return;
    }
    auto req_id = shell_->begin_media_req_(
        0, guarded(
               [this](std::vector<std::uint8_t> bytes) mutable
               {
                   if (!bytes.empty() && deps_.host->set_clipboard_image(bytes))
                   {
                       deps_.host->show_toast(tk::tr("Copied to clipboard"));
                   }
               }));
    pane_client_()->fetch_source_bytes_async(req_id, source_json);
}

void RoomPane::ensure_viewer_image_(const std::string& url)
{
    if (shell_ && !url.empty())
    {
        const ShellBase::MediaAccountScope media_scope(*shell_, session_());
        shell_->ensure_viewer_fullres_(url);
    }
}

} // namespace tesseract
