#pragma once

// ScrollableBase — shared vertical-scroll + scrollbar machinery for the tk
// list/grid family. ListView and GridView both render a virtualised column of
// content taller than their viewport and overlay a draggable scrollbar thumb on
// the right edge. The thumb geometry, hit-test, drag handling, scroll clamping,
// and thumb paint were byte-for-byte identical between the two; they live here.
//
// Subclasses provide only their content metric — `content_height()` — and keep
// their own item layout / paint / hit-test. The base owns `scroll_y_`, the
// drag state, and the scrollbar pointer handling. Subclasses that override the
// pointer handlers call the base's `scrollbar_*` helpers first so the thumb
// drag wins over any content hit underneath it (the pre-refactor order).

#include "kinetic_scroller.h"
#include "widget.h"

namespace tk
{

class ScrollableBase : public Widget
{
public:
    // The overlay scrollbar's thumb width and its gap from the right edge.
    // Content that must not sit under the thumb (right-aligned text, chips)
    // keeps kScrollbarGutter clear on the right.
    static constexpr float kScrollbarWidth = 6.0f;
    static constexpr float kScrollbarInset = 2.0f;
    static constexpr float kScrollbarGutter = kScrollbarWidth + 2 * kScrollbarInset;

    // Current vertical scroll offset (0 = top).
    float scroll_y() const
    {
        return scroll_y_;
    }

protected:
    // Total height of the scrollable content. 0 when empty / not yet laid out.
    virtual float content_height() const = 0;

    // Clamp scroll_y_ into [0, max(0, content_height() - viewport)].
    void clamp_scroll();
    // The part of bounds() that scrolls; the whole of it unless overridden.
    virtual Rect viewport() const
    {
        return bounds_;
    }

    // Applies a scroll delta and reports whether scroll_y_ actually moved
    // (false means a clamp bound was already hit). The default just does
    // the plain `scroll_y_ += dy; clamp_scroll();` every non-ListView
    // subclass already wants; ListView overrides this to also clear
    // stick_to_bottom_ and fire its near-top/near-bottom/on_scroll hooks,
    // so those keep firing during a kinetic fling too, not just on a
    // manual wheel event.
    virtual bool apply_scroll_delta(float dy)
    {
        float prev = scroll_y_;
        scroll_y_ += dy;
        clamp_scroll();
        return scroll_y_ != prev;
    }

    // Feed a wheel sample that should scroll content (call from on_wheel
    // once you've decided this event scrolls — e.g. not ListPopupBase's
    // fits-in-viewport selection-cycle branch) and apply its delta via
    // apply_scroll_delta(). Also feeds tk::KineticScroller so a trackpad
    // release coasts to a stop; keeps the paint loop alive while it does.
    // Defined in the .cpp (needs the full Host definition for
    // request_repaint(), and widget.h only forward-declares Host).
    bool on_wheel_scroll(float dy, bool is_touchpad);

    // Call once per paint() to advance an in-flight fling (or the idle
    // watch that precedes one). Mirrors the self-driven idiom
    // tk::FloatTween-based transitions already use elsewhere in tk/views
    // (step, then keep requesting repaints while still active).
    void step_kinetic();

    KineticScroller kinetic_;

public:
    bool wheel_motion_active() const override
    {
        return kinetic_.active();
    }
    void stop_wheel_motion() override
    {
        kinetic_.cancel();
    }

protected:
    // A fling must not carry on into the next time the view is shown.
    void on_effective_visibility_changed_(bool now_visible) override
    {
        if (!now_visible)
        {
            kinetic_.cancel();
        }
    }

protected:
    struct ThumbGeom
    {
        float track_top, track_h, thumb_h, thumb_top;
    };
    // Scrollbar thumb geometry in world coordinates. A zero-filled struct when
    // content fits the viewport (no thumb).
    ThumbGeom thumb_geom() const;

    // True when `local` (widget-local coords) is over the scrollbar thumb.
    // Subclasses test this first in on_pointer_down so the scrollbar wins over
    // any content hit test underneath it.
    bool thumb_hit(Point local) const;

    // Paint the scrollbar thumb overlay if content overflows the viewport.
    // Call after painting content (and popping any content clip).
    void paint_scrollbar(PaintCtx& ctx) const;

    // Scrollbar pointer handling. Subclasses route their pointer handlers
    // through these:
    //   - scrollbar_on_pointer_down: returns true (and begins a drag) when the
    //     press hit the thumb; the subclass then returns early.
    //   - scrollbar_on_pointer_drag: returns true while a thumb drag is active
    //     (and has moved scroll_y_); the subclass then returns early.
    //   - scrollbar_on_pointer_up: returns true when a thumb drag was active
    //     (and ends it); the subclass then returns early.
    bool scrollbar_on_pointer_down(Point local);
    bool scrollbar_on_pointer_drag(Point local);
    bool scrollbar_on_pointer_up();

    bool scrollbar_dragging() const
    {
        return scrollbar_drag_;
    }

public:
    // Adjust this region's scroll offset, if needed, so `world_rect` (a
    // descendant's own bounds(), already in the same world-coordinate space
    // as bounds_) becomes fully visible within this region's viewport.
    // Called by scroll_widget_into_view() (widget.cpp) when a keyboard focus
    // change lands on a descendant that isn't currently visible. Virtual so
    // a subclass with non-standard scroll semantics could override it, but
    // the default (expressed purely in terms of scroll_y_/bounds_/
    // clamp_scroll(), all already owned here) suffices for every current
    // scrollable widget.
    virtual void scroll_into_view(Rect world_rect);

    // Keyboard paging: PageUp/PageDown scroll by one viewport (minus a
    // little overlap), Home/End jump to the top/bottom. Routed through the
    // subclass's own on_wheel() so whatever it does after a scroll change
    // (re-arranging children, ListView's near-top pagination hooks, ...)
    // runs exactly as for a mouse wheel. Returns true when the key is a
    // paging key and the content overflows the viewport (consumed even at
    // an edge, so the key doesn't fall through to an outer region); false
    // otherwise. Host::dispatch_key_down offers it to every scrollable
    // ancestor of the focused widget the focused widget itself didn't
    // consume the key.
    bool scroll_by_key(const KeyEvent& e);

protected:
    float scroll_y_ = 0;

    // Scrollbar drag state. When `scrollbar_drag_` is true the pointer-down hit
    // the thumb and `drag_anchor_y_` records the local y-offset within the thumb
    // that should stay under the cursor for the duration of the drag.
    bool scrollbar_drag_ = false;
    float drag_anchor_y_ = 0;
};

} // namespace tk
