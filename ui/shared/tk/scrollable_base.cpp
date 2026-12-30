#include "scrollable_base.h"

#include "host.h"

#include <algorithm>
#include <cmath>

namespace tk
{

namespace
{

constexpr float kScrollbarRadius = 3.0f;
constexpr float kScrollbarMinLen = 24.0f;

} // namespace

void ScrollableBase::clamp_scroll()
{
    float max_scroll = std::max(0.0f, content_height() - viewport().h);
    scroll_y_ = std::max<float>(scroll_y_, 0);
    scroll_y_ = std::min(scroll_y_, max_scroll);
}

ScrollableBase::ThumbGeom ScrollableBase::thumb_geom() const
{
    ThumbGeom g{0, 0, 0, 0};
    float total = content_height();
    if (total <= viewport().h || viewport().h <= 0)
    {
        return g;
    }
    g.track_top = viewport().y + kScrollbarInset;
    g.track_h = viewport().h - kScrollbarInset * 2;
    g.thumb_h = std::max(kScrollbarMinLen, g.track_h * (viewport().h / total));
    g.thumb_top =
        g.track_top + (g.track_h - g.thumb_h) * (scroll_y_ / std::max(1.0f, total - viewport().h));
    return g;
}

bool ScrollableBase::thumb_hit(Point local) const
{
    // local is widget-local — convert to world to compare with the
    // thumb_geom (which is in world coords because bounds_ is world).
    float world_x = local.x + bounds_.x;
    float world_y = local.y + bounds_.y;
    if (content_height() <= viewport().h)
    {
        return false;
    }
    float right = viewport().x + viewport().w - kScrollbarInset;
    float left = right - kScrollbarWidth;
    if (world_x < left || world_x > right)
    {
        return false;
    }
    ThumbGeom g = thumb_geom();
    return world_y >= g.thumb_top && world_y < g.thumb_top + g.thumb_h;
}

void ScrollableBase::paint_scrollbar(PaintCtx& ctx) const
{
    float total = content_height();
    if (total > viewport().h && viewport().h > 0)
    {
        float track_h = viewport().h - kScrollbarInset * 2;
        float thumb_h = std::max(kScrollbarMinLen, track_h * (viewport().h / total));
        float thumb_y = viewport().y + kScrollbarInset +
                        (track_h - thumb_h) * (scroll_y_ / std::max(1.0f, total - viewport().h));
        Rect thumb{viewport().x + viewport().w - kScrollbarWidth - kScrollbarInset, thumb_y,
                   kScrollbarWidth, thumb_h};
        Color c = ctx.theme.palette.text_muted.with_alpha(128);
        ctx.canvas.fill_rounded_rect(thumb, kScrollbarRadius, c);
    }
}

bool ScrollableBase::on_wheel_scroll(float dy, bool is_touchpad)
{
    kinetic_.on_wheel_delta(dy, is_touchpad);
    bool changed = apply_scroll_delta(dy);
    if (kinetic_.active())
    {
        if (auto* h = host())
        {
            h->request_repaint();
        }
    }
    return changed;
}

void ScrollableBase::step_kinetic()
{
    if (!kinetic_.active())
    {
        return;
    }
    float d = kinetic_.step();
    if (d != 0.0f && !apply_scroll_delta(d))
    {
        // Hit a clamp bound — stop dead, no rubber-band/overscroll.
        kinetic_.cancel();
    }
    if (kinetic_.active())
    {
        if (auto* h = host())
        {
            h->request_repaint();
        }
    }
}

bool ScrollableBase::scrollbar_on_pointer_down(Point local)
{
    if (!thumb_hit(local))
    {
        return false;
    }
    kinetic_.cancel();
    scrollbar_drag_ = true;
    ThumbGeom g = thumb_geom();
    drag_anchor_y_ = (local.y + viewport().y) - g.thumb_top;
    return true;
}

bool ScrollableBase::scrollbar_on_pointer_drag(Point local)
{
    if (!scrollbar_drag_)
    {
        return false;
    }
    ThumbGeom g = thumb_geom();
    float total = content_height();
    float travel = g.track_h - g.thumb_h;
    if (travel <= 0 || total <= viewport().h)
    {
        return false;
    }
    float wanted_thumb_top = (local.y + bounds_.y) - drag_anchor_y_;
    float t = (wanted_thumb_top - g.track_top) / travel;
    t = std::max<float>(t, 0);
    t = std::min<float>(t, 1);
    scroll_y_ = t * (total - viewport().h);
    clamp_scroll();
    return true;
}

bool ScrollableBase::scrollbar_on_pointer_up()
{
    if (!scrollbar_drag_)
    {
        return false;
    }
    scrollbar_drag_ = false;
    return true;
}

bool ScrollableBase::scroll_by_key(const KeyEvent& e)
{
    if (e.ctrl || e.alt || e.meta)
    {
        return false;
    }
    const float total = content_height();
    if (total <= viewport().h || viewport().h <= 0.0f)
    {
        return false;
    }
    // Keep ~one line of the previous page visible so the reader doesn't
    // lose their place.
    constexpr float kPageOverlap = 40.0f;
    const float page = std::max(kPageOverlap, viewport().h - kPageOverlap);
    float dy = 0.0f;
    switch (e.key)
    {
    case Key::PageUp:
        dy = -page;
        break;
    case Key::PageDown:
        dy = page;
        break;
    case Key::Home:
        dy = -(total + viewport().h);
        break;
    case Key::End:
        dy = total + viewport().h;
        break;
    default:
        return false;
    }
    on_wheel({bounds_.w * 0.5f, bounds_.h * 0.5f}, 0.0f, dy, false);
    if (auto* h = host())
    {
        h->request_repaint();
    }
    return true;
}

void ScrollableBase::scroll_into_view(Rect world_rect)
{
    const float prev = scroll_y_;
    if (world_rect.y < viewport().y)
    {
        scroll_y_ -= (viewport().y - world_rect.y);
    }
    else if (world_rect.y + world_rect.h > viewport().y + viewport().h)
    {
        scroll_y_ += (world_rect.y + world_rect.h) - (viewport().y + viewport().h);
    }
    clamp_scroll();
    // Several regions bake scroll_y_ into their children's world rects at
    // arrange() time (RoomInfoPanelBody, SettingsPage, ...); re-arrange so a
    // Tab-driven scroll actually moves the focused child into view.
    if (scroll_y_ != prev)
    {
        if (auto* h = host())
        {
            h->mark_needs_relayout();
        }
    }
}

} // namespace tk
