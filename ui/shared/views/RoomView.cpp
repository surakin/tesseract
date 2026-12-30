#include "RoomView.h"
#include "shortcut_registry.h"

#include "icons.h"
#include "tesseract/client.h"
#include "tesseract/settings.h"
#include "tk/i18n.h"

#include <algorithm>
#include <memory>
#include <unordered_set>
#include <utility>

namespace tesseract::views
{

namespace
{
// Count of Image/Video rows currently synced into the timeline — i.e. only
// what's already loaded locally, not a server-side total. Feeds
// RoomInfoPanel's "Media (N)" row; grows as more history is paginated in
// (including via the room-media gallery's own backward pagination).
int count_synced_media_(const std::vector<MessageRowData>& rows)
{
    int n = 0;
    for (const auto& r : rows)
    {
        if (r.kind == MessageRowData::Kind::Image || r.kind == MessageRowData::Kind::Video)
        {
            ++n;
        }
    }
    return n;
}
} // namespace

// Transparent, paints-nothing widget that sits on top of message_list_ while
// the thread panel is open. Claims pointer-down (so the message list never
// sees a click) and fires on_click on release; returns true from pointer
// move so dispatch_pointer_move stops here, preventing the message list
// from updating its hover state.
class RoomView::MessageBlocker : public tk::Widget
{
public:
    std::function<void()> on_click;

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return constraints;
    }
    bool on_pointer_down(tk::Point /*local*/) override
    {
        pressed_ = true;
        return true;
    }
    void on_pointer_up(tk::Point /*local*/, bool inside_self) override
    {
        const bool fire = pressed_ && inside_self;
        pressed_ = false;
        if (fire && on_click)
        {
            on_click();
        }
    }
    bool on_pointer_move(tk::Point /*local*/) override
    {
        return false;
    }
    bool on_wheel(tk::Point /*local*/, float /*dx*/, float /*dy*/,
                  bool /*is_touchpad*/ = false) override
    {
        // Swallow wheel input on the dimmed main column. Without this,
        // wheel over the floating thread overlay falls through to
        // message_list_ whenever the thread view's MessageListView
        // declines (e.g. its room-switch gate is still up), scrolling
        // the main timeline behind the panel.
        return true;
    }
    void paint(tk::PaintCtx&) override
    {
        // Intentionally empty — the dim overlay is painted by MessageListView
        // itself; this widget is purely an input shield.
    }

private:
    bool pressed_ = false;
};

RoomView::RoomView()
{
    auto brand = std::make_unique<BrandView>();
    brand_view_ = add_child(std::move(brand));

    auto header = std::make_unique<RoomHeader>();
    header_ = add_child(std::move(header));
    header_->on_back_requested = [this]
    {
        if (on_back_requested)
        {
            on_back_requested();
        }
    };

    auto msg = std::make_unique<MessageListView>();
    message_list_ = add_child(std::move(msg));
    message_list_->set_content_column_enabled(true);

    // Added immediately after message_list_ so it dispatches BEFORE the
    // message list (children walk reverse in dispatch_pointer_*), capturing
    // clicks and hover while the thread panel is open. Hidden by default.
    auto blocker = std::make_unique<MessageBlocker>();
    message_blocker_ = add_child(std::move(blocker));
    message_blocker_->set_visible(false);
    message_blocker_->on_click = [this]
    {
        // The shell's CloseThread trigger only fires when an individual
        // thread is open — it's a no-op for List mode. Pick the callback
        // that actually closes the panel in each state.
        if (thread_panel_state_ == ThreadPanelState::Open)
        {
            if (on_thread_close_requested)
            {
                on_thread_close_requested();
            }
        }
        else if (thread_panel_state_ == ThreadPanelState::List)
        {
            if (on_threads_button_clicked)
            {
                on_threads_button_clicked();
            }
        }
    };

    auto compose = tk::create_widget<ComposeBar>(this);
    compose_bar_ = add_child(std::move(compose));
    compose_bar_->set_enabled(false);

    // Emoji/sticker pickers — constructed via create_widget (so their own
    // native search-field child gets a valid host()) but deliberately
    // never add_child'd; see show_emoji_picker_'s doc comment.
    emoji_picker_ = tk::create_widget<EmojiPicker>(this);
    emoji_picker_->on_dismiss = [this]
    {
        hide_pickers_();
    };
    emoji_picker_->on_selected = [this](const std::string& glyph)
    {
        // Reaction mode always closes the picker (one reaction per open).
        // Compose mode deliberately leaves it open — every shell's prior
        // per-platform implementation did this so a user can insert
        // several emoji into the compose box without reopening the picker
        // each time.
        if (!pending_reaction_event_id_.empty())
        {
            std::string ev = std::move(pending_reaction_event_id_);
            if (on_reaction_toggled)
            {
                on_reaction_toggled(ev, glyph, "");
            }
            hide_pickers_();
        }
        else if (compose_bar_ && compose_bar_->text_area())
        {
            compose_bar_->text_area()->insert_at_cursor(glyph);
            set_current_text(compose_bar_->text_area()->text());
            focus_compose_keeping_popup_();
        }
    };
    emoji_picker_->on_skin_tone_changed = [this](tesseract::emoji::SkinTone tone)
    {
        if (on_emoji_skin_tone_changed)
        {
            on_emoji_skin_tone_changed(tone);
        }
    };
    emoji_picker_->on_emoticon_selected = [this](const tesseract::ImagePackImage& img)
    {
        // See on_selected above for the reaction-vs-compose close behavior.
        if (!pending_reaction_event_id_.empty())
        {
            std::string ev = std::move(pending_reaction_event_id_);
            if (on_reaction_toggled)
            {
                on_reaction_toggled(ev, ":" + img.shortcode + ":", img.url);
            }
            hide_pickers_();
        }
        else if (compose_bar_ && compose_bar_->text_area())
        {
            auto* ta = compose_bar_->text_area();
            const int pos = ta->cursor_byte_pos();
            const tk::Image* image =
                emoji_picker_ ? emoji_picker_->resolve_image(img.url) : nullptr;
            ta->insert_emoticon(pos, pos, img.shortcode, img.url, image);
            set_current_text(ta->text());
            focus_compose_keeping_popup_();
        }
    };

    sticker_picker_ = tk::create_widget<StickerPicker>(this);
    sticker_picker_->on_dismiss = [this]
    {
        hide_pickers_();
    };
    sticker_picker_->on_selected = [this](const tesseract::ImagePackImage& img)
    {
        hide_pickers_();
        if (on_sticker_picked)
        {
            on_sticker_picked(img);
        }
    };

    receipt_popup_ = tk::create_widget<ReceiptGridPopup>(this);
    receipt_popup_->on_dismiss = [this]
    {
        hide_pickers_();
    };

    auto room_info = tk::create_widget<RoomInfoPanel>(this);
    room_info_panel_ = add_child(std::move(room_info));

    auto room_settings = tk::create_widget<RoomSettingsView>(this);
    room_settings_view_ = add_child(std::move(room_settings));

    auto knock_requests = std::make_unique<KnockRequestsPanel>();
    knock_requests_panel_ = add_child(std::move(knock_requests));

    auto user_profile = std::make_unique<UserProfilePanel>();
    user_profile_panel_ = add_child(std::move(user_profile));

    // Overflow popup — added last so it paints and dispatches above all other
    // children. Remains zero-area (invisible to hit-testing) while closed.
    auto overflow = std::make_unique<PopupMenu>();
    overflow_menu_ = add_child(std::move(overflow));
    overflow_menu_->on_dismissed = [this]
    {
        if (message_list_)
        {
            message_list_->set_hover_locked(false);
        }
        if (thread_view_ && thread_view_->message_list())
        {
            thread_view_->message_list()->set_hover_locked(false);
        }
        overflow_menu_->close();
    };
    overflow_menu_->on_layout_changed = [this]
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };

    // Call-type popup — anchored to the call button; opened by the
    // on_call_requested handler below when the button is pressed.
    {
        auto cp = std::make_unique<PopupMenu>();
        call_popup_ = add_child(std::move(cp));
        call_popup_->on_dismissed = [this]
        {
            call_popup_->close();
        };
        call_popup_->on_layout_changed = [this]
        {
            if (on_layout_changed)
            {
                on_layout_changed();
            }
        };
    }

    // RoomHeader's action-button overflow menu — see header_overflow_menu_'s
    // doc comment for why this lives here instead of inside RoomHeader.
    {
        auto ho = std::make_unique<PopupMenu>();
        header_overflow_menu_ = add_child(std::move(ho));
        header_overflow_menu_->on_dismissed = [this]
        {
            header_overflow_menu_->close();
        };
        header_overflow_menu_->on_layout_changed = [this]
        {
            if (on_layout_changed)
            {
                on_layout_changed();
            }
        };
    }
    header_->on_overflow_requested = [this](std::vector<PopupMenu::Item> items, tk::Rect anchor)
    {
        if (header_overflow_menu_)
        {
            header_overflow_menu_->open(std::move(items), anchor);
        }
    };
    header_->on_overflow_should_close = [this]
    {
        if (header_overflow_menu_)
        {
            header_overflow_menu_->close();
        }
    };

    // In-room search bar — docked strip under the header. Hidden until
    // open_room_search() is called.
    auto search_bar = tk::create_widget<RoomSearchBar>(this);
    room_search_bar_ = add_child(std::move(search_bar));
    room_search_bar_->set_visible(false);
    room_search_bar_->on_query_changed = [this](const std::string& q)
    {
        if (on_room_search_query)
        {
            on_room_search_query(q);
        }
    };
    room_search_bar_->on_navigate = [this](int delta)
    {
        if (on_room_search_navigate)
        {
            on_room_search_navigate(delta);
        }
    };
    room_search_bar_->on_paginate_toggled = [this](bool enabled)
    {
        if (on_room_search_paginate_toggled)
        {
            on_room_search_paginate_toggled(enabled);
        }
    };
    room_search_bar_->on_close = [this]
    {
        close_room_search();
    };

    if (header_)
    {
        header_->on_search_requested = [this]
        {
            open_room_search();
        };
    }

    auto banner = std::make_unique<CallBanner>();
    call_banner_ = add_child(std::move(banner));

    identity_banner_ = add_child(std::make_unique<IdentityChangeBanner>());
    identity_banner_->on_resolve = [this](const tesseract::IdentityWarning& w)
    {
        if (on_resolve_identity_warning)
        {
            on_resolve_identity_warning(w);
        }
    };

    replaced_banner_ = add_child(std::make_unique<RoomReplacedBanner>());
    replaced_banner_->set_visible(false);
    replaced_banner_->on_open = [this]
    {
        if (on_open_room_version && !current_room_info_.successor_room_id.empty())
        {
            on_open_room_version(current_room_info_.successor_room_id,
                                 current_room_info_.successor_via);
        }
    };
    if (message_list_)
    {
        message_list_->on_open_predecessor = [this]
        {
            if (on_open_room_version && !current_room_info_.predecessor_room_id.empty())
            {
                on_open_room_version(current_room_info_.predecessor_room_id,
                                     current_room_info_.predecessor_via);
            }
        };
    }

    if (header_)
    {
        header_->on_call_requested = [this](tk::Rect btn_rect)
        {
            if (!call_popup_)
            {
                return;
            }
            const std::string rid = current_room_info_.id;
            PopupMenu::Item audio;
            audio.svg_icon = kPhoneSvg;
            audio.label = tk::tr("Audio call");
            audio.on_selected = [this, rid]
            {
                if (on_start_call)
                {
                    on_start_call(rid, "call#default", CallType::Audio);
                }
            };
            PopupMenu::Item video;
            video.svg_icon = kVideoSvg;
            video.label = tk::tr("Video call");
            video.on_selected = [this, rid]
            {
                if (on_start_call)
                {
                    on_start_call(rid, "call#default", CallType::Video);
                }
            };
            call_popup_->open({audio, video}, btn_rect);
        };
    }

    // Full-bleed media gallery — added last so it paints and dispatches
    // above every other child in this room, including the other overlay
    // panels above. Hidden until opened via RoomInfoPanel's "Media (N)" row.
    auto rmv = std::make_unique<RoomMediaView>();
    room_media_view_ = add_child(std::move(rmv));
    room_media_view_->set_visible(false);

    // Invite dialog — above the gallery (they never coexist; the gallery
    // closes RoomInfoPanel, which is the only way in). Hidden until open().
    invite_dialog_ = add_child(tk::create_widget<InviteDialog>(this));
    invite_dialog_->on_layout_changed = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    invite_dialog_->on_close = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };

    // Power-level dialog — same layering and lifecycle as invite_dialog_
    // (opened from RoomInfoPanel, which closes first). Hidden until open().
    power_level_dialog_ = add_child(tk::create_widget<PowerLevelDialog>(this));
    power_level_dialog_->on_layout_changed = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    power_level_dialog_->on_close = [this]()
    {
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };
    power_level_dialog_->on_save = [this](std::string room_id, std::string user_id,
                                          std::string display_name, std::int64_t level)
    {
        if (on_set_member_power_level)
        {
            on_set_member_power_level(std::move(room_id), std::move(user_id),
                                      std::move(display_name), level);
        }
    };

    // Added last of all so it dispatches/paints above the whole room,
    // including room_media_view_ — see call_lobby()'s doc comment. Hidden
    // until open().
    auto lobby = std::make_unique<CallLobbyView>();
    call_lobby_ = add_child(std::move(lobby));
    call_lobby_->set_visible(false);

    wire_internal_callbacks();
}

void RoomView::wire_message_list_callbacks_(MessageListView* ml)
{
    if (!ml)
    {
        return;
    }

    // Reply flow: hover ↩ → compose enters reply mode + focus.
    ml->on_reply_requested = [this](const std::string& event_id, const std::string& sender_name,
                                    const std::string& body_preview)
    {
        compose_bar_->set_reply_to(event_id, sender_name, body_preview);
        compose_bar_->focus();
    };

    // Edit flow: hover ✏ → compose enters edit mode, the textarea is prefilled
    // with the message and focused (as the reply flow focuses it).
    ml->on_edit_requested =
        [this](const std::string& event_id, const std::string& current_body, bool is_caption)
    {
        compose_bar_->set_editing(event_id, is_caption);
        compose_bar_->set_text(current_body);
        compose_bar_->focus();
    };

    // Clipboard write — forwarded to the shell via on_set_clipboard.
    ml->on_set_clipboard = [this](std::string_view text)
    {
        if (on_set_clipboard)
        {
            on_set_clipboard(text);
        }
    };

    // Selection just became active — drop any selection in the sibling
    // timeline (main vs thread panel) so there's only ever one for
    // copy_active_selection() to act on, then forward to the shell via
    // on_selection_started.
    ml->on_selection_started = [this, ml]
    {
        MessageListView* thread_ml = thread_view_ ? thread_view_->message_list() : nullptr;
        for (MessageListView* other : {message_list_, thread_ml})
        {
            if (other && other != ml)
            {
                other->clear_selection();
            }
        }
        if (on_selection_started)
        {
            on_selection_started();
        }
    };

    // Selection just cleared (e.g. a new click elsewhere deselects it) —
    // return keyboard focus to the composer.
    ml->on_selection_cleared = [this]
    {
        if (compose_bar_)
        {
            compose_bar_->focus();
        }
    };
    // Escape out of the keyboard-focused timeline (main or thread — both
    // send through the one compose bar) goes back to typing.
    ml->on_keyboard_exit = [this]
    {
        if (compose_bar_)
        {
            compose_bar_->focus();
        }
    };

    // Pill "⋯" and right-click / Menu key: one popup over the shared action
    // list (MessageActions.h).
    ml->on_overflow_action_requested = [this](MessageActionId id, const std::string& event_id)
    {
        switch (id)
        {
        case MessageActionId::Forward:
            if (on_forward_requested)
            {
                on_forward_requested(event_id);
            }
            break;
        case MessageActionId::Delete:
            if (on_delete_requested)
            {
                on_delete_requested(event_id);
            }
            break;
        case MessageActionId::Report:
            confirm_and_report_(event_id);
            break;
        case MessageActionId::Pin:
            if (on_pin_requested)
            {
                on_pin_requested(event_id);
            }
            break;
        case MessageActionId::Unpin:
            if (on_unpin_requested)
            {
                on_unpin_requested(event_id);
            }
            break;
        case MessageActionId::CopyEventSource:
            if (on_copy_event_source_requested)
            {
                on_copy_event_source_requested(event_id);
            }
            break;
        default:
            break;
        }
    };
    ml->on_save_sticker_requested =
        [this](const std::string& mxc, const std::string& body, const std::string& info)
    {
        if (on_save_sticker_requested)
        {
            on_save_sticker_requested(mxc, body, info);
        }
    };
    ml->on_copy_image_requested = [this](const std::string& token)
    {
        if (on_copy_image_requested)
        {
            on_copy_image_requested(token);
        }
    };
    ml->is_sticker_saved = [this](const std::string& mxc, const std::string& info)
    {
        return is_sticker_saved && is_sticker_saved(mxc, info);
    };
    ml->on_actions_menu_requested = [this, ml](const MessageListView::MessageMenuRequest& req)
    {
        std::vector<PopupMenu::Item> items;
        if (req.copy_selection)
        {
            items.push_back({"", kCopySvg, tk::tr("Copy"), false, [ml]
                             {
                                 ml->copy_selection();
                             }});
        }
        if (req.copy_link)
        {
            items.push_back({"", kCopySvg, tk::tr("Copy link"), false, [ml]
                             {
                                 ml->copy_context_link();
                             }});
        }
        if (!items.empty() && !req.actions.empty())
        {
            PopupMenu::Item sep;
            sep.is_separator = true;
            items.push_back(std::move(sep));
        }
        for (const auto& act : req.actions)
        {
            items.push_back({"", act.svg, act.label, act.destructive,
                             [ml, id = act.id, ev = req.event_id, anchor = req.anchor]
                             {
                                 ml->invoke_message_action(id, ev, anchor);
                             }});
        }
        if (!items.empty())
        {
            ml->set_hover_locked(true);
            overflow_menu_->open(std::move(items), req.anchor);
        }
    };
    ml->on_reaction_toggled =
        [this](const std::string& event_id, const std::string& key, const std::string& source_mxc)
    {
        if (on_reaction_toggled)
        {
            on_reaction_toggled(event_id, key, source_mxc);
        }
    };
    ml->on_poll_vote = [this](const std::string& event_id, std::vector<std::string> answer_ids)
    {
        if (on_poll_vote)
        {
            on_poll_vote(event_id, std::move(answer_ids));
        }
    };
    ml->on_poll_end_requested = [this](const std::string& event_id)
    {
        // Ending a poll is irreversible: confirm first (fires directly when
        // no confirm provider is wired, like the other confirm helpers).
        auto fire = [this, event_id]()
        {
            if (on_poll_end_requested)
            {
                on_poll_end_requested(event_id);
            }
        };
        if (!confirm_provider_)
        {
            fire();
            return;
        }
        ConfirmDialog::Options opts;
        opts.title = tk::tr("End this poll?");
        opts.body = tk::tr("Voting will close and the final results will "
                           "be shown to everyone.");
        opts.confirm_label = tk::tr("End poll");
        opts.cancel_label = tk::tr("Cancel");
        opts.destructive = false;
        confirm_provider_(std::move(opts), std::move(fire));
    };
    ml->on_add_reaction_requested = [this, ml](const std::string& event_id, tk::Rect anchor)
    {
        show_emoji_picker_(anchor, /*for_reaction=*/true, event_id, ml);
    };
    ml->on_receipt_overflow_clicked =
        [this, ml](const std::string&, tk::Rect anchor, std::vector<tesseract::ReadReceipt> hidden)
    {
        show_receipt_popup_(ml, anchor, std::move(hidden));
    };
    ml->on_link_clicked = [this](const std::string& url)
    {
        if (on_link_clicked)
        {
            on_link_clicked(url);
        }
        // Clicking anywhere on the canvas steals OS focus from the native
        // text area overlay. Restore it after the browser opens.
        compose_bar_->focus();
    };
    ml->on_link_hovered = [this](const std::string& url)
    {
        if (on_link_hovered)
        {
            on_link_hovered(url);
        }
    };
    ml->on_receipt_needed = [this](const std::string& event_id)
    {
        if (on_receipt_needed)
        {
            on_receipt_needed(event_id);
        }
    };
    ml->on_jump_to_unread = [this](const std::string& event_id)
    {
        if (on_jump_to_unread)
        {
            on_jump_to_unread(event_id);
        }
    };
    ml->on_member_pronoun_needed = [this](const std::string& user_id)
    {
        if (on_member_pronoun_needed)
        {
            on_member_pronoun_needed(user_id);
        }
    };
    ml->on_sender_timezone_needed = [this](const std::string& user_id)
    {
        if (on_sender_timezone_needed)
        {
            on_sender_timezone_needed(user_id);
        }
    };
    ml->on_visible_range_changed = [this](const std::vector<std::string>& keys)
    {
        if (on_visible_range_changed)
        {
            on_visible_range_changed(keys);
        }
    };
    ml->on_visible_avatars_changed = [this](const std::vector<std::string>& urls)
    {
        if (on_visible_avatars_changed)
        {
            on_visible_avatars_changed(urls);
        }
    };
    ml->on_image_clicked = [this](const MessageListView::ImageHit& hit)
    {
        if (on_image_clicked)
        {
            on_image_clicked(hit);
        }
    };
    ml->on_video_clicked = [this](const MessageListView::VideoHit& hit)
    {
        if (on_video_clicked)
        {
            on_video_clicked(hit);
        }
    };
    ml->on_gallery_item_clicked = [this](const MessageListView::GalleryHit& hit)
    {
        if (on_gallery_item_clicked)
        {
            on_gallery_item_clicked(hit);
        }
    };
    ml->on_file_clicked = [this](const MessageListView::FileHit& hit)
    {
        if (on_file_clicked)
        {
            on_file_clicked(hit);
        }
    };
    ml->on_scroll_to_original = [this](const std::string& original_event_id)
    {
        if (on_scroll_to_original)
        {
            on_scroll_to_original(original_event_id);
        }
    };
    ml->on_forward_origin_clicked = [this](const std::string& room_id, const std::string& event_id)
    {
        if (on_forward_origin_clicked)
        {
            on_forward_origin_clicked(room_id, event_id);
        }
    };
    ml->on_sender_clicked = [this](std::string uid, std::string name, std::string av)
    {
        show_user_profile(std::move(uid), std::move(name), std::move(av));
    };
    // Inline mention pill → resolve the clicked user against the current
    // room's members and open the profile panel.
    ml->on_mention_clicked = [this](const std::string& uid)
    {
        open_user_profile(uid);
    };
}

void RoomView::wire_internal_callbacks()
{
    // Wire every MessageListView callback that's identical between the main
    // timeline and the thread panel. Timeline-only ones (pagination, thread
    // preview chips) stay below — see comments at each site.
    wire_message_list_callbacks_(message_list_);

    compose_bar_->preview_context = [this]
    {
        return composer_preview_context_();
    };
    compose_bar_->preview_post_delayed = [this](int ms, std::function<void()> fn)
    {
        if (post_delayed_)
        {
            post_delayed_(ms, std::move(fn));
        }
        else
        {
            fn();
        }
    };

    // Forward compose callbacks that reach the shell.
    compose_bar_->on_size_changed = [this]
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    compose_bar_->on_request_anim_repaint_ = [this](int delay_ms)
    {
        if (post_delayed_ && repaint_requester_ && !anim_repaint_pending_)
        {
            anim_repaint_pending_ = true;
            post_delayed_(delay_ms,
                          [weak = tk::track(this)]
                          {
                              // The window may have closed with this armed.
                              if (const auto self = weak.lock())
                              {
                                  self->anim_repaint_pending_ = false;
                                  self->repaint_requester_();
                              }
                          });
        }
    };
    compose_bar_->on_send = [this](const std::string& body)
    {
        if (thread_panel_state_ == ThreadPanelState::Open)
        {
            if (on_thread_send)
            {
                on_thread_send(body, std::string{});
            }
        }
        else if (on_send)
        {
            on_send(body);
        }
    };
    compose_bar_->on_send_reply = [this](const std::string& reply_id, const std::string& body)
    {
        if (thread_panel_state_ == ThreadPanelState::Open)
        {
            if (on_thread_send_reply)
            {
                on_thread_send_reply(reply_id, body, std::string{});
            }
            return;
        }
        if (on_send_reply)
        {
            on_send_reply(reply_id, body);
        }
    };
    compose_bar_->on_send_edit =
        [this](const std::string& event_id, const std::string& new_body, bool is_caption)
    {
        if (on_send_edit)
        {
            on_send_edit(event_id, new_body, is_caption);
        }
    };
    compose_bar_->on_send_image = [this](std::vector<std::uint8_t> bytes, std::string mime,
                                         std::string filename, std::string caption, std::uint32_t w,
                                         std::uint32_t h, bool is_animated, std::string reply_id)
    {
        if (on_send_image)
        {
            on_send_image(std::move(bytes), std::move(mime), std::move(filename),
                          std::move(caption), static_cast<int>(w), static_cast<int>(h), is_animated,
                          std::move(reply_id));
        }
    };
    compose_bar_->on_send_file = [this](std::vector<std::uint8_t> bytes, std::string mime,
                                        std::string filename, std::string caption,
                                        std::string reply_id)
    {
        if (on_send_file)
        {
            on_send_file(std::move(bytes), std::move(mime), std::move(filename), std::move(caption),
                         std::move(reply_id));
        }
    };
    compose_bar_->on_file_paste = [this](std::vector<tk::FileDropPayload> files)
    {
        if (!compose_bar_ || !compose_bar_->enabled())
        {
            return;
        }
        const std::uint64_t limit = media_upload_limit_provider ? media_upload_limit_provider() : 0;
        for (auto& f : files)
        {
            auto outcome =
                route_file_drop_to_compose_bar(*compose_bar_, std::move(f.bytes), std::move(f.mime),
                                               std::move(f.filename), limit, media_info_extractor);
            if (on_file_drop_outcome)
            {
                on_file_drop_outcome(outcome);
            }
        }
    };
    compose_bar_->on_send_video = [this](std::vector<std::uint8_t> bytes, std::string mime,
                                         std::string filename, std::string caption, std::uint32_t w,
                                         std::uint32_t h, std::vector<std::uint8_t> thumb_bytes,
                                         std::uint32_t tw, std::uint32_t th,
                                         std::uint64_t duration_ms, std::string reply_id)
    {
        if (on_send_video)
        {
            on_send_video(std::move(bytes), std::move(mime), std::move(filename),
                          std::move(caption), static_cast<int>(w), static_cast<int>(h),
                          std::move(thumb_bytes), static_cast<int>(tw), static_cast<int>(th),
                          duration_ms, std::move(reply_id));
        }
    };
    compose_bar_->on_send_audio = [this](std::vector<std::uint8_t> bytes, std::string mime,
                                         std::string filename, std::string caption,
                                         std::uint64_t duration_ms, std::string reply_id)
    {
        if (on_send_audio)
        {
            on_send_audio(std::move(bytes), std::move(mime), std::move(filename),
                          std::move(caption), duration_ms, std::move(reply_id));
        }
    };
    compose_bar_->on_send_gallery = [this](std::vector<ComposeBar::PendingAttachment> items,
                                           std::string caption, std::string reply_id)
    {
        if (on_send_gallery)
        {
            on_send_gallery(std::move(items), std::move(caption), std::move(reply_id));
        }
    };
    compose_bar_->on_mic_clicked = [this]
    {
        if (on_mic_clicked)
        {
            on_mic_clicked();
        }
    };
    compose_bar_->on_cancel_voice = [this]
    {
        if (on_cancel_voice)
        {
            on_cancel_voice();
        }
    };
    compose_bar_->on_edit_cancelled = [this]
    {
        compose_bar_->set_text({});
    };
    compose_bar_->on_emoji = [this](tk::Rect r)
    {
        // Already open via this same toggle button (not a per-message
        // reaction picker, which repositions instead — see
        // pending_reaction_event_id_) — leave it exactly as it is rather
        // than resetting its search text/scroll on every reclick.
        if (emoji_picker_visible_ && pending_reaction_event_id_.empty())
        {
            return;
        }
        show_emoji_picker_(r, /*for_reaction=*/false, {});
    };
    compose_bar_->on_sticker = [this](tk::Rect r)
    {
        if (sticker_picker_visible_)
        {
            return;
        }
        show_sticker_picker_(r);
    };

    header_->on_link_clicked = [this](const std::string& url)
    {
        if (on_link_clicked)
        {
            on_link_clicked(url);
        }
        compose_bar_->focus();
    };
    header_->on_link_hovered = [this](const std::string& url)
    {
        if (on_link_hovered)
        {
            on_link_hovered(url);
        }
    };
    message_list_->on_near_top = [this]
    {
        if (on_near_top)
        {
            on_near_top();
        }
    };
    message_list_->on_near_bottom = [this]
    {
        if (on_near_bottom)
        {
            on_near_bottom();
        }
    };
    message_list_->on_return_to_live = [this]
    {
        if (on_return_to_live)
        {
            on_return_to_live();
        }
    };
    header_->on_date_jump = [this](std::uint64_t ts_ms)
    {
        if (on_date_jump)
        {
            on_date_jump(ts_ms);
        }
    };
    header_->on_date_picker_opened = [this]
    {
        if (on_date_picker_opened)
        {
            on_date_picker_opened();
        }
    };
    header_->on_threads_requested = [this]
    {
        if (on_threads_button_clicked)
        {
            on_threads_button_clicked();
        }
    };
    message_list_->on_thread_preview_clicked = [this](const std::string& root_event_id)
    {
        if (on_thread_open_requested)
        {
            on_thread_open_requested(root_event_id);
        }
    };
    // Pin / Unpin hover-button forwarding. The message list raises one of
    // these when the user clicks the per-row 📌 affordance; the shell wires
    // the request to Client::pin_event / Client::unpin_event.
    message_list_->on_pin_requested = [this](const std::string& event_id)
    {
        if (on_pin_requested)
        {
            on_pin_requested(event_id);
        }
    };
    message_list_->on_unpin_requested = [this](const std::string& event_id)
    {
        if (on_unpin_requested)
        {
            on_unpin_requested(event_id);
        }
    };
    // Wire header info-requested to show room info panel.
    header_->on_info_requested = [this]()
    {
        show_room_info();
    };
    header_->on_bridge_avatar_needed = [this](const std::string& mxc)
    {
        if (on_bridge_avatar_needed)
        {
            on_bridge_avatar_needed(mxc);
        }
    };

    // Wire room info panel callbacks.
    room_info_panel_->on_close = [this]()
    {
        room_info_panel_->close();
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };
    room_info_panel_->on_fetch_notification_mode = [this](std::string room_id)
    {
        if (on_fetch_notification_mode)
        {
            on_fetch_notification_mode(std::move(room_id));
        }
    };
    room_info_panel_->on_notification_mode_changed = [this](std::string room_id, std::string mode)
    {
        if (on_notification_mode_changed)
        {
            on_notification_mode_changed(std::move(room_id), std::move(mode));
        }
    };
    room_info_panel_->on_favourite_changed = [this](std::string room_id, bool on)
    {
        if (on_favourite_changed)
        {
            on_favourite_changed(std::move(room_id), on);
        }
    };
    room_info_panel_->on_low_priority_changed = [this](std::string room_id, bool on)
    {
        if (on_low_priority_changed)
        {
            on_low_priority_changed(std::move(room_id), on);
        }
    };
    room_info_panel_->on_link_clicked = [this](std::string url)
    {
        if (on_link_clicked)
        {
            on_link_clicked(std::move(url));
        }
    };
    room_info_panel_->on_link_hovered = [this](std::string url)
    {
        if (on_link_hovered)
        {
            on_link_hovered(std::move(url));
        }
    };
    room_info_panel_->on_fetch_members = [this](std::string room_id)
    {
        if (on_fetch_room_members)
        {
            on_fetch_room_members(std::move(room_id));
        }
    };
    room_info_panel_->on_save_topic = [this](std::string room_id, std::string t)
    {
        // Optimistically update the header so it reflects the new topic
        // immediately, without waiting for the SDK to echo the state event back.
        if (room_id == current_room_info_.id && header_)
        {
            topic_before_save_ = current_room_info_;
            current_room_info_.topic = t;
            current_room_info_.topic_html = {};
            header_->set_room(current_room_info_);
        }
        if (on_save_topic)
        {
            on_save_topic(std::move(room_id), std::move(t));
        }
    };
    room_info_panel_->on_leave_room = [this](std::string room_id)
    {
        confirm_and_leave_room_(
            [this]()
            {
                if (room_info_panel_)
                {
                    room_info_panel_->close();
                }
            },
            std::move(room_id));
    };
    room_info_panel_->on_export_history_requested = [this](std::string room_id)
    {
        // Same hand-off shape as on_media_view_requested: close the panel
        // (RoomView-owned, so it would otherwise sit visually underneath
        // the MainAppWidget-level export overlay) before forwarding.
        if (room_info_panel_)
        {
            room_info_panel_->close();
        }
        if (on_layout_changed)
        {
            on_layout_changed();
        }
        if (export_history_provider_)
        {
            export_history_provider_(std::move(room_id), current_room_info_.name);
        }
    };
    room_info_panel_->on_media_view_requested = [this](std::string room_id)
    {
        // Close the panel as we hand off to the gallery — otherwise it
        // stays open (and, since RoomInfoPanel is a RoomView-owned overlay
        // rather than a MainAppWidget-level one, visually underneath) once
        // the gallery closes again.
        if (room_info_panel_)
        {
            room_info_panel_->close();
        }
        if (on_layout_changed)
        {
            on_layout_changed();
        }
        if (on_media_view_requested)
        {
            on_media_view_requested(std::move(room_id));
        }
    };
    room_info_panel_->on_member_clicked = [this](std::string uid, std::string name, std::string av)
    {
        show_user_profile(std::move(uid), std::move(name), std::move(av));
    };
    room_info_panel_->on_avatar_clicked = [this](std::string url, std::string name)
    {
        if (on_avatar_clicked)
        {
            on_avatar_clicked(std::move(url), std::move(name));
        }
    };
    room_info_panel_->on_layout_changed = [this]()
    {
        sync_side_panel_state_();
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    room_info_panel_->on_room_settings_requested = [this]()
    {
        show_room_settings();
    };
    room_info_panel_->on_knock_requests_view_requested = [this](std::string)
    {
        show_knock_requests();
    };
    room_info_panel_->on_invite_requested = [this](std::string)
    {
        show_invite_dialog();
    };
    room_info_panel_->on_kick_member =
        [this](std::string room_id, std::string user_id, std::string name)
    {
        confirm_and_moderate_member_(false, std::move(room_id), std::move(user_id),
                                     std::move(name));
    };
    room_info_panel_->on_ban_member =
        [this](std::string room_id, std::string user_id, std::string name)
    {
        confirm_and_moderate_member_(true, std::move(room_id), std::move(user_id), std::move(name));
    };
    room_info_panel_->on_change_power_level =
        [this](std::string room_id, std::string user_id, std::string name, std::string avatar_url,
               std::int64_t current_level, std::int64_t own_level)
    {
        if (!power_level_dialog_)
        {
            return;
        }
        if (room_info_panel_->is_open())
        {
            room_info_panel_->close();
        }
        PowerLevelDialog::Target t;
        t.room_id = std::move(room_id);
        t.room_name = current_room_info_.name;
        t.user_id = std::move(user_id);
        t.display_name = std::move(name);
        t.avatar_url = std::move(avatar_url);
        t.current_level = current_level;
        t.own_level = own_level;
        power_level_dialog_->open(std::move(t));
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };

    // Wire knock-requests panel callbacks.
    knock_requests_panel_->on_layout_changed = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    knock_requests_panel_->on_close = [this]()
    {
        knock_requests_panel_->close();
        if (on_knock_requests_closed)
        {
            on_knock_requests_closed();
        }
        show_room_info();
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };
    knock_requests_panel_->on_decline_and_ban = [this](std::string user_id, std::string reason)
    {
        // Deny & Ban is destructive (irreversible from the target's
        // perspective) — confirm before forwarding, mirroring
        // room_info_panel_->on_leave_room's confirm-then-forward pattern.
        if (!confirm_provider_)
        {
            if (on_decline_and_ban_knock_request)
            {
                on_decline_and_ban_knock_request(current_room_info_.id, std::move(user_id),
                                                 std::move(reason));
            }
            return;
        }
        ConfirmDialog::Options opts;
        opts.title = tk::tr("Deny and ban this user?");
        opts.body = tk::tr("They will be removed from the room and unable to rejoin or "
                           "knock again unless unbanned.");
        opts.confirm_label = tk::tr("Deny & Ban");
        opts.cancel_label = tk::tr("Cancel");
        opts.destructive = true;

        const std::string room_id = current_room_info_.id;
        confirm_provider_(
            std::move(opts),
            [this, room_id, user_id = std::move(user_id), reason = std::move(reason)]()
            {
                if (on_decline_and_ban_knock_request)
                {
                    on_decline_and_ban_knock_request(room_id, user_id, reason);
                }
            });
    };

    // Wire room settings view callbacks.
    room_settings_view_->on_layout_changed = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
    room_settings_view_->on_cancel = [this]()
    {
        room_settings_view_->close();
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };
    room_settings_view_->on_avatar_upload_clicked = [this]()
    {
        if (on_room_settings_avatar_upload_requested)
        {
            on_room_settings_avatar_upload_requested(current_room_info_.id);
        }
    };
    room_settings_view_->on_avatar_remove_clicked = [this]()
    {
        room_settings_view_->set_staged_avatar("");
    };
    room_settings_view_->on_copy_to_clipboard = [this](std::string text)
    {
        if (on_set_clipboard)
        {
            on_set_clipboard(text);
        }
    };
    room_settings_view_->on_leave_room = [this](std::string room_id)
    {
        confirm_and_leave_room_(
            [this]()
            {
                if (room_settings_view_)
                {
                    room_settings_view_->close();
                }
            },
            std::move(room_id));
    };
    room_settings_view_->on_unban_requested =
        [this](std::string room_id, std::string user_id, std::string name)
    {
        if (on_unban_member)
        {
            on_unban_member(std::move(room_id), std::move(user_id), std::move(name));
        }
    };
    room_settings_view_->on_bridge_override_changed = [this](std::string room_id, bool not_bridged)
    {
        if (on_bridge_override_changed)
        {
            on_bridge_override_changed(std::move(room_id), not_bridged);
        }
    };

    // Wire user profile panel callbacks.
    user_profile_panel_->on_close = [this]()
    {
        user_profile_panel_->close();
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    };
    user_profile_panel_->on_open_dm = [this](std::string user_id)
    {
        if (on_open_dm)
        {
            on_open_dm(std::move(user_id));
        }
    };
    user_profile_panel_->on_check_has_dm = [this](const std::string& user_id)
    {
        return on_has_dm && on_has_dm(user_id);
    };
    user_profile_panel_->on_ignore = [this](std::string user_id)
    {
        if (on_ignore_user)
        {
            on_ignore_user(std::move(user_id));
        }
    };
    user_profile_panel_->on_avatar_clicked = [this](std::string url, std::string name)
    {
        if (on_avatar_clicked)
        {
            on_avatar_clicked(std::move(url), std::move(name));
        }
    };
    user_profile_panel_->on_layout_changed = [this]()
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    };
}

// ── Private helpers ────────────────────────────────────────────────────────

// "Media (N)" value. Once the persistent per-room media index has been seeded
// (which happens the first time the room's gallery is opened), its COUNT(*) is
// authoritative — the badge shows exactly that. Before then it falls back to a
// linear scan of the loaded timeline window (what the badge always showed).
int RoomView::media_count_() const
{
    if (client_ && has_room_)
    {
        const std::uint64_t indexed = client_->room_media_count(current_room_info_.id);
        if (indexed > 0)
        {
            return static_cast<int>(indexed);
        }
    }
    return message_list_ ? count_synced_media_(message_list_->messages()) : 0;
}

void RoomView::confirm_and_leave_room_(std::function<void()> close_panel, std::string room_id)
{
    // If MainAppWidget supplied a confirm provider, prompt before forwarding
    // the SDK-touching callback. Falls back to firing directly so tests /
    // future hosts that skip wiring still work.
    if (confirm_provider_)
    {
        ConfirmDialog::Options opts;
        const std::string display =
            current_room_info_.name.empty() ? tk::tr("this room") : current_room_info_.name;
        opts.title = tk::trf(tk::tr("Leave {0}?"), {display});
        opts.body = tk::tr("You will stop receiving messages and need "
                           "to be re-invited to rejoin.");
        opts.confirm_label = tk::tr("Leave");
        opts.cancel_label = tk::tr("Cancel");
        opts.destructive = true;

        // Close whichever panel we're handing off from — otherwise the
        // prompt would sit on top of it and the user would see two
        // backdrops stacked.
        if (close_panel)
        {
            close_panel();
        }
        if (on_layout_changed)
        {
            on_layout_changed();
        }

        const std::string captured_id = room_id;
        confirm_provider_(std::move(opts),
                          [this, captured_id]()
                          {
                              if (on_leave_room)
                              {
                                  on_leave_room(captured_id);
                              }
                          });
        return;
    }
    if (on_leave_room)
    {
        on_leave_room(std::move(room_id));
    }
}

void RoomView::confirm_and_moderate_member_(bool ban, std::string room_id, std::string user_id,
                                            std::string display_name)
{
    auto forward = [this, ban](const std::string& rid, const std::string& uid,
                               const std::string& name, std::string reason)
    {
        auto& cb = ban ? on_ban_member : on_kick_member;
        if (cb)
        {
            cb(rid, uid, name, std::move(reason));
        }
    };
    if (!confirm_provider_)
    {
        forward(room_id, user_id, display_name, {});
        return;
    }

    const std::string who = display_name.empty() ? user_id : display_name;
    ConfirmDialog::Options opts;
    if (ban)
    {
        opts.title = tk::trf(tk::tr("Ban {0}?"), {who});
        opts.body = tk::tr("They will be removed from the room and unable "
                           "to rejoin unless unbanned.");
        opts.confirm_label = tk::tr("Ban");
    }
    else
    {
        opts.title = tk::trf(tk::tr("Remove {0} from the room?"), {who});
        opts.body = tk::tr("They can rejoin if the room allows it.");
        opts.confirm_label = tk::tr("Kick");
    }
    opts.cancel_label = tk::tr("Cancel");
    opts.destructive = true;
    opts.reason_field = true;
    opts.reason_placeholder = tk::tr("Reason (optional)");
    // on_reason fires immediately before the confirm callback; stash the text
    // for it to forward.
    auto reason = std::make_shared<std::string>();
    opts.on_reason = [reason](std::string r)
    {
        *reason = std::move(r);
    };

    // Close the panel so the prompt doesn't stack on top of its backdrop.
    if (room_info_panel_)
    {
        room_info_panel_->close();
    }
    if (on_layout_changed)
    {
        on_layout_changed();
    }

    confirm_provider_(std::move(opts),
                      [forward, reason, room_id = std::move(room_id), user_id = std::move(user_id),
                       display_name = std::move(display_name)]()
                      {
                          forward(room_id, user_id, display_name, std::move(*reason));
                      });
}

void RoomView::confirm_and_report_(std::string event_id)
{
    if (!confirm_provider_)
    {
        if (on_report_requested)
        {
            on_report_requested(std::move(event_id), {});
        }
        return;
    }

    ConfirmDialog::Options opts;
    opts.title = tk::tr("Report this message?");
    opts.body = tk::tr("The report is sent to your homeserver's "
                       "administrators, not to this room's moderators. "
                       "The message stays visible.");
    opts.confirm_label = tk::tr("Report");
    opts.cancel_label = tk::tr("Cancel");
    opts.destructive = true;
    opts.reason_field = true;
    opts.reason_placeholder = tk::tr("Reason (optional)");
    // on_reason fires immediately before the confirm callback; stash the text
    // for it to forward.
    auto reason = std::make_shared<std::string>();
    opts.on_reason = [reason](std::string r)
    {
        *reason = std::move(r);
    };

    confirm_provider_(std::move(opts),
                      [this, reason, event_id = std::move(event_id)]()
                      {
                          if (on_report_requested)
                          {
                              on_report_requested(event_id, std::move(*reason));
                          }
                      });
}

void RoomView::sync_side_panel_state_()
{
    if (!message_list_)
    {
        return;
    }
    message_list_->set_side_panel_open(thread_panel_state_ != ThreadPanelState::Closed ||
                                       (room_info_panel_ && room_info_panel_->is_open()));
}

void RoomView::show_room_info()
{
    if (!room_info_panel_ || !has_room_)
    {
        return;
    }
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        user_profile_panel_->close();
    }
    close_call_lobby_(); // it is painted over the panel but takes no input then
    room_info_panel_->set_media_count(media_count_());
    room_info_panel_->open(current_room_info_);
    if (on_room_info_opened)
    {
        on_room_info_opened(current_room_info_.id);
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::refresh_media_count_()
{
    if (!room_info_panel_ || !room_info_panel_->is_open())
    {
        return;
    }
    // A timeline burst (a sync batch, a backfill page) calls this once per row,
    // and the count is a database query. Mark it dirty and take it once in paint.
    media_count_dirty_ = true;
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::refresh_media_count()
{
    refresh_media_count_();
}

void RoomView::show_room_settings()
{
    if (!room_settings_view_ || !has_room_)
    {
        return;
    }
    if (room_info_panel_ && room_info_panel_->is_open())
    {
        room_info_panel_->close();
    }
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        user_profile_panel_->close();
    }
    room_settings_view_->open(current_room_info_);
    if (on_room_settings_opened)
    {
        on_room_settings_opened(current_room_info_.id);
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::show_knock_requests()
{
    if (!knock_requests_panel_ || !has_room_)
    {
        return;
    }
    if (room_info_panel_ && room_info_panel_->is_open())
    {
        room_info_panel_->close();
    }
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        user_profile_panel_->close();
    }
    knock_requests_panel_->open(current_room_info_.id);
    if (on_knock_requests_opened)
    {
        on_knock_requests_opened(current_room_info_.id);
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::show_invite_dialog()
{
    if (!invite_dialog_ || !has_room_)
    {
        return;
    }
    if (room_info_panel_ && room_info_panel_->is_open())
    {
        room_info_panel_->close();
    }
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        user_profile_panel_->close();
    }
    invite_dialog_->open(current_room_info_.id, current_room_info_.name);
    if (on_invite_dialog_opened)
    {
        on_invite_dialog_opened(current_room_info_.id);
    }
    if (on_layout_changed)
    {
        on_layout_changed();
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::open_user_profile(const std::string& user_id)
{
    // The panel can't look the name and avatar up itself: take them from the
    // room's members, as a mention click does.
    std::string name, avatar;
    for (const auto& m : room_members_)
    {
        if (m.user_id == user_id)
        {
            name = m.display_name;
            avatar = m.avatar_url;
            break;
        }
    }
    show_user_profile(user_id, std::move(name), std::move(avatar));
}

void RoomView::show_user_profile(std::string user_id, std::string display_name,
                                 std::string avatar_url)
{
    if (!user_profile_panel_)
    {
        return;
    }
    if (room_info_panel_ && room_info_panel_->is_open())
    {
        room_info_panel_->close();
    }
    user_profile_panel_->open(std::move(user_id), std::move(display_name), std::move(avatar_url));
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::set_dm_button_state(UserProfilePanel::DmButtonState state)
{
    if (user_profile_panel_)
    {
        user_profile_panel_->set_dm_button_state(state);
    }
}

void RoomView::close_user_profile()
{
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        user_profile_panel_->close();
        if (repaint_requester_)
        {
            repaint_requester_();
        }
    }
}

// ── Emoji/sticker picker hosting ─────────────────────────────────────────

tk::Rect RoomView::clamp_picker_rect_(tk::Rect anchor, float w, float h) const
{
    // Prefer opening above the anchor — both trigger points (compose bar
    // buttons, message-hover reaction button) tend to sit low in the view.
    float px = anchor.x;
    float py = anchor.y - h - 4.0f;
    if (py < bounds_.y)
    {
        py = anchor.y + anchor.h + 4.0f; // flip below if that would clip the top
    }
    return tk::fit_within({px, py, w, h}, bounds_);
}

void RoomView::show_emoji_picker_(tk::Rect anchor, bool for_reaction,
                                  const std::string& reaction_event_id, MessageListView* list)
{
    if (!emoji_picker_)
    {
        return;
    }
    sticker_picker_visible_ = false;
    if (sticker_picker_)
    {
        sticker_picker_->set_visible(false);
    }
    pending_reaction_event_id_ = for_reaction ? reaction_event_id : std::string();

    if (emoji_skin_tone_provider)
    {
        emoji_picker_->set_skin_tone(emoji_skin_tone_provider());
    }
    emoji_picker_->refresh_frequents();
    emoji_picker_->set_search_query("");
    if (auto* sf = emoji_picker_->search_field())
    {
        sf->set_text("");
    }
    emoji_picker_->show_frequents_page();

    emoji_picker_->open_at(clamp_picker_rect_(anchor, EmojiPicker::kWidth, EmojiPicker::kHeight));
    emoji_picker_->set_visible(true);
    emoji_picker_visible_ = true;

    // Lock the list the reaction was asked for: the timeline or the thread.
    if (!list)
    {
        list = message_list_;
    }
    if (reaction_locked_ml_)
    {
        reaction_locked_ml_->set_hover_locked(false);
    }
    reaction_locked_ml_ = for_reaction ? list : nullptr;
    if (list)
    {
        list->set_hover_locked(for_reaction);
    }

    if (auto* sf = emoji_picker_->search_field())
    {
        sf->set_focused(true);
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::show_sticker_picker_(tk::Rect anchor)
{
    if (!sticker_picker_)
    {
        return;
    }
    emoji_picker_visible_ = false;
    if (emoji_picker_)
    {
        emoji_picker_->set_visible(false);
    }
    pending_reaction_event_id_.clear();

    sticker_picker_->refresh_packs();
    sticker_picker_->set_search_query("");
    if (auto* sf = sticker_picker_->search_field())
    {
        sf->set_text("");
    }

    sticker_picker_->open_at(
        clamp_picker_rect_(anchor, StickerPicker::kWidth, StickerPicker::kHeight));
    sticker_picker_->set_visible(true);
    sticker_picker_visible_ = true;

    if (auto* sf = sticker_picker_->search_field())
    {
        sf->set_focused(true);
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::show_receipt_popup_(MessageListView* ml, tk::Rect anchor,
                                   std::vector<tesseract::ReadReceipt> hidden)
{
    if (!receipt_popup_)
    {
        return;
    }
    emoji_picker_visible_ = false;
    sticker_picker_visible_ = false;
    if (emoji_picker_)
    {
        emoji_picker_->set_visible(false);
    }
    if (sticker_picker_)
    {
        sticker_picker_->set_visible(false);
    }
    pending_reaction_event_id_.clear();

    receipt_popup_->set_entries(std::move(hidden));
    const tk::Size sz = receipt_popup_->natural_size();
    receipt_popup_->open_at(clamp_picker_rect_(anchor, sz.w, sz.h));
    receipt_popup_->set_visible(true);
    receipt_popup_visible_ = true;

    if (ml)
    {
        ml->set_hover_locked(true);
    }
    receipt_popup_locked_ml_ = ml;

    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::focus_compose_keeping_popup_()
{
    if (!compose_bar_)
    {
        return;
    }
    // Focusing the composer would otherwise dismiss the open picker as an
    // "outside" focus change; the picker stays up while emoji are inserted.
    if (host())
    {
        host()->with_popup_kept_open(
            [this]
            {
                compose_bar_->focus();
            });
    }
    else
    {
        compose_bar_->focus();
    }
}

void RoomView::close_pickers()
{
    hide_pickers_();
}

void RoomView::hide_pickers_()
{
    const bool was_visible =
        emoji_picker_visible_ || sticker_picker_visible_ || receipt_popup_visible_;
    emoji_picker_visible_ = false;
    sticker_picker_visible_ = false;
    receipt_popup_visible_ = false;
    if (emoji_picker_)
    {
        emoji_picker_->set_visible(false);
    }
    if (sticker_picker_)
    {
        sticker_picker_->set_visible(false);
    }
    if (receipt_popup_)
    {
        receipt_popup_->set_visible(false);
    }
    if (receipt_popup_locked_ml_)
    {
        receipt_popup_locked_ml_->set_hover_locked(false);
        receipt_popup_locked_ml_ = nullptr;
    }
    pending_reaction_event_id_.clear();
    if (reaction_locked_ml_)
    {
        reaction_locked_ml_->set_hover_locked(false);
        reaction_locked_ml_ = nullptr;
    }
    if (message_list_)
    {
        message_list_->set_hover_locked(false);
    }
    if (compose_bar_)
    {
        compose_bar_->focus();
    }
    if (was_visible && repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::set_client(tesseract::Client* c)
{
    client_ = c;
    if (emoji_picker_)
    {
        emoji_picker_->set_client(c);
    }
    if (sticker_picker_)
    {
        sticker_picker_->set_client(c);
    }
    refresh_media_count_();
}

void RoomView::set_current_room_parent_spaces(std::vector<std::string> space_ids)
{
    if (emoji_picker_)
    {
        emoji_picker_->set_current_room_parent_spaces(space_ids);
    }
    if (sticker_picker_)
    {
        sticker_picker_->set_current_room_parent_spaces(std::move(space_ids));
    }
}

void RoomView::refresh_emoticon_packs()
{
    if (emoji_picker_)
    {
        emoji_picker_->refresh_emoticon_packs();
    }
}

void RoomView::refresh_stickers()
{
    if (sticker_picker_)
    {
        sticker_picker_->refresh_packs();
    }
}

void RoomView::show_emoji_picker()
{
    // Anchor where clicking the compose bar's emoji button would. The button
    // has empty bounds while hidden (e.g. recording), so fall back to the bar.
    tk::Rect anchor = compose_bar_rect();
    if (compose_bar_ && compose_bar_->emoji_button())
    {
        const tk::Rect b = compose_bar_->emoji_button()->bounds();
        if (b.w > 0.0f && b.h > 0.0f)
        {
            anchor = b;
        }
    }
    show_emoji_picker_(anchor, /*for_reaction=*/false, {});
}

// ── Providers ─────────────────────────────────────────────────────────────

void RoomView::set_avatar_provider(MessageListView::ImageProvider p)
{
    stored_avatar_provider_ = p;
    // The same provider goes to the header (room avatar), the panels, the
    // thread view (if already open), and the message list (per-sender avatars).
    // Copy to all except the last recipient; move into the last one.
    if (header_)
    {
        header_->set_avatar_provider(p);
    }
    if (room_info_panel_)
    {
        room_info_panel_->set_avatar_provider(p);
    }
    if (power_level_dialog_)
    {
        power_level_dialog_->set_avatar_provider(p);
    }
    if (room_settings_view_)
    {
        room_settings_view_->set_avatar_provider(p);
    }
    if (receipt_popup_)
    {
        receipt_popup_->set_image_provider(p);
    }
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_avatar_provider(p);
        });
}

void RoomView::set_image_provider(MessageListView::MediaImageProvider p)
{
    stored_image_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_image_provider(stored_image_provider_);
        });
}

void RoomView::set_media_failed_provider(std::function<bool(const std::string&)> p)
{
    stored_media_failed_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_media_failed_provider(stored_media_failed_provider_);
        });
}

void RoomView::set_shortcode_provider(MessageListView::ShortcodeProvider p)
{
    stored_shortcode_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_shortcode_provider(stored_shortcode_provider_);
        });
}

void RoomView::set_preview_provider(MessageListView::PreviewProvider p)
{
    stored_preview_provider_ = std::move(p);
    for_each_message_list_(
        [&](MessageListView& ml)
        {
            ml.set_preview_provider(stored_preview_provider_);
        });
}

void RoomView::set_audio_player_factory(std::function<std::unique_ptr<tk::AudioPlayer>()> f)
{
    stored_audio_player_factory_ = std::move(f);
    for_each_message_list_(
        [&](MessageListView& ml)
        {
            if (auto player = stored_audio_player_factory_())
            {
                ml.set_audio_player(std::move(player));
            }
        });
}

void RoomView::set_voice_bytes_provider(MessageListView::VoiceBytesProvider p)
{
    stored_voice_bytes_provider_ = std::move(p);
    for_each_message_list_(
        [&](MessageListView& ml)
        {
            ml.set_voice_bytes_provider(stored_voice_bytes_provider_);
        });
}

void RoomView::set_repaint_requester(std::function<void()> f)
{
    repaint_requester_ = std::move(f);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_repaint_requester(repaint_requester_);
        });
}

void RoomView::set_post_delayed(std::function<void(int, std::function<void()>)> f)
{
    post_delayed_ = std::move(f);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_post_delayed(post_delayed_);
        });
}

void RoomView::set_confirm_provider(ConfirmProvider p)
{
    confirm_provider_ = std::move(p);
}

bool RoomView::request_confirm(ConfirmDialog::Options opts, std::function<void()> on_confirm)
{
    if (!confirm_provider_)
    {
        return false;
    }
    confirm_provider_(std::move(opts), std::move(on_confirm));
    return true;
}

void RoomView::set_export_history_provider(ExportHistoryProvider p)
{
    export_history_provider_ = std::move(p);
    if (auto* info = room_info_panel())
    {
        info->set_export_available(static_cast<bool>(export_history_provider_));
    }
}

bool RoomView::dismiss_top_panel()
{
    if (auto* pl = power_level_dialog(); pl && pl->is_open())
    {
        pl->close();
        return true;
    }
    if (auto* inv = invite_dialog(); inv && inv->is_open())
    {
        inv->close();
        return true;
    }
    if (auto* rmv = room_media_view_; rmv && rmv->is_open())
    {
        rmv->close();
        return true;
    }
    if (room_search_open())
    {
        close_room_search();
        return true;
    }
    // Panels that have no keyboard dismissal of their own. Escape closes them
    // the same way their close buttons do.

    if (auto* p = room_settings_view(); p && p->is_open())
    {
        p->close();
        return true;
    }
    if (auto* p = user_profile_panel(); p && p->is_open())
    {
        p->close();
        return true;
    }
    if (auto* p = knock_requests_panel(); p && p->is_open())
    {
        p->close();
        return true;
    }
    if (auto* p = room_info_panel(); p && p->is_open())
    {
        p->close();
        return true;
    }
    if (auto* p = call_lobby(); p && p->is_open())
    {
        p->close();
        return true;
    }
    return false;
}

bool RoomView::is_overlay_open() const
{
    return (room_settings_view_ && room_settings_view_->is_open()) ||
           (room_info_panel_ && room_info_panel_->is_open()) ||
           (user_profile_panel_ && user_profile_panel_->is_open()) ||
           (room_media_view_ && room_media_view_->is_open()) ||
           (invite_dialog_ && invite_dialog_->is_open()) ||
           (power_level_dialog_ && power_level_dialog_->is_open()) ||
           (call_lobby_ && call_lobby_->is_open());
}

RoomSearchBar* RoomView::room_search_bar() const
{
    return room_search_bar_;
}

void RoomView::open_room_search()
{
    if (!has_room_ || !room_search_bar_)
    {
        return;
    }
    room_search_bar_->set_visible(true);
    room_search_bar_->open();
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomView::close_room_search()
{
    if (!room_search_bar_ || !room_search_bar_->is_open())
    {
        return;
    }
    room_search_bar_->close();
    room_search_bar_->set_visible(false);
    if (message_list_)
    {
        message_list_->clear_search_matches();
        message_list_->set_highlighted_event({});
    }
    if (on_room_search_closed)
    {
        on_room_search_closed();
    }
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomView::set_call_banner(const std::string& room_id, const std::string& call_intent,
                               std::vector<CallBanner::Member> members, bool join_enabled)
{
    if (!call_banner_)
    {
        return;
    }

    const bool was_visible = call_banner_->visible();
    call_banner_->set_call(
        call_intent, std::move(members),
        [this, room_id]
        {
            if (on_start_call)
            {
                on_start_call(room_id, "call#default", CallType::Video);
            }
        },
        join_enabled);

    // The height only changes when the banner appears; member/avatar changes
    // just need a repaint, which the caller's data path already triggers.
    if (!was_visible && on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomView::clear_call_banner()
{
    if (!call_banner_ || !call_banner_->own_visible())
    {
        return;
    }
    call_banner_->clear();
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

void RoomView::set_call_banner_decline(std::function<void()> on_decline)
{
    if (!call_banner_)
    {
        return;
    }
    // The button changes the banner's layout, which only a relayout applies.
    if (call_banner_->set_decline(std::move(on_decline)) && on_layout_changed)
    {
        on_layout_changed();
    }
}

bool RoomView::call_banner_decline_visible() const
{
    return call_banner_ && call_banner_->visible() && call_banner_->decline_visible();
}

void RoomView::set_call_banner_avatar_provider(CallBanner::AvatarProvider p)
{
    if (call_banner_)
    {
        call_banner_->set_avatar_provider(std::move(p));
    }
}

bool RoomView::call_banner_visible() const
{
    return call_banner_ && call_banner_->visible();
}

bool RoomView::identity_warning_shown() const
{
    return identity_banner_ && identity_banner_->has_warning();
}

void RoomView::set_identity_warnings(std::vector<tesseract::IdentityWarning> warnings)
{
    if (!identity_banner_)
    {
        return;
    }
    // has_warning(), not visible(): the latter is false while RoomView itself
    // is hidden, and skipping the clear then would resurface a stale warning.
    if (!identity_banner_->has_warning() && warnings.empty())
    {
        return;
    }
    identity_banner_->set_warnings(std::move(warnings));
    // Relayout (and repaint): the strip's height or its text changed.
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

views::CallOverlayWidget*
RoomView::mount_call_panel(views::CallOverlayWidget::Mode initial_mode, PostDelayedFn post_delayed,
                           std::function<void()> repaint_requester,
                           std::function<const tk::Image*(const std::string&)> avatar_provider,
                           std::function<std::string(const std::string&)> display_name_provider)
{
    if (call_panel_)
    {
        unmount_call_panel();
    }
    auto w = tk::create_widget<views::CallOverlayWidget>(this);
    w->set_post_delayed(std::move(post_delayed));
    w->set_repaint_requester(std::move(repaint_requester));
    w->set_avatar_provider(std::move(avatar_provider));
    w->set_display_name_provider(std::move(display_name_provider));
    w->set_mode(initial_mode);
    call_panel_ = add_child(std::move(w));
    return call_panel_;
}

void RoomView::unmount_call_panel()
{
    if (!call_panel_)
    {
        return;
    }
    call_panel_->stop_timer();
    remove_child(call_panel_);
    call_panel_ = nullptr;
}

bool RoomView::room_search_open() const
{
    return room_search_bar_ && room_search_bar_->is_open();
}

void RoomView::set_video_player_factory(MessageListView::VideoPlayerFactory f)
{
    stored_video_player_factory_ = std::move(f);
    for_each_message_list_(
        [&](MessageListView& ml)
        {
            ml.set_video_player_factory(stored_video_player_factory_);
        });
}

void RoomView::set_video_fetch_provider(MessageListView::VideoFetchProvider f)
{
    stored_video_fetch_provider_ = std::move(f);
    for_each_message_list_(
        [&](MessageListView& ml)
        {
            ml.set_video_fetch_provider(stored_video_fetch_provider_);
        });
}

void RoomView::set_mention_avatar_provider(MessageListView::MentionAvatarProvider p)
{
    stored_mention_avatar_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_mention_avatar_provider(stored_mention_avatar_provider_);
        });
}

void RoomView::set_mention_name_provider(MessageListView::MentionNameProvider p)
{
    stored_mention_name_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_mention_name_provider(stored_mention_name_provider_);
        });
}

void RoomView::set_mention_room_name_provider(MessageListView::MentionRoomNameProvider p)
{
    stored_mention_room_name_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_mention_room_name_provider(stored_mention_room_name_provider_);
        });
}

void RoomView::set_mention_room_avatar_provider(MessageListView::MentionRoomAvatarProvider p)
{
    stored_mention_room_avatar_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_mention_room_avatar_provider(stored_mention_room_avatar_provider_);
        });
}

void RoomView::set_room_avatar_provider(MessageListView::RoomAvatarProvider p)
{
    stored_room_avatar_provider_ = std::move(p);
    for_each_drawing_list_(
        [&](MessageListView& ml)
        {
            ml.set_room_avatar_provider(stored_room_avatar_provider_);
        });
}

void RoomView::add_message_list_setup(std::function<void(MessageListView&)> setup)
{
    message_list_setups_.push_back(setup);
    for_each_message_list_(setup);
}

void RoomView::apply_stored_message_list_providers_(MessageListView& ml)
{
    for (const auto& setup : message_list_setups_)
    {
        setup(ml);
    }
    if (stored_avatar_provider_)
    {
        ml.set_avatar_provider(stored_avatar_provider_);
    }
    if (stored_image_provider_)
    {
        ml.set_image_provider(stored_image_provider_);
    }
    if (stored_media_failed_provider_)
    {
        ml.set_media_failed_provider(stored_media_failed_provider_);
    }
    if (stored_shortcode_provider_)
    {
        ml.set_shortcode_provider(stored_shortcode_provider_);
    }
    if (stored_preview_provider_)
    {
        ml.set_preview_provider(stored_preview_provider_);
    }
    if (stored_voice_bytes_provider_)
    {
        ml.set_voice_bytes_provider(stored_voice_bytes_provider_);
    }
    if (stored_audio_player_factory_)
    {
        if (auto player = stored_audio_player_factory_())
        {
            ml.set_audio_player(std::move(player));
        }
    }
    if (stored_video_player_factory_)
    {
        ml.set_video_player_factory(stored_video_player_factory_);
    }
    if (stored_video_fetch_provider_)
    {
        ml.set_video_fetch_provider(stored_video_fetch_provider_);
    }
    if (stored_mention_avatar_provider_)
    {
        ml.set_mention_avatar_provider(stored_mention_avatar_provider_);
    }
    if (stored_mention_name_provider_)
    {
        ml.set_mention_name_provider(stored_mention_name_provider_);
    }
    if (stored_mention_room_name_provider_)
    {
        ml.set_mention_room_name_provider(stored_mention_room_name_provider_);
    }
    if (stored_mention_room_avatar_provider_)
    {
        ml.set_mention_room_avatar_provider(stored_mention_room_avatar_provider_);
    }
    if (stored_room_avatar_provider_)
    {
        ml.set_room_avatar_provider(stored_room_avatar_provider_);
    }
    if (repaint_requester_)
    {
        ml.set_repaint_requester(repaint_requester_);
    }
    // Without this the room-switch gate armed by each thread reset has no
    // timeout fallback, so one unresolved dependency holds the thread list
    // invisible forever.
    if (post_delayed_)
    {
        ml.set_post_delayed(post_delayed_);
    }
}

// ── Historical-mode helpers ────────────────────────────────────────────────

void RoomView::set_historical_mode(bool historical)
{
    if (message_list_)
    {
        message_list_->set_historical_mode(historical);
    }
}

void RoomView::set_paginating(bool paginating)
{
    if (message_list_)
    {
        message_list_->set_paginating(paginating);
    }
}

void RoomView::set_message_list_relayout_suppressed(bool suppressed)
{
    if (message_list_)
    {
        message_list_->set_relayout_suppressed(suppressed);
    }
}

void RoomView::set_message_list_video_suspended(bool suspended)
{
    if (message_list_)
    {
        message_list_->set_video_playback_suspended(suspended);
    }
}

void RoomView::advance_video_generation()
{
    if (message_list_)
    {
        message_list_->advance_video_generation();
    }
}

void RoomView::sweep_video_players(unsigned keep_generations, std::chrono::milliseconds retired_ttl)
{
    if (message_list_)
    {
        message_list_->sweep_video_players(keep_generations, retired_ttl);
    }
}

void RoomView::release_idle_video_players(std::chrono::milliseconds retired_ttl)
{
    if (message_list_)
    {
        message_list_->release_idle_video_players(retired_ttl);
    }
}

std::size_t RoomView::video_memory_bytes() const
{
    return message_list_ ? message_list_->video_memory_bytes() : 0;
}

bool RoomView::scroll_to_event_id(const std::string& id)
{
    return message_list_ && message_list_->scroll_to_event_id(id);
}

// ── Room / message state ───────────────────────────────────────────────────

void RoomView::topic_save_failed(const std::string& attempted)
{
    // Unless a room update has replaced the optimistic topic since.
    if (header_ && current_room_info_.id == topic_before_save_.id &&
        current_room_info_.topic == attempted)
    {
        current_room_info_.topic = topic_before_save_.topic;
        current_room_info_.topic_html = topic_before_save_.topic_html;
        header_->set_room(current_room_info_);
    }
    if (room_info_panel_)
    {
        room_info_panel_->topic_save_failed(attempted);
    }
}

void RoomView::set_room(const tesseract::RoomInfo& info)
{
    if (host())
    {
        host()->set_file_target_provider(
            [weak = weak_self<RoomView>()]
            {
                auto self = weak.lock();
                return self ? self->file_target_() : tk::FileTarget{};
            });
    }

    // The lobby is a pre-join step for the specific room it was opened for
    // — compared against its own room_id() rather than gated on
    // room_changed below, since set_room() can otherwise be re-entered for
    // the same room (e.g. a rooms-list refresh) while the lobby is up, and
    // gating on room_changed alone would close it right after it opens.
    // Switching to a different room abandons it, exactly like Cancel.
    if (call_lobby_ && call_lobby_->is_open() && call_lobby_->room_id() != info.id)
    {
        if (call_lobby_->on_cancel)
        {
            call_lobby_->on_cancel();
        }
        call_lobby_->close();
    }

    const bool room_changed = info.id != current_room_info_.id;
    if (room_changed)
    {
        if (room_info_panel_)
        {
            room_info_panel_->close();
        }
        if (room_settings_view_)
        {
            room_settings_view_->close();
        }
        if (knock_requests_panel_ && knock_requests_panel_->is_open())
        {
            knock_requests_panel_->close();
            if (on_knock_requests_closed)
            {
                on_knock_requests_closed();
            }
        }
        if (user_profile_panel_)
        {
            user_profile_panel_->close();
        }
        if (room_media_view_ && room_media_view_->is_open())
        {
            room_media_view_->close();
        }
        if (invite_dialog_ && invite_dialog_->is_open())
        {
            invite_dialog_->close();
        }
        if (power_level_dialog_ && power_level_dialog_->is_open())
        {
            power_level_dialog_->close();
        }
        close_room_search();
        // The action-pill "more" submenu and the call-type popup are backdrop
        // overlays that only close via their own click-outside handling
        // (on_dismissed); without this they stay open across a room switch
        // until the user happens to click in the new room's timeline. Run
        // the same cleanup on_dismissed does rather than a bare close() so
        // hover-locked rows aren't left stuck.
        if (overflow_menu_ && overflow_menu_->is_open() && overflow_menu_->on_dismissed)
        {
            overflow_menu_->on_dismissed();
        }
        if (call_popup_ && call_popup_->is_open() && call_popup_->on_dismissed)
        {
            call_popup_->on_dismissed();
        }
        // A picker left open across a room switch would show the wrong
        // room's emoticon/sticker packs — not part of DatePickerView's
        // precedent (RoomHeader::set_room doesn't close it either), but
        // clearly correct here.
        if (header_overflow_menu_ && header_overflow_menu_->is_open())
        {
            header_overflow_menu_->close();
        }
        if (emoji_picker_visible_ || sticker_picker_visible_ || receipt_popup_visible_)
        {
            hide_pickers_();
        }
    }
    else if (room_info_panel_ && room_info_panel_->is_open())
    {
        room_info_panel_->refresh_info(info);
    }
    // A same-room update reaches an open settings form too, so an untouched
    // field follows the server instead of being saved back over it.
    if (!room_changed && room_settings_view_ && room_settings_view_->is_open())
    {
        room_settings_view_->refresh_room_info(info);
    }
    has_room_ = true;
    current_room_info_ = info;
    if (message_list_)
    {
        message_list_->set_room_language(info.language);
        message_list_->set_predecessor_available(!info.predecessor_room_id.empty());
    }
    // An upgraded room is read-only history: the strip points at its successor.
    const bool replaced = !info.successor_room_id.empty();
    if (replaced_banner_)
    {
        const bool was_shown = replaced_banner_->own_visible();
        replaced_banner_->set_successor_joined(info.successor_joined);
        replaced_banner_->set_visible(replaced);
        if (was_shown != replaced && on_layout_changed)
        {
            on_layout_changed();
        }
    }
    if (emoji_picker_)
    {
        emoji_picker_->set_current_room_id(info.id);
        // A bridge drops custom emoticons (reactions and inline images).
        const bool allowed = !info.is_bridged || info.bridge_overridden;
        emoji_picker_->set_custom_emoticons_allowed(allowed);
        emoji_picker_->refresh_emoticon_packs();
        // An open picker rebuilds its pack tabs and search results in place.
        if (emoji_picker_visible_ && repaint_requester_)
        {
            repaint_requester_();
        }
    }
    if (sticker_picker_)
    {
        sticker_picker_->set_current_room_id(info.id);
    }
    if (on_room_avatar_needed)
    {
        on_room_avatar_needed(info);
    }
    // Prefetch members on room change so mention pills (avatar) and mention
    // clicks (display name + avatar) resolve without first opening the
    // room-info panel. Lives here so every shell gets it for free.
    if (room_changed && on_fetch_room_members)
    {
        on_fetch_room_members(info.id);
    }
    if (header_)
    {
        header_->set_room(info);
        header_->set_show_search_btn(true);
    }
    if (compose_bar_)
    {
        compose_bar_->set_enabled(!replaced);
        compose_bar_->set_room_name(info.name.empty() ? info.id : info.name);
        // Default-focus policy: composing is the primary activity in a chat
        // client, so a genuine room switch (not a same-room metadata
        // refresh — see the else-if above) should land the user in the
        // compose box, ready to type, without them needing to click first.
        // The text area may still be hidden from the earlier "no room
        // active" layout (MainAppWidget::arrange() force-hides it), and
        // Host::request_focus() requires visible_in_tree() — show it first;
        // the next arrange() re-shows/repositions it.
        if (room_changed && !replaced)
        {
            if (auto* ta = compose_bar_->text_area())
            {
                ta->set_visible(true);
            }
            compose_bar_->focus();
        }
    }
}

void RoomView::close_call_lobby_()
{
    if (!call_lobby_ || !call_lobby_->is_open())
    {
        return;
    }
    if (call_lobby_->on_cancel)
    {
        call_lobby_->on_cancel();
    }
    call_lobby_->close();
}

void RoomView::clear_room()
{
    has_room_ = false;
    if (message_list_)
    {
        message_list_->set_room_language({});
        message_list_->set_predecessor_available(false);
    }
    if (replaced_banner_)
    {
        replaced_banner_->set_visible(false);
    }
    close_call_lobby_();
    close_room_search();
    // Left open they would still take clicks, unseen. The knock panel first:
    // closing it brings the info panel back.
    if (knock_requests_panel_ && knock_requests_panel_->is_open())
    {
        knock_requests_panel_->close();
    }
    if (room_settings_view_ && room_settings_view_->is_open())
    {
        room_settings_view_->close();
    }
    if (room_media_view_ && room_media_view_->is_open())
    {
        room_media_view_->close();
    }
    if (invite_dialog_ && invite_dialog_->is_open())
    {
        invite_dialog_->close();
    }
    if (power_level_dialog_ && power_level_dialog_->is_open())
    {
        power_level_dialog_->close();
    }
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        user_profile_panel_->close();
    }
    if (room_info_panel_ && room_info_panel_->is_open())
    {
        room_info_panel_->close();
    }
    current_room_info_ = {}; // the next set_room() is a room change again
    if (compose_bar_)
    {
        compose_bar_->set_enabled(false);
    }
    // Drop any pinned-events state from the previous room so it can't bleed
    // into the next set_room() before refresh_pinned_for_current_room_ runs
    // (e.g. account switch → onRoomSelected fast-path skips tab_select_room).
    set_pinned({});
    if (on_room_cleared)
    {
        on_room_cleared();
    }
}

void RoomView::set_messages(std::vector<MessageRowData> msgs, bool room_switch)
{
    if (message_list_)
    {
        message_list_->set_messages(std::move(msgs), room_switch);
    }
    refresh_media_count_();
}

void RoomView::insert_message(std::size_t index, MessageRowData msg)
{
    if (message_list_)
    {
        message_list_->insert_message(index, std::move(msg));
    }
    refresh_media_count_();
}

void RoomView::update_message(std::size_t index, MessageRowData msg)
{
    if (message_list_)
    {
        message_list_->update_message(index, std::move(msg));
    }
    refresh_media_count_();
}

void RoomView::remove_message(std::size_t index)
{
    if (message_list_)
    {
        message_list_->remove_message(index);
    }
    refresh_media_count_();
}

void RoomView::append_message(MessageRowData msg)
{
    if (message_list_)
    {
        message_list_->append_message(std::move(msg));
    }
    refresh_media_count_();
}

void RoomView::prepend_messages(std::vector<MessageRowData> rows)
{
    if (message_list_)
    {
        message_list_->prepend_messages(std::move(rows));
    }
    refresh_media_count_();
}

void RoomView::append_messages(std::vector<MessageRowData> rows)
{
    if (message_list_)
    {
        message_list_->append_messages(std::move(rows));
    }
    refresh_media_count_();
}

void RoomView::notify_image_ready(const std::string& url)
{
    if (message_list_)
    {
        message_list_->notify_image_ready(url);
    }
    if (thread_view_ && thread_view_->visible())
    {
        if (auto* ml = thread_view_->message_list())
        {
            ml->notify_image_ready(url);
        }
    }
}

void RoomView::notify_media_failed(const std::string& url)
{
    if (message_list_)
    {
        message_list_->notify_media_failed(url);
    }
    if (thread_view_ && thread_view_->visible())
    {
        if (auto* ml = thread_view_->message_list())
        {
            ml->notify_media_failed(url);
        }
    }
}

void RoomView::notify_url_preview_ready(const std::string& url)
{
    if (message_list_)
    {
        message_list_->notify_url_preview_ready(url);
    }
    if (thread_view_ && thread_view_->visible())
    {
        if (auto* ml = thread_view_->message_list())
        {
            ml->notify_url_preview_ready(url);
        }
    }
}

void RoomView::notify_reply_ready(const std::string& event_id)
{
    if (message_list_)
    {
        message_list_->notify_reply_ready(event_id);
    }
    if (thread_view_ && thread_view_->visible())
    {
        if (auto* ml = thread_view_->message_list())
        {
            ml->notify_reply_ready(event_id);
        }
    }
}

void RoomView::set_typing_text(std::string text)
{
    // The typing indicator is now a synthetic trailing row inside the
    // message list, so it scrolls with the timeline and is hidden when
    // the user scrolls up.
    if (message_list_)
    {
        message_list_->set_typing_text(std::move(text));
    }
}

// ── Compose integration ────────────────────────────────────────────────────

void RoomView::set_text_area_natural_height(float h)
{
    if (compose_bar_)
    {
        compose_bar_->set_text_area_natural_height(h);
    }
}

ComposeBar::PreviewContext RoomView::composer_preview_context_() const
{
    ComposeBar::PreviewContext who =
        own_identity_provider_ ? own_identity_provider_() : ComposeBar::PreviewContext{};
    // The user's latest loaded message carries this room's name and avatar.
    if (message_list_)
    {
        const auto& rows = message_list_->messages();
        for (auto it = rows.rbegin(); it != rows.rend(); ++it)
        {
            if (it->is_own && !it->sender_name.empty() && !it->has_profile())
            {
                who.sender_id = it->sender;
                who.sender_name = it->sender_name;
                who.avatar_url = it->sender_avatar_url;
                break;
            }
        }
    }
    who.commands_apply = thread_panel_state_ != ThreadPanelState::Open;
    return who;
}

void RoomView::set_current_text(std::string text)
{
    if (compose_bar_)
    {
        compose_bar_->set_current_text(std::move(text));
    }
}

void RoomView::clear_compose_text()
{
    if (compose_bar_)
    {
        compose_bar_->set_current_text({});
    }
}

bool RoomView::edit_last_own()
{
    if (!compose_bar_ || !message_list_)
    {
        return false;
    }
    // Don't hijack Up while the user is already mid-edit or composing a
    // reply — that would silently discard their in-progress context.
    if (compose_bar_->has_editing() || compose_bar_->has_reply())
    {
        return false;
    }
    return message_list_->edit_last_own();
}

tk::Rect RoomView::compose_text_area_rect() const
{
    // No active room → brand view is shown and the compose bar is not arranged,
    // so its cached rect is stale. Return empty to tell the shell to hide the
    // native text-area overlay.
    if (!has_room_)
    {
        return {};
    }
    // text_area_rect() inside ComposeBar is computed from bounds_ (world
    // coords) so the rect is already in surface space — no offset needed.
    return compose_bar_ ? compose_bar_->text_area_rect() : tk::Rect{};
}

tk::Rect RoomView::compose_bar_rect() const
{
    // Full compose-bar bounds in surface space (used to anchor the full-width
    // GIF strip just above the bar). Empty when no room is active.
    if (!has_room_)
    {
        return {};
    }
    return compose_bar_ ? compose_bar_->bounds() : tk::Rect{};
}

// ── Panel convenience setters ─────────────────────────────────────────────

void RoomView::set_room_members(std::vector<tesseract::RoomMember> members)
{
    // Copy only when the info panel also needs the list; otherwise move it.
    if (room_info_panel_)
    {
        room_members_ = members;
        room_info_panel_->set_members(std::move(members));
    }
    else
    {
        room_members_ = std::move(members);
    }
}

tk::FileTarget RoomView::file_target_() const
{
    std::string key = account_id_provider ? account_id_provider() : std::string{};
    key += '\n' + current_room_info_.id;
    if (thread_panel_state_ == ThreadPanelState::Open)
    {
        key += '\n' + thread_panel_root_;
    }
    return {std::move(key), media_upload_limit_provider ? media_upload_limit_provider() : 0};
}

// ── Thread panel ──────────────────────────────────────────────────────────

void RoomView::set_show_threads_button(bool show)
{
    if (header_)
    {
        header_->set_show_threads_btn(show);
    }
}

void RoomView::set_thread_subscriptions(bool supported,
                                        const std::vector<tesseract::ThreadInfo>& threads)
{
    thread_subscriptions_supported_ = supported;
    // The snapshot is authoritative for the threads it lists; a thread absent
    // from it keeps whatever direct lookup recorded.
    for (const auto& t : threads)
    {
        if (t.subscribed)
        {
            followed_threads_.insert(t.root_event_id);
        }
        else
        {
            followed_threads_.erase(t.root_event_id);
        }
    }
    if (thread_list_view_)
    {
        thread_list_view_->set_subscriptions_supported(supported);
    }
    refresh_thread_follow_state_();
}

void RoomView::set_thread_followed(const std::string& root_event_id, bool followed)
{
    if (followed)
    {
        followed_threads_.insert(root_event_id);
    }
    else
    {
        followed_threads_.erase(root_event_id);
    }
    refresh_thread_follow_state_();
}

void RoomView::refresh_thread_follow_state_()
{
    if (!thread_view_)
    {
        return;
    }
    thread_view_->set_follow_state(thread_subscriptions_supported_,
                                   followed_threads_.contains(thread_panel_root_));
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::set_threads_unread(bool any_unread, bool any_mention)
{
    if (!header_)
    {
        return;
    }
    header_->set_threads_unread(any_unread, any_mention);
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::set_thread_panel(ThreadPanelState state, const std::string& root_event_id)
{
    thread_panel_state_ = state;
    thread_panel_root_ = root_event_id;

    // Lazily instantiate the child widgets the first time each panel mode
    // is requested. Once created they live for the lifetime of the
    // RoomView and toggle visibility via set_visible.
    if (state == ThreadPanelState::List && !thread_list_view_)
    {
        // create_widget (not make_unique) so the real Host propagates down
        // to ThreadListView's own children (search_field_'s native overlay
        // needs a live Host or it silently never gets created).
        auto tlv = tk::create_widget<ThreadListView>(this);
        thread_list_view_ = add_child(std::move(tlv));
        thread_list_view_->on_close = [this]
        {
            if (on_threads_button_clicked)
            {
                on_threads_button_clicked();
            }
        };
        thread_list_view_->on_thread_clicked = [this](const std::string& root)
        {
            if (on_thread_open_requested)
            {
                on_thread_open_requested(root);
            }
        };
        thread_list_view_->on_mark_all_read = [this]
        {
            if (on_mark_all_read)
            {
                on_mark_all_read();
            }
        };
        thread_list_view_->set_subscriptions_supported(thread_subscriptions_supported_);
    }
    if (state == ThreadPanelState::Open && !thread_view_)
    {
        // create_widget (not make_unique) so the real Host propagates down to
        // ThreadView's own children — its embedded MessageListView and (once
        // added) its find-in-thread RoomSearchBar's native text field need a
        // live Host or they silently never get created.
        auto tv = tk::create_widget<ThreadView>(this);
        thread_view_ = add_child(std::move(tv));
        // Forward the providers that were set before this lazy creation.
        if (auto* ml = thread_view_->message_list())
        {
            apply_stored_message_list_providers_(*ml);
            // Wire the same hover-action / media / reaction callbacks as the
            // main timeline so reply / edit / redact (and friends) work
            // inside the thread panel. Reply sends are routed through the
            // thread by the thread_panel_state_ branch in compose_bar_->on_send_reply.
            wire_message_list_callbacks_(ml);
            // Route the thread panel's read-position callback to the threaded
            // receipt path (wire_message_list_callbacks_ pointed it at the
            // unthreaded on_receipt_needed).
            ml->on_receipt_needed = [this](const std::string& event_id)
            {
                if (on_thread_receipt_needed)
                {
                    on_thread_receipt_needed(event_id);
                }
            };
            // Polls are read-only inside the thread panel for now:
            // wire_message_list_callbacks_ set the vote/end callbacks, and an
            // unset callback is what makes a poll card inert (no hit rects,
            // hover cursor or a11y actions).
            ml->on_poll_vote = nullptr;
            ml->on_poll_end_requested = nullptr;
        }
        thread_view_->on_close = [this]
        {
            if (on_thread_close_requested)
            {
                on_thread_close_requested();
            }
        };
        thread_view_->on_follow_toggled = [this](bool follow)
        {
            // Optimistic: flip locally; the shell's set_thread_followed call
            // re-queries and on_threads_updated reconciles with the server.
            set_thread_followed(thread_panel_root_, follow);
            if (on_thread_follow_toggled)
            {
                on_thread_follow_toggled(thread_panel_root_, follow);
            }
        };
        if (auto* bar = thread_view_->search_bar())
        {
            bar->on_query_changed = [this](const std::string& q)
            {
                if (on_thread_search_query)
                {
                    on_thread_search_query(q);
                }
            };
            bar->on_navigate = [this](int delta)
            {
                if (on_thread_search_navigate)
                {
                    on_thread_search_navigate(delta);
                }
            };
        }
    }

    // Toggle child visibility so the tk pointer-dispatch + paint loop
    // honours the active mode automatically.
    if (thread_view_)
    {
        thread_view_->set_visible(state == ThreadPanelState::Open);
    }
    if (state == ThreadPanelState::Open)
    {
        refresh_thread_follow_state_();
    }
    if (thread_list_view_)
    {
        thread_list_view_->set_visible(state == ThreadPanelState::List);
    }

    // Block hover + click on the main timeline whenever any thread panel
    // is open. The blocker's on_click fires on_thread_close_requested.
    const bool panel_open = state != ThreadPanelState::Closed;
    if (message_blocker_)
    {
        message_blocker_->set_visible(panel_open);
    }
    // Clear any stale hover state on the main timeline so affordances
    // from before the panel opened don't linger under the blocker.
    if (panel_open && message_list_)
    {
        message_list_->on_pointer_leave();
    }

    // Dim the main timeline whenever any thread panel is open (list or a
    // single thread), and additionally highlight the thread root when a
    // single thread is open — List mode has no single root to highlight, and
    // the scrim falls back to a plain full-rect fill when nothing matches.
    if (message_list_)
    {
        message_list_->set_dimmed(state != ThreadPanelState::Closed);
        message_list_->set_highlighted_event(state == ThreadPanelState::Open ? root_event_id
                                                                             : std::string{});
    }
    sync_side_panel_state_();

    if (on_layout_changed)
    {
        on_layout_changed();
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
    if (compose_bar_)
    {
        compose_bar_->preview_context_changed();
    }
}

// ── Pinned events ─────────────────────────────────────────────────────────

void RoomView::set_pinned(std::vector<tesseract::PinnedEvent> pins)
{
    // Always update MessageListView's id-set first so the hover Pin/Unpin
    // button reflects the correct state even before the banner exists.
    std::unordered_set<std::string> ids;
    ids.reserve(pins.size());
    for (const auto& p : pins)
    {
        ids.insert(p.event_id);
    }
    if (message_list_)
    {
        message_list_->set_pinned_event_ids(std::move(ids));
    }

    // No banner needed and none ever created → cheap exit.
    if (pins.empty() && !pinned_banner_)
    {
        return;
    }

    // Lazily create the banner the first time a non-empty pin set arrives.
    // Mirrors the thread_view_ / thread_list_view_ pattern in
    // set_thread_panel(): add_child once, toggle visibility thereafter.
    if (!pinned_banner_)
    {
        auto banner = std::make_unique<PinnedBanner>();
        pinned_banner_ = add_child(std::move(banner));
        pinned_banner_->on_jump_to = [this](const std::string& event_id)
        {
            if (!message_list_)
            {
                return;
            }
            message_list_->set_highlighted_event(event_id);
            // If the pinned event is already loaded, just scroll. Otherwise
            // route through on_scroll_to_original so the shell rebuilds the
            // timeline focused on the target via subscribe_room_at — same
            // path the reply-quote click uses for off-window events.
            if (message_list_->scroll_to_event_id(event_id))
            {
                return;
            }
            if (on_scroll_to_original)
            {
                on_scroll_to_original(event_id);
            }
        };
    }

    const bool was_visible = pinned_banner_->visible();
    const bool now_visible = !pins.empty();
    pinned_banner_->set_pins(std::move(pins));
    pinned_banner_->set_visible(now_visible);

    // Trigger a relayout if the banner appeared or disappeared — the
    // message_list_ rect depends on whether the banner consumes the row.
    if (was_visible != now_visible)
    {
        if (on_layout_changed)
        {
            on_layout_changed();
        }
    }
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void RoomView::set_can_pin(bool can_pin)
{
    if (message_list_)
    {
        message_list_->set_can_pin(can_pin);
    }
}

void RoomView::set_can_redact_others(bool can_redact_others)
{
    if (message_list_)
    {
        message_list_->set_can_redact_others(can_redact_others);
    }
}

// ── tk::Widget overrides ───────────────────────────────────────────────────

tk::Size RoomView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    // RoomView fills the entire surface it's mounted on.
    return constraints;
}

void RoomView::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;

    if (!has_room_)
    {
        if (brand_view_)
        {
            brand_view_->arrange(ctx, bounds);
        }
        return;
    }

    // Room settings replaces the header/timeline/composer entirely while
    // open — skip laying out the rest of the room content.
    if (room_settings_view_ && room_settings_view_->is_open())
    {
        room_settings_view_->arrange(ctx, bounds);
        return;
    }

    const float compose_h =
        compose_bar_ ? compose_bar_->measure(ctx, {bounds.w, bounds.h}).h : ComposeBar::kMinHeight;

    const float header_h =
        header_ ? header_->measure(ctx, {bounds.w, bounds.h}).h : RoomHeader::kHeight;
    const float header_bottom = bounds.y + header_h;
    const float compose_top = bounds.y + bounds.h - compose_h;

    // Thread panel floats on top of the main column: header, message list,
    // and compose bar always arrange at full width. The panel paints last
    // and intercepts pointer events first (children dispatch in reverse),
    // so the message list keeps its natural width — text doesn't reflow
    // when the panel toggles.
    //
    // The pinned-events banner (when visible) consumes a kBannerH-tall
    // strip at the top of the message-list area. The banner spans the
    // full bounds.w just like the message list does, so when the thread
    // panel opens it floats on top of both header + banner + list.
    float list_top = header_bottom;
    const bool banner_visible =
        pinned_banner_ && pinned_banner_->visible() && !pinned_banner_->pins().empty();
    if (banner_visible)
    {
        const float bh = PinnedBanner::kBannerH;
        pinned_banner_->arrange(ctx, {bounds.x, list_top, bounds.w, bh});
        list_top += bh;
    }

    // Incoming-call banner — occupies kBannerH between the pinned banner and
    // the search bar / message list when visible.
    if (call_banner_ && call_banner_->visible())
    {
        call_banner_->arrange(ctx, {bounds.x, list_top, bounds.w, CallBanner::kBannerH});
        list_top += CallBanner::kBannerH;
    }

    // Identity-change strip — below the call banner, same full-width strip.
    if (identity_banner_ && identity_banner_->visible())
    {
        identity_banner_->arrange(ctx,
                                  {bounds.x, list_top, bounds.w, IdentityChangeBanner::kHeight});
        list_top += IdentityChangeBanner::kHeight;
    }

    // Room-replaced strip — same full-width strip, for an upgraded room.
    if (replaced_banner_ && replaced_banner_->visible())
    {
        replaced_banner_->arrange(ctx, {bounds.x, list_top, bounds.w, RoomReplacedBanner::kHeight});
        list_top += RoomReplacedBanner::kHeight;
    }

    // Docked call panel — occupies kDockedH between banners and message list.
    // DockedExpanded collapses the message area entirely.
    if (call_panel_ && call_panel_->visible())
    {
        const auto mode = call_panel_->mode();
        if (mode == views::CallOverlayWidget::Mode::DockedExpanded)
        {
            const float panel_h = bounds.bottom() - list_top;
            call_panel_->arrange(ctx, {bounds.x, list_top, bounds.w, panel_h});
            list_top = bounds.bottom(); // collapse messages
        }
        else // Docked (220 px strip)
        {
            constexpr float kDockedH = 220.0f;
            call_panel_->arrange(ctx, {bounds.x, list_top, bounds.w, kDockedH});
            list_top += kDockedH;
        }
    }

    // In-room search bar — occupies kStripH between the header/banner and the
    // message list when open. Arranged at zero height (invisible to
    // hit-testing) when closed.
    const bool search_bar_open = room_search_bar_ && room_search_bar_->is_open();
    if (room_search_bar_)
    {
        if (search_bar_open)
        {
            room_search_bar_->arrange(ctx, {bounds.x, list_top, bounds.w, RoomSearchBar::kStripH});
            list_top += RoomSearchBar::kStripH;
        }
        else
        {
            room_search_bar_->arrange(ctx, {bounds.x, list_top, bounds.w, 0.0f});
        }
    }

    const float msg_h = std::max(0.0f, compose_top - list_top);

    if (header_)
    {
        header_->arrange(ctx, {bounds.x, bounds.y, bounds.w, header_h});
    }

    if (message_list_)
    {
        message_list_->arrange(ctx, {bounds.x, list_top, bounds.w, msg_h});
    }

    if (message_blocker_)
    {
        message_blocker_->arrange(ctx, {bounds.x, list_top, bounds.w, msg_h});
    }

    if (compose_bar_)
    {
        compose_bar_->arrange(ctx, {bounds.x, compose_top, bounds.w, compose_h});
    }

    // Right-anchored floating panel. Fixed `kThreadPanelWidth`, clamped to
    // the room bounds so narrow windows still get a sensible overlay (it
    // just covers the message list — and the pinned banner, when visible —
    // entirely). Only one of {list, view} is visible at a time. Always
    // anchored from header_bottom (not list_top) so it covers the banner
    // strip too, keeping it hidden while the thread panel is up.
    const float panel_w = std::min(kThreadPanelWidth, bounds.w);
    const float panel_x = bounds.x + bounds.w - panel_w;
    const float panel_h = std::max(0.0f, compose_top - header_bottom);
    if (thread_list_view_ && thread_panel_state_ == ThreadPanelState::List)
    {
        thread_list_view_->arrange(ctx, {panel_x, header_bottom, panel_w, panel_h});
    }
    if (thread_view_ && thread_panel_state_ == ThreadPanelState::Open)
    {
        thread_view_->arrange(ctx, {panel_x, header_bottom, panel_w, panel_h});
    }

    // Overlay panels fill the full bounds (painted on top of all other
    // children). Always arranged, even closed, so each can zero its own
    // hit-testable area — see overlay_panels_()'s doc comment.
    for (tk::Widget* panel : overlay_panels_())
    {
        if (panel)
        {
            panel->arrange(ctx, bounds);
        }
    }

    // Pre-call lobby — covers everything below the header (banners, search
    // bar, docked call panel, message list, compose bar, thread panel) but
    // deliberately not the header itself, so back/room-name/call-button stay
    // usable. Only arranged while open (unlike overlay_panels_(), its bounds
    // depend on header_h, which the lobby doesn't need to zero when closed
    // since dispatch already gates on visible()).
    if (call_lobby_ && call_lobby_->is_open())
    {
        call_lobby_->arrange(ctx,
                             {bounds.x, header_bottom, bounds.w, bounds.bottom() - header_bottom});
    }
}

// Genuine paint() override, kept intentionally (see the paint_children()-
// automation work in ui/shared/tk/widget.h): this function has an early
// return for the no-room/settings-open states, syncs the keyboard focus
// scope before painting, forces call_panel_/overlay panels to paint last
// regardless of creation order, and registers whichever emoji/sticker
// picker is open with the host afterward — none of that collapses into
// paint_before_children()/paint_after_children() or a plain
// paint_children() call, and since this function never calls
// paint_children() at all, giving call_panel_/overlay panels a z_order
// would have no effect (they're already manually sequenced below,
// independent of add_child() order).
void RoomView::paint(tk::PaintCtx& ctx)
{
    if (media_count_dirty_)
    {
        media_count_dirty_ = false;
        if (room_info_panel_ && room_info_panel_->is_open())
        {
            room_info_panel_->set_media_count(media_count_());
        }
    }
    // Scope Tab/Shift-Tab traversal to whichever overlay panel is open (if
    // any) — mirrors active_overlay_panel_()'s existing role for pointer
    // dispatch, just for keyboard focus instead. Re-synced every paint
    // rather than pushed from each panel's open()/close(), so it can't drift
    // out of sync and covers all five panels uniformly. The emoji/sticker
    // pickers and the read-receipt popup need no entry here: they're
    // register_popup()'d and report popup_scopes_focus(), which
    // Host::advance_focus_ honours on its own.
    if (ctx.host)
    {
        if (tk::Widget* o = active_overlay_panel_())
        {
            ctx.host->set_focus_scope(o);
        }
        else if (call_lobby_ && call_lobby_->is_open())
        {
            // Covers the timeline + compose bar, which stay visible() under
            // it — without a scope Tab would wander into them.
            ctx.host->set_focus_scope(call_lobby_);
        }
        else
        {
            ctx.host->clear_focus_scope();
        }
    }

    if (!has_room_)
    {
        if (brand_view_)
        {
            brand_view_->paint(ctx);
        }
        return;
    }

    if (room_settings_view_ && room_settings_view_->is_open())
    {
        room_settings_view_->paint(ctx);
        return;
    }

    // Each child paints its own background; the typing indicator now lives
    // inside the message list (synthetic trailing row), so RoomView paints
    // no strip of its own.
    if (header_)
    {
        header_->paint(ctx);
    }
    if (pinned_banner_ && pinned_banner_->visible() && !pinned_banner_->pins().empty())
    {
        pinned_banner_->paint(ctx);
    }
    if (call_banner_ && call_banner_->visible())
    {
        call_banner_->paint(ctx);
    }
    if (identity_banner_ && identity_banner_->visible())
    {
        identity_banner_->paint(ctx);
    }
    if (replaced_banner_ && replaced_banner_->visible())
    {
        replaced_banner_->paint(ctx);
    }
    if (room_search_bar_ && room_search_bar_->is_open())
    {
        room_search_bar_->paint(ctx);
    }
    if (message_list_)
    {
        message_list_->paint(ctx);
    }

    if (compose_bar_)
    {
        compose_bar_->paint(ctx);
        if (native_drag_hover_)
        {
            tk::paint_native_drag_hover_highlight(ctx, compose_bar_->bounds());
        }
    }

    // Paint call panel last so it always draws on top of both message list and
    // compose bar (critical in DockedExpanded mode where it fills the area).
    if (call_panel_ && call_panel_->visible())
    {
        call_panel_->paint(ctx);
    }

    // Right-side thread panel.
    if (thread_list_view_ && thread_panel_state_ == ThreadPanelState::List)
    {
        thread_list_view_->paint(ctx);
    }
    if (thread_view_ && thread_panel_state_ == ThreadPanelState::Open)
    {
        thread_view_->paint(ctx);
    }

    // Each of these self-gates on its own is_open()/open_ state — see
    // overlay_panels_()'s doc comment.
    for (tk::Widget* panel : overlay_panels_())
    {
        if (panel)
        {
            panel->paint(ctx);
        }
    }

    // Pre-call lobby paints last of all so it's the true topmost content
    // below the header.
    if (call_lobby_ && call_lobby_->is_open())
    {
        call_lobby_->paint(ctx);
    }

    // Register whichever picker is visible as the active popup so the host
    // routes input to it first and calls paint_overlay() on it after the
    // tree paint — mirrors RoomHeader's date-picker registration. At most
    // one is ever visible at once (show_emoji_picker_/show_sticker_picker_
    // each clear the other's flag).
    if (ctx.host)
    {
        // Register the compose bar's own toggle button as the trigger so
        // reclicking it while the picker is already open doesn't
        // dismiss-then-reopen it (see register_popup()'s doc comment).
        if (emoji_picker_visible_ && emoji_picker_)
        {
            ctx.host->register_popup(emoji_picker_.get(),
                                     compose_bar_ ? compose_bar_->emoji_button() : nullptr);
        }
        else if (sticker_picker_visible_ && sticker_picker_)
        {
            ctx.host->register_popup(sticker_picker_.get(),
                                     compose_bar_ ? compose_bar_->sticker_button() : nullptr);
        }
        else if (receipt_popup_visible_ && receipt_popup_)
        {
            // No persistent trigger widget — the "+N" pill isn't a
            // standalone widget, just a rect painted inline by
            // MessageListView.
            ctx.host->register_popup(receipt_popup_.get(), nullptr);
        }
    }
}

void RoomView::paint_overlay(tk::PaintCtx& ctx)
{
    Widget::paint_overlay(ctx);
    // None of these popups are ever a tree child, so the tree traversal
    // inside Widget::paint_overlay() never reaches them — call explicitly.
    if (emoji_picker_visible_ && emoji_picker_)
    {
        emoji_picker_->paint_overlay(ctx);
    }
    else if (sticker_picker_visible_ && sticker_picker_)
    {
        sticker_picker_->paint_overlay(ctx);
    }
    else if (receipt_popup_visible_ && receipt_popup_)
    {
        receipt_popup_->paint_overlay(ctx);
    }
}

void RoomView::on_popup_dismiss()
{
    hide_pickers_();
    // Each PopupMenu renders in its own native popup surface, not as
    // canvas-drawn content here, so a click elsewhere in the app dismisses
    // it via this path (Host::dispatch_pointer_down's "click outside the
    // registered popup" branch) rather than any bounds-based backdrop logic
    // of its own — mirrors tk::ComboBox::on_popup_dismiss().
    if (overflow_menu_ && overflow_menu_->is_open())
    {
        overflow_menu_->close();
    }
    if (call_popup_ && call_popup_->is_open())
    {
        call_popup_->close();
    }
    if (header_overflow_menu_ && header_overflow_menu_->is_open())
    {
        header_overflow_menu_->close();
    }
}

MessageListView* RoomView::selection_list_() const
{
    // A hidden list (the thread panel is hidden, not destroyed, on close) or
    // one under a modal overlay — any active focus scope it isn't part of:
    // RoomView's own panels, MainAppWidget's transient overlays — holds a
    // selection the user can't see, which a Ctrl+C must not copy.
    // An open popup (emoji/sticker picker, receipt popup, a menu) covers
    // the timeline the same way.
    if (host() && host()->popup())
    {
        return nullptr;
    }
    tk::Widget* scope = host() ? host()->focus_scope() : nullptr;
    const auto usable = [scope](MessageListView* ml)
    {
        return ml && ml->visible() && ml->has_selection() && (!scope || scope->is_ancestor_of(ml));
    };
    if (usable(message_list_))
    {
        return message_list_;
    }
    MessageListView* thread_ml = thread_view_ ? thread_view_->message_list() : nullptr;
    if (usable(thread_ml))
    {
        return thread_ml;
    }
    return nullptr;
}

bool RoomView::has_active_selection() const
{
    return selection_list_() != nullptr;
}

bool RoomView::copy_active_selection()
{
    MessageListView* target = selection_list_();
    if (!target)
    {
        return false;
    }
    target->copy_selection();
    return true;
}

bool RoomView::has_context_link() const
{
    MessageListView* thread_ml = thread_view_ ? thread_view_->message_list() : nullptr;
    return (message_list_ && message_list_->has_context_link()) ||
           (thread_ml && thread_ml->has_context_link());
}

std::string RoomView::copy_menu_label() const
{
    return has_context_link() && !has_active_selection() ? tk::tr("Copy link") : tk::tr("Copy");
}

bool RoomView::copy_context_menu_target()
{
    if (copy_active_selection())
    {
        return true;
    }
    MessageListView* thread_ml = thread_view_ ? thread_view_->message_list() : nullptr;
    return (message_list_ && message_list_->copy_context_link()) ||
           (thread_ml && thread_ml->copy_context_link());
}

bool RoomView::on_key_down(const tk::KeyEvent& event)
{
    if (matches(ShortcutId::CopyMessage, event))
    {
        if (copy_active_selection())
        {
            return true;
        }
        // No text selection anywhere: copy the keyboard-focused timeline's
        // cursor message (no-op unless that list has focus).
        MessageListView* thread_ml = thread_view_ ? thread_view_->message_list() : nullptr;
        return (message_list_ && message_list_->copy_keyboard_cursor_message()) ||
               (thread_ml && thread_ml->copy_keyboard_cursor_message());
    }
    return false;
}

void RoomView::on_theme_changed(const tk::Theme& t)
{
    if (emoji_picker_)
    {
        emoji_picker_->apply_theme(t);
    }
    if (sticker_picker_)
    {
        sticker_picker_->apply_theme(t);
    }
    if (receipt_popup_)
    {
        receipt_popup_->apply_theme(t);
    }
}

std::array<tk::Widget*, 9> RoomView::overlay_panels_() const
{
    return {room_info_panel_,      user_profile_panel_, overflow_menu_,
            call_popup_,           room_media_view_,    header_overflow_menu_,
            knock_requests_panel_, invite_dialog_,      power_level_dialog_};
}

// ── Pointer/hit-test routing ────────────────────────────────────────────────
//
// Of the overlay_panels_(), only room_info_panel_/user_profile_panel_/
// room_media_view_ are arranged at the full RoomView bounds and consume
// backdrop clicks — active_overlay_panel_() delegates to whichever is open so
// it both blocks pass-through to the widgets it covers (pinned banner, thread
// panel) and still lets the panel's own children (avatar, member rows,
// buttons) work. The 3 PopupMenus are excluded from that routing (see
// active_overlay_panel_()'s own doc comment) since they no longer have any
// hit-testable content in this tree at all. When no routable panel is open we
// fall through to the base traversal, leaving normal dispatch intact.

tk::Widget* RoomView::active_overlay_panel_() const
{
    // Mutually exclusive in practice (show_room_info / show_room_settings /
    // show_user_profile all close each other, and RoomInfoPanel closes
    // itself before firing on_media_view_requested); prefer the one painted
    // last if more than one is somehow open — the reverse of
    // overlay_panels_()'s paint order, plus room_settings_view_ (which
    // isn't in that list — see its own doc comment).
    //
    // overflow_menu_/call_popup_/header_overflow_menu_ are deliberately NOT
    // here: each renders in its own native popup surface now (see
    // PopupMenu's own doc comment) and has no hit-testable content left in
    // this tree at all — routing input to it here would swallow every click/
    // hover/right-click in RoomView while one is open instead of just
    // dismissing it. Host::register_popup()'s click-anywhere-dismiss (see
    // on_popup_dismiss()) is what closes them now, independent of this path.
    if (power_level_dialog_ && power_level_dialog_->is_open())
    {
        return power_level_dialog_;
    }
    if (invite_dialog_ && invite_dialog_->is_open())
    {
        return invite_dialog_;
    }
    if (room_media_view_ && room_media_view_->is_open())
    {
        return room_media_view_;
    }
    if (room_settings_view_ && room_settings_view_->is_open())
    {
        return room_settings_view_;
    }
    if (knock_requests_panel_ && knock_requests_panel_->is_open())
    {
        return knock_requests_panel_;
    }
    if (user_profile_panel_ && user_profile_panel_->is_open())
    {
        return user_profile_panel_;
    }
    if (room_info_panel_ && room_info_panel_->is_open())
    {
        return room_info_panel_;
    }
    return nullptr;
}

tk::Widget* RoomView::hit_test(tk::Point world)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->hit_test(world);
    }
    return tk::Widget::hit_test(world);
}

tk::Widget* RoomView::dispatch_pointer_down(tk::Point world)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->dispatch_pointer_down(world);
    }
    if (tk::Widget* hit = tk::Widget::dispatch_pointer_down(world))
    {
        return hit;
    }
    // Nothing in the room claimed the click (blank timeline/header space,
    // gaps between rows, etc.) and it's genuinely within our own bounds —
    // redirect it to the compose box rather than losing focus to nothing,
    // matching the "click anywhere, just start typing" chat-app
    // convention. text_area() is itself focusable() (already gates on
    // enabled_) and has a no-op on_pointer_up, so handing it back here is
    // exactly as if the click had landed on it directly — Host's own
    // existing post-dispatch request_focus(pressed) does the rest.
    if (has_room_ && contains_world(world) && compose_bar_)
    {
        return compose_bar_->text_area();
    }
    return nullptr;
}

tk::Widget* RoomView::dispatch_pointer_move(tk::Point world, bool* dirty)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->dispatch_pointer_move(world, dirty);
    }
    return tk::Widget::dispatch_pointer_move(world, dirty);
}

tk::Widget* RoomView::dispatch_right_click(tk::Point world)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->dispatch_right_click(world);
    }
    return tk::Widget::dispatch_right_click(world);
}

bool RoomView::dispatch_wheel(tk::Point world, float dx, float dy, bool is_touchpad)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->dispatch_wheel(world, dx, dy, is_touchpad);
    }
    return tk::Widget::dispatch_wheel(world, dx, dy, is_touchpad);
}

tk::Widget* RoomView::dispatch_file_drop(tk::Point world, tk::FileDropPayload& payload)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->dispatch_file_drop(world, payload);
    }
    return tk::Widget::dispatch_file_drop(world, payload);
}

bool RoomView::on_file_drop(tk::Point /*local*/, tk::FileDropPayload& payload)
{
    if (!compose_bar_ || !compose_bar_->enabled())
    {
        return false;
    }
    const std::uint64_t limit = media_upload_limit_provider ? media_upload_limit_provider() : 0;
    auto outcome = route_file_drop_to_compose_bar(
        *compose_bar_, std::move(payload.bytes), std::move(payload.mime),
        std::move(payload.filename), limit, media_info_extractor);
    if (on_file_drop_outcome)
    {
        on_file_drop_outcome(outcome);
    }
    return outcome == FileDropOutcome::Accepted;
}

tk::Widget* RoomView::dispatch_native_drag_hover(tk::Point world)
{
    if (tk::Widget* o = active_overlay_panel_())
    {
        return o->dispatch_native_drag_hover(world);
    }
    return tk::Widget::dispatch_native_drag_hover(world);
}

bool RoomView::on_native_drag_hover(tk::Point /*local*/)
{
    if (!compose_bar_ || !compose_bar_->enabled())
    {
        return false;
    }
    native_drag_hover_ = true;
    return true;
}

void RoomView::on_native_drag_leave()
{
    native_drag_hover_ = false;
}

} // namespace tesseract::views
