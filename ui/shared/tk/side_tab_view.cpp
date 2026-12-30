#include "side_tab_view.h"

#include <optional>
#include <algorithm>
#include <utility>

namespace tk
{

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

SideTabView::SideTabView() = default;

void SideTabView::add_tab(std::string label, std::unique_ptr<Widget> content)
{
    Tab t;
    t.label = std::move(label);
    t.content = add_child(std::move(content));

    const bool first = tabs_.empty();
    tabs_.push_back(std::move(t));

    // Hide all content initially; the auto-select below will show the first tab.
    tabs_.back().content->set_visible(false);

    if (first)
    {
        // Auto-select the first tab without firing the callback (no prior
        // listener could have been set yet, and the index goes from -1 → 0
        // which is the natural construction order).
        selected_idx_ = 0;
        tabs_[0].content->set_visible(true);
    }
}

void SideTabView::add_bottom_tab(std::string label, std::unique_ptr<Widget> content)
{
    Tab t;
    t.label = std::move(label);
    t.content = add_child(std::move(content));
    t.bottom = true;

    const bool first = tabs_.empty();
    tabs_.push_back(std::move(t));
    tabs_.back().content->set_visible(false);

    // A bottom tab can be the very first tab added; in that case auto-select
    // it so SideTabView always has something visible.
    if (first)
    {
        selected_idx_ = 0;
        tabs_[0].content->set_visible(true);
    }
}

// ---------------------------------------------------------------------------
// Visibility
// ---------------------------------------------------------------------------

bool SideTabView::tab_visible(int idx) const
{
    if (idx < 0 || std::cmp_greater_equal(idx, tabs_.size()))
    {
        return false;
    }
    return tabs_[idx].visible;
}

void SideTabView::set_tab_visible(int idx, bool visible)
{
    if (idx < 0 || std::cmp_greater_equal(idx, tabs_.size()))
    {
        return;
    }
    if (tabs_[idx].visible == visible)
    {
        return;
    }
    tabs_[idx].visible = visible;

    if (!visible)
    {
        tabs_[idx].content->set_visible(false);
        if (idx == selected_idx_)
        {
            selected_idx_ = -1;
            for (int i = 0; std::cmp_less(i, tabs_.size()); ++i)
            {
                if (tabs_[i].visible)
                {
                    select(i);
                    break;
                }
            }
        }
    }
    else if (selected_idx_ < 0)
    {
        // Every tab had been hidden; adopt this one now that it's back.
        select(idx);
    }

    // The set of top tabs changed, so the old scroll offset may now be out of
    // range (hiding tabs one by one moves the selection, which scrolls).
    scroll_y_ = std::clamp(scroll_y_, 0.0f, max_top_scroll_());
    if (selected_idx_ >= 0)
    {
        scroll_tab_into_view_(selected_idx_);
    }
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

void SideTabView::select(int idx)
{
    if (idx < 0 || std::cmp_greater_equal(idx, tabs_.size()))
    {
        return;
    }
    if (idx == selected_idx_)
    {
        return;
    }

    // Hide old content.
    if (selected_idx_ >= 0 && std::cmp_less(selected_idx_, tabs_.size()))
    {
        tabs_[selected_idx_].content->set_visible(false);
    }

    selected_idx_ = idx;
    tabs_[selected_idx_].content->set_visible(true);
    scroll_tab_into_view_(idx);

    if (on_tab_selected)
    {
        on_tab_selected(selected_idx_);
    }
}

// ---------------------------------------------------------------------------
// Layout — measure
// ---------------------------------------------------------------------------

Size SideTabView::measure(LayoutCtx& ctx, Size constraints)
{
    // Left column is fixed width; right content takes the remaining space.
    const float avail_w = constraints.w > 0 ? constraints.w : kSidebarWidth;
    const float avail_h = constraints.h > 0 ? constraints.h : 0.0f;

    const float content_w = std::max(0.0f, avail_w - kSidebarWidth);

    // Measure the selected content widget so we report a sensible height.
    float content_h = 0.0f;
    if (selected_idx_ >= 0 && std::cmp_less(selected_idx_, tabs_.size()))
    {
        Widget* w = tabs_[selected_idx_].content;
        Size cs = w->measure(ctx, {content_w, avail_h});
        content_h = cs.h;
    }

    // Sidebar height is at least the number of visible tabs × tab height.
    const float sidebar_h =
        static_cast<float>(num_visible_top_tabs_() + num_visible_bottom_tabs_()) * kTabHeight;
    const float h = avail_h > 0 ? avail_h : std::max(sidebar_h, content_h);

    return {avail_w, h};
}

// ---------------------------------------------------------------------------
// Layout — arrange
// ---------------------------------------------------------------------------

void SideTabView::arrange(LayoutCtx& ctx, Rect bounds)
{
    bounds_ = bounds;
    // A resize (or a selection made before the first layout, when the
    // sidebar had no height) can leave the offset out of range.
    scroll_y_ = std::clamp(scroll_y_, 0.0f, max_top_scroll_());

    const float content_x = bounds.x + kSidebarWidth;
    const float content_w = std::max(0.0f, bounds.w - kSidebarWidth);

    // Ensure TextLayout caches are ready for the sidebar labels.
    const float label_max_w = kSidebarWidth - kTabHPad * 2 - kTabInset * 2;
    for (int i = 0; std::cmp_less(i, tabs_.size()); ++i)
    {
        ensure_layout_(ctx, i, label_max_w);
    }

    // Arrange every content widget into the right pane, but only the
    // selected one is visible (set_visible controls paint + hit-test).
    Rect content_bounds{content_x, bounds.y, content_w, bounds.h};
    for (auto& t : tabs_)
    {
        t.content->arrange(ctx, content_bounds);
    }
}

// ---------------------------------------------------------------------------
// Paint
// ---------------------------------------------------------------------------

void SideTabView::paint_before_children(PaintCtx& ctx)
{
    const auto& pal = ctx.theme.palette;

    // Sidebar background.
    Rect sidebar{bounds_.x, bounds_.y, kSidebarWidth, bounds_.h};
    ctx.canvas.fill_rect(sidebar, pal.sidebar_bg);

    const float btn_x = bounds_.x + kTabInset;
    const float btn_w = kSidebarWidth - kTabInset * 2;
    const float label_w = btn_w - kTabHPad * 2;

    const int n_vis_top = num_visible_top_tabs_();
    const int n_vis_bot = num_visible_bottom_tabs_();
    const int n_total = static_cast<int>(tabs_.size());

    // Clip tab-button painting to the sidebar column so a scrolled-off top
    // tab never draws past the sidebar's own bounds (e.g. over the content
    // pane or the window edge).
    {
        ClipScope clip(ctx.canvas, sidebar);

        auto button_y = [&](int i) -> float
        {
            const int slot = visible_slot_(i);
            if (!tabs_[i].bottom)
            {
                return bounds_.y + static_cast<float>(slot) * kTabHeight - scroll_y_;
            }
            // Bottom group: lay out from the bottom of the sidebar upwards.
            // Never scrolls — always pinned to the bottom of the column.
            const float group_top =
                bounds_.y + bounds_.h - static_cast<float>(n_vis_bot) * kTabHeight;
            return group_top + static_cast<float>(slot) * kTabHeight;
        };

        for (int i = 0; i < n_total; ++i)
        {
            auto& t = tabs_[i];
            if (!t.visible)
            {
                continue;
            }

            Rect btn{btn_x, button_y(i) + kTabVPad * 0.5f, btn_w, kTabHeight - kTabVPad};
            std::optional<ClipScope> above_bottom;
            if (!t.bottom)
            {
                above_bottom.emplace(
                    ctx.canvas,
                    Rect{sidebar.x, sidebar.y, sidebar.w,
                         std::max(0.0f, sidebar.h - static_cast<float>(n_vis_bot) * kTabHeight)});
            }

            // Choose fill colour based on state.
            Color fill = Color::rgba(0, 0, 0, 0); // transparent default
            if (i == selected_idx_)
            {
                fill = pal.sidebar_selected;
            }
            else if (t.hovered)
            {
                fill = pal.sidebar_hover;
            }

            if (fill.a > 0)
            {
                ctx.canvas.fill_rounded_rect(btn, kTabRadius, fill);
            }
            if (i != selected_idx_ && t.hovered)
            {
                paint_hc_hover_outline(ctx.canvas, ctx.theme, btn, kTabRadius);
            }

            // Draw label text.
            ensure_layout_(ctx, i, label_w);
            if (t.layout)
            {
                Size ts = t.layout->measure();
                float tx = btn.x + kTabHPad;
                float ty = btn.y + (btn.h - ts.h) * 0.5f;
                Color tc = (i == selected_idx_) ? on_selected(ctx.theme, pal.text_primary)
                                                : pal.text_secondary;
                ctx.canvas.draw_text(*t.layout, {tx, ty}, tc);
            }
        }
    }

    // Lightweight scrollbar thumb over the sidebar's inner right edge when
    // the top tab group overflows the space left for it.
    const float max_scroll = max_top_scroll_();
    if (max_scroll > 0.0f)
    {
        constexpr float kThumbW = 3.0f;
        constexpr float kThumbInset = 2.0f;
        constexpr float kThumbMinLen = 16.0f;
        const float available_top_h = bounds_.h - static_cast<float>(n_vis_bot) * kTabHeight;
        const float top_h = static_cast<float>(n_vis_top) * kTabHeight;
        const float thumb_h = std::max(kThumbMinLen, available_top_h * (available_top_h / top_h));
        const float frac = scroll_y_ / max_scroll;
        const float thumb_y = bounds_.y + frac * (available_top_h - thumb_h);
        Rect thumb{bounds_.x + kSidebarWidth - kThumbW - kThumbInset, thumb_y, kThumbW, thumb_h};
        ctx.canvas.fill_rounded_rect(thumb, kThumbW * 0.5f, pal.text_muted.with_alpha(120));
    }

    // Separator line above the bottom-tab group (when both groups exist and
    // there is real space between them).
    if (n_vis_bot > 0 && n_vis_top > 0)
    {
        const float group_top = bounds_.y + bounds_.h - static_cast<float>(n_vis_bot) * kTabHeight;
        const float top_stack_bottom = bounds_.y + static_cast<float>(n_vis_top) * kTabHeight;
        if (group_top > top_stack_bottom + kTabVPad)
        {
            Rect divider{bounds_.x + kTabInset, group_top - kTabVPad * 0.5f - 0.5f,
                         kSidebarWidth - kTabInset * 2, 1.0f};
            ctx.canvas.fill_rect(divider, pal.separator);
        }
    }

    // Vertical separator between sidebar and content area.
    Rect sep{bounds_.x + kSidebarWidth - 1.0f, bounds_.y, 1.0f, bounds_.h};
    ctx.canvas.fill_rect(sep, pal.separator);

    // The selected content widget (the only visible child — see select())
    // is painted via the base class's implicit paint_children().
}

// ---------------------------------------------------------------------------
// Pointer input
// ---------------------------------------------------------------------------

bool SideTabView::on_pointer_down(Point local)
{
    // Only claim presses within the sidebar column.
    if (local.x < 0 || local.x >= kSidebarWidth)
    {
        return false;
    }
    int idx = tab_at_y(local.y);
    if (idx < 0)
    {
        return false;
    }
    pressed_idx_ = idx;
    return true;
}

void SideTabView::on_pointer_up(Point local, bool inside_self)
{
    const int pressed = pressed_idx_;
    pressed_idx_ = -1;
    if (!inside_self)
    {
        return;
    }
    // Only act if the release is still over the sidebar.
    if (local.x < 0 || local.x >= kSidebarWidth)
    {
        return;
    }
    int idx = tab_at_y(local.y);
    if (idx >= 0 && idx == pressed)
    {
        select(idx);
    }
}

bool SideTabView::on_pointer_move(Point local)
{
    const int hit = (local.x >= 0 && local.x < kSidebarWidth) ? tab_at_y(local.y) : -1;
    if (hit == hovered_idx_)
    {
        return false;
    }
    for (int i = 0; std::cmp_less(i, tabs_.size()); ++i)
    {
        tabs_[i].hovered = (i == hit);
    }
    hovered_idx_ = hit;
    return true;
}

void SideTabView::on_pointer_leave()
{
    for (auto& t : tabs_)
    {
        t.hovered = false;
    }
    hovered_idx_ = -1;
}

bool SideTabView::on_wheel(Point local, float /*dx*/, float dy, bool /*is_touchpad*/)
{
    // Only the sidebar column scrolls; wheel events over the content pane
    // are already claimed by the content widget before bubbling up here.
    if (local.x < 0 || local.x >= kSidebarWidth)
    {
        return false;
    }
    const float max_scroll = max_top_scroll_();
    if (max_scroll <= 0.0f)
    {
        return false;
    }
    const float prev = scroll_y_;
    scroll_y_ = std::clamp(scroll_y_ + dy, 0.0f, max_scroll);
    return scroll_y_ != prev;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

int SideTabView::tab_at_y(float y) const
{
    // y is already widget-local (pointer coordinates are always local in tk).
    if (y < 0)
    {
        return -1;
    }

    const int n_vis_top = num_visible_top_tabs_();
    const int n_vis_bot = num_visible_bottom_tabs_();

    // Top group: occupies [0, n_vis_top * kTabHeight), shifted by scroll_y_
    // to match the offset applied in button_y() during paint.
    // The pinned bottom group covers whatever scrolls under it.
    const bool under_bottom = y >= bounds_.h - static_cast<float>(n_vis_bot) * kTabHeight;
    const float top_extent = static_cast<float>(n_vis_top) * kTabHeight;
    const float scrolled_y = y + scroll_y_;
    if (!under_bottom && scrolled_y >= 0.0f && scrolled_y < top_extent)
    {
        const int slot = static_cast<int>(scrolled_y / kTabHeight);
        return tab_at_visible_slot_(slot, /*bottom=*/false);
    }

    // Bottom group: anchored at the bottom of the column.
    if (n_vis_bot > 0)
    {
        const float group_top = bounds_.h - static_cast<float>(n_vis_bot) * kTabHeight;
        if (y >= group_top && y < bounds_.h)
        {
            const int slot = static_cast<int>((y - group_top) / kTabHeight);
            return tab_at_visible_slot_(slot, /*bottom=*/true);
        }
    }

    return -1;
}

int SideTabView::num_top_tabs_() const
{
    int n = 0;
    for (const auto& t : tabs_)
    {
        if (t.bottom)
        {
            break;
        }
        ++n;
    }
    return n;
}

int SideTabView::num_bottom_tabs_() const
{
    return static_cast<int>(tabs_.size()) - num_top_tabs_();
}

int SideTabView::num_visible_top_tabs_() const
{
    int n = 0;
    for (const auto& t : tabs_)
    {
        if (t.bottom)
        {
            break;
        }
        if (t.visible)
        {
            ++n;
        }
    }
    return n;
}

int SideTabView::num_visible_bottom_tabs_() const
{
    int n = 0;
    for (const auto& t : tabs_)
    {
        if (t.bottom && t.visible)
        {
            ++n;
        }
    }
    return n;
}

float SideTabView::max_top_scroll_() const
{
    const float top_h = static_cast<float>(num_visible_top_tabs_()) * kTabHeight;
    const float bottom_h = static_cast<float>(num_visible_bottom_tabs_()) * kTabHeight;
    const float available_top_h = std::max(0.0f, bounds_.h - bottom_h);
    return std::max(0.0f, top_h - available_top_h);
}

int SideTabView::visible_slot_(int idx) const
{
    if (idx < 0 || std::cmp_greater_equal(idx, tabs_.size()) || !tabs_[idx].visible)
    {
        return -1;
    }
    const bool bottom_group = tabs_[idx].bottom;
    int slot = 0;
    for (int j = 0; j < idx; ++j)
    {
        if (tabs_[j].bottom == bottom_group && tabs_[j].visible)
        {
            ++slot;
        }
    }
    return slot;
}

int SideTabView::tab_at_visible_slot_(int slot, bool bottom) const
{
    int seen = 0;
    for (int i = 0; std::cmp_less(i, tabs_.size()); ++i)
    {
        if (tabs_[i].bottom != bottom || !tabs_[i].visible)
        {
            continue;
        }
        if (seen == slot)
        {
            return i;
        }
        ++seen;
    }
    return -1;
}

void SideTabView::scroll_tab_into_view_(int idx)
{
    if (idx < 0 || std::cmp_greater_equal(idx, tabs_.size()) || tabs_[idx].bottom)
    {
        return; // bottom group never scrolls — always pinned/visible
    }
    const int slot = visible_slot_(idx);
    if (slot < 0)
    {
        return; // hidden tab
    }
    const float top = static_cast<float>(slot) * kTabHeight;
    const float bottom = top + kTabHeight;
    const float bottom_h = static_cast<float>(num_visible_bottom_tabs_()) * kTabHeight;
    const float available_top_h = std::max(0.0f, bounds_.h - bottom_h);
    if (top < scroll_y_)
    {
        scroll_y_ = top;
    }
    else if (bottom > scroll_y_ + available_top_h)
    {
        scroll_y_ = bottom - available_top_h;
    }
    scroll_y_ = std::clamp(scroll_y_, 0.0f, max_top_scroll_());
}

template <typename Ctx>
void SideTabView::ensure_layout_(Ctx& ctx, int i, float max_w)
{
    auto& t = tabs_[i];
    if (t.layout && t.layout_max_w == max_w)
    {
        return;
    }
    TextStyle st{};
    st.role = FontRole::UiSemibold;
    st.halign = TextHAlign::Leading;
    st.trim = TextTrim::Ellipsis;
    st.max_width = max_w;
    t.layout = ctx.factory.build_text(t.label, st);
    t.layout_max_w = max_w;
}

template void SideTabView::ensure_layout_(LayoutCtx&, int, float);
template void SideTabView::ensure_layout_(PaintCtx&, int, float);

} // namespace tk
