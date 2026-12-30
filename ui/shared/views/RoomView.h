#pragma once

// Shared room-chat view. Owns and lays out three child widgets:
//   1. RoomHeader  — 60 px strip (avatar, name, topic)
//   2. MessageListView — flex middle area (scrollable message log)
//   3. ComposeBar  — dynamic-height bottom strip (text input + attachments)
//
// A 20 px typing-indicator strip sits between the message list and compose
// bar; it is painted directly (no child widget) and always reserves its
// space even when empty.
//
// The shell mounts this widget as the root of a single tk::Surface. The
// shell is responsible for all NativeTextArea state (set_text,
// insert_at_cursor, set_focused) and calls set_text_area_natural_height /
// set_current_text to feed changes back in.
//
// Internal wiring (reply → compose, edit → compose, compose sends) is done
// inside the constructor so the shell only wires SDK-touching callbacks.

#include "BrandView.h"
#include "ComposeBar.h"
#include "ComposerPreviewPanel.h"
#include "ConfirmDialog.h"
#include "EmojiPicker.h"
#include "MessageListView.h"
#include "PinnedBanner.h"
#include "PopupMenu.h"
#include "ReceiptGridPopup.h"
#include "RoomHeader.h"
#include "RoomInfoPanel.h"
#include "KnockRequestsPanel.h"
#include "InviteDialog.h"
#include "PowerLevelDialog.h"
#include "RoomMediaView.h"
#include "RoomSearchBar.h"
#include "RoomSettingsView.h"
#include "StickerPicker.h"
#include "ThreadListView.h"
#include "ThreadView.h"
#include "UserProfilePanel.h"
#include "media_drop.h"
#include "CallOverlayWidget.h"
#include "CallBanner.h"
#include "IdentityChangeBanner.h"
#include "RoomReplacedBanner.h"
#include "CallLobbyView.h"

#include "tk/audio.h"
#include "tk/widget.h"

#include <tesseract/types.h>

#include <array>
#include <unordered_set>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tesseract
{
class Client;
}

namespace tesseract::views
{

class RoomView : public tk::Widget
{
protected:
    // host() is nullable: when null, room_settings_view_'s name field is
    // simply not constructed — lets tests that don't care about the native
    // field default-construct without a Host.
    RoomView();
    TK_WIDGET_FACTORY_FRIEND(RoomView)

public:
    ~RoomView() override = default;

    // ── Providers (forwarded to MessageListView / RoomHeader) ────────────

    void set_avatar_provider(MessageListView::ImageProvider p);
    void set_image_provider(MessageListView::MediaImageProvider p);
    void set_media_failed_provider(std::function<bool(const std::string&)> p);
    void set_shortcode_provider(MessageListView::ShortcodeProvider p);
    void set_preview_provider(MessageListView::PreviewProvider p);
    // Called once per message list (the main timeline and the thread panel
    // each own their player), so both lists can play voice messages.
    void set_audio_player_factory(std::function<std::unique_ptr<tk::AudioPlayer>()> f);
    void set_voice_bytes_provider(MessageListView::VoiceBytesProvider p);
    void set_repaint_requester(std::function<void()> f);
    void set_post_delayed(std::function<void(int, std::function<void()>)> f);
    void set_video_player_factory(MessageListView::VideoPlayerFactory f);
    void set_video_fetch_provider(MessageListView::VideoFetchProvider f);
    // Mention-pill resolvers (see the MessageListView setters of the same
    // names). Like every provider above they reach both the main timeline and
    // the thread panel's list, so a pill looks the same in either.
    void set_mention_avatar_provider(MessageListView::MentionAvatarProvider p);
    void set_mention_name_provider(MessageListView::MentionNameProvider p);
    void set_mention_room_name_provider(MessageListView::MentionRoomNameProvider p);
    void set_mention_room_avatar_provider(MessageListView::MentionRoomAvatarProvider p);
    void set_room_avatar_provider(MessageListView::RoomAvatarProvider p);
    // Anything else an owner configures on a message list (callbacks, gating
    // predicates, ...). `setup` runs now on the main timeline's list, and on
    // the thread panel's list whenever that is created, so the two always have
    // the same capabilities. Set message-list state here, never directly on
    // message_list(). The list is passed in: capture nothing list-specific.
    void add_message_list_setup(std::function<void(MessageListView&)> setup);

    // Closure that opens a confirmation dialog with the given options. Set by
    // MainAppWidget to route through its shared ConfirmDialog overlay; if
    // unset, destructive callbacks fire directly without confirmation.
    using ConfirmProvider = std::function<void(ConfirmDialog::Options, std::function<void()>)>;
    void set_confirm_provider(ConfirmProvider p);
    // Opens the shared confirmation dialog. Returns false (nothing shown,
    // `on_confirm` never runs) when no provider is installed.
    bool request_confirm(ConfirmDialog::Options opts, std::function<void()> on_confirm);

    // Closure that opens the shared history-export overlay for a room. Set
    // by MainAppWidget to route through its ExportHistoryDialog; unset
    // means the "Export History" button in the room-info panel is a no-op.
    using ExportHistoryProvider =
        std::function<void(std::string room_id, std::string room_display_name)>;
    void set_export_history_provider(ExportHistoryProvider p);

    // ── Room / message state ─────────────────────────────────────────────

    // Update room header and enable the compose bar. Must be called when the
    // user navigates to a room; RoomView is deliberately inert before this.
    void set_room(const tesseract::RoomInfo& info);
    // Saving `attempted` as the topic failed: show the old one again.
    void topic_save_failed(const std::string& attempted);

    // Reset to the brand-view state (no active room). Call when switching
    // accounts or logging out so the splash reappears.
    void clear_room();
    void close_call_lobby_();

    // Fired when the user clicks the collapsed-header back button (narrow-
    // window layout only — see MainAppWidget's RootLayoutWidget).
    std::function<void()> on_back_requested;

    // Fired at the end of clear_room(), regardless of caller. Lets the owner
    // reset any UI state that assumed a room was selected (e.g. narrow-mode
    // pane visibility) without RoomView itself knowing about that concept.
    std::function<void()> on_room_cleared;

    void set_messages(std::vector<MessageRowData> msgs, bool room_switch = false);
    void insert_message(std::size_t index, MessageRowData msg);
    void update_message(std::size_t index, MessageRowData msg);
    void remove_message(std::size_t index);
    void append_message(MessageRowData msg);
    void prepend_messages(std::vector<MessageRowData> rows);
    void append_messages(std::vector<MessageRowData> rows);

    void notify_image_ready(const std::string& url);
    void notify_media_failed(const std::string& url);
    void notify_url_preview_ready(const std::string& url);
    void notify_reply_ready(const std::string& event_id);

    // Typing indicator text (e.g. "Alice is typing…"). Pass an empty string
    // to clear. Triggers on_layout_changed so the surface repaints.
    void set_typing_text(std::string text);

    // ── Compose integration (shell owns NativeTextArea) ──────────────────

    // Called by the shell from NativeTextArea on_height_changed.
    void set_text_area_natural_height(float h);

    // Called by the shell from NativeTextArea on_changed.
    void set_current_text(std::string text);

    // Clear compose bar text state (the field is not touched; use
    // ComposeBar::set_text to set both).
    void clear_compose_text();

    // Surface-space rect the shell should use to position the NativeTextArea.
    // Valid after the first arrange() pass.
    tk::Rect compose_text_area_rect() const;

    // Surface-space rect of the full compose bar (used to anchor the full-width
    // GIF strip just above it). Valid after the first arrange() pass.
    tk::Rect compose_bar_rect() const;

    // ── Historical-mode helpers (forwarded to MessageListView) ──────────

    // Toggle historical display mode (pill stays visible; clicking it
    // fires on_return_to_live instead of scrolling to the bottom).
    void set_historical_mode(bool historical);

    // Show/hide the back-pagination spinner (delegates to MessageListView).
    void set_paginating(bool paginating);

    // Suppress the main timeline's expensive relayout work while it's
    // fully covered by another overlay (the room media gallery) — see
    // MessageListView::set_relayout_suppressed(). Data mutations (new
    // messages, pagination) still apply normally underneath.
    void set_message_list_relayout_suppressed(bool suppressed);

    // Pause/resume inline autoplay video on a main-window visibility edge —
    // see MessageListView::set_video_playback_suspended().
    void set_message_list_video_suspended(bool suspended);

    // Video GC hooks; see MessageListView::advance_video_generation().
    void advance_video_generation();
    void sweep_video_players(unsigned keep_generations, std::chrono::milliseconds retired_ttl);
    void release_idle_video_players(std::chrono::milliseconds retired_ttl);
    std::size_t video_memory_bytes() const;

    // Scroll to the row matching event_id. Returns true when found.
    bool scroll_to_event_id(const std::string& id);

    // Open the user-profile panel for user_id without a room-member context
    // (display_name and avatar_url may be empty; the panel fills them in).
    void open_user_profile(const std::string& user_id);

    // ── Direct accessors for shell integration ───────────────────────────

    // Needed by the shell for: emoji/sticker picker anchor (popupAt),
    // pending attachment (add_pending_image / add_pending_file),
    // and cursor insert after emoji selection.
    RoomHeader* header() const
    {
        return header_;
    }
    // Who the composer's preview says is writing, for rooms where none of the
    // user's own messages is loaded.
    void set_own_identity_provider(std::function<ComposeBar::PreviewContext()> p)
    {
        own_identity_provider_ = std::move(p);
    }

    ComposeBar* compose_bar() const
    {
        return compose_bar_;
    }
    // Raw accessors so the shell can wire shell-specific state this class
    // has no business owning (the image provider closure, in particular —
    // set_client()/refresh_emoticon_packs()/etc. above cover everything
    // else). Neither picker is ever add_child'd — see
    // show_emoji_picker_'s doc comment — so these are the only way to
    // reach them from outside.
    EmojiPicker* emoji_picker() const
    {
        return emoji_picker_.get();
    }
    StickerPicker* sticker_picker() const
    {
        return sticker_picker_.get();
    }
    // Neither picker has an independent "am I currently shown" concept of
    // its own (unlike a real native popup window) — visibility lives here.
    // Used by e.g. the shell's animation tick to skip invalidating a
    // hidden picker's image cache every frame.
    bool emoji_picker_visible() const
    {
        return emoji_picker_visible_;
    }
    bool sticker_picker_visible() const
    {
        return sticker_picker_visible_;
    }
    MessageListView* message_list() const
    {
        return message_list_;
    }
    RoomInfoPanel* room_info_panel() const
    {
        return room_info_panel_;
    }
    RoomSettingsView* room_settings_view() const
    {
        return room_settings_view_;
    }
    UserProfilePanel* user_profile_panel() const
    {
        return user_profile_panel_;
    }
    RoomMediaView* room_media_view() const
    {
        return room_media_view_;
    }
    InviteDialog* invite_dialog() const
    {
        return invite_dialog_;
    }
    PowerLevelDialog* power_level_dialog() const
    {
        return power_level_dialog_;
    }
    KnockRequestsPanel* knock_requests_panel() const
    {
        return knock_requests_panel_;
    }
    ThreadView* thread_view() const
    {
        return thread_view_;
    }
    PopupMenu* overflow_menu() const
    {
        return overflow_menu_;
    }
    ThreadListView* thread_list_view() const
    {
        return thread_list_view_;
    }
    PinnedBanner* pinned_banner() const
    {
        return pinned_banner_;
    }

    // ── In-room search bar ("find in conversation") ──────────────────────

    // Open the docked search strip (also reveals the header search button).
    void open_room_search();
    // Close the search strip, clear match highlights and focused event.
    void close_room_search();

    bool has_room() const
    {
        return has_room_;
    }
    bool room_search_open() const;

    RoomSearchBar* room_search_bar() const;

    // Forwarded to the shell. Shell debounces and calls Client::search_messages
    // with the current room id.
    std::function<void(const std::string& query)> on_room_search_query;
    // delta: -1 = older/UP, +1 = newer/DOWN.
    std::function<void(int delta)> on_room_search_navigate;
    std::function<void(bool enabled)> on_room_search_paginate_toggled;
    // Fired by close_room_search() so ShellBase can stop the paginate loop.
    std::function<void()> on_room_search_closed;

    // Find-in-thread (ThreadView's own search bar). Wired once here; forwarded
    // to whichever ThreadView instance is lazily created by set_thread_panel(),
    // mirroring the on_room_search_* fields above.
    std::function<void(const std::string& query)> on_thread_search_query;
    // delta: -1 = older/UP, +1 = newer/DOWN.
    std::function<void(int delta)> on_thread_search_navigate;

    // ── Pinned events ────────────────────────────────────────────────────

    // Drive the pinned-events banner + the per-message Pin/Unpin button
    // state. set_pinned() lazily creates the banner widget the first time a
    // non-empty pin list arrives; the banner shrinks to zero-height when
    // empty so the message list reclaims the row. set_can_pin() gates the
    // hover Pin/Unpin button in the message list based on the user's PL.
    void set_pinned(std::vector<tesseract::PinnedEvent> pins);
    void set_can_pin(bool can_pin);

    // Gates the "Delete message" overflow item for messages sent by users
    // OTHER than the current one, based on the user's room-level redact PL.
    void set_can_redact_others(bool can_redact_others);

    // Forwarded by RoomView → shell. Fired when the user clicks the hover
    // Pin / Unpin button on a message row in the main timeline.
    std::function<void(const std::string& event_id)> on_pin_requested;
    std::function<void(const std::string& event_id)> on_unpin_requested;

    // Fixed width of the floating right-side thread overlay (panel paints
    // on top of the message list rather than reshaping it). Clamped to
    // `bounds.w` so narrow windows still get a sensible overlay.
    static constexpr float kThreadPanelWidth = 420.0f;

    // Mirror enum (avoids include cycle with ShellBase::ThreadPanel).
    enum class ThreadPanelState
    {
        Closed,
        List,
        Open,
    };
    void set_thread_panel(ThreadPanelState state, const std::string& root_event_id);
    ThreadPanelState thread_panel_state() const
    {
        return thread_panel_state_;
    }

    // Show or hide the threads button in the room header. Driven by the shell
    // from the latest SDK thread-list snapshot — hidden when empty.
    void set_show_threads_button(bool show);

    // Unread-thread indicator on the header threads button: `any_unread`
    // shows a neutral dot, `any_mention` promotes it to the accent colour.
    // Driven by ShellBase::apply_threads_list_ from the per-thread flags.
    void set_threads_unread(bool any_unread, bool any_mention);

    // MSC4306 thread subscriptions. `supported` gates the follow toggle in the
    // thread panel and the followed-only filter / row bells in the thread
    // list; `threads` is the latest snapshot (each `subscribed` flag seeds the
    // followed set). Driven by the shell alongside set_threads_unread().
    void set_thread_subscriptions(bool supported,
                                  const std::vector<tesseract::ThreadInfo>& threads);
    // Record a single thread's follow state (e.g. a direct lookup for a thread
    // not yet in the list snapshot) and refresh the open thread panel.
    void set_thread_followed(const std::string& root_event_id, bool followed);

    // Forwarded by RoomView → shell.
    std::function<void()> on_threads_button_clicked;
    // The thread panel's follow toggle: (root_event_id, follow).
    std::function<void(const std::string& root_event_id, bool follow)> on_thread_follow_toggled;
    std::function<void(const std::string& root_event_id)> on_thread_open_requested;
    std::function<void()> on_thread_close_requested;
    // Thread-list panel's "mark all as read" button.
    std::function<void()> on_mark_all_read;
    std::function<void(const std::string& body, const std::string& formatted_body)> on_thread_send;
    // Reply send routed through the active thread instead of the room. Fires
    // when compose_bar_->on_send_reply triggers and thread_panel_state_ ==
    // Open; the shell calls send_thread_reply on the SDK.
    std::function<void(const std::string& reply_to_event_id, const std::string& body,
                       const std::string& formatted_body)>
        on_thread_send_reply;

    // "Press Up in an empty composer to edit your last message." Wired by
    // the shell to the NativeTextArea's set_on_edit_last hook. No-op (and
    // returns false so Up keeps default caret behaviour) while already
    // editing or composing a reply, or when there is no editable own
    // message. Returns true when an edit was started (consume the key).
    bool edit_last_own();

    void set_room_members(std::vector<tesseract::RoomMember> members);

    // True when any room-view-owned modal (room-info or user-profile panel)
    // is currently up. MainAppWidget combines this with its own ConfirmDialog
    // state to hide the compose-textarea + room-search NativeTextField while
    // overlays cover the canvas.
    bool is_overlay_open() const;

    // Escape: closes the topmost panel or dialog over the timeline. False when
    // none is open.
    bool dismiss_top_panel();

    // Forward DM button state to the user profile panel.
    void set_dm_button_state(UserProfilePanel::DmButtonState state);

    // Close the user profile panel if open and trigger a repaint.
    void close_user_profile();

    // Close the emoji/sticker/read-receipt popups if open. Public wrapper
    // around hide_pickers_() for callers outside RoomView — e.g. a shell's
    // resize handler, where a stale-positioned popup should just close
    // rather than stay open in the wrong place.
    void dismiss_popups()
    {
        hide_pickers_();
    }

    // Show the "call in progress" banner: a state of the room, so it has no
    // dismiss and no timeout. The shell shows it while the room has a live call
    // the user is not part of and clears it otherwise. Join fires
    // on_start_call; join_enabled is false while the user is in another call.
    void set_call_banner(const std::string& room_id, const std::string& call_intent,
                         std::vector<CallBanner::Member> members, bool join_enabled);
    void clear_call_banner();
    // Show (non-empty) or hide (empty) the banner's Decline button, which the
    // shell offers while an invite to the call is pending.
    void set_call_banner_decline(std::function<void()> on_decline);
    bool call_banner_decline_visible() const;
    // Resolves a member's avatar image for the banner's avatar stack.
    void set_call_banner_avatar_provider(CallBanner::AvatarProvider p);
    // Returns true while the call banner is visible.
    bool call_banner_visible() const;

    // Identity-change warnings (MSC4153 pinning) for the shown room. An empty
    // set hides the strip. The shell clears it on room switch.
    void set_identity_warnings(std::vector<tesseract::IdentityWarning> warnings);
    // Whether the identity-change strip holds a warning (whether or not
    // RoomView itself is currently visible).
    bool identity_warning_shown() const;
    // The "this room has been replaced" strip (shown for an upgraded room).
    RoomReplacedBanner* replaced_banner() const
    {
        return replaced_banner_;
    }
    // Fired when the user clicks the strip's button for `w`: pin the new
    // identity (Kind::Changed) or withdraw verification (VerificationBroken).
    std::function<void(const tesseract::IdentityWarning& w)> on_resolve_identity_warning;

    // Room upgrades: fired to open the shown room's previous version ("View
    // older messages" at the top of the timeline) or its replacement (the
    // "replaced" strip's button). `via` are candidate servers for joining it.
    std::function<void(const std::string& room_id, const std::vector<std::string>& via)>
        on_open_room_version;

    // Fired when the user answers (banner or header button). The shell calls
    // ShellBase::start_call(room_id, slot_id, type).
    std::function<void(const std::string& room_id, const std::string& slot_id, CallType type)>
        on_start_call;

    // ── Docked call panel ────────────────────────────────────────────────
    // post_delayed signature matches the post_delayed_ provider used by
    // CallOverlayWidget's elapsed-time ticker.
    using PostDelayedFn = std::function<void(int, std::function<void()>)>;

    // Creates and mounts a CallOverlayWidget child in Docked or DockedExpanded
    // mode. Returns a borrowed pointer (ownership stays in the widget tree).
    views::CallOverlayWidget*
    mount_call_panel(views::CallOverlayWidget::Mode initial_mode, PostDelayedFn post_delayed,
                     std::function<void()> repaint_requester,
                     std::function<const tk::Image*(const std::string&)> avatar_provider,
                     std::function<std::string(const std::string&)> display_name_provider);

    // Removes and destroys the CallOverlayWidget child.
    void unmount_call_panel();

    // Returns the active docked call panel, or nullptr if not mounted.
    views::CallOverlayWidget* call_panel() const
    {
        return call_panel_;
    }

    // ── Pre-call lobby ────────────────────────────────────────────────────
    // Always mounted (hidden until opened). ShellBase::request_call_() calls
    // open() on this instead of joining directly — see CallLobbyView.h.
    // Covers the message list + compose bar (everything below the header)
    // while open; the header itself stays interactive.
    views::CallLobbyView* call_lobby() const
    {
        return call_lobby_;
    }

    // ── External callbacks — wire to SDK ─────────────────────────────────

    // Plain text send.
    std::function<void(std::string body)> on_send;

    // Reply send.
    std::function<void(std::string reply_event_id, std::string body)> on_send_reply;

    // Edit send. `is_caption` is true for a media-caption edit (route to
    // `Client::send_caption_edit`) vs. a text-body edit (`Client::send_edit`).
    std::function<void(std::string event_id, std::string new_body, bool is_caption)> on_send_edit;

    // Image send. `is_animated` is true for animated GIF/WebP — the host
    // sends via the MSC4230 raw path instead of re-encoding.
    std::function<void(std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                       std::string caption, int w, int h, bool is_animated,
                       std::string reply_event_id)>
        on_send_image;

    // Video send. `thumb_bytes` is a JPEG first-frame thumbnail (empty when
    // unavailable) with dimensions `thumb_w`/`thumb_h`; `duration_ms`
    // populates `info.duration`. Wired to real routing in a later task.
    std::function<void(std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                       std::string caption, int w, int h, std::vector<std::uint8_t> thumb_bytes,
                       int thumb_w, int thumb_h, std::uint64_t duration_ms,
                       std::string reply_event_id)>
        on_send_video;

    // Audio send (plain m.audio, not MSC3245 voice). `duration_ms`
    // populates `info.duration`. Wired to real routing in a later task.
    std::function<void(std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                       std::string caption, std::uint64_t duration_ms, std::string reply_event_id)>
        on_send_audio;

    // File send.
    std::function<void(std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                       std::string caption, std::string reply_event_id)>
        on_send_file;

    // Gallery send (MSC4274): fires when the composer had 2+ attachments
    // queued. Passthrough of ComposeBar::on_send_gallery — see its doc
    // comment for why this is a separate callback from the four scalar
    // sends above rather than a size-1-vs-N branch inside them.
    std::function<void(std::vector<ComposeBar::PendingAttachment> items, std::string caption,
                       std::string reply_event_id)>
        on_send_gallery;

    std::function<void()> on_mic_clicked;
    std::function<void()> on_cancel_voice;

    std::function<void(std::string event_id)> on_delete_requested;
    std::function<void(std::string event_id)> on_forward_requested;
    // Fired after the user confirms the "Report message" prompt. `reason` is
    // the trimmed optional text (empty if none).
    std::function<void(std::string event_id, std::string reason)> on_report_requested;
    // Fired from the "Copy event source" overflow-menu item, shown only
    // when Settings::developer_mode is on. Hosts route this to
    // Client::get_event_source() + a clipboard write.
    std::function<void(std::string event_id)> on_copy_event_source_requested;
    // "Add to Saved Stickers" on a sticker row; hosts route this to
    // Client::save_sticker_to_user_pack. is_sticker_saved hides the action
    // for stickers already in the pack.
    std::function<void(const std::string& mxc_url, const std::string& body,
                       const std::string& info_json)>
        on_save_sticker_requested;
    std::function<bool(const std::string& mxc_url, const std::string& info_json)> is_sticker_saved;
    // "Copy image" on an image or sticker row (see MessageListView).
    std::function<void(const std::string& source_token)> on_copy_image_requested;
    // `source_mxc` is the mxc:// URI for MSC4027 custom-image reactions,
    // empty for plain Unicode. Hosts route empty → `Client::send_reaction`,
    // non-empty → `Client::send_reaction_custom`.
    std::function<void(std::string event_id, std::string key, std::string source_mxc)>
        on_reaction_toggled;
    // MSC3381 polls. on_poll_vote carries the full new selection of answer
    // ids; on_poll_end_requested fires only after the user confirmed.
    std::function<void(std::string event_id, std::vector<std::string> answer_ids)> on_poll_vote;
    std::function<void(std::string event_id)> on_poll_end_requested;
    std::function<void(std::string url)> on_link_clicked;
    std::function<void(std::string url)> on_link_hovered;
    std::function<void(std::string event_id)> on_receipt_needed;
    // Same as on_receipt_needed but fired only from the open thread panel's
    // message list — the host sends an MSC3771 threaded receipt (for the
    // current thread root) instead of an unthreaded one, so the thread's
    // unread dot clears.
    std::function<void(std::string event_id)> on_thread_receipt_needed;
    // Forwarded from MessageListView: a visible membership row needs the
    // target user's MSC4247 grammatical-gender pronoun resolved. The host
    // wires this to ShellBase::request_member_pronoun_ui_.
    std::function<void(std::string user_id)> on_member_pronoun_needed;
    // Forwarded from MessageListView: a visible sender name wants its profile
    // timezone for the opt-in timezone difference. The host wires this to
    // ShellBase::request_sender_timezone_ui_.
    std::function<void(std::string user_id)> on_sender_timezone_needed;
    // Forwarded from MessageListView (both the main list and the thread panel):
    // the visible rows' media tokens changed; the host re-prioritizes them.
    std::function<void(const std::vector<std::string>&)> on_visible_range_changed;
    // Forwarded from MessageListView: the visible rows' avatar mxc URLs changed;
    // the host calls ensure_user_avatar_ for each so only visible avatars are fetched.
    std::function<void(const std::vector<std::string>&)> on_visible_avatars_changed;
    std::function<void(MessageListView::ImageHit)> on_image_clicked;
    std::function<void(MessageListView::VideoHit)> on_video_clicked;
    std::function<void(MessageListView::GalleryHit)> on_gallery_item_clicked;
    std::function<void(MessageListView::FileHit)> on_file_clicked;
    std::function<void()> on_near_top;
    std::function<void()> on_near_bottom;
    std::function<void()> on_return_to_live;
    std::function<void(std::uint64_t ts_ms)> on_date_jump;
    std::function<void()> on_date_picker_opened;
    std::function<void(std::string original_event_id)> on_scroll_to_original;
    // A forwarded message's "Forwarded from …" attribution was clicked
    // (main timeline and thread panel): open that event, possibly in another room.
    std::function<void(std::string room_id, std::string event_id)> on_forward_origin_clicked;
    // The timeline's "Jump to first unread" found the divider outside the
    // loaded window; `fully_read_event_id` is the room's m.fully_read event.
    std::function<void(std::string fully_read_event_id)> on_jump_to_unread;

    // Clipboard write — forward to the platform host. Wire to
    // Host::set_clipboard_text in the shell.
    std::function<void(std::string_view)> on_set_clipboard;

    // A message-list text selection just became active. Wire to
    // Host::release_focus_to_canvas() in the shell so Ctrl+C/Cmd+C reaches
    // on_key_down() through the surface instead of being swallowed by the
    // still-focused composer.
    std::function<void()> on_selection_started;

    // Right-click on an active selection, or on a link with no selection, in
    // either timeline. The shell should show a native context menu with one
    // item labelled copy_menu_label() that calls copy_context_menu_target().
    // Falls back to copying directly if unset.
    std::function<void()> on_show_copy_menu;

    // True when the last right-click landed on a link (no selection).
    bool has_context_link() const;

    // "Copy link" for a right-clicked link, otherwise "Copy" (translated).
    std::string copy_menu_label() const;

    // Context-menu Copy action: the selection if any, else the right-clicked
    // link. Returns false when there is nothing to copy.
    bool copy_context_menu_target();

    // True when either timeline (main or thread panel) has a non-empty,
    // visible, uncovered text selection.
    bool has_active_selection() const;

    // Copy the active timeline selection to the clipboard. Only one of the
    // two lists holds a selection at a time (starting one clears the
    // other). Returns false (and does nothing) when there's none, or it's
    // hidden or covered by a modal overlay. Ctrl+C/Cmd+C
    // reaches this through on_key_down(); shells call it directly from
    // native Copy paths (macOS Edit menu, context menus).
    bool copy_active_selection();

    // Fired from set_room() so the shell can ensure the room's avatar thumbnail
    // is fetched and cached before the header paints.
    std::function<void(const tesseract::RoomInfo&)> on_room_avatar_needed;

    // Fired from the header's paint() when a bridged room's network logo
    // isn't cached yet; the shell fetches the thumbnail.
    std::function<void(const std::string& mxc_url)> on_bridge_avatar_needed;

    std::function<void(std::string room_id)> on_fetch_notification_mode;
    std::function<void(std::string room_id, std::string)> on_notification_mode_changed;
    std::function<void(std::string room_id, bool)> on_favourite_changed;
    std::function<void(std::string room_id, bool)> on_low_priority_changed;
    std::function<void(std::string room_id)> on_fetch_room_members;
    std::function<void(std::string room_id, std::string t)> on_save_topic;
    std::function<void(std::string room_id)> on_leave_room;
    // Fired when the user clicks the "Media (N)" row in RoomInfoPanel. The
    // shell opens the MainAppWidget-level RoomMediaView overlay for room_id.
    std::function<void(std::string room_id)> on_media_view_requested;
    // Fired when RoomInfoPanel opens, so the shell can push
    // set_knock_requests_visible() from a fresh permission check.
    std::function<void(std::string room_id)> on_room_info_opened;
    // Fired when RoomSettingsView opens, so the shell can push per-field
    // permissions (can_set_room_name/topic/avatar).
    std::function<void(std::string room_id)> on_room_settings_opened;
    // Fired when KnockRequestsPanel opens/closes, so the shell can
    // subscribe/unsubscribe Client's live knock-request watcher for room_id
    // (see ShellBase::subscribe_knock_requests_panel_/
    // unsubscribe_knock_requests_panel_).
    std::function<void(std::string room_id)> on_knock_requests_opened;
    // Fired right after invite_dialog_ opens for room_id (from
    // RoomInfoPanel's "Invite people" button) — the owner pushes the room's
    // existing members and wires/refreshes its providers here.
    std::function<void(std::string room_id)> on_invite_dialog_opened;
    std::function<void()> on_knock_requests_closed;
    // Fired when the user confirms "Deny & Ban" in the confirm dialog RoomView
    // itself interposes on knock_requests_panel_->on_decline_and_ban (mirrors
    // on_leave_room's confirm-then-forward pattern).
    std::function<void(std::string room_id, std::string user_id, std::string reason)>
        on_decline_and_ban_knock_request;
    // Fired once the user confirms Kick / Ban from the room info panel's
    // member context menu (RoomView interposes a ConfirmDialog with an
    // optional reason field). `reason` empty = none given.
    std::function<void(std::string room_id, std::string user_id, std::string display_name,
                       std::string reason)>
        on_kick_member;
    std::function<void(std::string room_id, std::string user_id, std::string display_name,
                       std::string reason)>
        on_ban_member;
    // Fired when the user saves a new level in the power-level dialog opened
    // from the room info panel's member context menu.
    std::function<void(std::string room_id, std::string user_id, std::string display_name,
                       std::int64_t level)>
        on_set_member_power_level;
    // Fired when the user clicks the room-settings avatar disc to pick a
    // new image. The shell uploads it (Client::upload_media) and calls
    // room_settings_view()->set_staged_avatar() — never commits directly.
    std::function<void(std::string room_id)> on_room_settings_avatar_upload_requested;
    // Fired immediately when the room-settings General tab's bridge-override
    // checkbox is toggled — see RoomSettingsView::on_bridge_override_changed's
    // doc comment (local-only preference, applied right away, not staged).
    std::function<void(std::string room_id, bool not_bridged)> on_bridge_override_changed;
    // The account's default emoji skin tone, read each time the emoji picker
    // opens; on_emoji_skin_tone_changed fires when the user picks a new one
    // from the picker's tone menu.
    std::function<tesseract::emoji::SkinTone()> emoji_skin_tone_provider;
    std::function<void(tesseract::emoji::SkinTone)> on_emoji_skin_tone_changed;
    // Room Settings → Moderation's Unban button (applies immediately — see
    // RoomSettingsView::on_unban_requested).
    std::function<void(std::string room_id, std::string user_id, std::string display_name)>
        on_unban_member;
    std::function<void(std::string user_id)> on_open_dm;
    // Predicate: return true when a DM with user_id already exists.
    // Set by the shell (ShellBase wires this to find_existing_dm_).
    std::function<bool(const std::string& user_id)> on_has_dm;
    std::function<void(std::string user_id)> on_ignore_user;
    std::function<void(std::string avatar_url, std::string display_name)> on_avatar_clicked;

    // Emoji picking (compose insert or reaction toggle) and sticker sending
    // are both handled internally — RoomView owns and positions the picker
    // widgets itself (see show_emoji_picker_/show_sticker_picker_). A
    // compose-mode emoji pick inserts directly into compose_bar_'s
    // tk::TextArea; a reaction-mode pick re-fires on_reaction_toggled
    // above. Only the sticker-send path still needs to leave RoomView,
    // since sending requires Client access the shell owns.
    //
    // Fires when the user picks a sticker to send (compose-mode only —
    // stickers have no reaction-picker equivalent). Wire to
    // RoomPane::send_sticker_(), which routes into the open thread panel
    // when one is active.
    std::function<void(const tesseract::ImagePackImage&)> on_sticker_picked;

    // Borrowed SDK client, forwarded to both pickers (Frequents/recent-bump,
    // pack listing) and used for the "Media (N)" badge's persistent-index
    // count (Client::room_media_count). May be null (e.g. pop-out windows,
    // logged out).
    void set_client(tesseract::Client* c);

    // Nudge the "Media (N)" badge to re-read Client::room_media_count — the
    // gallery calls this after a media-index page lands so an already-open
    // Room Info panel picks up a freshly-seeded / grown index.
    void refresh_media_count();

    // Every Space (direct and ancestor) the current room is in — forwarded
    // to both pickers so refresh_emoticon_packs()/refresh_stickers() can
    // order that room's own pack + its spaces' packs first. Callers should
    // set this before calling either refresh method; set_room() already
    // keeps each picker's current-room-id in sync on its own.
    void set_current_room_parent_spaces(std::vector<std::string> space_ids);

    // Re-pull the emoji picker's Unicode/custom-pack tabs and the sticker
    // picker's pack list from the client. Call from the shell's
    // on_image_packs_updated handler — replaces the old per-shell
    // emoji_picker_shared_->refresh_*()/stickerPicker_->refreshPacks()
    // direct calls now that RoomView owns the picker instances.
    void refresh_emoticon_packs();
    void refresh_stickers();

    // Open the emoji picker in compose mode, anchored on the compose bar's
    // emoji button exactly as clicking it would — for entry points that have
    // no click geometry of their own (e.g. macOS's Edit-menu "Emoji &
    // Stickers" item, screenshot mode). The compose-bar button and
    // message-hover reaction button call show_emoji_picker_ directly with
    // their own rect instead.
    void show_emoji_picker();
    // Close the emoji/sticker picker if open. Public counterpart of the
    // compose-bar toggle, used by screenshot mode to tear its scene down.
    void close_pickers();
    // Open the room-info side panel for the current room (what the header's
    // info button does). Also used by screenshot mode's room-info scene.
    void show_room_info();
    // Tells the main message list whether a side panel (thread list/view or
    // room info) is open. Idempotent; call after any of them opens/closes.
    void sync_side_panel_state_();

    // Fired when the compose bar or typing indicator changes the internal
    // layout. Shell should call roomSurface_->relayout() in response.
    std::function<void()> on_layout_changed;

    // ── Drop-into-compose-bar wiring ─────────────────────────────────────
    // Set once by the shell (alongside RoomView's other providers), not
    // per-drop. Used by on_file_drop, the catch-all leaf handler reached
    // when a dropped file doesn't land on anything more specific (e.g. the
    // room/space image-pack grid, which claims it first via
    // RoomSettingsView being the active overlay panel).
    std::function<std::uint64_t()> media_upload_limit_provider;
    // The account this view sends as; part of what a loading file is meant for.
    std::function<std::string()> account_id_provider;
    MediaInfoExtractor media_info_extractor;
    std::function<void(FileDropOutcome)> on_file_drop_outcome;

    // ── tk::Widget overrides ─────────────────────────────────────────────

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint(tk::PaintCtx&) override;
    // The emoji/sticker picker is never a tree child (see
    // show_emoji_picker_/show_sticker_picker_'s doc comment), so the
    // default paint_overlay() recursion never reaches it — this explicitly
    // forwards, mirroring RoomHeader::paint_overlay for DatePickerView.
    void paint_overlay(tk::PaintCtx&) override;
    // The pickers/receipt popup are register_popup()'d, never add_child()'d
    // (see paint_overlay above) — surface them to the access tree directly.
    void access_detached_children(std::vector<tk::Widget*>& out) const override
    {
        if (emoji_picker_visible_ && emoji_picker_)
        {
            out.push_back(emoji_picker_.get());
        }
        if (sticker_picker_visible_ && sticker_picker_)
        {
            out.push_back(sticker_picker_.get());
        }
        if (receipt_popup_visible_ && receipt_popup_)
        {
            out.push_back(receipt_popup_.get());
        }
    }
    // Reached via Host's popup-first-refusal click-outside path while a
    // picker is the registered popup.
    void on_popup_dismiss() override;
    // Widget::apply_theme() only recurses into real tree children, so a
    // theme switch never reaches either picker on its own — forward
    // explicitly (needed for their native search field's text colour,
    // which doesn't otherwise pick up a palette change).
    void on_theme_changed(const tk::Theme&) override;
    // Ctrl+C / Cmd+C copies the active timeline selection (see
    // copy_active_selection()); falls through when there is none.
    bool on_key_down(const tk::KeyEvent& event) override;

    // Pointer/hit-test routing. The overlay panels (RoomInfoPanel /
    // UserProfilePanel) paint last (on top) but are created before the
    // lazily-added pinned banner and thread panels, so the default
    // child-vector dispatch order would let those underlying widgets steal
    // clicks the panel covers. While a panel is open we route all input to
    // it so it intercepts events first, matching its paint order.
    tk::Widget* hit_test(tk::Point world) override;
    tk::Widget* dispatch_pointer_down(tk::Point world) override;
    tk::Widget* dispatch_pointer_move(tk::Point world, bool* dirty) override;
    tk::Widget* dispatch_right_click(tk::Point world) override;
    bool dispatch_wheel(tk::Point world, float dx, float dy, bool is_touchpad = false) override;
    // Same overlay-first routing as above, for a dropped file — e.g. while
    // RoomSettingsView is open, a drop anywhere in the room reaches its
    // image-pack grid (or is discarded if it misses the dialog) rather than
    // falling through to the compose bar behind it.
    tk::Widget* dispatch_file_drop(tk::Point world, tk::FileDropPayload& payload) override;
    // Catch-all leaf: reached only when dispatch_file_drop's base-class walk
    // finds no more specific claimant. Routes into compose_bar_ by MIME via
    // views::route_file_drop_to_compose_bar.
    bool on_file_drop(tk::Point local, tk::FileDropPayload& payload) override;
    // Same overlay-first routing, for drag-hover feedback.
    tk::Widget* dispatch_native_drag_hover(tk::Point world) override;
    // Claims whenever on_file_drop would (mirrors its compose_bar_->enabled()
    // gate) and shows a highlight scoped to compose_bar_'s own bounds — not
    // RoomView's whole content pane — since that's where the drop will land.
    bool on_native_drag_hover(tk::Point local) override;
    void on_native_drag_leave() override;

private:
    // The open overlay panel that should receive input ahead of all other
    // children, or nullptr when none is open.
    tk::Widget* active_overlay_panel_() const;

    // Widgets that overlay the normal room content when open, in the order
    // they layer on top of it (bottom to top — arrange()/paint() walk this
    // forward; active_overlay_panel_() walks the equivalent list in reverse
    // to prefer whichever is visually topmost). A single list so adding a
    // new overlay panel is one array entry instead of separate, easy-to-
    // forget call sites scattered across arrange()/paint() — each of these
    // already self-gates its own paint() on its own is_open()/open_ state,
    // so paint() doesn't need to check it again; arrange() always arranges
    // all of them (even closed) so each can zero its own hit-testable
    // area. room_settings_view_ is deliberately not here — it replaces the
    // ENTIRE room content (early-returns from both arrange() and paint())
    // rather than layering on top of it.
    std::array<tk::Widget*, 9> overlay_panels_() const;

    // Transparent overlay placed on top of the main MessageListView while the
    // thread panel is open. It eats hover events (so the timeline doesn't
    // surface hover affordances behind the focused thread) and treats any
    // click as a "close the thread panel" request. Defined in RoomView.cpp.
    class MessageBlocker;

    void wire_internal_callbacks();
    // Wire every MessageListView callback that is identical between the main
    // timeline and the thread-panel timeline. Called from
    // wire_internal_callbacks() for message_list_ and from set_thread_panel()
    // for thread_view_->message_list() so action buttons (reply / edit /
    // redact, reactions, media clicks, etc.) work in both contexts.
    void wire_message_list_callbacks_(MessageListView* ml);
    // Recompute the room-info panel's "Media (N)" count from
    // message_list_->messages() and push it. Gated on the panel being open
    // (except from show_room_info(), which always seeds it) so mutations in
    // rooms nobody is looking at don't pay the O(n) rescan.
    void refresh_media_count_();
    int media_count_() const;
    // Set by refresh_media_count_(); paint() takes the count once for a burst.
    bool media_count_dirty_ = false;
    void show_room_settings();
    // Confirms leaving room_id (via confirm_provider_, falling back to
    // firing directly if unset) then forwards to on_leave_room. Shared by
    // room_info_panel_->on_leave_room and room_settings_view_->on_leave_room
    // — close_panel closes whichever of the two panels is currently open.
    void confirm_and_leave_room_(std::function<void()> close_panel, std::string room_id);
    // Confirms kicking (ban=false) / banning a member, collecting an
    // optional reason, then forwards to on_kick_member / on_ban_member.
    // Falls back to firing directly (no reason) if confirm_provider_ is unset.
    void confirm_and_moderate_member_(bool ban, std::string room_id, std::string user_id,
                                      std::string display_name);
    // Asks for an optional reason, then fires on_report_requested. Falls back
    // to firing directly (no reason) if confirm_provider_ is unset.
    void confirm_and_report_(std::string event_id);
    // Swap room_info_panel_ for knock_requests_panel_. Mirrors
    // show_room_settings(); the reverse (knock_requests_panel_->on_close)
    // calls show_room_info() to go back, unlike Settings' Cancel which
    // leaves the slot empty (see RoomInfoPanel::on_knock_requests_view_requested).
    void show_knock_requests();
    // Close room_info_panel_ and open invite_dialog_ for the current room.
    void show_invite_dialog();
    void show_user_profile(std::string user_id, std::string display_name, std::string avatar_url);

    // ── Emoji/sticker picker hosting ─────────────────────────────────────
    // Both pickers are constructed via tk::create_widget (so their own
    // native search-field child gets a valid host()) but deliberately never
    // add_child'd — like DatePickerView, they're driven entirely through
    // Host::register_popup()/open_at()/paint_overlay(), never the normal
    // tree. `anchor` is the trigger button/row's world-space rect (from
    // compose_bar_'s on_emoji/on_sticker or message_list_'s
    // on_add_reaction_requested, both already wired to call these directly
    // — see wire_internal_callbacks()/wire_message_list_callbacks_()).
    void show_emoji_picker_(tk::Rect anchor, bool for_reaction,
                            const std::string& reaction_event_id, MessageListView* list = nullptr);
    void show_sticker_picker_(tk::Rect anchor);
    // Read-receipt overflow "+N" pill → grid popup of hidden receipts.
    // `ml` is whichever MessageListView fired on_receipt_overflow_clicked
    // (the main timeline or the thread panel's own list) — its hover state
    // is locked while the popup is open, same as show_emoji_picker_ locks
    // message_list_ for a reaction pick.
    void show_receipt_popup_(MessageListView* ml, tk::Rect anchor,
                             std::vector<tesseract::ReadReceipt> hidden);
    void hide_pickers_();
    /// Focus the composer without the open picker treating it as an outside
    /// focus change and closing.
    void focus_compose_keeping_popup_();
    // Clamp+flip-above helper shared by both show_*_picker_ methods —
    // prefers opening above `anchor` (both anchors sit low in the view),
    // falling back to below if that would clip the top of RoomView's own
    // bounds, then clamps horizontally/vertically to bounds_ either way.
    tk::Rect clamp_picker_rect_(tk::Rect anchor, float w, float h) const;

    std::unique_ptr<EmojiPicker> emoji_picker_;
    std::unique_ptr<StickerPicker> sticker_picker_;
    std::unique_ptr<ReceiptGridPopup> receipt_popup_;
    bool emoji_picker_visible_ = false;
    bool sticker_picker_visible_ = false;
    bool receipt_popup_visible_ = false;
    // Which message list's row is currently hover-locked because the
    // receipt popup is open over it (main timeline or the thread panel's
    // own list) — cleared on dismiss. Null when no row is locked.
    MessageListView* receipt_popup_locked_ml_ = nullptr;
    MessageListView* reaction_locked_ml_ = nullptr;
    // Non-empty while the emoji picker is open in "pick a reaction for this
    // message" mode (opened via on_add_reaction_requested) rather than
    // "insert into the compose box" mode (opened via the compose bar's
    // emoji button).
    std::string pending_reaction_event_id_;

    bool has_room_ = false;               // true after the first set_room() call
    tesseract::Client* client_ = nullptr; // borrowed; see set_client()
    bool native_drag_hover_ = false;      // true while claiming on_native_drag_hover

    std::function<void()> repaint_requester_;
    std::function<void(int, std::function<void()>)> post_delayed_;
    bool anim_repaint_pending_ = false;

    ConfirmProvider confirm_provider_;
    ExportHistoryProvider export_history_provider_;

    // Cached so show_room_info() can open the panel with the current room data.
    tesseract::RoomInfo current_room_info_;
    tesseract::RoomInfo topic_before_save_;

    // Child widgets — owned via add_child, raw pointers borrowed back.
    BrandView* brand_view_ = nullptr;
    RoomHeader* header_ = nullptr;
    MessageListView* message_list_ = nullptr;
    ComposeBar* compose_bar_ = nullptr;
    RoomInfoPanel* room_info_panel_ = nullptr;
    RoomSettingsView* room_settings_view_ = nullptr;
    UserProfilePanel* user_profile_panel_ = nullptr;
    PopupMenu* overflow_menu_ = nullptr;
    PopupMenu* call_popup_ = nullptr;
    // Backs RoomHeader's action-button overflow ("more") trigger. A
    // dedicated instance rather than reusing overflow_menu_ (the per-message
    // "more" menu) — RoomHeader can't own this itself since it paints early
    // in this class's paint() order (header_ before message_list_ etc.), so
    // anything it painted would just get overdrawn; owning it here, arranged
    // at RoomView's own full bounds like every other overlay panel, is what
    // lets it paint last and appear above everything.
    PopupMenu* header_overflow_menu_ = nullptr;
    // Full-bleed media gallery, opened from the "Media (N)" row in
    // RoomInfoPanel. Added last (after everything else, including
    // room_search_bar_/call_banner_) so it paints and dispatches above the
    // whole room — RoomView-owned (not MainAppWidget/PopoutRoomWidget-level)
    // so it participates in active_overlay_panel_()'s Tab-scoping/pointer
    // routing and set_room()'s room-switch panel-closing for free, the same
    // as room_info_panel_/room_settings_view_/user_profile_panel_.
    RoomMediaView* room_media_view_ = nullptr;
    // Modal invite-to-room card, opened from RoomInfoPanel's "Invite
    // people" button. RoomView-owned (added after room_media_view_) for the
    // same reasons as room_media_view_: pop-out windows get it for free, and
    // it joins active_overlay_panel_() routing and set_room()'s room-switch
    // closing.
    InviteDialog* invite_dialog_ = nullptr;
    // Member "Change power level…" dialog, opened from room_info_panel_'s
    // member context menu (which closes the panel). Handled like
    // invite_dialog_ everywhere.
    PowerLevelDialog* power_level_dialog_ = nullptr;
    // Admin-side "Requests to join" panel (MSC2403). Swaps in for
    // room_info_panel_ exactly like room_settings_view_ does — see
    // show_knock_requests()/KnockRequestsPanel's own header doc comment.
    KnockRequestsPanel* knock_requests_panel_ = nullptr;
    // Stored so they can be forwarded to the lazily-created thread view.
    // The main timeline and the thread panel's list must always have the same
    // capabilities: every set_*_provider above stores here and applies to
    // both lists, and apply_stored_message_list_providers_ replays the lot onto
    // the thread list when it is created.
    MessageListView::ImageProvider stored_avatar_provider_;
    MessageListView::MediaImageProvider stored_image_provider_;
    std::function<bool(const std::string&)> stored_media_failed_provider_;
    MessageListView::ShortcodeProvider stored_shortcode_provider_;
    MessageListView::PreviewProvider stored_preview_provider_;
    MessageListView::VoiceBytesProvider stored_voice_bytes_provider_;
    MessageListView::VideoPlayerFactory stored_video_player_factory_;
    MessageListView::VideoFetchProvider stored_video_fetch_provider_;
    std::function<std::unique_ptr<tk::AudioPlayer>()> stored_audio_player_factory_;
    MessageListView::MentionAvatarProvider stored_mention_avatar_provider_;
    MessageListView::MentionNameProvider stored_mention_name_provider_;
    MessageListView::MentionRoomNameProvider stored_mention_room_name_provider_;
    MessageListView::MentionRoomAvatarProvider stored_mention_room_avatar_provider_;
    MessageListView::RoomAvatarProvider stored_room_avatar_provider_;
    // Runs `f` on the main timeline's list and the thread panel's, if open.
    template <class F>
    void for_each_message_list_(F&& f)
    {
        if (message_list_)
        {
            f(*message_list_);
        }
        if (thread_view_ && thread_view_->message_list())
        {
            f(*thread_view_->message_list());
        }
    }
    // for_each_message_list_ plus the composer's preview. For what a message
    // needs to be drawn; the preview gets no callbacks or players.
    template <class F>
    void for_each_drawing_list_(F&& f)
    {
        for_each_message_list_(f);
        if (compose_bar_)
        {
            f(*compose_bar_->preview()->list());
        }
    }
    ComposeBar::PreviewContext composer_preview_context_() const;
    std::function<ComposeBar::PreviewContext()> own_identity_provider_;
    void apply_stored_message_list_providers_(MessageListView& ml);
    std::vector<std::function<void(MessageListView&)>> message_list_setups_;
    // Lazily created when the thread panel first opens. Owned by the tk
    // child list (add_child); we keep a borrowed pointer for access.
    ThreadView* thread_view_ = nullptr;
    // The visible list copy_active_selection() would copy from, or null.
    MessageListView* selection_list_() const;
    ThreadListView* thread_list_view_ = nullptr;
    // Lazily created the first time set_pinned() is called with a non-empty
    // list. Owned by the tk child list (add_child); we keep a borrowed
    // pointer for access. Stays in the child list (with set_visible(false))
    // after the room's pins drop back to empty so subsequent set_pinned()
    // calls don't re-add it.
    PinnedBanner* pinned_banner_ = nullptr;
    // Click/hover blocker over message_list_, visible only while the
    // thread panel is open. See the nested class doc above.
    MessageBlocker* message_blocker_ = nullptr;
    // Call-in-progress banner — created in constructor (hidden), driven by
    // set_call_banner() / clear_call_banner().
    CallBanner* call_banner_ = nullptr;
    // Identity-change strip — created in constructor (hidden), driven by
    // set_identity_warnings().
    IdentityChangeBanner* identity_banner_ = nullptr;
    // "This room has been replaced" strip — shown for a tombstoned room, whose
    // composer is disabled. Created hidden; driven by set_room().
    RoomReplacedBanner* replaced_banner_ = nullptr;
    // Docked call panel — lazily created by mount_call_panel(), removed by
    // unmount_call_panel(). nullptr when no call is active.
    views::CallOverlayWidget* call_panel_ = nullptr;
    // Pre-call lobby — created in constructor (hidden), covers the message
    // list + compose bar while open(). See call_lobby()'s doc comment.
    views::CallLobbyView* call_lobby_ = nullptr;
    // Docked search strip under the header; nullptr until first open.
    RoomSearchBar* room_search_bar_ = nullptr;
    ThreadPanelState thread_panel_state_ = ThreadPanelState::Closed;
    std::string thread_panel_root_;
    // Where a dropped or pasted file would go right now.
    tk::FileTarget file_target_() const;
    bool thread_subscriptions_supported_ = false;
    std::unordered_set<std::string> followed_threads_;
    void refresh_thread_follow_state_();
    // Current room's members (mirrors what was last passed to
    // set_room_members) — used to resolve a clicked mention's display name
    // and avatar for the profile panel.
    std::vector<tesseract::RoomMember> room_members_;
};

} // namespace tesseract::views
