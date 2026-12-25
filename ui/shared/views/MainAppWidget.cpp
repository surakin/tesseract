#include "MainAppWidget.h"

#include "icons.h"
#include "media_utils.h"
#include "shortcut_registry.h"
#include "sidebar_metrics.h"
#include "SpacePickerView.h"
#include "tk/access_tree.h"
#include "tk/i18n.h"
#include "tk/keyboard_target.h"
#include "tk/layout.h"
#include "tk/svg.h"
#include "tk/theme.h"

#include <tesseract/visual.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace tesseract::views
{

namespace
{

bool point_in_rect(tk::Point p, tk::Rect r)
{
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h;
}

} // namespace

class MainAppWidget::SpaceNavWidget : public tk::Widget
{
public:
    SpaceNavWidget()
    {
        auto back = tk::create_widget<tk::Button>(
            this, "",
            [this]
            {
                if (on_back)
                {
                    on_back();
                }
            },
            tk::Button::Variant::Icon);
        back->set_accessible_name(tk::tr("Back"));
        back_btn_ = add_child(std::move(back));

        auto name = tk::create_widget<tk::Label>(this, "", tk::FontRole::Body);
        name_lbl_ = add_child(std::move(name));
        name_lbl_->set_halign(tk::TextHAlign::Leading);
        name_lbl_->set_trim(tk::TextTrim::Ellipsis);

        // Keyboard stand-in for the clickable avatar + name (on_header).
        header_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
        header_target_->set_accessible_name(tk::tr("Space home"));
        header_target_->on_activate = [this]
        {
            if (on_header)
            {
                on_header();
            }
        };
    }

    std::function<void()> on_back;
    std::function<void()> on_header;

    void set_avatar_provider(std::function<const tk::Image*(const std::string&)> provider)
    {
        avatar_provider_ = std::move(provider);
    }

    void set_space(std::string_view name, std::string_view avatar_url)
    {
        space_name_ = std::string(name);
        avatar_url_ = std::string(avatar_url);
        if (name_lbl_)
        {
            name_lbl_->set_text(space_name_);
        }
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return {constraints.w, kHeight};
    }

    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override
    {
        bounds_ = bounds;
        const float btn_y = bounds.y + (kHeight - 24.0f) / 2.0f;
        if (back_btn_)
        {
            back_btn_->arrange(ctx, {bounds.x + kPad, btn_y, kBtnW, 24.0f});
        }

        constexpr float kNameH = 18.0f;
        const float name_x = bounds.x + kPad + kBtnW + kPad + kAvatarSize + kPad;
        const float name_w = std::max(0.0f, bounds.x + bounds.w - name_x - kPad);
        if (name_lbl_)
        {
            name_lbl_->arrange(ctx, {name_x, bounds.y + (kHeight - kNameH) * 0.5f, name_w, kNameH});
        }
        if (header_target_)
        {
            tk::Rect r = header_rect_();
            r.y += 3.0f;
            r.h -= 6.0f;
            header_target_->arrange(ctx, r);
            header_target_->set_accessible_description(space_name_);
        }
    }

    void paint(tk::PaintCtx& ctx) override
    {
        const auto& pal = ctx.theme.palette;
        ctx.canvas.fill_rect(bounds_, pal.chrome_bg);

        if (header_hovered_ || header_pressed_)
        {
            tk::Rect r = header_rect_();
            r.x += kPad;
            r.w = std::max(0.0f, r.w - 2.0f * kPad);
            ctx.canvas.fill_rounded_rect(r, kHoverRadius,
                                         header_pressed_ ? pal.subtle_pressed : pal.subtle_hover);
            tk::paint_hc_hover_outline(ctx.canvas, ctx.theme, r, kHoverRadius);
        }

        if (name_lbl_)
        {
            name_lbl_->paint(ctx);
        }

        const tk::Point avatar_centre{bounds_.x + kPad + kBtnW + kPad + kAvatarSize * 0.5f,
                                      bounds_.y + kHeight * 0.5f};
        const bool has_provider = avatar_provider_ && !avatar_url_.empty();
        const tk::Image* space_img = has_provider ? avatar_provider_(avatar_url_) : nullptr;
        if (has_provider || !space_name_.empty())
        {
            draw_avatar(ctx.canvas, space_img, avatar_centre, kAvatarSize, space_name_,
                        pal.avatar_initials_bg, pal.avatar_initials_text);
        }

        if (back_btn_)
        {
            back_btn_->paint(ctx);
            back_icon_.draw(ctx.canvas, ctx.factory, kArrowLeftSvg, back_btn_->bounds(), kNavIconPx,
                            pal.text_primary);
        }
    }

    bool on_pointer_down(tk::Point local) override
    {
        if (!on_header)
        {
            return false;
        }
        if (point_in_rect({bounds_.x + local.x, bounds_.y + local.y}, header_rect_()))
        {
            header_pressed_ = true;
            return true;
        }
        return false;
    }

    void on_pointer_up(tk::Point local, bool inside_self) override
    {
        const bool was_pressed = header_pressed_;
        header_pressed_ = false;
        if (!was_pressed || !inside_self || !on_header)
        {
            return;
        }

        if (point_in_rect({bounds_.x + local.x, bounds_.y + local.y}, header_rect_()))
        {
            on_header();
        }
    }

    bool on_pointer_move(tk::Point local) override
    {
        const bool prev = header_hovered_;
        header_hovered_ =
            on_header && point_in_rect({bounds_.x + local.x, bounds_.y + local.y}, header_rect_());
        return header_hovered_ != prev;
    }

    void on_pointer_leave() override
    {
        header_hovered_ = false;
        header_pressed_ = false;
    }

    // Base Widget::dispatch_pointer_move stops recursion at the deepest
    // child under the cursor (unlike dispatch_pointer_down, which bubbles).
    // name_lbl_ covers most of header_rect_(), so without this override the
    // default recursion would hand hover off to the label and our own
    // on_pointer_move (which drives the header hover highlight) would never
    // run except over the small gap next to it. Only back_btn_ needs its
    // own hover handling, so recurse into that child and nothing else.
    tk::Widget* dispatch_pointer_move(tk::Point world, bool* dirty = nullptr) override
    {
        if (!visible() || !contains_world(world))
        {
            return nullptr;
        }
        if (back_btn_ && back_btn_->visible())
        {
            if (tk::Widget* hit = back_btn_->dispatch_pointer_move(world, dirty))
            {
                return hit;
            }
        }
        tk::Point local{world.x - bounds_.x, world.y - bounds_.y};
        if (on_pointer_move(local) && dirty)
        {
            *dirty = true;
        }
        return this;
    }

private:
    tk::KeyboardTarget* header_target_ = nullptr;

    tk::Rect header_rect_() const
    {
        return {bounds_.x + kPad + kBtnW, bounds_.y, std::max(0.0f, bounds_.w - kPad - kBtnW),
                kHeight};
    }

    static constexpr float kHeight = MainAppWidget::kSpaceNavH;
    static constexpr float kBtnW = 32.0f;
    static constexpr float kPad = 4.0f;
    static constexpr float kAvatarSize = MainAppWidget::kNavAvatarSize;
    static constexpr float kNavIconPx = 16.0f;
    static constexpr float kHoverRadius = tesseract::visual::kRadiusSM;

    tk::Button* back_btn_ = nullptr;
    tk::Label* name_lbl_ = nullptr;
    tk::IconCache back_icon_;
    bool header_pressed_ = false;
    bool header_hovered_ = false;
    std::string space_name_;
    std::string avatar_url_;
    std::function<const tk::Image*(const std::string&)> avatar_provider_;
};

class MainAppWidget::SidebarWidget : public tk::Widget
{
public:
    explicit SidebarWidget(tk::Host* host)
    {
        auto picker = std::make_unique<SpacePickerView>();
        picker_ = add_child(std::move(picker));
        picker_->set_visible(false);

        auto nav = std::make_unique<SpaceNavWidget>();
        space_nav_ = add_child(std::move(nav));
        space_nav_->set_visible(false);

        auto rlv = tk::create_root_widget<RoomListView>(host);
        room_list_view_ = add_child(std::move(rlv));

        auto ui = std::make_unique<UserInfo>();
        user_info_ = add_child(std::move(ui));
    }

    SpacePickerView* space_picker() const
    {
        return picker_;
    }
    SpaceNavWidget* space_nav() const
    {
        return space_nav_;
    }
    RoomListView* room_list_view() const
    {
        return room_list_view_;
    }
    UserInfo* user_info() const
    {
        return user_info_;
    }
    // Height of the user-info strip as of the last arrange().
    float user_strip_h() const
    {
        return user_strip_h_;
    }

    void set_space_nav(bool show, std::string_view space_name, std::string_view avatar_url)
    {
        space_nav_visible_ = show;
        if (space_nav_)
        {
            space_nav_->set_visible(show);
            space_nav_->set_space(show ? space_name : std::string_view{},
                                  show ? avatar_url : std::string_view{});
        }
    }

    void set_avatar_provider(std::function<const tk::Image*(const std::string&)> provider)
    {
        if (space_nav_)
        {
            space_nav_->set_avatar_provider(std::move(provider));
        }
    }

    // Width of the space-picker column (0 hides it).
    void set_picker_width(float w)
    {
        picker_w_ = w;
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return {kSidebarW, constraints.h};
    }

    // Vertical stack: [ picker | (space header + room list) ] over the
    // full-width user-info strip, so the strip runs under the picker too.
    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override
    {
        bounds_ = bounds;

        // The strip is as tall as UserInfo needs for the current fonts, but
        // never shorter than the design height.
        if (user_info_)
        {
            user_strip_h_ = std::max(kUserStripBaseH,
                                     std::ceil(user_info_->measure(ctx, {bounds.w, bounds.h}).h));
        }
        const float user_strip_y = bounds.y + bounds.h - user_strip_h_;
        if (user_info_)
        {
            user_info_->arrange(ctx, {bounds.x, user_strip_y, bounds.w, user_strip_h_});
        }

        const float pw = std::min(picker_w_, bounds.w);
        if (picker_)
        {
            picker_->set_visible(pw > 0.0f);
            picker_->arrange(ctx, pw > 0.0f ? tk::Rect{bounds.x, bounds.y, pw,
                                                       std::max(0.0f, user_strip_y - bounds.y)}
                                            : tk::Rect{});
        }

        const float list_x = bounds.x + pw;
        const float list_w = bounds.w - pw;
        float content_y = bounds.y;
        if (space_nav_visible_ && space_nav_)
        {
            space_nav_->arrange(ctx, {list_x, bounds.y, list_w, kSpaceNavH});
            content_y = bounds.y + kSpaceNavH;
        }

        if (room_list_view_)
        {
            room_list_view_->arrange(
                ctx, {list_x, content_y, list_w, std::max(0.0f, user_strip_y - content_y)});
        }
    }

    void paint(tk::PaintCtx& ctx) override
    {
        const auto& pal = ctx.theme.palette;
        ctx.canvas.fill_rect(bounds_, pal.sidebar_bg);

        const float strip_y = bounds_.y + bounds_.h - user_strip_h_;
        ctx.canvas.fill_rect({bounds_.x, strip_y, bounds_.w, user_strip_h_}, pal.sidebar_bg);
        ctx.canvas.fill_rect({bounds_.x, strip_y, bounds_.w, 1.0f}, pal.separator);

        paint_children(ctx);
    }

private:
    static constexpr float kSidebarW = MainAppWidget::kSidebarW;
    static constexpr float kSpaceNavH = MainAppWidget::kSpaceNavH;
    static constexpr float kUserStripBaseH = MainAppWidget::kUserStripBaseH;

    SpaceNavWidget* space_nav_ = nullptr;
    RoomListView* room_list_view_ = nullptr;
    UserInfo* user_info_ = nullptr;
    float user_strip_h_ = kUserStripBaseH;
    SpacePickerView* picker_ = nullptr;
    float picker_w_ = 0.0f;
    bool space_nav_visible_ = false;
};

class MainAppWidget::OfflineBannerWidget : public tk::Widget
{
public:
    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return {constraints.w, kHeight};
    }

    void arrange(tk::LayoutCtx&, tk::Rect bounds) override
    {
        if (bounds.w != bounds_.w)
        {
            layout_.reset();
        }
        bounds_ = bounds;
    }

    void paint(tk::PaintCtx& ctx) override
    {
        const tk::Color kBg = ctx.theme.palette.warning_bg;
        const tk::Color kFg = ctx.theme.palette.warning_text;
        ctx.canvas.fill_rect(bounds_, kBg);
        if (!layout_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Small;
            st.max_width = bounds_.w - 16.0f;
            layout_ = ctx.factory.build_text(
                no_network_
                    ? tk::tr("No internet connection \xe2\x80\x94 reconnecting\xe2\x80\xa6")
                    : tk::tr(
                          "Can\xe2\x80\x99t reach the server \xe2\x80\x94 reconnecting\xe2\x80\xa6"),
                st);
        }
        if (layout_)
        {
            tk::Size ts = layout_->measure();
            const float tx = bounds_.x + (bounds_.w - ts.w) * 0.5f;
            const float ty = bounds_.y + (bounds_.h - ts.h) * 0.5f;
            ctx.canvas.draw_text(*layout_, {tx, ty}, kFg);
        }
    }

    // True when the OS reports no network at all; false when only the
    // homeserver is unreachable.
    void set_no_network(bool no_network)
    {
        if (no_network_ == no_network)
        {
            return;
        }
        no_network_ = no_network;
        layout_.reset();
    }

private:
    static constexpr float kHeight = MainAppWidget::kOfflineBannerH;
    bool no_network_ = false;
    tk::CachedTextLayout layout_;
};

class MainAppWidget::ChatContentStack : public tk::Stack
{
};

class MainAppWidget::ChatPanelWidget : public tk::Widget
{
public:
    ChatPanelWidget()
    {
        auto offline = std::make_unique<OfflineBannerWidget>();
        offline_banner_ = add_child(std::move(offline));
        offline_banner_->set_visible(false);

        auto reminder = std::make_unique<EncryptionReminderBanner>();
        reminder_banner_ = add_child(std::move(reminder));
        reminder_banner_->set_visible(false);

        auto tb = tk::create_widget<tk::TabBar>(this);
        tab_bar_ = add_child(std::move(tb));
        tab_bar_->set_visible(false);

        auto content = std::make_unique<ChatContentStack>();
        chat_content_ = add_child(std::move(content));
    }

    OfflineBannerWidget* offline_banner() const
    {
        return offline_banner_;
    }
    EncryptionReminderBanner* encryption_reminder() const
    {
        return reminder_banner_;
    }
    tk::TabBar* tab_bar() const
    {
        return tab_bar_;
    }
    ChatContentStack* chat_content() const
    {
        return chat_content_;
    }

    void set_offline(bool offline, bool no_network)
    {
        if (!offline_banner_)
        {
            return;
        }
        offline_banner_->set_no_network(no_network);
        offline_banner_->set_visible(offline);
    }

    bool reminder_requested() const
    {
        return reminder_requested_;
    }

    void set_reminder_requested(bool show)
    {
        reminder_requested_ = show;
        update_reminder_visibility_();
    }

    void refresh_reminder_visibility()
    {
        update_reminder_visibility_();
    }

    void set_tab_bar_visible(bool visible)
    {
        tab_bar_visible_ = visible;
        if (tab_bar_)
        {
            tab_bar_->set_visible(visible);
        }
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return constraints;
    }

    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override
    {
        bounds_ = bounds;
        float y = bounds.y;

        if (offline_banner_ && offline_banner_->visible())
        {
            offline_banner_->arrange(ctx, {bounds.x, y, bounds.w, kOfflineBannerH});
            y += kOfflineBannerH;
        }

        update_reminder_visibility_();
        if (reminder_banner_ && reminder_banner_->visible())
        {
            const float reminder_h =
                reminder_banner_->measure(ctx, {bounds.w, bounds.h - (y - bounds.y)}).h;
            reminder_banner_->arrange(ctx, {bounds.x, y, bounds.w, reminder_h});
            y += reminder_h;
        }

        if (tab_bar_visible_ && tab_bar_)
        {
            tab_bar_->arrange(ctx, {bounds.x, y, bounds.w, tk::TabBar::kHeight});
            y += tk::TabBar::kHeight;
        }

        if (chat_content_)
        {
            chat_content_->arrange(
                ctx, {bounds.x, y, bounds.w, std::max(0.0f, bounds.y + bounds.h - y)});
        }
    }

    std::function<bool()> reminder_suppressed;

private:
    void update_reminder_visibility_()
    {
        const bool suppressed = reminder_suppressed && reminder_suppressed();
        if (reminder_banner_)
        {
            reminder_banner_->set_visible(reminder_requested_ && !suppressed);
        }
    }

    OfflineBannerWidget* offline_banner_ = nullptr;
    EncryptionReminderBanner* reminder_banner_ = nullptr;
    tk::TabBar* tab_bar_ = nullptr;
    ChatContentStack* chat_content_ = nullptr;
    bool reminder_requested_ = false;
    bool tab_bar_visible_ = false;
};

class MainAppWidget::RootLayoutWidget : public tk::Widget
{
public:
    // Which pane is shown full-width while is_narrow(); irrelevant otherwise.
    enum class Pane : std::uint8_t
    {
        List,
        Room
    };

    explicit RootLayoutWidget(tk::Host* host)
    {
        auto sidebar = std::make_unique<SidebarWidget>(host);
        sidebar_ = add_child(std::move(sidebar));

        auto panel = std::make_unique<ChatPanelWidget>();
        chat_panel_ = add_child(std::move(panel));

        // Keyboard stand-in for the separator grip: Enter toggles icon-only
        // mode (the grip's click), Left/Right resize (its drag).
        grip_target_ = add_child(tk::create_widget<tk::KeyboardTarget>(this));
        grip_target_->set_accessible_name(tk::tr("Resize sidebar"));
        grip_target_->set_accessible_description(
            tk::tr("Enter collapses or expands it; Left and Right resize it"));
        grip_target_->set_focus_ring_radius(kGripR + 2.0f);
        grip_target_->on_activate = [this]
        {
            collapsed_ = !collapsed_;
            commit_keyboard_resize_();
        };
        grip_target_->on_key = [this](const tk::KeyEvent& e)
        {
            if ((e.key != tk::Key::Left && e.key != tk::Key::Right) || e.ctrl || e.alt || e.meta)
            {
                return false;
            }
            constexpr float kStep = 16.0f;
            if (collapsed_)
            {
                if (e.key == tk::Key::Right)
                {
                    collapsed_ = false;
                }
            }
            else
            {
                const float raw = sidebar_w_ + (e.key == tk::Key::Right ? kStep : -kStep);
                const auto r = resolve_sidebar_drag(raw, max_sidebar_w_, collapsed_w_);
                collapsed_ = r.collapsed;
                if (!r.collapsed)
                {
                    sidebar_w_ = r.width;
                }
            }
            commit_keyboard_resize_();
            return true;
        };
    }

    SidebarWidget* sidebar() const
    {
        return sidebar_;
    }
    ChatPanelWidget* chat_panel() const
    {
        return chat_panel_;
    }
    SpacePickerView* space_picker() const
    {
        return sidebar_->space_picker();
    }

    // The picker only exists while at least one space is pinned, and only in
    // the two-pane layout (the narrow layout shows a single full-width pane).
    void set_picker_shown(bool shown)
    {
        if (picker_shown_ == shown)
        {
            return;
        }
        picker_shown_ = shown;
        if (host())
        {
            host()->mark_needs_relayout();
        }
    }
    bool picker_shown() const
    {
        return picker_shown_;
    }
    // Whether the layout has room for the picker column: not in the
    // single-pane layout and not with the sidebar collapsed to icons.
    bool picker_fits() const
    {
        return !is_narrow_ && !collapsed_;
    }

    Pane active_pane() const
    {
        return active_pane_;
    }
    // Requests its own relayout on an actual change — a custom enum-based
    // pane switch, not a set_visible() cascade Widget's own automatic
    // invalidation would otherwise catch (see Widget::set_visible()'s doc
    // comment in widget.h). Every caller used to have to remember its own
    // follow-up request_relayout() call; one (MainAppWidget::show_room())
    // didn't and was only safe by virtue of a relayout guarantee several
    // call frames away.
    void set_active_pane(Pane p)
    {
        if (p == active_pane_)
        {
            return;
        }
        active_pane_ = p;
        if (host())
        {
            host()->mark_needs_relayout();
        }
    }
    // True below kNarrowBreakpoint, where only one pane is shown at a time.
    bool is_narrow() const
    {
        return is_narrow_;
    }

    // ── Resizable sidebar ────────────────────────────────────────────────
    void set_sidebar_width(float w)
    {
        sidebar_w_ = std::clamp(w, kSidebarMinExpandedW, 100000.0f);
        if (host())
        {
            host()->mark_needs_relayout();
        }
    }
    void set_collapsed(bool c)
    {
        if (collapsed_ == c)
        {
            return;
        }
        collapsed_ = c;
        apply_icon_only_();
        if (host())
        {
            host()->mark_needs_relayout();
        }
    }
    float sidebar_width() const
    {
        return sidebar_w_;
    }
    // Width of the collapsed (icon-only) sidebar; narrower for the compact room list.
    void set_collapsed_width(float w)
    {
        if (collapsed_w_ == w)
        {
            return;
        }
        collapsed_w_ = w;
        if (host())
        {
            host()->mark_needs_relayout();
        }
    }
    bool collapsed() const
    {
        return collapsed_;
    }

    using Cursor = MainAppWidget::SidebarCursor;

    // Fired on drag-end / grip toggle (width, collapsed) and as the pointer
    // moves over the separator (which cursor the shell should show).
    std::function<void(float, bool)> on_resize_committed_;
    std::function<void(Cursor)> on_cursor_;

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return constraints;
    }

    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override
    {
        bounds_ = bounds;
        is_narrow_ = bounds.w < kNarrowBreakpoint;

        if (!is_narrow_)
        {
            // Draggable-width cap = min(½ window (≥ default), widest room row
            // currently on screen). Recomputed every layout (cheap — only the
            // visible rows are measured), but the stored width is only
            // ratcheted *down* to it when the window actually narrows — never
            // when it widens, and never just because the user scrolled a
            // shorter row into view.
            float longest = 0.0f;
            if (sidebar_ && sidebar_->room_list_view())
            {
                longest =
                    sidebar_->room_list_view()->longest_visible_row_width(ctx.factory, ctx.theme);
            }
            const float picker_w = picker_w_();
            max_sidebar_w_ = sidebar_max_width(bounds.w - picker_w, longest);
            const bool shrank = last_root_w_ > 0.0f && bounds.w < last_root_w_;
            last_root_w_ = bounds.w;
            if (shrank)
            {
                sidebar_w_ = std::clamp(sidebar_w_, kSidebarMinExpandedW,
                                        std::max(max_sidebar_w_, kSidebarMinExpandedW));
            }

            apply_icon_only_();
            const float eff_w = collapsed_ ? collapsed_w_ : sidebar_w_;
            const float pw = picker_w_();

            if (sidebar_)
            {
                sidebar_->set_visible(true);
                sidebar_->set_picker_width(pw);
                sidebar_->arrange(ctx, {bounds.x, bounds.y, pw + eff_w, bounds.h});
            }
            if (chat_panel_)
            {
                const float chat_x = bounds.x + pw + eff_w + kSepW;
                chat_panel_->set_visible(true);
                chat_panel_->arrange(ctx,
                                     {chat_x, bounds.y, bounds.w - pw - eff_w - kSepW, bounds.h});
            }
            if (grip_target_)
            {
                const tk::Rect g = grip_rect_();
                grip_target_->arrange(ctx, {g.x - 2.0f, g.y - 2.0f, g.w + 4.0f, g.h + 4.0f});
            }
            return;
        }
        if (grip_target_)
        {
            grip_target_->arrange(ctx, {}); // no separator in narrow mode
        }

        // Narrow: only the active pane is shown, full width. Icon-only mode is
        // dropped here (it's a single full-width pane). Both children still get
        // an arrange() call (empty rect for the hidden one) so each zeros its
        // own hit-testable area.
        apply_icon_only_(); // is_narrow_ is true → forces both off
        const bool show_room = active_pane_ == Pane::Room;
        if (sidebar_)
        {
            sidebar_->set_visible(!show_room);
            sidebar_->set_picker_width(0.0f);
            sidebar_->arrange(ctx, !show_room ? bounds : tk::Rect{});
        }
        if (chat_panel_)
        {
            chat_panel_->set_visible(show_room);
            chat_panel_->arrange(ctx, show_room ? bounds : tk::Rect{});
        }
    }

    void paint(tk::PaintCtx& ctx) override
    {
        // Draw the separator + grip *after* our own child panes (so they don't
        // cover it) but still inside paint() — the MainAppWidget-level modal
        // overlays (image / video viewer, dialogs) are painted by our parent
        // after this whole subtree, so they correctly cover the separator.
        paint_children(ctx);
        if (!is_narrow_)
        {
            draw_separator_and_grip_(ctx);
        }
    }

    tk::Widget* hit_test(tk::Point world) override
    {
        if (!is_narrow_ && over_grip_or_band_(world))
        {
            return this;
        }
        return tk::Widget::hit_test(world);
    }

    // Claim the grip / drag band before the default child-first descent hands
    // the press to a ListView row or the chat pane (mirrors
    // RoomListView::dispatch_pointer_down's sticky-header interception). The
    // Host does NOT call on_pointer_down() on a widget returned this way (see
    // Host::dispatch_pointer_down — it only tracks the pressed widget), so we
    // must invoke it ourselves to arm the drag.
    tk::Widget* dispatch_pointer_down(tk::Point world) override
    {
        if (!is_narrow_ && over_grip_or_band_(world))
        {
            (void)on_pointer_down({world.x - bounds_.x, world.y - bounds_.y});
            return this;
        }
        return tk::Widget::dispatch_pointer_down(world);
    }

    tk::Widget* dispatch_pointer_move(tk::Point world, bool* dirty) override
    {
        if (!is_narrow_)
        {
            const Cursor cur = cursor_for_(world);
            emit_cursor_(cur);
            const bool ng = cur == Cursor::Toggle;
            const bool nb = cur == Cursor::Resize;
            if (ng != hover_grip_ || nb != hover_band_)
            {
                hover_grip_ = ng;
                hover_band_ = nb;
                if (dirty)
                {
                    *dirty = true;
                }
            }
            if (cur != Cursor::None)
            {
                // Don't leave a room row / chat element hover-highlighted
                // under the separator cursor.
                if (sidebar_)
                {
                    sidebar_->on_pointer_leave();
                }
                if (chat_panel_)
                {
                    chat_panel_->on_pointer_leave();
                }
                return this;
            }
        }
        else
        {
            emit_cursor_(Cursor::None);
            hover_grip_ = hover_band_ = false;
        }
        return tk::Widget::dispatch_pointer_move(world, dirty);
    }

    bool on_pointer_down(tk::Point local) override
    {
        if (is_narrow_)
        {
            return false;
        }
        dragging_ = true;
        moved_ = false;
        press_on_grip_ = point_in_rect({bounds_.x + local.x, bounds_.y + local.y}, grip_rect_());
        drag_start_x_ = local.x;
        drag_start_w_ = eff_sidebar_w_();
        // Don't change the cursor on press — it stays whatever the hover set
        // (hand over the grip, ↔ over the band); a drag switches it below.
        if (host())
        {
            host()->request_repaint(); // grip fills accent while pressed
        }
        return true;
    }

    void on_pointer_drag(tk::Point local) override
    {
        if (!dragging_)
        {
            return;
        }
        if (!moved_ && std::abs(local.x - drag_start_x_) > 3.0f)
        {
            moved_ = true;
            emit_cursor_(Cursor::Resize);
        }
        if (!moved_)
        {
            return;
        }
        const float raw = drag_start_w_ + (local.x - drag_start_x_);
        const auto r = resolve_sidebar_drag(raw, max_sidebar_w_, collapsed_w_);
        collapsed_ = r.collapsed;
        if (!r.collapsed)
        {
            sidebar_w_ = r.width; // keep last expanded width while collapsed
        }
        apply_icon_only_();
        if (host())
        {
            host()->mark_needs_relayout();
        }
    }

    void on_pointer_up(tk::Point local, bool) override
    {
        if (!dragging_)
        {
            return;
        }
        dragging_ = false;
        if (!moved_ && press_on_grip_)
        {
            // A click on the grip (no drag) toggles collapse.
            collapsed_ = !collapsed_;
            apply_icon_only_();
            if (host())
            {
                host()->mark_needs_relayout();
            }
        }
        moved_ = false;
        press_on_grip_ = false;
        if (on_resize_committed_)
        {
            on_resize_committed_(sidebar_w_, collapsed_);
        }
        emit_cursor_(cursor_for_({bounds_.x + local.x, bounds_.y + local.y}));
    }

    void on_pointer_leave() override
    {
        hover_grip_ = hover_band_ = false;
        press_on_grip_ = false;
        emit_cursor_(Cursor::None);
    }

private:
    static constexpr float kSidebarW = MainAppWidget::kSidebarW;
    static constexpr float kSidebarCollapsedW = MainAppWidget::kSidebarCollapsedW;
    static constexpr float kSidebarMinExpandedW = MainAppWidget::kSidebarMinExpandedW;
    static constexpr float kSepW = MainAppWidget::kSepW;
    static constexpr float kNarrowBreakpoint = MainAppWidget::kNarrowBreakpoint;
    static constexpr float kHandleHalfW = 3.0f; // 6 px total drag band
    static constexpr float kGripR = 9.0f;

    float eff_sidebar_w_() const
    {
        return collapsed_ ? collapsed_w_ : sidebar_w_;
    }

    // Width the picker column takes to the left of the room list.
    float picker_w_() const
    {
        return picker_shown_ && picker_fits() ? SpacePickerView::kWidth : 0.0f;
    }

    // x of the room-list / chat separator.
    float separator_x_() const
    {
        return bounds_.x + picker_w_() + eff_sidebar_w_();
    }

    bool over_handle_band_(tk::Point world) const
    {
        if (world.y < bounds_.y || world.y >= bounds_.y + bounds_.h)
        {
            return false;
        }
        const float sx = separator_x_();
        return std::abs(world.x - sx) <= kHandleHalfW;
    }

    // The grip sits on the separator at the top edge of the user-info strip
    // (the room-list / account-strip boundary) — grouped with the account
    // panel but clear of the composer bar in the pane to its right.
    tk::Rect grip_rect_() const
    {
        const float sx = separator_x_();
        const float strip_h = sidebar_ ? sidebar_->user_strip_h() : MainAppWidget::kUserStripBaseH;
        const float cy = bounds_.y + bounds_.h - strip_h;
        return {sx - kGripR, cy - kGripR, kGripR * 2.0f, kGripR * 2.0f};
    }

    bool over_grip_or_band_(tk::Point world) const
    {
        return over_handle_band_(world) || point_in_rect(world, grip_rect_());
    }

    Cursor cursor_for_(tk::Point world) const
    {
        if (point_in_rect(world, grip_rect_()))
        {
            return Cursor::Toggle;
        }
        if (over_handle_band_(world))
        {
            return Cursor::Resize;
        }
        return Cursor::None;
    }

    void emit_cursor_(Cursor c)
    {
        if (c == last_cursor_)
        {
            return;
        }
        last_cursor_ = c;
        if (on_cursor_)
        {
            on_cursor_(c);
        }
    }

    void draw_separator_and_grip_(tk::PaintCtx& ctx)
    {
        const auto& pal = ctx.theme.palette;
        const float sx = separator_x_();
        const tk::Rect g = grip_rect_();
        const float cy = g.y + g.h * 0.5f;
        // The separator line gets the accent tint while the bar is hovered
        // (but NOT when the hover is over the grip) or during a drag. The grip
        // circle goes blue only while the user is actively clicking it.
        const bool bar_active = hover_band_ || dragging_;
        const bool grip_active = press_on_grip_ && !moved_;

        ctx.canvas.draw_line({sx, bounds_.y}, {sx, bounds_.y + bounds_.h},
                             bar_active ? pal.accent : pal.separator, bar_active ? 2.0f : 1.0f);

        const tk::Color fill = grip_active ? pal.accent : pal.sidebar_bg;
        ctx.canvas.fill_rounded_rect(g, kGripR, fill);
        ctx.canvas.stroke_rounded_rect(g, kGripR, pal.border_strong, 1.0f);

        const tk::Color arrow = grip_active ? pal.text_on_accent : pal.text_secondary;
        constexpr float kAx = 3.0f;
        constexpr float kAy = 4.0f;
        if (collapsed_)
        {
            // › — points right ("click to expand")
            ctx.canvas.draw_line({sx - kAx, cy - kAy}, {sx + kAx, cy}, arrow, 1.6f);
            ctx.canvas.draw_line({sx + kAx, cy}, {sx - kAx, cy + kAy}, arrow, 1.6f);
        }
        else
        {
            // ‹ — points left ("click to collapse")
            ctx.canvas.draw_line({sx + kAx, cy - kAy}, {sx - kAx, cy}, arrow, 1.6f);
            ctx.canvas.draw_line({sx - kAx, cy}, {sx + kAx, cy + kAy}, arrow, 1.6f);
        }
    }

    void commit_keyboard_resize_()
    {
        apply_icon_only_();
        if (host())
        {
            host()->mark_needs_relayout();
        }
        if (on_resize_committed_)
        {
            on_resize_committed_(sidebar_w_, collapsed_);
        }
    }

    void apply_icon_only_()
    {
        if (!sidebar_)
        {
            return;
        }
        const bool on = !is_narrow_ && collapsed_;
        if (sidebar_->room_list_view())
        {
            sidebar_->room_list_view()->set_icon_only(on);
        }
        if (sidebar_->user_info())
        {
            sidebar_->user_info()->set_icon_only(on);
        }
    }

    SidebarWidget* sidebar_ = nullptr;
    bool picker_shown_ = false;
    ChatPanelWidget* chat_panel_ = nullptr;
    tk::KeyboardTarget* grip_target_ = nullptr;
    Pane active_pane_ = Pane::List;
    bool is_narrow_ = false;

    float sidebar_w_ = MainAppWidget::kSidebarW;
    float max_sidebar_w_ = MainAppWidget::kSidebarW;
    float last_root_w_ = 0.0f;
    bool collapsed_ = false;
    float collapsed_w_ = kSidebarCollapsedW;
    bool dragging_ = false;
    bool moved_ = false;
    bool press_on_grip_ = false;
    bool hover_grip_ = false;
    bool hover_band_ = false;
    float drag_start_x_ = 0.0f;
    float drag_start_w_ = 0.0f;
    Cursor last_cursor_ = Cursor::None;
};

class MainAppWidget::OverlayStackWidget : public tk::Stack
{
public:
    tk::Widget* dispatch_pointer_move(tk::Point world, bool* dirty) override
    {
        if (!visible())
        {
            return nullptr;
        }
        const auto& ch = children();
        for (auto it = ch.rbegin(); it != ch.rend(); ++it)
        {
            auto* child = it->get();
            if (!child->visible())
            {
                continue;
            }
            if (tk::Widget* hit = child->dispatch_pointer_move(world, dirty))
            {
                return hit;
            }
        }
        return nullptr;
    }

    // Hover feedback (Widget::set_hoverable) is driven by Host via hit_test,
    // not dispatch_pointer_move above. Without this override, the base
    // Widget::hit_test falls back to claiming `this` whenever no child
    // absorbs the hit, which swallows every button hover in the app since
    // this stack always spans the full window.
    tk::Widget* hit_test(tk::Point world) override
    {
        if (!visible())
        {
            return nullptr;
        }
        const auto& ch = children();
        for (auto it = ch.rbegin(); it != ch.rend(); ++it)
        {
            auto* child = it->get();
            if (!child->visible())
            {
                continue;
            }
            if (tk::Widget* hit = child->hit_test(world))
            {
                return hit;
            }
        }
        return nullptr;
    }
};

class MainAppWidget::FloatingCallLayerWidget : public tk::Widget
{
public:
    views::CallOverlayWidget* add_call_overlay(std::unique_ptr<views::CallOverlayWidget> widget)
    {
        return add_child(std::move(widget));
    }

    void remove_call_overlay(views::CallOverlayWidget* widget)
    {
        remove_child(widget);
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        return constraints;
    }

    // World-space rect the call bubble must never cover (the room compose
    // bar). Its native text control still receives real OS pointer input on
    // macOS/Qt6/GTK4 even though it's canvas-rendered, so a bubble over it
    // would lose clicks to it — and there's no reason to park a call there.
    // Empty = no exclusion.
    void set_avoid_rect(tk::Rect r)
    {
        avoid_rect_ = r;
    }

    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override
    {
        bounds_ = bounds;
        for (auto& child : children())
        {
            auto* call = static_cast<views::CallOverlayWidget*>(child.get());
            const auto [cx, cy] = call->float_position();
            const float fx = std::max(bounds.x, std::min(cx, bounds.x + bounds.w - kFloatingCallW));
            float fy = std::max(bounds.y, std::min(cy, bounds.y + bounds.h - kFloatingCallH));
            const tk::Rect& a = avoid_rect_;
            if (!a.empty() && fx < a.x + a.w && fx + kFloatingCallW > a.x && fy < a.y + a.h &&
                fy + kFloatingCallH > a.y)
            {
                fy = std::max(bounds.y, a.y - kAvoidGap - kFloatingCallH);
            }
            call->arrange(ctx, {fx, fy, kFloatingCallW, kFloatingCallH});
        }
    }

    // This layer spans the full app bounds so the floating call bubble can be
    // dragged anywhere, but it has no content of its own when no call is
    // active. The base Widget::dispatch_pointer_move falls back to claiming
    // `this` whenever no child absorbs the hit, which would swallow every
    // pointer-move over the whole app (blocking message-row hover) even with
    // no call running. Stay transparent instead: only return a hit if a real
    // child (the call bubble) claimed it.
    tk::Widget* dispatch_pointer_move(tk::Point world, bool* dirty) override
    {
        if (!visible())
        {
            return nullptr;
        }
        const auto& ch = children();
        for (auto it = ch.rbegin(); it != ch.rend(); ++it)
        {
            auto* child = it->get();
            if (!child->visible())
            {
                continue;
            }
            if (tk::Widget* hit = child->dispatch_pointer_move(world, dirty))
            {
                return hit;
            }
        }
        return nullptr;
    }

    // Same reasoning as dispatch_pointer_move above, but for the hit_test
    // path that Host uses to drive hover feedback (hit_test + the nearest
    // hoverable ancestor). Without this override, the base Widget::hit_test falls
    // back to claiming `this` whenever no child absorbs the hit, which
    // swallows every button hover in the app while this layer exists.
    tk::Widget* hit_test(tk::Point world) override
    {
        if (!visible())
        {
            return nullptr;
        }
        const auto& ch = children();
        for (auto it = ch.rbegin(); it != ch.rend(); ++it)
        {
            auto* child = it->get();
            if (!child->visible())
            {
                continue;
            }
            if (tk::Widget* hit = child->hit_test(world))
            {
                return hit;
            }
        }
        return nullptr;
    }

private:
    static constexpr float kFloatingCallW = 320.0f;
    static constexpr float kFloatingCallH = 240.0f;
    static constexpr float kAvoidGap = 8.0f;
    tk::Rect avoid_rect_{};
};

MainAppWidget::MainAppWidget()
{
    tk::Host* host = this->host();

    auto root_layout = std::make_unique<RootLayoutWidget>(host);
    root_layout_ = add_child(std::move(root_layout));
    sidebar_ = root_layout_->sidebar();
    SpaceNavWidget* space_nav = sidebar_->space_nav();
    room_list_view_ = sidebar_->room_list_view();
    user_info_ = sidebar_->user_info();
    space_nav->on_back = [this]
    {
        if (on_space_back)
        {
            on_space_back();
        }
    };
    space_nav->on_header = [this]
    {
        if (on_space_header)
        {
            on_space_header();
        }
    };

    root_layout_->on_resize_committed_ = [this](float w, bool collapsed)
    {
        if (on_sidebar_layout_changed)
        {
            on_sidebar_layout_changed(w, collapsed);
        }
    };
    root_layout_->on_cursor_ = [this](SidebarCursor c)
    {
        if (on_sidebar_cursor)
        {
            on_sidebar_cursor(c);
        }
    };

    chat_panel_ = root_layout_->chat_panel();
    chat_panel_->reminder_suppressed = [this]
    {
        return encryption_setup_ && encryption_setup_->visible();
    };
    reminder_banner_ = chat_panel_->encryption_reminder();
    tab_bar_ = chat_panel_->tab_bar();
    ChatContentStack* chat_content = chat_panel_->chat_content();

    // Chat panel: main room view (header + messages + compose bar).
    auto rv = tk::create_root_widget<RoomView>(host);
    room_view_ = chat_content->add_child(std::move(rv));
    room_view_->on_back_requested = [this]
    {
        show_room_list_pane_narrow_();
    };
    room_view_->on_room_cleared = [this]
    {
        // A real deselect (logout/account switch/leave) — always snap back
        // to the list pane so a later re-narrow (or an already-narrow view)
        // never shows a stale/empty room pane behind a live back button.
        if (root_layout_)
        {
            root_layout_->set_active_pane(RootLayoutWidget::Pane::List);
        }
    };

    // Chat panel: invite card (shown instead of room_view_ for pending invites).
    auto ic = std::make_unique<InviteCard>();
    invite_card_ = chat_content->add_child(std::move(ic));
    // InviteCard starts invisible (clear() is called in its constructor).

    // Chat panel: knock status card (shown instead of room_view_ for the
    // current user's own pending knock requests, MSC2403).
    auto kc = std::make_unique<KnockStatusCard>();
    knock_status_card_ = chat_content->add_child(std::move(kc));
    // KnockStatusCard starts invisible (set_visible(false) in its constructor).

    // Chat panel: room preview (shown for unjoined space-child rooms).
    auto rp = std::make_unique<RoomPreviewView>();
    room_preview_ = chat_content->add_child(std::move(rp));
    // RoomPreviewView starts invisible (set_visible(false) in its constructor).

    // Chat panel: joined-space root summary.
    auto sr = tk::create_root_widget<SpaceRootView>(host);
    space_root_ = chat_content->add_child(std::move(sr));
    // SpaceRootView starts invisible (set_visible(false) in its constructor).

    // Full-surface overlays — added last so they win hit-testing and are
    // painted on top of the sidebar/chat content when visible.
    auto overlays = std::make_unique<OverlayStackWidget>();
    overlay_stack_ = add_child(std::move(overlays));

    auto viewer = std::make_unique<MediaViewerOverlay>();
    media_viewer_ = overlay_stack_->add_child(std::move(viewer));
    media_viewer_->set_visible(false);

    auto enc =
        tk::create_root_widget<EncryptionSetupOverlay>(host, EncryptionSetupOverlay::Mode::Fresh);
    encryption_setup_ = overlay_stack_->add_child(std::move(enc));
    encryption_setup_->set_visible(false);

    {
        auto v = tk::create_root_widget<QRGrantView>(host);
        v->set_visible(false);
        qr_grant_view_ = overlay_stack_->add_child(std::move(v));
    }

    // Modal confirmation overlay — added after the lightboxes so it paints
    // on top of *everything*. Visibility is gated by ConfirmDialog::open()
    // / close() so an idle dialog doesn't capture hit-tests.
    auto confirm = std::make_unique<ConfirmDialog>();
    confirm_dialog_ = overlay_stack_->add_child(std::move(confirm));

    // Room-history export options/progress overlay — same "added after the
    // lightboxes, gated by open()/close()" treatment as confirm_dialog_.
    auto export_dialog = std::make_unique<ExportHistoryDialog>();
    export_history_dialog_ = overlay_stack_->add_child(std::move(export_dialog));

    // Create-poll form — same open()/close()-gated treatment.
    create_poll_dialog_ = overlay_stack_->add_child(std::make_unique<CreatePollDialog>());
    create_poll_dialog_->on_layout_changed = [this]()
    {
        notify_layout_changed_();
    };

    // Keyboard shortcuts list — same open()/close()-gated treatment.
    shortcuts_overlay_ =
        overlay_stack_->add_child(tk::create_root_widget<KeyboardShortcutsOverlay>(host));
    shortcuts_overlay_->on_layout_changed = [this]()
    {
        notify_layout_changed_();
    };

    // Ctrl+K quick switcher — added last so it paints above (and hit-tests
    // before) every other overlay. Hidden until show_quick_switch(true).
    auto qs = tk::create_root_widget<QuickSwitcher>(host);
    quick_switcher_ = overlay_stack_->add_child(std::move(qs));
    quick_switcher_->set_visible(false);

    // Ctrl+Tab / Ctrl+Shift+Tab MRU room switcher — added alongside the
    // quick switcher, same topmost z-order. Hidden until begin_mru_cycle().
    auto mru = tk::create_root_widget<MruSwitcher>(host);
    mru_switcher_ = overlay_stack_->add_child(std::move(mru));
    mru_switcher_->set_visible(false);
    // Committing fires on Ctrl-release, which (unlike Ctrl+Tab itself) needs
    // no per-shell accelerator — every backend's native key handling calls
    // fire_ctrl_key_up_() at its own key-up/flags-changed site, converging
    // on this one shared handler (see tk::Host::set_on_ctrl_key_up's doc
    // comment).
    if (host)
    {
        host->set_on_ctrl_key_up(
            [this]
            {
                commit_mru_cycle();
            });
    }

    // Ctrl+Shift+F message search — topmost overlay alongside the switcher.
    // Built via create_root_widget() from the local `host` (resolved from
    // this->host() above) rather than create_widget(overlay_stack_, ...):
    // overlay_stack_ is itself a plain make_unique-constructed container,
    // so its own host() is not populated.
    auto ms = tk::create_root_widget<MessageSearchView>(host);
    message_search_ = overlay_stack_->add_child(std::move(ms));
    message_search_->set_visible(false);

    // Forward room picker — topmost modal, opened by the "Forward message"
    // action. Added after message_search so it paints above all other overlays.
    auto fp = tk::create_root_widget<ForwardRoomPicker>(host);
    forward_picker_ = overlay_stack_->add_child(std::move(fp));
    forward_picker_->set_visible(false);

    // Combined Join/Create "Add Room" dialog — topmost modal, opened by
    // RoomListView's "+" button or an unjoined matrix: link.
    auto ar = tk::create_root_widget<AddRoomView>(host);
    add_room_view_ = overlay_stack_->add_child(std::move(ar));

    // Undismissable "please wait" overlay — added last so it paints above every
    // other overlay and swallows input until the owner closes it.
    busy_dialog_ = overlay_stack_->add_child(std::make_unique<BusyDialog>());
    busy_dialog_->on_layout_changed = [this]()
    {
        notify_layout_changed_();
    };
    add_room_view_->set_visible(false);

    auto floating_calls = std::make_unique<FloatingCallLayerWidget>();
    floating_call_layer_ = add_child(std::move(floating_calls));

    // Hand RoomView a closure that opens this dialog with caller-supplied
    // options. Downstream destructive actions (leave room, …) route through
    // this provider without each shell needing its own native dialog code.
    if (room_view_ && confirm_dialog_)
    {
        room_view_->set_confirm_provider(
            [this](ConfirmDialog::Options opts, std::function<void()> on_confirm)
            {
                confirm_dialog_->open(std::move(opts), std::move(on_confirm));
            });

        // Route the dialog's layout-changed notification through RoomView's
        // shared on_layout_changed chain so the shell hides the compose
        // textarea + room-search overlays while the dialog is up.
        confirm_dialog_->on_layout_changed = [this]()
        {
            notify_layout_changed_();
        };
    }
    if (room_view_ && export_history_dialog_)
    {
        // Same shape as the confirm_provider_ wiring above: RoomView just
        // needs somewhere to open the dialog. Feeding it Client data
        // (starting the actual export, wiring progress/resume) is done by
        // ShellBase against export_history_dialog()'s other callbacks,
        // since that needs HistoryExportController — this provider only
        // needs to show the overlay.
        room_view_->set_export_history_provider(
            [this](std::string room_id, std::string room_display_name)
            {
                export_history_dialog_->open(std::move(room_id), std::move(room_display_name));
            });

        export_history_dialog_->on_layout_changed = [this]()
        {
            notify_layout_changed_();
        };
    }
}

// ── Visibility controls ────────────────────────────────────────────────────

void MainAppWidget::set_space_nav(bool show, std::string_view space_name,
                                  std::string_view avatar_url)
{
    if (sidebar_)
    {
        sidebar_->set_space_nav(show, space_name, avatar_url);
    }
}

void MainAppWidget::set_space_picker_entries(std::vector<SpacePickerEntry> entries)
{
    if (!root_layout_ || !root_layout_->space_picker())
    {
        return;
    }
    const bool shown = !entries.empty();
    root_layout_->space_picker()->set_entries(std::move(entries));
    root_layout_->set_picker_shown(shown);
}

SpacePickerView* MainAppWidget::space_picker() const
{
    return root_layout_ ? root_layout_->space_picker() : nullptr;
}

void MainAppWidget::set_avatar_provider(
    std::function<const tk::Image*(const std::string& mxc_url)> provider)
{
    if (root_layout_ && root_layout_->space_picker())
    {
        root_layout_->space_picker()->set_image_provider(provider);
    }
    if (sidebar_)
    {
        sidebar_->set_avatar_provider(provider);
    }
    if (quick_switcher_)
    {
        quick_switcher_->set_avatar_provider(provider);
    }
    if (mru_switcher_)
    {
        mru_switcher_->set_avatar_provider(std::move(provider));
    }
}

void MainAppWidget::show_encryption_reminder(bool show)
{
    if (chat_panel_)
    {
        chat_panel_->set_reminder_requested(show);
    }
}

bool MainAppWidget::encryption_reminder_requested() const
{
    return chat_panel_ && chat_panel_->reminder_requested();
}

void MainAppWidget::set_offline(bool offline)
{
    if (chat_panel_)
    {
        // Probe only when going offline: distinguishes "no network at all"
        // from "homeserver unreachable" so the banner doesn't blame the
        // user's internet for a server-side outage.
        const bool no_network = offline && host() && !host()->is_network_available();
        chat_panel_->set_offline(offline, no_network);
    }
}

void MainAppWidget::set_sidebar_width(float w)
{
    if (root_layout_)
    {
        root_layout_->set_sidebar_width(w);
    }
}

void MainAppWidget::set_room_list_compact(bool compact)
{
    if (!sidebar_ || !sidebar_->room_list_view())
    {
        return;
    }
    auto* rlv = sidebar_->room_list_view();
    rlv->set_compact(compact);
    const float av = rlv->compact_avatar_size();
    // The user strip's avatar and the collapsed column shrink with the rows.
    if (sidebar_->user_info())
    {
        sidebar_->user_info()->set_icon_avatar_size(av);
    }
    if (root_layout_)
    {
        root_layout_->set_collapsed_width(sidebar_collapsed_width(av));
    }
}

bool MainAppWidget::space_pins_shown() const
{
    return !root_layout_ || root_layout_->picker_fits();
}

void MainAppWidget::notify_pins_shown_()
{
    const bool shown = space_pins_shown();
    if (shown == last_pins_shown_)
    {
        return;
    }
    last_pins_shown_ = shown;
    if (on_space_pins_shown_changed)
    {
        on_space_pins_shown_changed(shown);
    }
}

void MainAppWidget::set_sidebar_collapsed(bool collapsed)
{
    if (root_layout_)
    {
        root_layout_->set_collapsed(collapsed);
    }
}

void MainAppWidget::set_tab_bar_visible(bool visible)
{
    if (chat_panel_)
    {
        chat_panel_->set_tab_bar_visible(visible);
    }
    if (room_view_ && room_view_->header())
    {
        room_view_->header()->set_condensed(visible);
    }
}

void MainAppWidget::clear_alternate_content_()
{
    if (invite_card_)
    {
        invite_card_->clear();
    }
    if (knock_status_card_)
    {
        knock_status_card_->clear();
    }
    if (room_preview_)
    {
        room_preview_->clear();
    }
    if (space_root_)
    {
        space_root_->clear();
    }
}

void MainAppWidget::notify_layout_changed_()
{
    if (room_view_ && room_view_->on_layout_changed)
    {
        room_view_->on_layout_changed();
    }
}

void MainAppWidget::set_room_visible_(bool visible)
{
    if (room_view_)
    {
        room_view_->set_visible(visible);
    }
}

bool MainAppWidget::handle_primary_shortcut_(const tk::KeyEvent& event)
{
    if (matches(ShortcutId::QuickSwitcher, event))
    {
        if (on_quick_switch_shortcut)
        {
            on_quick_switch_shortcut();
            return true;
        }
    }
    // Ctrl+I / Cmd+I and Ctrl+, / Cmd+, open views on top of the room, so
    // they stay inert while anything already covers it: a scoped panel or
    // overlay, an open popup, or a modal dialog.
    const bool covered = host() && (host()->focus_scope() || host()->popup() ||
                                    tk::find_topmost_modal(this) != nullptr);
    // Ctrl+/ / Cmd+/ or F1 toggles the keyboard shortcuts overlay. Opening
    // it is inert while something else covers the app, like Ctrl+I; the
    // overlay itself is one of those covers, so the same key closes it.
    if (matches(ShortcutId::ShowShortcuts, event))
    {
        if (shortcuts_overlay_ && shortcuts_overlay_->is_open())
        {
            shortcuts_overlay_->close();
        }
        else if (!covered)
        {
            show_keyboard_shortcuts();
        }
        return true;
    }
    // Some formatting chords are also window shortcuts (Ctrl+I), and where the
    // window's binding fires first the composer only sees them from here.
    if (room_view_ && room_view_->visible() && !covered)
    {
        auto* bar = room_view_->compose_bar();
        if (bar && bar->text_area_focused() && bar->handle_format_shortcut(event, true))
        {
            return true;
        }
    }
    // Ctrl+I / Cmd+I: room info for the open room — the keyboard route to
    // everything that panel hosts (settings, invite, members, media, ...).
    if (matches(ShortcutId::RoomInfo, event))
    {
        if (!covered && room_view_ && room_view_->has_room() && room_view_->visible())
        {
            room_view_->show_room_info();
            return true;
        }
    }
    // Ctrl+, / Cmd+, (the platform-standard preferences chord).
    if (matches(ShortcutId::Settings, event) && on_settings_shortcut)
    {
        if (!covered)
        {
            on_settings_shortcut();
        }
        return true;
    }
    if (matches(ShortcutId::SearchMessages, event))
    {
        if (on_message_search_shortcut)
        {
            on_message_search_shortcut();
            return true;
        }
    }
    else if (matches(ShortcutId::FindInRoom, event) && on_find_in_room_shortcut)
    {
        on_find_in_room_shortcut();
        return true;
    }
    return false;
}

bool MainAppWidget::handle_mru_shortcut_(const tk::KeyEvent& event)
{
    const bool next = matches(ShortcutId::RecentRoomNext, event);
    if (!next && !matches(ShortcutId::RecentRoomPrev, event))
    {
        return false;
    }
    if (mru_cycle_active())
    {
        advance_mru_cycle(next ? +1 : -1);
    }
    else
    {
        begin_mru_cycle();
    }
    return true;
}

bool MainAppWidget::handle_history_shortcut_(const tk::KeyEvent& event) const
{
    if (matches(ShortcutId::HistoryBack, event))
    {
        if (on_history_back_shortcut)
        {
            on_history_back_shortcut();
            return true;
        }
    }
    if (matches(ShortcutId::HistoryForward, event))
    {
        if (on_history_forward_shortcut)
        {
            on_history_forward_shortcut();
            return true;
        }
    }
    return false;
}

bool MainAppWidget::dismiss_top_transient_()
{
    // The busy dialog cannot be dismissed; Escape is swallowed.
    if (busy_dialog_ && busy_dialog_->is_open())
    {
        return true;
    }
    // Match visual priority for transient overlays. Native text controls may
    // still handle Escape before this when they own focus; this path is for the
    // shared canvas/widget tree and lets shells stop duplicating canvas policy.
    if (camera_overlay_ && camera_overlay_->is_open())
    {
        close_camera_overlay();
        return true;
    }
    if (add_room_view_ && add_room_view_->is_open())
    {
        add_room_view_->close();
        return true;
    }
    if (forward_picker_ && forward_picker_->is_open())
    {
        forward_picker_->close();
        return true;
    }
    if (message_search_ && message_search_->is_open())
    {
        message_search_->close();
        return true;
    }
    if (quick_switcher_ && quick_switcher_->is_open())
    {
        quick_switcher_->close();
        return true;
    }
    if (mru_switcher_ && mru_switcher_->is_open())
    {
        // Escape here means "cancel the switch, stay on the current room" —
        // not just dismiss, hence cancel() rather than close().
        mru_switcher_->cancel();
        return true;
    }
    // Paints above confirm_dialog_ (added to overlay_stack_ after it).
    if (shortcuts_overlay_ && shortcuts_overlay_->is_open())
    {
        shortcuts_overlay_->close();
        return true;
    }
    if (create_poll_dialog_ && create_poll_dialog_->is_open())
    {
        create_poll_dialog_->close();
        return true;
    }
    if (confirm_dialog_ && confirm_dialog_->is_open())
    {
        confirm_dialog_->close();
        return true;
    }
    if (media_viewer_ && media_viewer_->is_open())
    {
        media_viewer_->close();
        media_viewer_->set_visible(false);
        return true;
    }
    if (auto* pl = room_view_ ? room_view_->power_level_dialog() : nullptr; pl && pl->is_open())
    {
        pl->close();
        return true;
    }
    if (auto* inv = room_view_ ? room_view_->invite_dialog() : nullptr; inv && inv->is_open())
    {
        inv->close();
        return true;
    }
    if (auto* rmv = room_media_view(); rmv && rmv->is_open())
    {
        rmv->close();
        return true;
    }
    if (room_view_ && room_view_->room_search_open())
    {
        room_view_->close_room_search();
        return true;
    }
    // Panels that have no keyboard dismissal of their own. Escape closes them
    // the same way their close buttons do.
    if (room_view_)
    {
        if (auto* p = room_view_->room_settings_view(); p && p->is_open())
        {
            p->close();
            return true;
        }
        if (auto* p = room_view_->user_profile_panel(); p && p->is_open())
        {
            p->close();
            return true;
        }
        if (auto* p = room_view_->knock_requests_panel(); p && p->is_open())
        {
            p->close();
            return true;
        }
        if (auto* p = room_view_->room_info_panel(); p && p->is_open())
        {
            p->close();
            return true;
        }
        if (auto* p = room_view_->call_lobby(); p && p->is_open())
        {
            p->close();
            return true;
        }
    }
    if (export_history_dialog_ && export_history_dialog_->is_open())
    {
        export_history_dialog_->close();
        return true;
    }
    return false;
}

bool MainAppWidget::show_room_list_pane_narrow_()
{
    if (!root_layout_ || !root_layout_->is_narrow())
    {
        return false;
    }
    if (root_layout_->active_pane() != RootLayoutWidget::Pane::Room)
    {
        return false;
    }
    if (active_transient_overlay_() != nullptr)
    {
        return false;
    }
    if (room_view_ && room_view_->room_search_open())
    {
        room_view_->close_room_search();
    }
    root_layout_->set_active_pane(RootLayoutWidget::Pane::List);
    return true;
}

tk::Widget* MainAppWidget::active_transient_overlay_() const
{
    if (busy_dialog_ && busy_dialog_->is_open())
    {
        return busy_dialog_;
    }
    if (add_room_view_ && add_room_view_->is_open())
    {
        return add_room_view_;
    }
    if (forward_picker_ && forward_picker_->is_open())
    {
        return forward_picker_;
    }
    if (message_search_ && message_search_->is_open())
    {
        return message_search_;
    }
    if (quick_switcher_ && quick_switcher_->is_open())
    {
        return quick_switcher_;
    }
    if (shortcuts_overlay_ && shortcuts_overlay_->is_open())
    {
        return shortcuts_overlay_;
    }
    if (create_poll_dialog_ && create_poll_dialog_->is_open())
    {
        return create_poll_dialog_;
    }
    if (confirm_dialog_ && confirm_dialog_->is_open())
    {
        return confirm_dialog_;
    }
    if (media_viewer_ && media_viewer_->is_open())
    {
        return media_viewer_;
    }
    if (qr_grant_view_ && qr_grant_view_->visible())
    {
        return qr_grant_view_;
    }
    if (encryption_setup_ && encryption_setup_->visible())
    {
        return encryption_setup_;
    }
    if (export_history_dialog_ && export_history_dialog_->is_open())
    {
        return export_history_dialog_;
    }
    if (screen_picker_ && screen_picker_->visible())
    {
        return screen_picker_;
    }
    if (camera_overlay_ && camera_overlay_->widget() && camera_overlay_->widget()->visible())
    {
        return camera_overlay_->widget();
    }
    return nullptr;
}

void MainAppWidget::show_invite(const tesseract::InviteInfo& invite,
                                InviteCard::ImageProvider provider)
{
    if (invite_card_)
    {
        invite_card_->set_invite(invite, std::move(provider));
    }
    if (knock_status_card_)
    {
        knock_status_card_->clear();
    }
    if (space_root_)
    {
        space_root_->clear();
    }
    set_room_visible_(false);
}

void MainAppWidget::show_knock_status(const tesseract::KnockedRoomInfo& knock,
                                      KnockStatusCard::ImageProvider provider)
{
    if (invite_card_)
    {
        invite_card_->clear();
    }
    if (room_preview_)
    {
        room_preview_->clear();
    }
    if (space_root_)
    {
        space_root_->clear();
    }
    set_room_visible_(false);
    if (knock_status_card_)
    {
        knock_status_card_->set_knock(knock, std::move(provider));
    }
}

void MainAppWidget::show_room()
{
    // Switching to a different room must not leave the fullscreen media
    // lightbox open and its video/audio playing against the room the user
    // just left — only Escape/close-button/outside-tap tore these down
    // before, so a plain room switch left video_player_ decoding and
    // repainting on top of the newly-shown room indefinitely.
    if (media_viewer_ && media_viewer_->is_open())
    {
        media_viewer_->close();
        media_viewer_->set_visible(false);
    }
    clear_alternate_content_();
    set_room_visible_(true);
    if (root_layout_ && root_layout_->is_narrow())
    {
        root_layout_->set_active_pane(RootLayoutWidget::Pane::Room);
    }
}

void MainAppWidget::show_room_preview(const tesseract::RoomSummary& s,
                                      RoomPreviewView::AvatarProvider provider)
{
    if (invite_card_)
    {
        invite_card_->clear();
    }
    if (knock_status_card_)
    {
        knock_status_card_->clear();
    }
    if (space_root_)
    {
        space_root_->clear();
    }
    set_room_visible_(false);
    if (room_preview_)
    {
        room_preview_->set_avatar_provider(std::move(provider));
        room_preview_->set_summary(s);
    }
}

void MainAppWidget::hide_room_preview()
{
    if (room_preview_)
    {
        room_preview_->clear();
    }
    set_room_visible_(true);
}

void MainAppWidget::show_space_root(const tesseract::RoomInfo& space, std::size_t joined_children,
                                    std::size_t unjoined_children,
                                    SpaceRootView::AvatarProvider provider)
{
    if (invite_card_)
    {
        invite_card_->clear();
    }
    if (knock_status_card_)
    {
        knock_status_card_->clear();
    }
    if (room_preview_)
    {
        room_preview_->clear();
    }
    set_room_visible_(false);
    if (space_root_)
    {
        space_root_->set_avatar_provider(std::move(provider));
        space_root_->set_space(space, joined_children, unjoined_children);
    }
}

void MainAppWidget::hide_space_root()
{
    if (space_root_)
    {
        space_root_->clear();
    }
    set_room_visible_(true);
}

void MainAppWidget::clear_content()
{
    clear_alternate_content_();
    if (room_view_)
    {
        room_view_->clear_room();
    }
    set_room_visible_(true);
}

void MainAppWidget::show_media_viewer(bool show)
{
    if (media_viewer_)
    {
        media_viewer_->set_visible(show);
    }
}

void MainAppWidget::show_encryption_setup(bool show)
{
    if (encryption_setup_)
    {
        encryption_setup_->set_visible(show);
    }
    if (chat_panel_)
    {
        chat_panel_->refresh_reminder_visibility();
    }
}

void MainAppWidget::show_qr_grant(bool show)
{
    if (qr_grant_view_)
    {
        qr_grant_view_->set_visible(show);
    }
}

void MainAppWidget::open_camera_overlay()
{
    if (!overlay_stack_)
    {
        return;
    }
    if (!camera_overlay_)
    {
        camera_overlay_ = std::make_unique<CameraOverlayHost>(overlay_stack_,
                                                              [this]
                                                              {
                                                                  notify_layout_changed_();
                                                              });
        camera_overlay_->is_call_active = [this]
        {
            return is_call_active && is_call_active();
        };
        camera_overlay_->on_captured =
            [this](std::vector<std::uint8_t> bgra, std::uint32_t w, std::uint32_t h)
        {
            if (on_selfie_captured)
            {
                on_selfie_captured(std::move(bgra), w, h);
            }
        };
    }
    camera_overlay_->open();
}

void MainAppWidget::close_camera_overlay()
{
    if (camera_overlay_)
    {
        camera_overlay_->close();
    }
}

void MainAppWidget::mount_call_overlay(
    views::CallOverlayWidget::Mode initial_mode,
    std::function<void(int, std::function<void()>)> post_delayed,
    std::function<void()> repaint_requester,
    std::function<const tk::Image*(const std::string&)> avatar_provider,
    std::function<std::string(const std::string&)> display_name_provider)
{
    if (initial_mode == views::CallOverlayWidget::Mode::Floating)
    {
        // Floating mode: create a CallOverlayWidget child in the floating layer.
        auto w = std::make_unique<views::CallOverlayWidget>();
        w->set_post_delayed(std::move(post_delayed));
        w->set_repaint_requester(std::move(repaint_requester));
        w->set_avatar_provider(std::move(avatar_provider));
        w->set_display_name_provider(std::move(display_name_provider));
        w->set_mode(views::CallOverlayWidget::Mode::Floating);
        if (floating_call_layer_)
        {
            float_call_overlay_ = floating_call_layer_->add_call_overlay(std::move(w));
        }
    }
    else
    {
        // Docked / DockedExpanded: delegate to RoomView's call panel.
        if (room_view_)
        {
            room_view_->mount_call_panel(initial_mode, std::move(post_delayed),
                                         std::move(repaint_requester), std::move(avatar_provider),
                                         std::move(display_name_provider));
        }
    }
    notify_layout_changed_();
}

void MainAppWidget::unmount_call_overlay()
{
    // Tear down the docked panel if one is active.
    if (room_view_ && room_view_->call_panel())
    {
        room_view_->unmount_call_panel();
    }

    // Tear down the floating overlay if one is active.
    if (float_call_overlay_)
    {
        float_call_overlay_->stop_timer();
        if (floating_call_layer_)
        {
            floating_call_layer_->remove_call_overlay(float_call_overlay_);
        }
        float_call_overlay_ = nullptr;
    }

    notify_layout_changed_();
}

views::ScreenPickerWidget*
MainAppWidget::mount_screen_picker(std::vector<tk::ScreenSource> sources,
                                   std::function<void(std::string)> on_selected,
                                   std::function<void()> on_cancelled)
{
    unmount_screen_picker(); // remove any stale picker first

    auto w = std::make_unique<views::ScreenPickerWidget>(std::move(sources));
    screen_picker_ = overlay_stack_->add_child(std::move(w));

    screen_picker_->on_source_selected = [this, cb = std::move(on_selected)](std::string id)
    {
        unmount_screen_picker();
        if (cb)
        {
            cb(std::move(id));
        }
    };
    screen_picker_->on_cancelled = [this, cb = std::move(on_cancelled)]()
    {
        unmount_screen_picker();
        if (cb)
        {
            cb();
        }
    };

    notify_layout_changed_();
    return screen_picker_;
}

void MainAppWidget::unmount_screen_picker()
{
    if (!screen_picker_)
    {
        return;
    }
    overlay_stack_->remove_child(screen_picker_);
    screen_picker_ = nullptr;
    notify_layout_changed_();
}

views::CallOverlayWidget* MainAppWidget::call_panel_for_room() const
{
    if (float_call_overlay_)
    {
        return float_call_overlay_;
    }
    return room_view_ ? room_view_->call_panel() : nullptr;
}

void MainAppWidget::show_quick_switch(bool show)
{
    if (!quick_switcher_)
    {
        return;
    }
    if (show)
    {
        quick_switcher_->open();
    }
    else
    {
        quick_switcher_->close();
    }
}

void MainAppWidget::begin_mru_cycle()
{
    if (!mru_switcher_ || any_modal_open_())
    {
        return;
    }
    mru_switcher_->begin_cycle();
}

void MainAppWidget::advance_mru_cycle(int delta)
{
    if (!mru_switcher_)
    {
        return;
    }
    mru_switcher_->advance(delta);
}

void MainAppWidget::commit_mru_cycle()
{
    if (!mru_switcher_)
    {
        return;
    }
    mru_switcher_->commit();
}

void MainAppWidget::cancel_mru_cycle()
{
    if (!mru_switcher_)
    {
        return;
    }
    mru_switcher_->cancel();
}

bool MainAppWidget::mru_cycle_active() const
{
    return mru_switcher_ && mru_switcher_->is_open();
}

void MainAppWidget::show_message_search(bool show)
{
    if (!message_search_)
    {
        return;
    }
    if (show)
    {
        message_search_->open();
    }
    else
    {
        message_search_->close();
    }
}

void MainAppWidget::show_keyboard_shortcuts()
{
    if (!shortcuts_overlay_)
    {
        return;
    }
    shortcuts_overlay_->open();
    if (auto* h = host())
    {
        h->mark_needs_relayout();
    }
}

// ── Native overlay rect queries ────────────────────────────────────────────

bool MainAppWidget::any_modal_open_() const
{
    const bool existing_modals = (busy_dialog_ && busy_dialog_->is_open()) ||
                                 (confirm_dialog_ && confirm_dialog_->is_open()) ||
                                 (create_poll_dialog_ && create_poll_dialog_->is_open()) ||
                                 (shortcuts_overlay_ && shortcuts_overlay_->is_open()) ||
                                 (room_view_ && room_view_->is_overlay_open()) ||
                                 (media_viewer_ && media_viewer_->is_open()) ||
                                 (encryption_setup_ && encryption_setup_->visible()) ||
                                 (qr_grant_view_ && qr_grant_view_->visible()) ||
                                 (quick_switcher_ && quick_switcher_->is_open()) ||
                                 (mru_switcher_ && mru_switcher_->is_open()) ||
                                 (message_search_ && message_search_->is_open()) ||
                                 (forward_picker_ && forward_picker_->is_open()) ||
                                 (add_room_view_ && add_room_view_->is_open()) ||
                                 (export_history_dialog_ && export_history_dialog_->is_open()) ||
                                 (camera_overlay_ && camera_overlay_->is_open()) || screen_picker_;
    // Docked mode is NOT modal — it sits inside RoomView and doesn't suppress
    // native overlays. Neither is Floating: FloatingCallLayerWidget keeps the
    // bubble off the compose bar instead. Only DockedExpanded (covers the
    // chat panel) is treated as modal.
    const auto* panel = room_view_ ? room_view_->call_panel() : nullptr;
    const bool panel_modal =
        panel && panel->mode() == views::CallOverlayWidget::Mode::DockedExpanded;
    return existing_modals || panel_modal;
}

tk::Rect MainAppWidget::compose_text_area_rect() const
{
    // While a modal covers the canvas the native textarea must not steal
    // focus or clicks — report an empty rect so the shell hides the overlay.
    // visible_in_tree() (rather than plain visible()) also covers the
    // narrow-window layout, where chat_panel_ (an ancestor of room_view_)
    // is hidden while the list pane is showing — clear_room() is
    // deliberately not called on that transition, so room_view_'s own
    // has_room_/visible_ flags stay unchanged; only the ancestor's
    // visibility actually changed.
    if (any_modal_open_())
    {
        return {};
    }
    if (!room_view_ || !room_view_->visible_in_tree())
    {
        return {};
    }
    return room_view_->compose_text_area_rect();
}

// ── tk::Widget overrides ───────────────────────────────────────────────────

tk::Size MainAppWidget::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void MainAppWidget::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    // Default: every child (root_layout_, overlay_stack_, ...) fills the
    // full widget bounds — this is what gives the lightboxes/quick switcher/
    // message search their full-bleed coverage.
    const bool was_narrow = root_layout_ && root_layout_->is_narrow();
    tk::Widget::arrange(ctx, bounds);
    notify_pins_shown_();

    if (root_layout_ && !was_narrow && root_layout_->is_narrow())
    {
        // Just crossed into narrow mode this frame: open on whichever pane
        // was logically active (a selected room, or the list if none), then
        // re-arrange once more so this same frame shows the right pane
        // instead of a stale one.
        root_layout_->set_active_pane(room_view_ && room_view_->has_room()
                                          ? RootLayoutWidget::Pane::Room
                                          : RootLayoutWidget::Pane::List);
        root_layout_->arrange(ctx, bounds);
        notify_pins_shown_();
    }

    if (root_layout_)
    {
        const bool hidden = root_layout_->is_narrow() &&
                            root_layout_->active_pane() == RootLayoutWidget::Pane::List;
        if (hidden != room_pane_hidden_)
        {
            room_pane_hidden_ = hidden;
            if (on_room_pane_hidden_changed)
            {
                on_room_pane_hidden_changed(hidden);
            }
        }
    }

    // The floating call layer was arranged above before the compose bar's
    // final bounds were known (and the narrow-mode re-arrange may have just
    // moved it) — re-arrange it now with the up-to-date exclusion rect.
    if (floating_call_layer_ && float_call_overlay_)
    {
        tk::Rect avoid{};
        if (room_view_ && room_view_->visible_in_tree())
        {
            if (auto* cb = room_view_->compose_bar(); cb && cb->visible())
            {
                avoid = cb->bounds();
            }
        }
        floating_call_layer_->set_avoid_rect(avoid);
        floating_call_layer_->arrange(ctx, bounds);
    }

    if (room_view_ && room_view_->header() && root_layout_)
    {
        room_view_->header()->set_show_back_button(root_layout_->is_narrow() &&
                                                   root_layout_->active_pane() ==
                                                       RootLayoutWidget::Pane::Room);
    }

    // A full-bleed modal (image/video viewer, quick switcher, confirm
    // dialog, ...) paints over the sidebar on the canvas, but the room
    // search field's native OS control would otherwise keep floating above
    // it — hide it for the duration, mirroring compose_text_area_rect()'s
    // any_modal_open_() gating. visible_in_tree() also covers the
    // narrow-window layout hiding the sidebar (see compose_text_area_rect()'s
    // comment on the analogous room_view_ case).
    if (room_list_view_ && room_list_view_->search_field() &&
        (any_modal_open_() || !room_list_view_->visible_in_tree()))
    {
        room_list_view_->search_field()->set_visible(false);
    }

    // The compose bar's self-owned text_area() needs the same treatment —
    // compose_text_area_rect() already folds in any_modal_open_() plus
    // RoomView's own has_room_/recording_ gating. Only a force-HIDE is
    // needed here: the "show" case is already handled correctly by
    // ComposeBar's own arrange() (reached via the tk::Widget::arrange(ctx,
    // bounds) call above) whenever room_view_ is visible and no modal is
    // open.
    if (room_view_ && room_view_->compose_bar())
    {
        if (auto* ta = room_view_->compose_bar()->text_area())
        {
            if (compose_text_area_rect().empty())
            {
                ta->set_visible(false);
            }
        }
    }
}

void MainAppWidget::paint_before_children(tk::PaintCtx&)
{
    const bool modal_open = any_modal_open_();
    if (modal_open && !modal_was_open_ && host())
    {
        // A modal overlay (image/video viewer, quick switcher, message
        // search, forward-room picker, confirm dialog, room media view,
        // ...) just opened — drop tk-level keyboard focus so its stale
        // focus ring doesn't keep showing through/around the overlay.
        host()->clear_focus();
    }
    modal_was_open_ = modal_open;
}

void MainAppWidget::paint_after_children(tk::PaintCtx&)
{
    // Scope Tab/Shift-Tab traversal to whichever top-level transient overlay
    // is open, if any — mirrors RoomView::paint()'s identical role for its
    // own nested panels (room settings, room info, ...). Runs after the
    // child paint pass above (which includes room_view_->paint(), already
    // having set or cleared the scope for its own panels this frame) so a
    // MainAppWidget-level overlay correctly wins when one is open.
    // Deliberately no "clear_focus_scope() otherwise" branch: when no
    // MainAppWidget-level overlay is open, RoomView's own paint() has
    // already made the correct scope decision for its own panels (or
    // cleared it) this same frame — clearing again here would stomp on a
    // legitimately open RoomView-level panel's scope.
    if (host())
    {
        if (tk::Widget* o = active_transient_overlay_())
        {
            host()->set_focus_scope(o);
        }
    }
}

bool MainAppWidget::on_key_down(const tk::KeyEvent& event)
{
    if (busy_dialog_ && busy_dialog_->is_open())
    {
        return true;
    }
    if (handle_primary_shortcut_(event))
    {
        return true;
    }

    if (handle_history_shortcut_(event))
    {
        return true;
    }

    if (handle_mru_shortcut_(event))
    {
        return true;
    }

    if (event.key != tk::Key::Escape)
    {
        return false;
    }
    if (dismiss_top_transient_())
    {
        return true;
    }
    return show_room_list_pane_narrow_();
}

} // namespace tesseract::views
