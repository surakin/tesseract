#pragma once

// tk::TextArea — a canvas-tree widget that owns and positions a native
// multi-line text area overlay, and participates fully in the tk-level
// keyboard-focus system (Tab/Shift-Tab traversal, click-to-focus) alongside
// ordinary canvas widgets. Mirrors tk::TextField (see text_field.h) for the
// single-line control; the two differ in exactly one place, called out on
// push_popup_nav() below: TextField always claims Tab/Shift-Tab for canvas
// focus traversal before any pushed handler runs, but TextArea's consumers
// (the compose bar's mention/slash/shortcode/gif popups) need to claim
// Tab/Shift-Tab themselves for suggestion-cycling, so TextArea gives its
// pushed handler stack first refusal on every NavKey and only falls back to
// canvas traversal when nothing in the stack consumes it.
//
// Reserves layout space like a plain Label (draws nothing itself — the
// native control paints on top) and positions the native control directly
// from its own arrange(), replacing the old pattern of a separate
// placeholder Label whose bounds() had to be read and reapplied by an
// external "position_overlay()"-style pass.

#include "controls.h"
#include "host.h"

#include <tesseract/mentions.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tk
{

class TextArea : public Label
{
protected:
    // `min_height` is the minimum vertical space to reserve (and the
    // minimum height handed to the native control) — mirrors
    // tk::TextField's constructor convention. Auto-grow above this floor
    // is the caller's responsibility (via natural_height()/
    // set_on_height_changed() below); this widget does not own a max-height
    // clamp — it just applies whatever bounds its caller computed. Host
    // comes from host() (inherited, valid from the first line of this
    // constructor's body — see widget.h), not a parameter.
    // Does NOT create the native control — see ensure_native_() below.
    explicit TextArea(float min_height);
    TK_WIDGET_FACTORY_FRIEND(TextArea)

public:
    void set_text(std::string text);
    std::string text() const;
    void set_placeholder(std::string text);
    // Accessible label (what a screen reader calls the field), e.g. the
    // composer's "Message {room}". Falls back to the placeholder. Must be
    // tk::tr()'d by the caller.
    void set_accessible_name(std::string name);
    void set_text_color(Color c);
    void on_fonts_changed() override;
    void on_theme_changed(const Theme& t) override;
    void set_font_role(FontRole role);

    // Last value passed to set_visible() — matches
    // NativeTextArea::visible()'s "defaults to true, tracks the
    // hidden→visible transition" semantics some shells rely on for prefill.
    bool visible() const;

    // Natural content height for the caller's auto-grow clamp (e.g.
    // ComposeBar's [min, max] envelope), and a hook fired whenever it
    // changes so the caller can re-run that clamp. This widget already
    // requests its own relayout (via Host::mark_needs_relayout(), which is
    // safe to call unconditionally — see that method's doc comment in
    // host.h) whenever the native control's height changes, so `cb` only
    // needs to update the caller's own natural-height bookkeeping, not
    // trigger a relayout itself.
    float natural_height() const;
    void set_on_height_changed(std::function<void(float)> cb);

    void set_on_changed(std::function<void(const std::string&)> cb);
    void set_on_submit(std::function<void()> cb);

    // Notifies whenever this area's native OS focus changes, after the
    // internal native-sync guard logic below has already run — mirrors
    // tk::TextField::set_on_focus_changed.
    void set_on_focus_changed(std::function<void(bool)> cb);

    // Cursor / selection / pill-insertion API — thin pass-throughs to the
    // wrapped NativeTextArea. See host.h's NativeTextArea for the full
    // contract of each.
    void insert_at_cursor(std::string text);
    Rect cursor_rect() const;
    void replace_range(int start, int end, std::string text);
    int cursor_byte_pos() const;
    void insert_mention(int start, int end, const std::string& user_id,
                        const std::string& display_name, bool is_room, const Image* avatar);
    void insert_emoticon(int start, int end, const std::string& shortcode,
                         const std::string& mxc_url, const Image* image);
    std::vector<tesseract::MentionSeg> composer_draft() const;
    void set_cursor_byte_pos(int byte_pos);
    void set_mention_colors(const MentionColors& colors);
    void refresh_mention_avatar(const std::string& user_id, const Image* avatar);
    void refresh_room_mention_avatar(const Image* avatar);

    // Fired when Up is pressed while the area is empty and no popup is
    // open — used to load the last own message for editing. See
    // NativeTextArea::set_on_edit_last.
    void set_on_edit_last(std::function<bool()> cb);

    // See NativeTextArea for these three.
    std::pair<int, int> selection_byte_range() const;
    void set_selection_byte_range(int start, int end);
    void set_on_shortcut(NativeTextArea::ShortcutHandler cb);
    void begin_edit_group();
    void end_edit_group();

    void set_on_image_paste(NativeTextArea::ImagePasteHandler cb);
    void set_on_file_paste(NativeTextArea::FilePasteHandler cb);
    void set_image_resolver(std::function<const Image*(const std::string& uri)> cb);

    // Stackable navigation-key handler chain: any number of independent
    // installers can layer popup-list navigation onto this area without
    // clobbering each other. Tried most-recently-pushed first, for every
    // NavKey INCLUDING Tab/ShiftTab — unlike tk::TextField, which always
    // claims Tab/ShiftTab for canvas traversal before consulting this
    // stack. Falls back to Host::advance_focus() only once nothing in the
    // stack consumes the key, so composer popups (which claim Tab/ShiftTab
    // for suggestion-cycling) keep working, while plain areas with no
    // pushed handler (the topic-edit / paste-catcher uses) still get
    // ordinary Tab-advances-focus behavior.
    void push_popup_nav(std::function<bool(NavKey)> cb);
    void pop_popup_nav();

    // See tk::TextField::set_overlay_inset() — same rationale, mirrored
    // here. Defaults to 2px; pass 0.0f to opt out (e.g. ComposeBar, which
    // already insets its text rect inside the card and clips its paint).
    void set_overlay_inset(float inset)
    {
        overlay_inset_ = inset;
    }

    void set_enabled(bool enabled) override;

    // Shadows Widget::set_visible (not virtual) so this widget's own
    // visible_ flag and the native control's OS-level visibility always
    // move together — mirrors tk::TextField::set_visible, including its
    // same-value native-forward guard (see that header's comment for the
    // full rationale). Must compare against Widget::visible() specifically,
    // NOT this class's own visible() override just below: that one forwards
    // to the native area_->visible() and returns false unconditionally when
    // area_ is null (e.g. a headless test Host), so using it here would
    // misclassify every set_visible(false) on a null-backed TextArea as
    // "redundant" and skip Widget::set_visible() itself, permanently
    // desyncing visible_ from reality.
    void set_visible(bool v);

    // Widget hook — see tk::TextField::on_effective_visibility_changed_.
    void on_effective_visibility_changed_(bool now_visible) override;

    // Programmatic focus, routed through Host::request_focus()/
    // clear_focus() so a caller-driven focus change stays in sync with
    // tk-level focus tracking exactly like a Tab-driven one.
    void set_focused(bool focused);

    void arrange(LayoutCtx& ctx, Rect bounds) override;
    void paint(PaintCtx& ctx) override;
    void on_scale_changed(float scale_factor) override;

    // See tk::TextField::on_pointer_down's doc comment — same rationale,
    // mirrored here for TextArea.
    bool on_pointer_down(Point local) override;
    void on_pointer_drag(Point local) override;
    void on_pointer_up(Point local, bool inside_self) override;

    // See NativeTextField::set_hovering()'s doc comment in host.h — same
    // rationale, mirrored here for TextArea.
    bool on_pointer_move(Point local) override;
    void on_pointer_leave() override;

    // Hover-based wheel scroll — see NativeTextArea::forward_wheel's doc
    // comment in host.h for why this exists (Win32's region-clipped
    // BetterTextArea doesn't get real wheel input for free the way a
    // genuinely on-screen native control would).
    bool on_wheel(Point local, float dx, float dy, bool is_touchpad = false) override;

    bool focusable() const override
    {
        return enabled_ && area_ != nullptr;
    }
    bool holds_native_focus() const override
    {
        return area_ != nullptr;
    }

    // See tk::TextField::access_role()'s identical comment — the "native
    // overlay already has OS-level accessibility" assumption this used to
    // rest on is disproven (confirmed for Qt6's WA_DontShowOnScreen native
    // control; suspected elsewhere), so this widget drives its own
    // accessible identity instead.
    Role access_role() const override
    {
        return Role::TextInput;
    }
    // Falls back to the placeholder when empty — see TextField's identical
    // access_name() rationale.
    std::string access_name() const override
    {
        if (!accessible_name_.empty())
        {
            return accessible_name_;
        }
        std::string t = text();
        return t.empty() ? placeholder_ : t;
    }

    // See tk::TextField::on_focus_gained for why syncing_from_native_
    // guards against redundant set_focused() calls back into a native
    // control that just told us it changed on its own.
    void on_focus_gained() override
    {
        if (area_ && !syncing_from_native_)
        {
            area_->set_focused(true);
        }
        if (on_focus_changed_cb_)
        {
            on_focus_changed_cb_(true);
        }
    }
    void on_focus_lost() override
    {
        if (area_ && !syncing_from_native_)
        {
            area_->set_focused(false);
        }
        if (on_focus_changed_cb_)
        {
            on_focus_changed_cb_(false);
        }
    }

private:
    // See tk::TextField::ensure_native_() — same rationale, mirrored here,
    // including the creating_native_ reentrancy guard (Qt6's
    // QWidget::render()-during-construction can reach back into
    // Host::relayout() before area_ is assigned).
    // Called from set_visible(true) and arrange(), not the constructor.
    void ensure_native_();
    bool creating_native_ = false;

    // Forwards to on_height_changed_cb_ (if set) then requests a relayout —
    // the single place that owns the height-changed → relayout dance
    // (see set_on_height_changed()'s doc comment above), instead of every
    // owner hand-rolling it. Called from the native area's own
    // set_on_height_changed callback (wired in ensure_native_()) and once
    // more there to seed the initial natural height.
    void notify_height_changed_(float h);
    std::function<void(float)> on_height_changed_cb_;

    std::unique_ptr<NativeTextArea> area_;
    float min_height_;
    float overlay_inset_ = 2.0f;
    bool syncing_from_native_ = false;
    // Set by set_placeholder(); read by access_name() as the empty-field
    // fallback — see TextField::placeholder_'s identical comment.
    std::string placeholder_;
    std::string accessible_name_;
    std::function<void(bool)> on_focus_changed_cb_;
    std::vector<std::function<bool(NavKey)>> nav_handlers_;
    // See tk::TextField::last_bg_pushed_ — same rationale, mirrored here.
    std::optional<Color> last_bg_pushed_;

    // State set through the setters below before area_ exists, replayed by
    // ensure_native_() once it does — see tk::TextField::PendingState. Only
    // covers plain single-value setters; the cursor/mention/emoticon
    // mutation API (insert_at_cursor, replace_range, insert_mention,
    // insert_emoticon) and read-only queries (cursor_rect, cursor_byte_pos,
    // composer_draft, natural_height, visible) are left exactly as they are
    // today — already null-safe, and every real caller only reaches them
    // after this area has already been shown (composer/paste-catcher usage
    // both call set_visible(true) before anything else), so they never
    // observe a not-yet-created area_ in practice.
    struct PendingState
    {
        std::optional<std::string> text;
        std::optional<std::string> placeholder;
        std::optional<Color> text_color;
        std::optional<bool> enabled;
        std::function<void(const std::string&)> on_changed;
        std::function<void()> on_submit;
        std::optional<MentionColors> mention_colors;
        std::function<bool()> on_edit_last;
        NativeTextArea::ShortcutHandler on_shortcut;
        NativeTextArea::ImagePasteHandler on_image_paste;
        NativeTextArea::FilePasteHandler on_file_paste;
        std::function<const Image*(const std::string&)> image_resolver;
    };
    std::optional<FontRole> font_role_; // last role set; re-applied on a font change
    PendingState pending_;
};

} // namespace tk
