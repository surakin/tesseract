#pragma once

#include "tk/canvas.h"
#include "tk/combobox.h"
#include "tk/controls.h"
#include "tk/host.h"
#include "tk/hover_area.h"
#include "tk/keyboard_target.h"
#include "tk/scrollable_base.h"
#include "tk/badge_flow.h"
#include "tk/svg.h"
#include "tk/text_area.h"
#include "tk/widget.h"

#include "PopupMenu.h"

#include <tesseract/types.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tesseract::views
{

// The scrollable body of RoomInfoPanel: everything below the panel's fixed
// header strip (settings/close buttons), which the outer RoomInfoPanel owns
// directly. Mirrors ImagePackEditorView/ImagePackSectionList's composition
// (see that pair in ImagePackEditorView.h/.cpp for the identical "fixed
// header + tk::ScrollableBase body" split) — RoomInfoPanel can't inherit
// tk::ScrollableBase directly, since its own bounds_ span the whole screen
// (needed for backdrop-click-to-close) and include a non-scrolling header,
// whereas ScrollableBase assumes bounds_ *is* the scrollable viewport.
//
// Unlike ImagePackSectionList, this body owns real interactive tk::Widget
// children (buttons, a combo box, switches, the topic TextArea) rather than
// only hand-painted content, so it relies on tk::Widget's normal
// paint_before_children()/paint_children()/paint_after_children() hook split
// (see widget.h) instead of a wholesale paint() override: the scroll offset
// is baked into each child's world-space arrange() rect every relayout, so
// the base class's automatic child-painting picks it up for free, still
// inside this class's own clip. Direct-painted content (avatar, topic text,
// member rows, etc.) is stored in content-local (unscrolled) coordinates and
// converted to world space at paint/hit-test time instead, exactly like
// ImagePackSectionList's own `origin`/`y_content` idiom.
class RoomInfoPanelBody : public tk::ScrollableBase
{
protected:
    RoomInfoPanelBody();
    TK_WIDGET_FACTORY_FRIEND(RoomInfoPanelBody)

public:
    static constexpr float kPanelW = 280.0f;

    ~RoomInfoPanelBody() override = default;

    void open(const tesseract::RoomInfo& info);
    void refresh_info(const tesseract::RoomInfo& info);
    void close();

    void set_members(std::vector<tesseract::RoomMember> members);
    void set_notification_mode(std::string mode);
    void set_media_count(int count);
    void set_knock_requests_visible(bool visible);
    void set_invite_visible(bool visible);

    using ImageProvider = std::function<const tk::Image*(const std::string& mxc)>;
    using PresenceProvider = std::function<tesseract::PresenceState(const std::string& user_id)>;
    void set_avatar_provider(ImageProvider p);
    void set_presence_provider(PresenceProvider p);
    // The room's users_default: members at this level get no role label.
    void set_default_power_level(std::int64_t level);

    // Which moderation actions the current user may take on one member —
    // queried when that member's context menu opens. Without a provider
    // both are false (items shown disabled). `can_change_power_level` adds a
    // "Change power level…" item (hidden otherwise); `own_power_level` is the
    // current user's level, passed through to on_change_power_level.
    struct MemberActions
    {
        bool can_kick = false;
        bool can_ban = false;
        bool can_change_power_level = false;
        std::int64_t own_power_level = 0;
    };
    using MemberActionsProvider = std::function<MemberActions(const std::string& user_id)>;
    void set_member_actions_provider(MemberActionsProvider p);

    // Test-only: the items of the most recently opened member context menu,
    // and member row i's rect in on_right_click()'s local coordinates
    // (empty if that row isn't laid out).
    const std::vector<PopupMenu::Item>& member_menu_items_for_test() const;
    tk::Rect member_row_rect_for_test(int i) const;
    // Test-only: display names of the rows laid out, in list order (regular
    // members, then service members).
    std::vector<std::string> shown_member_names_for_test() const;
    // Test-only: the role label shown on member row `row` ("" for none).
    std::string member_role_label_for_test(int row) const;
    // Test-only: the accessible name of member row `row`.
    std::string member_access_name_for_test(int row) const;
    // Test-only: the user id the cached text layout of member row `row` was
    // built for ("" if none has been painted).
    std::string member_layout_owner_for_test(int row) const
    {
        return row >= 0 && std::cmp_less(row, member_layouts_.size())
                   ? member_layouts_[static_cast<std::size_t>(row)].user_id
                   : std::string{};
    }
    // Test-only: whether the "Service members" section is laid out.
    bool service_section_shown_for_test() const
    {
        return service_hdr_y_ >= 0.0f;
    }
    // Test-only: expands the member list as its "Show all" button does.
    void expand_members_for_test()
    {
        expand_members_();
    }
    // Test-only: the joined labels of the badge row (encrypted, history, language, bridged).
    std::string badge_labels_for_test() const;

    // Puts back the topic a failed save had shown (no-op if it has changed since).
    void topic_save_failed(const std::string& attempted);

    // Self-owned topic-edit control — see tk::TextArea. Non-null whenever
    // this body was constructed with a real Host.
    tk::TextArea* topic_field() const
    {
        return topic_field_;
    }

    // For the outer RoomInfoPanel's access_name().
    const std::string& display_name() const
    {
        return display_name_;
    }
    const std::string& topic() const
    {
        return topic_;
    }

    void on_theme_changed(const tk::Theme& t) override;

    // Forwarded by the outer RoomInfoPanel's constructor to its own
    // on_layout_changed. Fired on every internal state change that needs a
    // relayout — including a scroll change (wheel or scrollbar drag), which
    // must reposition every widget child's baked-in world rect.
    std::function<void()> on_layout_changed;

    // Shell callbacks, forwarded from the outer RoomInfoPanel's like-named
    // public members (wired once in RoomInfoPanel's constructor) — kept
    // here (rather than only on the outer) because this class is the one
    // that actually fires them.
    std::function<void(std::string room_id)> on_fetch_notification_mode;
    std::function<void(std::string room_id, std::string)> on_notification_mode_changed;
    std::function<void(std::string room_id, bool)> on_favourite_changed;
    std::function<void(std::string room_id, bool)> on_low_priority_changed;
    std::function<void(std::string room_id)> on_fetch_members;
    std::function<void(std::string room_id, std::string t)> on_save_topic;
    std::function<void(std::string room_id)> on_leave_room;
    std::function<void(std::string room_id)> on_invite_requested;
    // The export button shows only where an export can be run (pop-outs have
    // no export dialog).
    void set_export_available(bool available);
    bool export_available() const;
    std::function<void(std::string room_id)> on_export_history_requested;
    std::function<void(std::string room_id)> on_media_view_requested;
    std::function<void(std::string user_id, std::string display_name, std::string avatar_url)>
        on_member_clicked;
    std::function<void(const tesseract::RoomMember&)> on_member_avatar_needed;
    std::function<void(std::string avatar_url, std::string display_name)> on_avatar_clicked;
    std::function<void(std::string url)> on_link_clicked;
    std::function<void(std::string url)> on_link_hovered;
    std::function<void(std::string room_id)> on_knock_requests_view_requested;
    std::function<void(std::string room_id, std::string user_id, std::string display_name)>
        on_kick_member;
    std::function<void(std::string room_id, std::string user_id, std::string display_name)>
        on_ban_member;
    std::function<void(std::string room_id, std::string user_id, std::string display_name,
                       std::string avatar_url, std::int64_t current_level, std::int64_t own_level)>
        on_change_power_level;

    // tk::Widget overrides
    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint_before_children(tk::PaintCtx&) override;
    void paint_after_children(tk::PaintCtx&) override;
    // Member row → context menu (Show profile / Kick / Ban).
    bool on_right_click(tk::Point local) override;
    void on_popup_dismiss() override;
    bool on_pointer_down(tk::Point local) override;
    void on_pointer_up(tk::Point local, bool inside_self) override;
    void on_pointer_drag(tk::Point local) override;
    bool on_pointer_move(tk::Point local) override;
    void on_pointer_leave() override;
    bool on_wheel(tk::Point local, float dx, float dy, bool is_touchpad = false) override;

protected:
    float content_height() const override
    {
        return content_height_;
    }

private:
    bool open_ = false;

    // Room data
    std::string room_id_;
    std::string display_name_;
    std::string avatar_url_;
    std::string topic_;
    std::string topic_before_save_; // the topic a pending save replaced
    std::string topic_html_;
    std::vector<tk::TextSpan> topic_spans_; // non-empty when plain topic has links
    bool is_encrypted_ = false;
    std::string history_visibility_;
    std::string language_;
    bool is_bridged_ = false; // effective (raw && !overridden)
    std::string bridge_network_name_;
    std::string bridge_network_avatar_url_;

    // Members
    std::vector<tesseract::RoomMember> members_;
    std::size_t members_ordered_ = 0; // leading members_ entries in display order
    // MSC4171 service members (bridge bots and the like), listed apart from and
    // below the regular members. Rows share one index space with `members_`:
    // laid-out regular rows first (`regular_rows_` of them), then these.
    std::vector<tesseract::RoomMember> service_members_;
    std::size_t regular_rows_ = 0; // regular member rows laid out by the last arrange
    float service_hdr_y_ = -1.0f;  // content-local y of the section header; < 0 = none
    const tesseract::RoomMember* member_at_(std::size_t row) const;
    std::size_t shown_member_count_() const;
    void order_members_(std::size_t count);
    void expand_members_();
    bool members_expanded_ = false;

    // Topic edit state
    bool editing_topic_ = false;
    std::string topic_edit_text_;
    tk::TextArea* topic_field_ = nullptr; // self-owned; null if constructed without a Host

    // Child widgets (borrowed pointers from add_child)
    tk::ComboBox* notification_combo_ = nullptr;
    tk::SwitchButton* favourite_btn_ = nullptr;
    tk::SwitchButton* low_priority_btn_ = nullptr;
    tk::Button* edit_topic_btn_ = nullptr;

    tk::Button* save_btn_ = nullptr;
    tk::Button* cancel_btn_ = nullptr;
    tk::Button* expand_btn_ = nullptr;
    tk::Button* invite_btn_ = nullptr;
    tk::Button* export_btn_ = nullptr;
    tk::Button* leave_btn_ = nullptr;

    // Keyboard stand-ins for the hand-painted clickable parts (avatar,
    // topic links, member rows, Media / Requests-to-join rows) — placed by
    // place_keyboard_targets_() at the end of arrange(). The member list is
    // ONE Tab stop however long it is: members_target_ sits on the row at
    // member_cursor_ and Up/Down/Home/End move it (Enter opens the profile,
    // the context-menu key the member menu).
    tk::KeyboardTarget* avatar_target_ = nullptr;
    // Pointer side of the same action: hover ring, pointer cursor, click.
    tk::HoverArea* avatar_area_ = nullptr;
    tk::KeyboardTarget* topic_target_ = nullptr;
    tk::KeyboardTarget* media_target_ = nullptr;
    tk::KeyboardTarget* knock_target_ = nullptr;
    tk::KeyboardTarget* members_target_ = nullptr;
    int member_cursor_ = 0;
    // Links parsed from the HTML topic, cached per topic_html_ value so
    // arrange() doesn't re-parse on every layout pass.
    std::string topic_links_html_;
    std::vector<tk::TextSpan> topic_html_spans_;
    void place_keyboard_targets_(tk::LayoutCtx& lc);
    bool move_member_cursor_(const tk::KeyEvent& e);

    // Layout rects — content-local (unscrolled, body-relative x) coordinates; converted to
    // world space at paint time via `bounds_.x` / `bounds_.y - scroll_y_`.
    tk::Rect avatar_rect_{};
    tk::Rect topic_rect_{};
    bool topic_truncated_ = false; // topic exceeds kTopicMaxLines lines
    bool hover_topic_ = false;     // pointer is over the topic region
    // Member row rects: up to 5 (or all when expanded), 44px each
    std::vector<tk::Rect> member_rects_;
    // "Media (N)" row — locally-known image/video count, direct-painted and
    // hand-hit-tested like the member rows (see media_row_rect_ below).
    int media_count_ = 0;
    tk::Rect media_row_rect_{};
    bool hover_media_ = false;
    bool press_media_ = false;
    tk::CachedTextLayout media_row_layout_;

    // "Requests to join (N)" row — same direct-painted/hit-tested treatment
    // as the "Media (N)" row above, but only present when
    // set_knock_requests_visible(true) was called.
    bool knock_row_visible_ = false;
    tk::Rect knock_row_rect_{};
    bool hover_knock_ = false;
    bool press_knock_ = false;
    tk::CachedTextLayout knock_row_layout_;

    // Cached text layouts
    tk::CachedTextLayout name_layout_;
    tk::CachedTextLayout topic_layout_;
    bool high_contrast_ = false; // topic syntax colours are dropped when set

    // Encrypted / history-visibility / language / bridged badges; wraps
    // onto extra rows. Rebuilt by update_badges_() whenever its inputs change.
    tk::BadgeFlow* badge_flow_ = nullptr;
    float badge_block_h_ = 16.0f; // flow height from the last arrange()
    void update_badges_();
    struct MemberLayout
    {
        // Whose text this is: rows are re-indexed when the list expands or the
        // service-member section moves, so a layout is only reused for the
        // member it was built for.
        std::string user_id;
        tk::CachedTextLayout name;
        tk::CachedTextLayout uid;
        tk::CachedTextLayout role;
    };
    std::vector<MemberLayout> member_layouts_;

    // Content-local y of separators/rows (see rect comment above).
    float notif_sep_y_ = 0.0f;
    float tags_sep_y_ = 0.0f;
    float tags_row_y_ = 0.0f;

    std::string press_link_url_;
    std::string hover_link_url_; // non-empty while pointer is over a topic link
    int hover_member_ = -1;
    int press_member_ = -1;
    float content_height_ = 0.0f; // total scrollable content height, updated each arrange

    ImageProvider image_provider_;
    PresenceProvider presence_provider_;
    std::int64_t users_default_ = 0;
    // A row's display name (or user id), plus its role label when it has one.
    std::string member_access_name_(const tesseract::RoomMember& mem) const;
    MemberActionsProvider member_actions_provider_;

    // Member-row context menu — renders in its own native popup surface (see
    // PopupMenu's doc comment), so it's never painted/hit-tested here.
    PopupMenu* member_menu_ = nullptr;

    static constexpr float kAvatarD = 72.0f;
    static constexpr float kAvatarSmall = 32.0f;
    static constexpr float kPadX = 16.0f;
    static constexpr float kPadY = 12.0f;
    static constexpr float kHeaderH = 48.0f;
    static constexpr float kButtonH = 36.0f;
    static constexpr float kMemberRowH = 44.0f;
    static constexpr float kMediaRowH = 36.0f;
    static constexpr float kSmallEditH = 28.0f;
    static constexpr int kTopicMaxLines = 5;    // wrapped-topic display cap
    static constexpr float kTopicEditH = 80.0f; // editable-area height

    // Measure the wrapped topic and set topic_truncated_. Returns the display
    // height for the topic block (1..kTopicMaxLines lines). Builds and caches
    // topic_layout_ as a side effect.
    float measure_topic_height_(tk::CanvasFactory& factory, float max_w);
};

class RoomInfoPanel : public tk::Widget
{
protected:
    // host() is nullable: when null (e.g. unit tests constructing the panel
    // detached), body_'s topic_field_ is skipped — topic_field() stays null.
    RoomInfoPanel();
    TK_WIDGET_FACTORY_FRIEND(RoomInfoPanel)

public:
    static constexpr float kPanelW = RoomInfoPanelBody::kPanelW;
    static constexpr float kHeaderBarH = 44.0f;  // fixed non-scrolling header strip
    static constexpr float kHeaderBtnSz = 32.0f; // settings/close icon buttons

    ~RoomInfoPanel() override = default;

    void open(const tesseract::RoomInfo& info);
    void refresh_info(const tesseract::RoomInfo& info); // update without resetting state
    void close();
    bool is_open() const
    {
        return open_;
    }

    void set_members(std::vector<tesseract::RoomMember> members);

    // Set the current per-room notification mode. No-op when the panel is closed.
    void set_notification_mode(std::string mode);

    // Update the locally-known media (image/video) count shown by the
    // "Media (N)" row. Stored regardless of open state (so it's correct the
    // instant the panel next opens); RoomView pushes this right before
    // open() and on every timeline mutation while the panel is open. No-op
    // if the value is unchanged, so unrelated timeline updates don't
    // invalidate the cached text layout or force a repaint.
    void set_media_count(int count);

    // Show/hide the "Requests to join" row (MSC2403). Called by the shell
    // whenever RoomInfoPanel opens — visible only when the room is knock/
    // knock_restricted AND the current user can invite or kick (see
    // Client::can_invite_users/can_kick_users). No live count: the panel
    // this row opens (KnockRequestsPanel) subscribes to the live list and
    // shows the count itself; showing one here too would need this panel to
    // hold its own duplicate subscription for as long as it's open, purely
    // to keep a summary badge in sync. No-op if unchanged.
    void set_knock_requests_visible(bool visible);

    // Show the "Invite people" button. Pushed by the shell whenever this
    // panel opens (see Client::can_invite_users) — hidden by default. No-op
    // if unchanged.
    void set_invite_visible(bool visible);

    using ImageProvider = RoomInfoPanelBody::ImageProvider;
    using PresenceProvider = RoomInfoPanelBody::PresenceProvider;
    void set_avatar_provider(ImageProvider p);
    void set_presence_provider(PresenceProvider p);
    void set_default_power_level(std::int64_t level);

    using MemberActions = RoomInfoPanelBody::MemberActions;
    using MemberActionsProvider = RoomInfoPanelBody::MemberActionsProvider;
    // See RoomInfoPanelBody::set_member_actions_provider. Pushed by the
    // shell whenever this panel opens.
    void set_member_actions_provider(MemberActionsProvider p);

    // Test-only access to the body (member-row rects are body-local).
    RoomInfoPanelBody* body_for_test() const
    {
        return body_;
    }

    // Puts back the topic a failed save had shown.
    void topic_save_failed(const std::string& attempted);

    // Self-owned topic-edit control — see tk::TextArea. Non-null whenever
    // this panel was constructed with a real Host.
    tk::TextArea* topic_field() const;

    void on_theme_changed(const tk::Theme& t) override;

    // Fired when editing_topic_ flips so the shell can relayout the surface
    // and show/hide the NativeTextArea overlay.
    std::function<void()> on_layout_changed;

    // Shell callbacks
    std::function<void(std::string room_id)> on_fetch_notification_mode;
    std::function<void(std::string room_id, std::string)> on_notification_mode_changed;
    std::function<void(std::string room_id, bool)> on_favourite_changed;
    std::function<void(std::string room_id, bool)> on_low_priority_changed;
    std::function<void(std::string room_id)> on_fetch_members;
    std::function<void(std::string room_id, std::string t)> on_save_topic;
    std::function<void(std::string room_id)> on_leave_room;

    // Fired when the "Invite people" button is clicked. RoomView closes
    // this panel and opens its InviteDialog.
    std::function<void(std::string room_id)> on_invite_requested;
    // Fired when the "Export History" button is clicked. The shell opens
    // the shared ExportHistoryDialog for this room.
    // Forwards to the body (see RoomInfoPanelBody::set_export_available).
    void set_export_available(bool available);
    bool export_available() const;
    std::function<void(std::string room_id)> on_export_history_requested;
    // Fired when the user clicks the "Media (N)" row.
    std::function<void(std::string room_id)> on_media_view_requested;
    std::function<void(std::string user_id, std::string display_name, std::string avatar_url)>
        on_member_clicked;
    // Fired from paint() when a visible member row's avatar is a cache miss
    // (image_provider_ returned nullptr) — mirrors RoomListView's
    // on_room_avatar_needed: only members actually scrolled into view in the
    // open panel trigger a fetch. Safe to fire on every paint of that row;
    // the shell's own dedup (media_fetches_in_flight_) makes repeat calls a
    // no-op until the fetch resolves.
    std::function<void(const tesseract::RoomMember&)> on_member_avatar_needed;
    std::function<void(std::string avatar_url, std::string display_name)> on_avatar_clicked;
    std::function<void(std::string url)> on_link_clicked;
    std::function<void(std::string url)> on_link_hovered;
    std::function<void()> on_close;
    // Fired when the wrench icon is clicked. The shell closes this panel
    // and opens RoomSettingsView in its place.
    std::function<void()> on_room_settings_requested;
    // Fired when the "Requests to join (N)" row is clicked. The shell closes
    // this panel and opens KnockRequestsPanel in its place (mirrors
    // on_room_settings_requested).
    std::function<void(std::string room_id)> on_knock_requests_view_requested;
    // Fired by the member-row context menu's "Kick user…" / "Ban user…"
    // items (enabled only when MemberActionsProvider allows). RoomView
    // confirms (with an optional reason) before forwarding to the shell.
    std::function<void(std::string room_id, std::string user_id, std::string display_name)>
        on_kick_member;
    std::function<void(std::string room_id, std::string user_id, std::string display_name)>
        on_ban_member;
    // Fired by the member-row context menu's "Change power level…" item
    // (shown only when MemberActionsProvider allows). `current_level` is the
    // member's level, `own_level` the current user's.
    std::function<void(std::string room_id, std::string user_id, std::string display_name,
                       std::string avatar_url, std::int64_t current_level, std::int64_t own_level)>
        on_change_power_level;

    // tk::Widget overrides
    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    // Only the fixed chrome (backdrop, panel background/border) is painted
    // here; body_/settings_btn_/close_btn_ paint via the default
    // paint_children() (see widget.h) since they're ordinary add_child()
    // children now that body_ owns and clips its own scrollable content.
    void paint_before_children(tk::PaintCtx&) override;
    bool on_pointer_down(tk::Point local) override;
    void on_pointer_up(tk::Point local, bool inside_self) override;

    // Accessibility: a Group announcing the (canvas-painted) room name +
    // topic; the panel's buttons + member rows attach under it.
    tk::Role access_role() const override
    {
        return open_ ? tk::Role::Group : tk::Role::None;
    }
    std::string access_name() const override;

private:
    bool open_ = false;

    tk::Button* close_btn_ = nullptr;
    tk::Button* settings_btn_ = nullptr;

    RoomInfoPanelBody* body_ = nullptr;

    // Layout rects (world-space, updated each arrange)
    tk::Rect panel_rect_{};
    tk::Rect backdrop_rect_{};

    bool press_backdrop_ = false;
};

} // namespace tesseract::views
