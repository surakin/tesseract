#include "widget.h"

#include "host.h"            // Host::queue_for_deletion, called via RootWidget::queue_for_deletion
#include "scrollable_base.h" // ScrollableBase, for scroll_widget_into_view()'s dynamic_cast

#include <tesseract/visual.h>

#include <algorithm>
#include <cassert>

namespace tk
{

namespace detail
{
std::vector<Host*>& pending_host_stack()
{
    thread_local std::vector<Host*> stack;
    return stack;
}
} // namespace detail

// Reads whatever Host is ambient at construction time — the top of
// pending_host_stack() if create_widget()/create_root_widget() pushed one
// (widget.h), nullptr if this widget was constructed directly with
// no such call anywhere on the current call stack. See the doc comment on
// pending_host_stack() (widget.h) for why this is a stack read, not a write
// into not-yet-live storage.
Widget::Widget()
{
    auto& stack = detail::pending_host_stack();
    host_ = stack.empty() ? nullptr : stack.back();
}

namespace
{
std::vector<RootWidget*>& live_roots()
{
    static std::vector<RootWidget*> roots;
    return roots;
}
} // namespace

RootWidget::RootWidget()
{
    live_roots().push_back(this);
}

RootWidget::~RootWidget()
{
    auto& roots = live_roots();
    roots.erase(std::remove(roots.begin(), roots.end(), this), roots.end());
}

void RootWidget::apply_fonts_to_all_roots()
{
    // Copy: a handler must not be able to invalidate the iteration.
    const std::vector<RootWidget*> snapshot = live_roots();
    for (RootWidget* r : snapshot)
    {
        r->apply_fonts();
        if (Host* h = r->host())
        {
            h->mark_needs_relayout();
        }
    }
}

void paint_native_drag_hover_highlight(PaintCtx& ctx, Rect rect)
{
    constexpr float kInset = 4.0f;
    constexpr float kRadius = tesseract::visual::kRadiusMD;
    const Rect area{rect.x + kInset, rect.y + kInset, std::max(0.0f, rect.w - 2.0f * kInset),
                    std::max(0.0f, rect.h - 2.0f * kInset)};
    if (area.empty())
    {
        return;
    }
    const Color accent = ctx.theme.palette.accent;
    if (ctx.theme.high_contrast)
    {
        ctx.canvas.stroke_rounded_rect(area, kRadius, accent, 2.0f);
        return;
    }
    ctx.canvas.fill_rounded_rect(area, kRadius, accent.with_alpha(28));
    ctx.canvas.stroke_rounded_rect(area, kRadius, accent.with_alpha(192), 2.0f);
}

void paint_focus_ring(PaintCtx& ctx, Rect rect, float radius)
{
    ctx.canvas.stroke_rounded_rect(rect, radius, ctx.theme.palette.accent, 2.0f);
}

// `bounds_` is stored in world (root-surface) coordinates throughout the
// tree — that's the convention paint and arrange already use (every
// FlexBox::arrange call writes `parent.x + offset` into the child's
// bounds, and Label::paint draws at `{bounds_.x, bounds_.y}` directly).
// The dispatch routines below therefore traverse in world coords too:
// the inside-bounds check compares against `bounds_.x + bounds_.w` (not
// `0 + bounds_.w`), and we only convert to widget-local right before
// handing a Point to a virtual callback.

void Widget::arrange(LayoutCtx& ctx, Rect bounds)
{
    bounds_ = bounds;
    // Default: every child fills the same bounds. Containers override.
    for (auto& ch : children_)
    {
        if (ch->visible())
        {
            ch->arrange(ctx, bounds);
        }
    }
}

namespace
{
constexpr float kHoverFadeMs = 110.0f;
} // namespace

float Widget::hover_fade()
{
    auto& fade_state = hover_data_ensure_().fade;
    fade_state.set_target(hovered_ ? 1.0f : 0.0f);
    const float fade = fade_state.step(kHoverFadeMs);
    if (fade_state.still_animating())
    {
        if (auto* h = host())
        {
            h->request_repaint();
        }
    }
    return fade;
}

void Widget::set_hovered(bool h)
{
    if (h == hovered_)
    {
        return;
    }
    hovered_ = h;
    if (!hover_data_)
    {
        return;
    }
    // Copy: a callback may reconfigure or destroy this widget.
    if (h)
    {
        if (auto cb = hover_data_->on_enter)
        {
            cb();
        }
    }
    else if (auto cb = hover_data_->on_leave)
    {
        cb();
    }
}

void Widget::notify_host_input_state_changed_()
{
    if (host_)
    {
        host_->revalidate_hover_feedback_();
    }
}

void Widget::click()
{
    if (enabled_ && hover_data_ && hover_data_->on_click)
    {
        // Copy the handler before invoking — a handler that destroys this
        // widget (e.g. by rebuilding its parent's children) would otherwise
        // free the std::function while operator() is still executing.
        auto cb = hover_data_->on_click;
        cb();
    }
}

bool Widget::on_pointer_down(Point /*local*/)
{
    if (!enabled_ || !clickable())
    {
        return false;
    }
    pressed_ = true;
    return true;
}

void Widget::on_pointer_up(Point /*local*/, bool inside_self)
{
    const bool was_pressed = pressed_;
    pressed_ = false;
    if (was_pressed && inside_self)
    {
        click();
    }
}

bool Widget::on_key_down(const KeyEvent& event)
{
    if (clickable() && !pointer_only_ && enabled_ && has_focus_ &&
        (event.key == Key::Enter || event.key == Key::Space))
    {
        click();
        return true;
    }
    return false;
}

void Widget::paint_hover_fill(PaintCtx& ctx)
{
    if (!hoverable_ || !hover_data_ ||
        (hover_data_->style != HoverStyle::Fill && hover_data_->style != HoverStyle::Ring))
    {
        return;
    }
    const HoverStyle style = hover_data_->style;
    const float radius = hover_data_->radius;
    const auto& pal = ctx.theme.palette;
    const float fade = hover_fade();
    if (style == HoverStyle::Ring)
    {
        const float amount = enabled_ ? (pressed_ ? 1.0f : fade) : 0.0f;
        if (amount > 0.0f)
        {
            ctx.canvas.stroke_rounded_rect(
                bounds_, radius, pal.accent.with_alpha(static_cast<std::uint8_t>(255.0f * amount)),
                2.0f);
        }
        return;
    }
    if (enabled_ && pressed_)
    {
        ctx.canvas.fill_rounded_rect(bounds_, radius, pal.subtle_pressed);
    }
    else if (enabled_ && fade > 0.0f)
    {
        ctx.canvas.fill_rounded_rect(
            bounds_, radius, Color::lerp(pal.subtle_hover.with_alpha(0), pal.subtle_hover, fade));
    }
}

void Widget::paint(PaintCtx& ctx)
{
    paint_hover_fill(ctx);
    paint_before_children(ctx);
    paint_children(ctx);
    paint_after_children(ctx);
}

void Widget::paint_children(PaintCtx& ctx)
{
    for (auto& ch : children_)
    {
        if (ch->visible())
        {
            ch->paint(ctx);
        }
    }
}

void Widget::set_enabled(bool enabled)
{
    if (enabled == enabled_)
    {
        return;
    }
    enabled_ = enabled;
    if (host())
    {
        host()->request_repaint_rect(bounds_);
    }
    notify_host_input_state_changed_();
}

bool Widget::contains_world(Point world) const
{
    return world.x >= bounds_.x && world.y >= bounds_.y && world.x < bounds_.x + bounds_.w &&
           world.y < bounds_.y + bounds_.h;
}

// Snapshot child raw pointers (topmost-first) before dispatching. A pointer
// handler can rebuild this widget's child list (e.g. a click that swaps
// views); iterating children_ directly would then invalidate the live
// reverse-iterator. The snapshot is stable across such a mutation.
static std::vector<Widget*>
snapshot_children_rev(const std::vector<std::unique_ptr<Widget>>& children)
{
    std::vector<Widget*> out;
    out.reserve(children.size());
    for (auto it = children.rbegin(); it != children.rend(); ++it)
    {
        out.push_back(it->get());
    }
    return out;
}

// A disabled widget is opaque to pointer input: it swallows any event that
// lands on it and never descends into its own children, so nothing reaches
// its subtree, the z-order siblings painted behind it, or its ancestors.
// "Disabled" therefore means greyed-out + not interactable + not focusable
// (focus is filtered separately — see Host::request_focus / collect_focus_order).
// This mirrors the way !visible_ cuts a subtree out of hit-testing entirely.

Widget* Widget::dispatch_pointer_down(Point world)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        return this; // absorb the press; on_pointer_up on us is a guarded no-op
    }

    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->dispatch_pointer_down(world))
        {
            return hit;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    return on_pointer_down(local) ? this : nullptr;
}

Widget* Widget::dispatch_right_click(Point world)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        return this; // absorb: no context menu from a widget behind
    }
    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->dispatch_right_click(world))
        {
            return hit;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    return on_right_click(local) ? this : nullptr;
}

Widget* Widget::dispatch_file_drop(Point world, FileDropPayload& payload)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        return this; // absorb: the drop is consumed, not routed behind us
    }
    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->dispatch_file_drop(world, payload))
        {
            return hit;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    return on_file_drop(local, payload) ? this : nullptr;
}

Widget* Widget::dispatch_native_drag_hover(Point world)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        return this; // absorb: no drop-target highlight behind us (our own
                     // on_native_drag_hover never runs, so we paint none either)
    }
    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->dispatch_native_drag_hover(world))
        {
            return hit;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    return on_native_drag_hover(local) ? this : nullptr;
}

Widget* Widget::dispatch_drag_enter(Point world, const DragPayload& payload)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        return this; // absorb: no drop-target highlight behind us (our own
                     // on_drag_enter never runs, so we paint none either)
    }
    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->dispatch_drag_enter(world, payload))
        {
            return hit;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    return on_drag_enter(local, payload) ? this : nullptr;
}

bool Widget::dispatch_key_down(const KeyEvent& event)
{
    if (!visible_ || !enabled_)
    {
        return false;
    }

    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (ch->dispatch_key_down(event))
        {
            return true;
        }
    }
    return on_key_down(event);
}

bool Widget::on_key_up(const KeyEvent&)
{
    return false;
}

bool Widget::dispatch_key_up(const KeyEvent& event)
{
    if (!visible_ || !enabled_)
    {
        return false;
    }

    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (ch->dispatch_key_up(event))
        {
            return true;
        }
    }
    return on_key_up(event);
}

void Widget::on_keys_released()
{
}

// Two rects are considered part of the same visual "row" for reading-order
// purposes if their vertical extents overlap at all — not just exact-y
// equality — so a row of differently-sized widgets (e.g. an HBox with
// Cross::Center/End alignment, where children legitimately get slightly
// different y) still sorts left-to-right within the row instead of letting
// that small y difference take priority. Not a strict weak ordering in a
// fully general/adversarial layout, but comparisons only ever happen within
// one widget's own immediate children (see collect_focus_order below), a
// bounded and usually visually-consistent set, which keeps this practical.
bool reading_order_less(const Rect& a, const Rect& b)
{
    const bool same_row = a.y < b.bottom() && b.y < a.bottom();
    return same_row ? a.x < b.x : a.y < b.y;
}

// Pre-order DFS in reading order — top-to-bottom rows, left-to-right within
// a row (NOT reverse/topmost-first like the dispatch_* routines above, and
// NOT raw insertion order either). At each level, children are snapshotted
// and stable-sorted by their own bounds() before recursing, so Tab
// traversal follows visual position regardless of add_child() order —
// needed for Stack/rect-positioned children (grids, pickers) as much as
// VBox/HBox ones, whose insertion order previously only coincidentally
// matched visual order. stable_sort keeps not-yet-arranged (all-zero-rect)
// or genuinely same-rect (Stack) children in their original insertion order
// as a deterministic tiebreak. Invisible and disabled subtrees are skipped
// entirely — a disabled container makes its whole subtree non-focusable, the
// same way it makes it non-interactable for pointer input.
static void collect_focus_order(Widget* w, std::vector<Widget*>& out)
{
    if (!w->visible() || !w->enabled() || w->inert())
    {
        return;
    }
    if (w->focusable())
    {
        out.push_back(w);
    }

    std::vector<Widget*> kids;
    kids.reserve(w->children().size());
    for (auto& ch : w->children())
    {
        kids.push_back(ch.get());
    }
    std::stable_sort(kids.begin(), kids.end(),
                     [](Widget* a, Widget* b)
                     {
                         return reading_order_less(a->bounds(), b->bounds());
                     });

    for (Widget* ch : kids)
    {
        collect_focus_order(ch, out);
    }
}

Widget* next_focusable(Widget* root, Widget* current, bool forward)
{
    if (!root)
    {
        return nullptr;
    }

    std::vector<Widget*> order;
    collect_focus_order(root, order);
    if (order.empty())
    {
        return nullptr;
    }

    if (!current)
    {
        return forward ? order.front() : order.back();
    }

    auto it = std::find(order.begin(), order.end(), current);
    if (it == order.end())
    {
        return forward ? order.front() : order.back();
    }

    const std::size_t n = order.size();
    std::size_t idx = static_cast<std::size_t>(it - order.begin());
    idx = forward ? (idx + 1) % n : (idx + n - 1) % n;
    return order[idx];
}

void scroll_widget_into_view(Widget* w)
{
    if (!w)
    {
        return;
    }
    const Rect target = w->bounds();
    for (Widget* p = w->parent(); p; p = p->parent())
    {
        if (auto* region = dynamic_cast<ScrollableBase*>(p))
        {
            region->scroll_into_view(target);
        }
    }
}

Widget* Widget::dispatch_pointer_move(Point world, bool* dirty)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        // Absorb hover so it can't leak to our subtree or to a sibling painted
        // behind us. We return `this` (not nullptr) precisely so the host sees
        // the hovered widget change and sends on_pointer_leave to whatever was
        // hovered before; our own on_pointer_move never runs, so nothing on us
        // shows a hover state.
        return this;
    }

    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->dispatch_pointer_move(world, dirty))
        {
            return hit;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    if (on_pointer_move(local) && dirty)
    {
        *dirty = true;
    }
    return this;
}

Point Widget::world_to_local(Point world) const
{
    return {world.x - bounds_.x, world.y - bounds_.y};
}

bool Widget::dispatch_wheel(Point world, float dx, float dy, bool is_touchpad)
{
    if (!visible_ || !contains_world(world))
    {
        return false;
    }

    // Try children first (topmost paint order).
    for (Widget* ch : snapshot_children_rev(children()))
    {
        if (!ch->visible())
        {
            continue;
        }
        if (ch->dispatch_wheel(world, dx, dy, is_touchpad))
        {
            return true;
        }
    }
    Point local{world.x - bounds_.x, world.y - bounds_.y};
    const bool consumed = on_wheel(local, dx, dy, is_touchpad);
    if (consumed && host_)
    {
        host_->note_wheel_consumer_(this);
    }
    return consumed;
}

Widget* Widget::hit_test(Point world)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    if (!enabled_)
    {
        // A disabled widget is what's under the cursor — don't descend past it.
        // Cursor shape resolves from it (plain arrow), and popup-dismiss hit
        // checks treat it as the hit target.
        return this;
    }

    // Topmost child wins. Iterate in reverse paint order.
    for (auto it = children_.rbegin(); it != children_.rend(); ++it)
    {
        Widget* ch = it->get();
        if (!ch->visible())
        {
            continue;
        }
        if (Widget* hit = ch->hit_test(world))
        {
            return hit;
        }
    }
    return this;
}

void Widget::remove_child(Widget* child)
{
    assert(child != nullptr && "remove_child: child pointer is null");
    assert(child->parent_ == this && "remove_child: child's parent is not this");

    // Find the child in the children_ vector by comparing raw pointers.
    for (auto it = children_.begin(); it != children_.end(); ++it)
    {
        if (it->get() == child)
        {
            std::unique_ptr<Widget> removed = std::move(*it);
            children_.erase(it);
            removed->parent_ = nullptr;
            // Detached — no ancestor can hide it any more (matters only if it
            // gets re-parented rather than destroyed).
            removed->apply_parent_visible_(true);
            // If this tree is rooted in a RootWidget, ownership passes to it
            // (Host's deferred-deletion queue) instead of destroying
            // `removed` right here.
            if (RootWidget* rw = get_root_widget())
            {
                rw->queue_for_deletion(std::move(removed));
            }
            mark_relayout_needed_();
            return;
        }
    }

    // Child not found in children_ vector — assertion failure.
    assert(false && "remove_child: child not found in children_");
}

void Widget::clear_children()
{
    if (children_.empty())
    {
        return;
    }

    RootWidget* rw = get_root_widget();

    for (auto& child : children_)
    {
        child->parent_ = nullptr;
        child->apply_parent_visible_(true); // detached — see remove_child()
        if (rw)
        {
            rw->queue_for_deletion(std::move(child));
        }
    }
    children_.clear();
    mark_relayout_needed_();
}

void Widget::mark_relayout_needed_()
{
    if (host_)
    {
        host_->mark_needs_relayout();
    }
}

RootWidget* Widget::get_root_widget()
{
    Widget* root = this;
    while (root->parent_)
    {
        root = root->parent_;
    }
    return dynamic_cast<RootWidget*>(root);
}

void RootWidget::queue_for_deletion(std::unique_ptr<Widget> subtree)
{
    host()->queue_for_deletion(std::move(subtree));
}

bool Widget::lock_pointer()
{
    return host_ != nullptr && host_->lock_pointer(*this);
}

void Widget::unlock_pointer()
{
    if (host_ != nullptr)
    {
        host_->unlock_pointer(*this);
    }
}

} // namespace tk
