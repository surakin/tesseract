#pragma once

// One row of "avatar + display name + Matrix ID". Reused by the sidebar
// user-strip on every platform and by every row of the multi-account picker.
// Avatar bytes resolve through an `image_provider` lambda the host wires up;
// missing or unfetched URLs fall back to the canvas's initials disc.

#include "tk/canvas.h"
#include "tk/keyboard_target.h"
#include "tk/widget.h"

#include <functional>
#include <memory>
#include <string>

namespace tesseract::views
{

class UserInfo : public tk::Widget
{
public:
    UserInfo();
    // The strip opens the account picker when clicked.
    tk::CursorShape cursor() const override
    {
        return on_primary ? tk::CursorShape::Pointer : tk::CursorShape::Default;
    }
    ~UserInfo() override = default;

    // ----- Content ----------------------------------------------------------

    void set_display_name(std::string name);
    void set_user_id(std::string user_id);    // shown under display_name
    void set_avatar_url(std::string mxc_url); // empty → initials fallback

    // Optional: resolve the avatar URL on every paint instead of using the
    // value from set_avatar_url(). The sidebar strip uses this so it can show
    // the active room's own avatar and follow room switches without the host
    // re-populating the widget. Must be cheap (a cache lookup). It may start an
    // idempotent, deduped lookup as a side effect (the same lazy
    // fetch-on-paint pattern as on_avatar_needed).
    using AvatarUrlProvider = std::function<std::string()>;
    void set_avatar_url_provider(AvatarUrlProvider provider);

    // MSC4426 status — a third text line below the Matrix ID. Only rendered
    // when set_status_line_enabled(true) (the sidebar strip; NOT AccountPicker
    // rows). With both parts empty the line shows a "Click to set status"
    // placeholder — unless set_status_editable(false) (server lacks MSC4133
    // profile fields), which drops the placeholder and routes status-line
    // clicks to on_primary; the row keeps its height either way. A pointer-up
    // inside the status line fires on_status_clicked
    // instead of on_primary.
    void set_status(std::string emoji, std::string text);
    void set_status_line_enabled(bool enabled);
    void set_status_editable(bool editable);

    // Host hook: given an mxc:// URL, return a decoded image or null. The
    // shell typically reads a `tk_avatars_` cache and kicks off an async
    // fetch on miss; the UserInfo doesn't care which.
    using ImageProvider = std::function<const tk::Image*(const std::string& mxc)>;
    void set_image_provider(ImageProvider provider);

    // Fired from paint() when image_provider_ misses on a non-empty
    // avatar_url_ (e.g. the shell flushed its avatar cache after a display
    // scale change). Mirrors RoomListView::on_room_avatar_needed's
    // lazy-fetch-on-visible pattern so the avatar self-heals without
    // requiring an explicit re-populate call from the host.
    std::function<void(const std::string& /*mxc*/)> on_avatar_needed;

    // Visual marker on the right side. Used by AccountPicker to flag the
    // currently-active row.
    void set_active_indicator(bool on);
    bool active_indicator() const
    {
        return active_indicator_;
    }

    // Icon-only mode for the collapsed sidebar: renders just the avatar,
    // centred, with no name / Matrix ID / status line.
    void set_icon_only(bool on);
    // Smaller avatar for the icon-only strip (compact room list); 0 restores the default.
    void set_icon_avatar_size(float size)
    {
        icon_avatar_size_ = size;
    }
    bool icon_only() const
    {
        return icon_only_;
    }

    // Small dot on the avatar's corner, independent of active_indicator_.
    // Used by the sidebar user-strip (some *other* signed-in account has an
    // unread notification) and by AccountPicker rows (*this* account has
    // one).
    void set_notification_dot(bool on);
    bool notification_dot() const
    {
        return notification_dot_;
    }

    // Warning badge on the avatar's opposite corner from the notification
    // dot (so both can show at once). Used by the sidebar user-strip to flag
    // that the current session is not verified.
    void set_warning_dot(bool on);
    bool warning_dot() const
    {
        return warning_dot_;
    }

    const std::string& display_name() const
    {
        return display_name_;
    }
    const std::string& user_id() const
    {
        return user_id_;
    }
    const std::string& avatar_url() const
    {
        return avatar_url_;
    }

    // ----- Callbacks --------------------------------------------------------

    /// Fires on pointer-up that lands back inside the row (matching the
    /// Button click convention). World coords are passed through so account-
    /// picker hosts can position child popovers relative to the row.
    std::function<void(tk::Point world)> on_primary;

    /// Right-click / secondary affordance. tk's Widget API doesn't
    /// differentiate left vs right pointer events natively, so the host
    /// dispatches this callback directly on its platform-native
    /// right-click signal: `if (info.on_secondary) info.on_secondary(p);`.
    std::function<void(tk::Point world)> on_secondary;

    /// Fired instead of on_primary when a click lands on the status line
    /// (only possible when set_status_line_enabled(true)). Wired by the
    /// sidebar strip to open Settings → Account.
    std::function<void()> on_status_clicked;

    // ----- tk::Widget overrides --------------------------------------------

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint(tk::PaintCtx&) override;

    bool on_pointer_down(tk::Point local) override;
    void on_pointer_up(tk::Point local, bool inside_self) override;

    // Keyboard access for the sidebar strip (AccountPicker rows stay
    // mouse/list-driven, so it's opt-in). When on, the strip is a Tab stop:
    // Enter/Space fires on_keyboard_activate (falling back to on_primary at
    // the strip's centre), the context-menu key fires on_secondary, and the
    // editable status line becomes its own Tab stop firing on_status_clicked.
    void set_keyboard_focusable(bool on)
    {
        keyboard_focusable_ = on;
    }
    std::function<void()> on_keyboard_activate;
    bool focusable() const override
    {
        return keyboard_focusable_ && enabled_;
    }
    bool focus_on_click() const override
    {
        return false;
    }
    bool on_key_down(const tk::KeyEvent& e) override;
    bool on_context_menu_key() override;
    bool on_pointer_move(tk::Point local) override;
    void on_pointer_leave() override;

    // Row is a clickable target (on_primary) in every current use — the
    // account-picker list and the sidebar user strip — so Button is the
    // closest match. Keyboard-focusable only via set_keyboard_focusable().
    tk::Role access_role() const override
    {
        return tk::Role::Button;
    }
    // Combines both identity fields so a screen reader gets the full
    // picture in one announcement, mirroring the initials-fallback
    // priority paint() already uses (display name first, user id as
    // fallback/qualifier).
    std::string access_name() const override
    {
        std::string base;
        if (display_name_.empty())
        {
            base = user_id_;
        }
        else if (user_id_.empty())
        {
            base = display_name_;
        }
        else
        {
            base = display_name_ + " (" + user_id_ + ")";
        }
        if (status_line_enabled_ && !status_text_.empty())
        {
            base += " — " + status_text_;
        }
        return base;
    }
    // active_indicator_ marks "the currently active account" in its one
    // real use (AccountPicker) — the natural accessibility equivalent is
    // the selected item in a list of choices.
    tk::AccessState access_state() const override
    {
        tk::AccessState s;
        s.selected = active_indicator_;
        return s;
    }

private:
    void invalidate_text(); // drop cached text layouts when content changes

    std::string display_name_;
    std::string user_id_;
    std::string avatar_url_;
    AvatarUrlProvider avatar_url_provider_;
    std::string status_emoji_;
    std::string status_text_;
    bool keyboard_focusable_ = false;
    // Tab stop for the editable status line (see set_keyboard_focusable).
    tk::KeyboardTarget* status_target_ = nullptr;
    bool status_line_enabled_ = false;
    bool status_editable_ = true;
    bool active_indicator_ = false;
    bool notification_dot_ = false;
    bool warning_dot_ = false;
    bool icon_only_ = false;
    float avatar_size_ = 44.0f;
    // Avatar size used in icon-only mode when set (>0); 0 = same as avatar_size_.
    float icon_avatar_size_ = 0.0f;
    float shown_avatar_() const
    {
        return icon_only_ && icon_avatar_size_ > 0.0f ? icon_avatar_size_ : avatar_size_;
    }
    ImageProvider image_provider_;

    // Cached layouts — rebuilt lazily inside paint() when the content or
    // surface factory changes.
    tk::CachedTextLayout name_layout_;
    tk::CachedTextLayout uid_layout_;
    // Status line: the emoji is drawn a touch larger than the text run, so
    // it gets its own layout beside status_layout_ (the text, or the whole
    // placeholder string).
    tk::CachedTextLayout status_emoji_layout_;
    tk::CachedTextLayout status_layout_;

    // World-space bounds of the drawn status line, cached each paint() for
    // on_pointer_up() hit-testing. Empty when the status line isn't shown.
    tk::Rect status_rect_{};

    bool hovered_ = false;
    bool pressed_ = false;
};

} // namespace tesseract::views
