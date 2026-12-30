#include "list_view.h"
#include "host.h"
#include "key_chord.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace tk
{

namespace
{

constexpr int kInvalidIndex = -1;

} // namespace

void ListView::set_adapter(ListAdapter* adapter)
{
    adapter_ = adapter;
    heights_dirty_ = true;
    has_dirty_range_ = false;
    selected_index_ = kInvalidIndex;
    hovered_index_ = kInvalidIndex;
    pressed_index_ = kInvalidIndex;
    scroll_y_ = 0;
}

void ListView::invalidate_data(bool container_may_resize)
{
    // The rows may have moved: take the keyboard cursor along.
    if (adapter_ && !cursor_key_.empty())
    {
        const std::size_t n = adapter_->count();
        for (std::size_t row = 0; row < n; ++row)
        {
            if (adapter_->cursor_key(row) == cursor_key_)
            {
                selected_index_ = static_cast<int>(row);
                break;
            }
        }
    }
    heights_dirty_ = true;
    has_dirty_range_ = false;
    if (container_may_resize && host())
    {
        host()->mark_needs_relayout();
    }
}

void ListView::mark_dirty_range_(std::size_t lo, std::size_t hi)
{
    if (lo >= hi)
    {
        return;
    }
    if (!has_dirty_range_)
    {
        dirty_lo_ = lo;
        dirty_hi_ = hi;
        has_dirty_range_ = true;
    }
    else
    {
        dirty_lo_ = std::min(dirty_lo_, lo);
        dirty_hi_ = std::max(dirty_hi_, hi);
    }
}

// A pending dirty range recorded by an earlier insert/erase names rows by
// absolute index. If another insert/erase lands before the next rebuild
// consumes that range, every row at or after the mutation point shifts —
// but the stored bounds don't. Left uncorrected, a row that was spliced in
// with a 0-height placeholder (see insert_row) can shift outside the
// now-stale range, never get remeasured, and paint at zero height forever —
// its content lands squarely on top of the next row, which starts at the
// exact same Y. Shift the pending bounds by the same displacement so they
// keep naming the same logical rows. Over-widening (e.g. hi lands exactly
// on the mutation point) is harmless — rebuild_dirty_ just remeasures a
// little more than strictly necessary; under-widening is the actual bug.
void ListView::shift_dirty_range_for_insert_(std::size_t index)
{
    if (!has_dirty_range_)
    {
        return;
    }
    if (dirty_lo_ >= index)
    {
        ++dirty_lo_;
    }
    if (dirty_hi_ > index)
    {
        ++dirty_hi_;
    }
}

void ListView::shift_dirty_range_for_erase_(std::size_t index)
{
    if (!has_dirty_range_)
    {
        return;
    }
    if (dirty_lo_ > index)
    {
        --dirty_lo_;
    }
    if (dirty_hi_ > index)
    {
        --dirty_hi_;
    }
}

void ListView::mark_dependency_span_(std::size_t index)
{
    if (!adapter_)
    {
        return;
    }
    std::size_t lo = index;
    std::size_t hi = index + 1;
    adapter_->height_dependency_span(index, lo, hi);
    const std::size_t n = adapter_->count();
    mark_dirty_range_(std::min(lo, n), std::min(hi, n));
}

void ListView::invalidate_row(std::size_t index)
{
    if (heights_dirty_)
    {
        return; // a full rebuild already subsumes this
    }
    if (index >= row_heights_.size())
    {
        invalidate_data();
        return;
    }
    mark_dependency_span_(index);
}

void ListView::invalidate_rows(std::size_t lo, std::size_t hi)
{
    if (heights_dirty_)
    {
        return;
    }
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (row_heights_.size() != n)
    {
        invalidate_data();
        return;
    }
    mark_dirty_range_(std::min(lo, n), std::min(hi, n));
}

void ListView::insert_row(std::size_t index)
{
    // The adapter's model already reflects the insertion, so count() is the
    // post-insert size; the cached vectors are still pre-insert.
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (heights_dirty_)
    {
        return; // full rebuild will pick up the new row
    }
    if (n == 0 || row_heights_.size() + 1 != n || index > row_heights_.size())
    {
        invalidate_data();
        return;
    }
    // Splice a placeholder; rebuild_dirty_ measures it and rewalks offsets.
    // Copy the offset to a local first: passing row_offsets_[index] directly
    // would be a reference into the same vector, which is UB if insert
    // reallocates (the common at-capacity tail-append path).
    const float offset_at_index = row_offsets_[index];
    shift_dirty_range_for_insert_(index);
    row_heights_.insert(row_heights_.begin() + index, 0.0f);
    row_offsets_.insert(row_offsets_.begin() + index, offset_at_index);
    mark_dependency_span_(index);
    was_near_bottom_ = false; // content appeared — re-arm the backfill latch
}

void ListView::erase_row(std::size_t index)
{
    // count() is the post-erase size; the cached vectors are still pre-erase.
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (heights_dirty_)
    {
        return;
    }
    if (index >= row_heights_.size() || row_heights_.size() != n + 1)
    {
        invalidate_data();
        return;
    }
    shift_dirty_range_for_erase_(index);
    row_heights_.erase(row_heights_.begin() + index);
    // Drop the boundary offset *after* the erased row so the prefix sum up to
    // `index` stays correct; rebuild_dirty_ rewalks everything from there on.
    row_offsets_.erase(row_offsets_.begin() + index + 1);
    if (n == 0)
    {
        return; // nothing left to measure; offsets are already {0}
    }
    // Re-measure the neighbourhood the now-removed row coupled to.
    mark_dependency_span_(std::min(index, n - 1));
}

void ListView::rebuild_dirty_(LayoutCtx& ctx, float width)
{
    has_dirty_range_ = false;
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (row_heights_.size() != n || row_offsets_.size() != n + 1)
    {
        rebuild_heights(ctx, width); // structural drift — rebuild fully
        return;
    }
    const std::size_t lo = std::min(dirty_lo_, n);
    const std::size_t hi = std::min(dirty_hi_, n);
    for (std::size_t i = lo; i < hi; ++i)
    {
        row_heights_[i] = adapter_->measure_row_height(i, ctx, width);
    }
    // Rewalk the prefix sum from the first dirty row to the end. Rows above lo
    // are untouched, so row_offsets_[lo] is already correct.
    float cursor = row_offsets_[lo];
    for (std::size_t i = lo; i < n; ++i)
    {
        row_offsets_[i] = cursor;
        cursor += row_heights_[i];
    }
    row_offsets_[n] = cursor;
}

void ListView::consume_scroll_anchor_()
{
    if (!anchor_.pending)
    {
        return;
    }
    std::size_t new_idx = 0;
    if (locate_anchor_(new_idx) && new_idx + 1 < row_offsets_.size())
    {
        if (anchor_.from_bottom)
        {
            // Pin the anchored row's bottom to the screen Y it had pre-resize,
            // measured from the viewport bottom — so a shrunk viewport keeps
            // the same content flush with its bottom edge.
            scroll_y_ = row_offsets_[new_idx + 1] + anchor_.offset - bounds_.h;
        }
        else
        {
            // Pin the anchored row's top to the screen Y it had pre-mutation.
            scroll_y_ = row_offsets_[new_idx] - anchor_.offset;
        }
    }
    else
    {
        // No stable key / row vanished: shift by the total height delta.
        scroll_y_ += content_height() - anchor_.pre_height;
    }
    anchor_.pending = false;
    was_near_top_ = false;
    anchored_relayout_pending_ = true;
}

void ListView::set_selected_index(int idx, bool force)
{
    cursor_key_.clear();
    if (idx == selected_index_ && !force)
    {
        return;
    }
    selected_index_ = idx;
    if (on_selection_changed)
    {
        on_selection_changed(idx);
    }
}

void ListView::scroll_to_top()
{
    stop_wheel_motion();
    scroll_y_ = 0;
    stick_to_bottom_ = false;
}
void ListView::scroll_to_bottom()
{
    stop_wheel_motion();
    stick_to_bottom_ = true;
    // Snap eagerly: hosts repaint without re-running arrange, so deferring
    // the snap to the next arrange() means the click does nothing visible
    // until the window is resized or another data mutation triggers a
    // relayout. `content_height()` is already valid here because the pill
    // is only ever drawn after a frame that has measured the rows.
    scroll_y_ = std::max(0.0f, content_height() - bounds_.h);
    clamp_scroll();
}

void ListView::scroll_to_index(int idx, bool align_top)
{
    stop_wheel_motion();
    if (!adapter_ || idx < 0 || static_cast<std::size_t>(idx) >= adapter_->count())
    {
        return;
    }
    // row_offsets_ is sized (count+1) as of the last rebuild_heights(); the
    // adapter count can have grown since (heights dirty), so bound against
    // row_offsets_ itself, not the live adapter count, to avoid OOB.
    if (static_cast<std::size_t>(idx) + 1 >= row_offsets_.size())
    {
        return;
    }
    if (align_top)
    {
        scroll_y_ = row_offsets_[idx];
    }
    else
    {
        // Bring into view: scroll only enough that the row sits inside
        // [scroll_y, scroll_y + viewport_h].
        float top = row_offsets_[idx];
        float bot = row_offsets_[idx + 1];
        float viewport = bounds_.h;
        if (top < scroll_y_)
        {
            scroll_y_ = top;
        }
        else if (bot > scroll_y_ + viewport)
        {
            scroll_y_ = bot - viewport;
        }
    }
    stick_to_bottom_ = false;
    clamp_scroll();
}

void ListView::reveal_index(int idx)
{
    if (!adapter_ || idx < 0 || static_cast<std::size_t>(idx) + 1 >= row_offsets_.size())
    {
        return;
    }
    const float top = row_offsets_[static_cast<std::size_t>(idx)];
    const float bot = row_offsets_[static_cast<std::size_t>(idx) + 1];
    float target = scroll_y_;
    if (top < scroll_y_)
    {
        target = top;
    }
    else if (bot > scroll_y_ + bounds_.h)
    {
        target = bot - bounds_.h;
    }
    if (target != scroll_y_)
    {
        apply_scroll_delta(target - scroll_y_);
    }
    else
    {
        // Already visible (e.g. the cursor reached the oldest loaded row
        // without scrolling): still give pagination a chance.
        maybe_fire_near_top();
        maybe_fire_near_bottom();
    }
}

void ListView::consume_pending_scroll_()
{
    if (pending_scroll_idx_ < 0)
    {
        return;
    }
    const int idx = pending_scroll_idx_;
    const bool align_top = pending_scroll_align_top_;
    pending_scroll_idx_ = -1;
    scroll_to_index(idx, align_top);
}

float ListView::content_height() const
{
    return row_offsets_.empty() ? 0.0f : row_offsets_.back();
}

float ListView::content_top_pad_() const
{
    if (!anchor_content_bottom_)
    {
        return 0.0f;
    }
    const float ch = content_height();
    return ch < bounds_.h ? (bounds_.h - ch) : 0.0f;
}

std::size_t ListView::first_visible_row_() const
{
    auto it = std::upper_bound(row_offsets_.begin(), row_offsets_.end(), scroll_y_);
    return it == row_offsets_.begin() ? 0 : static_cast<std::size_t>(it - row_offsets_.begin() - 1);
}

std::pair<int, int> ListView::visible_range() const
{
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (n == 0 || heights_dirty_ || row_offsets_.size() < n + 1)
    {
        return {0, -1};
    }

    float viewport_bot = scroll_y_ + bounds_.h;
    std::size_t first = first_visible_row_();

    int last = -1;
    for (std::size_t i = first; i < n; ++i)
    {
        if (row_offsets_[i] >= viewport_bot)
        {
            break;
        }
        last = static_cast<int>(i);
    }
    return {static_cast<int>(first), last};
}

int ListView::index_at(Point local) const
{
    if (!adapter_ || row_offsets_.empty())
    {
        return kInvalidIndex;
    }
    // Subtract the bottom-anchor pad so screen→content mapping matches paint,
    // which adds it. A click in the empty band above short content maps to a
    // negative content_y and is correctly rejected below.
    float content_y = local.y - content_top_pad_() + scroll_y_;
    if (content_y < 0 || content_y >= row_offsets_.back())
    {
        return kInvalidIndex;
    }
    auto it = std::upper_bound(row_offsets_.begin(), row_offsets_.end(), content_y);
    int idx = static_cast<int>(it - row_offsets_.begin()) - 1;
    idx = std::max(idx, 0);
    if (static_cast<std::size_t>(idx) >= adapter_->count())
    {
        idx = kInvalidIndex;
    }
    return idx;
}

Size ListView::measure(LayoutCtx&, Size constraints)
{
    return constraints;
}

void ListView::arrange(LayoutCtx& ctx, Rect bounds)
{
    bounds_ = bounds;
    if (!adapter_)
    {
        row_heights_.clear();
        row_offsets_.clear();
        anchor_.pending = false;
        return;
    }
    const bool width_changed = measured_width_ != bounds.w;
    const bool height_changed = measured_height_ != 0.0f && measured_height_ != bounds.h;

    // Bottom-anchored lists (chat timelines) pin content to the viewport's
    // bottom edge across a resize: shrinking the window must keep the newest
    // message visible, not push it off the bottom. A *height-only* change
    // leaves row geometry untouched, so a raw pixel shift is exact — no
    // re-measure needed. clamp_scroll() below handles hitting the top.
    if (anchor_content_bottom_ && height_changed && !width_changed && !heights_dirty_ &&
        !anchor_.pending && !stick_to_bottom_ && !row_offsets_.empty())
    {
        scroll_y_ += measured_height_ - bounds.h;
    }

    if (heights_dirty_ || width_changed)
    {
        if (width_changed && !anchor_.pending && !stick_to_bottom_ && !row_offsets_.empty())
        {
            // A width change re-wraps every row without inserting/removing
            // any — anchor a row through the rebuild so scroll_y_ isn't left
            // as a stale pixel offset into the freshly rebuilt row_offsets_.
            // Bottom-anchored lists pin the bottom-visible row to the viewport
            // bottom (keeping the newest message in view); other lists pin the
            // hovered / topmost-visible row (see capture_anchor_()).
            if (anchor_content_bottom_)
            {
                capture_anchor_bottom_();
            }
            else
            {
                capture_anchor_();
            }
        }
        // Snapshot the last-measured row count (from row_heights_, which
        // rebuild_heights will overwrite) rather than querying the adapter,
        // which may already reflect additions made before this arrange call.
        std::size_t prev_count = row_heights_.size();
        rebuild_heights(ctx, bounds.w);
        has_dirty_range_ = false; // subsumed by the full rebuild
        if (anchor_.pending)
        {
            // Preserve the user's visual position by pinning the anchored row
            // (see consume_scroll_anchor_). row_offsets_[idx] is the prefix sum
            // of heights above the anchor, so growth/prepend above it moves
            // prefix and scroll together (screen Y unchanged), growth of the
            // anchor row only moves its bottom, and growth strictly below
            // leaves the prefix — hence scroll_y_ — untouched.
            consume_scroll_anchor_();
        }
        else
        {
            // Re-arm the near-bottom trigger only when rows were actually
            // appended. A pure resize (same row count, different width)
            // must not spuriously re-fire on_near_bottom.
            std::size_t new_count = adapter_ ? adapter_->count() : 0;
            if (new_count > prev_count)
            {
                was_near_bottom_ = false;
            }
        }
    }
    else if (has_dirty_range_)
    {
        // Targeted path: re-measure only the dirty span and rewalk offsets.
        rebuild_dirty_(ctx, bounds.w);
        // insert_row/erase_row already re-armed the near-bottom latch; here we
        // only need to settle the scroll anchor a preserve_top_through set up.
        consume_scroll_anchor_();
    }
    if (stick_to_bottom_)
    {
        scroll_y_ = std::max(0.0f, content_height() - bounds.h);
    }
    clamp_scroll();
    consume_pending_scroll_();
    if (anchored_relayout_pending_)
    {
        anchored_relayout_pending_ = false;
        on_anchored_relayout_();
    }
    if (on_near_top && visible())
    {
        // Auto-fire on_near_top to pull more history when the loaded content
        // doesn't fill the viewport. Message lists set autofill_only_when_empty_
        // (Element X behaviour): a room switch shows the cached tail and
        // back-paginates only on scroll, so here we fire only for a genuinely
        // empty list (bootstrap of an empty/focused timeline). Other lists keep
        // the fill-on-open behaviour. Gated on visible() — a hidden list (e.g.
        // a closed overlay that still gets arranged) has no business pulling
        // more history; without this, a small/media-sparse gallery whose
        // viewport was never filled would keep re-firing on every unrelated
        // app-wide relayout after it closed.
        const std::size_t n = adapter_ ? adapter_->count() : 0;
        const bool needs_fill =
            autofill_only_when_empty_ ? (n == 0) : (n > 0 && content_height() < bounds_.h);
        if (needs_fill)
        {
            // Safe to call on every arrange: the consumer's own
            // in-flight/reached-start gate (see ShellBase::pagination_) makes
            // redundant calls harmless no-ops, and it naturally stops once the
            // room's real history is exhausted.
            on_near_top();
        }
    }
    measured_height_ = bounds.h;
}

void ListView::preserve_top_through(const std::function<void()>& mutate)
{
    if (stick_to_bottom_)
    {
        // The user is reading the latest message — the top edge is off-
        // screen and irrelevant. Just mutate without anchoring.
        if (mutate)
        {
            mutate();
        }
        return;
    }
    // No prior layout to anchor against (e.g. the very first set_messages()
    // on a freshly-constructed view) — there's nothing visual to preserve,
    // and capture_anchor_()'s height-delta fallback would otherwise jump
    // scroll_y_ by the full new content height instead of leaving it at its
    // already-correct default. Just mutate; the next arrange() measures
    // normally with no anchor pending.
    if (row_offsets_.empty())
    {
        if (mutate)
        {
            mutate();
        }
        return;
    }
    // Capture the row anchor once; if multiple height-changing mutations stack
    // up before the next arrange, they all share this single snapshot so the
    // anchored row stays consistent.
    if (!anchor_.pending)
    {
        capture_anchor_();
    }
    if (mutate)
    {
        mutate();
    }
}

void ListView::capture_anchor_()
{
    // Always record the pre-mutation total height so the height-delta fallback
    // is available even before any per-row layout exists.
    anchor_.key.clear();
    anchor_.index = 0;
    anchor_.offset = 0.0f;
    anchor_.pre_height = content_height();
    anchor_.pending = true;
    anchor_.from_bottom = false;

    // `measured` is the row count of the *current* (pre-mutation) layout. It
    // may differ from adapter_->count() when the adapter swapped its backing
    // model just before calling preserve_top_through; we anchor against the
    // measured layout the user is actually looking at.
    const std::size_t measured = row_offsets_.empty() ? 0 : row_offsets_.size() - 1;
    if (measured == 0)
    {
        return; // no per-row data yet — height-delta fallback only
    }
    // Anchor the row under the mouse so it stays pixel-stable; with no pointer
    // over the list, fall back to the top-of-viewport row.
    std::size_t idx;
    if (hovered_index_ >= 0 && std::cmp_less(hovered_index_, measured))
    {
        idx = static_cast<std::size_t>(hovered_index_);
    }
    else
    {
        idx = std::min(first_visible_row_(), measured - 1);
    }
    anchor_.index = idx;
    anchor_.offset = row_offsets_[idx] - scroll_y_;
    // row_key must be read against the OLD model. Adapters that swap their
    // model before preserve_top_through (e.g. the thread list) leave the key
    // empty and rely on the height-delta fallback; adapters that want precise
    // row anchoring swap inside the mutate lambda so the OLD row is still here.
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (idx < n)
    {
        anchor_.key = adapter_->row_key(idx);
    }
}

void ListView::capture_anchor_bottom_()
{
    anchor_.key.clear();
    anchor_.index = 0;
    anchor_.offset = 0.0f;
    anchor_.pre_height = content_height();
    anchor_.pending = true;
    anchor_.from_bottom = true;

    const std::size_t measured = row_offsets_.empty() ? 0 : row_offsets_.size() - 1;
    if (measured == 0)
    {
        return; // no per-row data yet — height-delta fallback only
    }
    // Walk from the first visible row to the last row whose top is still above
    // the viewport bottom — that's the row we pin. (visible_range() can't be
    // used here: it bails while heights_dirty_.) Use the pre-resize height:
    // arrange() has already overwritten bounds_ with the new size, but
    // measured_height_ still holds the height the user was looking at.
    const float old_h = measured_height_ != 0.0f ? measured_height_ : bounds_.h;
    const float vp_bot = scroll_y_ + old_h;
    std::size_t idx = std::min(first_visible_row_(), measured - 1);
    for (std::size_t i = idx; i + 1 < row_offsets_.size(); ++i)
    {
        if (row_offsets_[i] >= vp_bot)
        {
            break;
        }
        idx = i;
    }
    anchor_.index = idx;
    // Gap between the anchored row's bottom edge and the viewport bottom
    // (negative when the row extends past the bottom, i.e. only partly visible).
    anchor_.offset = vp_bot - row_offsets_[idx + 1];
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    if (idx < n)
    {
        anchor_.key = adapter_->row_key(idx);
    }
}

bool ListView::locate_anchor_(std::size_t& out_index) const
{
    if (anchor_.key.empty())
    {
        return false;
    }
    const std::size_t n = adapter_ ? adapter_->count() : 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (adapter_->row_key(i) == anchor_.key)
        {
            out_index = i;
            return true;
        }
    }
    return false; // anchored row removed by a concurrent update
}

void ListView::fire_latch_(bool now_near, bool& was_near, const std::function<void()>& callback)
{
    if (now_near && !was_near)
    {
        was_near = true;
        if (callback)
        {
            callback();
        }
    }
    else if (!now_near && was_near)
    {
        was_near = false;
    }
}

void ListView::maybe_fire_near_top()
{
    if (!adapter_ || adapter_->count() == 0 || stick_to_bottom_ || scrollbar_drag_)
    {
        return;
    }
    fire_latch_(scroll_y_ < near_top_threshold_px_, was_near_top_, on_near_top);
}

void ListView::maybe_fire_near_bottom()
{
    if (!adapter_ || adapter_->count() == 0 || stick_to_bottom_ || scrollbar_drag_)
    {
        return;
    }
    float total = content_height();
    if (total <= bounds_.h)
    {
        return;
    }
    fire_latch_((total - (scroll_y_ + bounds_.h)) < near_bottom_threshold_px_, was_near_bottom_,
                on_near_bottom);
}

void ListView::rebuild_heights(LayoutCtx& ctx, float width)
{
    measured_width_ = width;
    heights_dirty_ = false;
    std::size_t n = adapter_ ? adapter_->count() : 0;
    row_heights_.resize(n);
    row_offsets_.assign(n + 1, 0.0f);
    float cursor = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        row_heights_[i] = adapter_->measure_row_height(i, ctx, width);
        row_offsets_[i] = cursor;
        cursor += row_heights_[i];
    }
    row_offsets_[n] = cursor;
}

void ListView::ensure_measured(PaintCtx& ctx)
{
    if (!adapter_)
    {
        return;
    }
    // Heights may be dirty when data changed since the last arrange — e.g. a
    // collapse toggle calls invalidate_data() then triggers a repaint without
    // an intervening layout pass. Rebuild now so paint_row receives correct
    // bounds rather than stale row heights from the previous item set.
    if (heights_dirty_ || has_dirty_range_)
    {
        LayoutCtx lctx{ctx.factory, ctx.theme};
        if (heights_dirty_)
        {
            rebuild_heights(lctx, measured_width_);
            has_dirty_range_ = false;
        }
        else
        {
            rebuild_dirty_(lctx, measured_width_);
        }
        // A paint can land before the deferred arrange that a relayout was
        // scheduled for. Consume any pending scroll anchor here too, otherwise
        // clearing the dirty state above would strand it (the later arrange
        // sees nothing dirty and never pins the anchored row).
        if (anchor_.pending)
        {
            consume_scroll_anchor_();
        }
        if (stick_to_bottom_)
        {
            scroll_y_ = std::max(0.0f, content_height() - bounds_.h);
        }
        clamp_scroll();
        consume_pending_scroll_();
    }
}

void ListView::paint(PaintCtx& ctx)
{
    // Background.
    ctx.canvas.fill_rect(bounds_, background_color(ctx.theme));

    step_kinetic();

    if (!adapter_ || adapter_->count() == 0)
    {
        return;
    }

    ensure_measured(ctx);

    {
        ClipScope list_clip(ctx.canvas, bounds_);

        // Find the first row whose end is past the viewport top.
        float viewport_bot = scroll_y_ + bounds_.h;
        std::size_t first = first_visible_row_();

        // Snapshot the canvas clip once (after push_clip_rect above). For partial
        // repaints such as animated-image ticks the clip is a small rect around the
        // GIF; skipping rows that fall entirely outside it avoids all the per-row
        // work (build_text, span iteration, image lookups) that QPainter would
        // otherwise silently discard at pixel-write time.
        const Rect clip = ctx.canvas.clip_rect();

        // Bound by row_offsets_ (size = count+1 as of the last rebuild), not the
        // live adapter count: if rows were appended without invalidate_data()
        // since the last rebuild, the two diverge and row_offsets_[i+1] would be
        // out of bounds. The next layout pass reconciles them.
        std::size_t row_limit = row_offsets_.empty() ? 0 : row_offsets_.size() - 1;
        std::size_t paint_end = std::min(adapter_->count(), row_limit);
        for (std::size_t i = first; i < paint_end; ++i)
        {
            float row_top = row_offsets_[i];
            float row_bottom = row_offsets_[i + 1];
            if (row_top >= viewport_bot)
            {
                break;
            }
            Rect row_bounds{bounds_.x, bounds_.y + content_top_pad_() + (row_top - scroll_y_),
                            bounds_.w, row_bottom - row_top};
            if (row_bounds.bottom() <= clip.y || row_bounds.y >= clip.bottom())
            {
                continue;
            }
            bool selected = std::cmp_equal(i, selected_index_);
            bool hovered = std::cmp_equal(i, hovered_index_);
            adapter_->paint_row(i, ctx, row_bounds, selected, hovered);
        }
    }

    // Scrollbar overlay — only if content overflows the viewport.
    paint_scrollbar(ctx);
}

bool ListView::apply_scroll_delta(float dy)
{
    float prev = scroll_y_;
    scroll_y_ += dy;
    stick_to_bottom_ = false;
    clamp_scroll();
    maybe_fire_near_top();
    maybe_fire_near_bottom();
    bool changed = (scroll_y_ != prev);
    if (changed && on_scroll)
    {
        on_scroll();
    }
    return changed;
}

bool ListView::on_wheel(Point /*local*/, float /*dx*/, float dy, bool is_touchpad)
{
    if (!adapter_ || adapter_->count() == 0)
    {
        return false;
    }
    return on_wheel_scroll(dy, is_touchpad);
}

bool ListView::on_pointer_down(Point local)
{
    // Scrollbar thumb first — it sits on top of the rows visually, so
    // it should win the press regardless of which row is underneath.
    if (scrollbar_on_pointer_down(local))
    {
        stick_to_bottom_ = false;
        return true;
    }
    if (!adapter_)
    {
        return false;
    }
    int idx = index_at(local);
    if (idx == kInvalidIndex)
    {
        return false;
    }
    if (!adapter_->is_selectable(idx))
    {
        return false;
    }
    pressed_index_ = idx;
    return true;
}

void ListView::on_pointer_drag(Point local)
{
    float prev = scroll_y_;
    if (!scrollbar_on_pointer_drag(local))
    {
        return;
    }
    maybe_fire_near_top();
    maybe_fire_near_bottom();
    if (scroll_y_ != prev && on_scroll)
    {
        on_scroll();
    }
}

void ListView::on_pointer_up(Point local, bool inside_self)
{
    if (scrollbar_on_pointer_up())
    {
        maybe_fire_near_top();    // check now that the drag guard is lifted
        maybe_fire_near_bottom(); // check now that the drag guard is lifted
        return;                   // drag releases never select a row
    }
    int idx = inside_self ? index_at(local) : kInvalidIndex;
    if (pressed_index_ != kInvalidIndex && pressed_index_ == idx)
    {
        selected_index_ = idx;
        if (on_row_clicked)
        {
            on_row_clicked(idx);
        }
    }
    pressed_index_ = kInvalidIndex;
}

float ListView::scroll_fraction() const
{
    float max_s = std::max(0.f, content_height() - bounds_.h);
    return (max_s > 0.f) ? scroll_y_ / max_s : 0.f;
}

void ListView::scroll_to_offset(float t)
{
    stop_wheel_motion();
    float max_s = std::max(0.f, content_height() - bounds_.h);
    scroll_y_ = t * max_s;
    clamp_scroll();
    stick_to_bottom_ = false;
}

// ─────────────────────────────────────────────────────────────────────────
//  GridView
// ─────────────────────────────────────────────────────────────────────────

void GridView::set_adapter(GridAdapter* adapter)
{
    adapter_ = adapter;
    selected_index_ = kInvalidIndex;
    hovered_index_ = kInvalidIndex;
    pressed_index_ = kInvalidIndex;
    scroll_y_ = 0;
}

void GridView::set_cell_size(float w, float h)
{
    cell_w_ = w;
    cell_h_ = h;
}

void GridView::set_spacing(float h_spacing, float v_spacing)
{
    h_spacing_ = h_spacing;
    v_spacing_ = v_spacing;
}

void GridView::set_padding(Edges padding)
{
    padding_ = padding;
}

void GridView::set_selected_index(int idx)
{
    if (idx == selected_index_)
    {
        return;
    }
    selected_index_ = idx;
    if (on_selection_changed)
    {
        on_selection_changed(idx);
    }
}

void GridView::invalidate_data()
{ /* nothing cached — paint reads on demand */
}

int GridView::cols(float available_w) const
{
    if (cell_w_ <= 0)
    {
        return 1;
    }
    float inner = std::max(0.0f, available_w - padding_.horizontal());
    int c = static_cast<int>((inner + h_spacing_) / (cell_w_ + h_spacing_));
    return std::max(1, c);
}

int GridView::rows(int n_cells, int cols_)
{
    if (cols_ <= 0 || n_cells <= 0)
    {
        return 0;
    }
    return (n_cells + cols_ - 1) / cols_;
}

float GridView::col_w(float available_w, int c) const
{
    if (c <= 0)
    {
        return cell_w_;
    }
    float inner = std::max(0.0f, available_w - padding_.horizontal());
    float w = (inner - static_cast<float>(c - 1) * h_spacing_) / static_cast<float>(c);
    return std::max(cell_w_, w);
}

int GridView::index_at(Point local) const
{
    if (!adapter_ || adapter_->count() == 0)
    {
        return kInvalidIndex;
    }
    int c = cols(bounds_.w);
    float cw = col_w(bounds_.w, c);
    float x = local.x - padding_.left;
    float y = local.y + scroll_y_ - padding_.top;
    if (x < 0 || y < 0)
    {
        return kInvalidIndex;
    }
    int col = static_cast<int>(x / (cw + h_spacing_));
    int row = static_cast<int>(y / (cell_h_ + v_spacing_));
    // Reject the gap between cells.
    float cell_local_x = x - col * (cw + h_spacing_);
    float cell_local_y = y - row * (cell_h_ + v_spacing_);
    if (cell_local_x >= cw || cell_local_y >= cell_h_)
    {
        return kInvalidIndex;
    }
    if (col >= c)
    {
        return kInvalidIndex;
    }
    int idx = row * c + col;
    if (idx < 0 || static_cast<std::size_t>(idx) >= adapter_->count())
    {
        return kInvalidIndex;
    }
    return idx;
}

bool GridView::on_pointer_move(Point local)
{
    int idx = index_at(local);
    if (idx == hovered_index_)
    {
        return false;
    }
    hovered_index_ = idx;
    invalidate_data();
    return true;
}

void GridView::on_pointer_leave()
{
    if (hovered_index_ == -1)
    {
        return;
    }
    hovered_index_ = -1;
    invalidate_data();
}

tk::Rect GridView::rect_at(int idx) const
{
    if (!adapter_ || idx < 0 || static_cast<std::size_t>(idx) >= adapter_->count())
    {
        return {};
    }
    int c = cols(bounds_.w);
    if (c <= 0)
    {
        return {};
    }
    float cw = col_w(bounds_.w, c);
    int row = idx / c;
    int col = idx % c;
    float x = bounds_.x + padding_.left + col * (cw + h_spacing_);
    float y = bounds_.y + padding_.top + row * (cell_h_ + v_spacing_) - scroll_y_;
    return {x, y, cw, cell_h_};
}

std::pair<int, int> GridView::visible_range() const
{
    if (!adapter_ || adapter_->count() == 0)
    {
        return {0, -1};
    }

    int c = cols(bounds_.w);
    int total = static_cast<int>(adapter_->count());
    float row_h = cell_h_ + v_spacing_;
    float origin_y = bounds_.y + padding_.top - scroll_y_;

    // Skip rows above the viewport — same math as paint()'s identical block.
    int first_row = 0;
    if (row_h > 0 && origin_y < bounds_.y)
    {
        first_row = static_cast<int>((bounds_.y - origin_y) / row_h);
        first_row = std::max(first_row, 0);
    }
    if (c <= 0 || first_row * c >= total)
    {
        return {0, -1};
    }

    int last_row = first_row;
    for (int row = first_row; row * c < total; ++row)
    {
        float row_top = origin_y + row * row_h;
        if (row_top >= bounds_.y + bounds_.h)
        {
            break;
        }
        last_row = row;
    }

    int first_idx = first_row * c;
    int last_idx = std::min(total - 1, last_row * c + c - 1);
    return {first_idx, last_idx};
}

std::pair<int, int> grid_prefetch_range(const GridView& grid, std::size_t item_count, int lookahead)
{
    if (item_count == 0)
    {
        return {0, -1};
    }
    const auto [first, last] = grid.visible_range();
    if (last < first)
    {
        return {0, -1};
    }
    const int lo = std::max(0, first - lookahead);
    const int hi = std::min(static_cast<int>(item_count) - 1, last + lookahead);
    if (hi < lo)
    {
        return {0, -1};
    }
    return {lo, hi};
}

Size GridView::measure(LayoutCtx&, Size constraints)
{
    return constraints;
}

void GridView::arrange(LayoutCtx&, Rect bounds)
{
    bounds_ = bounds;
    clamp_scroll();
}

float GridView::content_height() const
{
    if (!adapter_)
    {
        return 0;
    }
    int c = cols(bounds_.w);
    int r = rows(static_cast<int>(adapter_->count()), c);
    return padding_.vertical() + (r > 0 ? r * cell_h_ + (r - 1) * v_spacing_ : 0);
}

void GridView::paint(PaintCtx& ctx)
{
    ctx.canvas.fill_rect(bounds_, background_color(ctx.theme));
    step_kinetic();
    if (!adapter_ || adapter_->count() == 0)
    {
        return;
    }

    {
        ClipScope clip(ctx.canvas, bounds_);

        int c = cols(bounds_.w);
        float cw = col_w(bounds_.w, c);
        int total = static_cast<int>(adapter_->count());
        float row_h = cell_h_ + v_spacing_;
        float origin_x = bounds_.x + padding_.left;
        float origin_y = bounds_.y + padding_.top - scroll_y_;

        auto [first_idx, last_idx] = visible_range();
        if (last_idx >= first_idx && c > 0)
        {
            int first_row = first_idx / c;
            int last_row = last_idx / c;
            for (int row = first_row; row <= last_row; ++row)
            {
                float row_top = origin_y + row * row_h;
                for (int col = 0; col < c; ++col)
                {
                    int idx = row * c + col;
                    if (idx >= total)
                    {
                        break;
                    }
                    Rect cell_bounds{origin_x + col * (cw + h_spacing_), row_top, cw, cell_h_};
                    bool selected = (idx == selected_index_);
                    bool hovered = (idx == hovered_index_);
                    adapter_->paint_cell(static_cast<std::size_t>(idx), ctx, cell_bounds, selected,
                                         hovered);
                }
            }
        }
    }

    // Scrollbar overlay — only when content overflows the viewport.
    paint_scrollbar(ctx);
}

bool GridView::on_wheel(Point /*local*/, float /*dx*/, float dy, bool is_touchpad)
{
    ++long_press_gen_; // scrolling under a held press isn't a long press
    if (!adapter_)
    {
        return false;
    }
    return on_wheel_scroll(dy, is_touchpad);
}

bool GridView::on_pointer_down(Point local)
{
    if (scrollbar_on_pointer_down(local))
    {
        return true;
    }
    if (!adapter_)
    {
        return false;
    }
    int idx = index_at(local);
    if (idx == kInvalidIndex)
    {
        return false;
    }
    if (!adapter_->is_selectable(idx))
    {
        return false;
    }
    pressed_index_ = idx;
    long_press_fired_ = false;
    const int gen = ++long_press_gen_;
    if (on_cell_context_requested && host())
    {
        press_point_ = local;
        host()->post_delayed(
            kLongPressMs, guarded(
                              [this, gen, idx]
                              {
                                  if (gen != long_press_gen_ || pressed_index_ != idx)
                                  {
                                      return;
                                  }
                                  if (on_cell_context_requested && on_cell_context_requested(idx))
                                  {
                                      long_press_fired_ = true;
                                  }
                              }));
    }
    return true;
}

void GridView::on_pointer_drag(Point local)
{
    if (std::abs(local.x - press_point_.x) > kLongPressSlop ||
        std::abs(local.y - press_point_.y) > kLongPressSlop)
    {
        ++long_press_gen_;
    }
    scrollbar_on_pointer_drag(local);
}

void GridView::reveal_context_anchor()
{
    const Rect r = rect_at(selected_index_);
    if (r.w > 0.0f && r.h > 0.0f)
    {
        scroll_into_view(r);
    }
}

Rect GridView::context_anchor_rect() const
{
    const Rect r = rect_at(selected_index_);
    return r.w > 0.0f && r.h > 0.0f ? r : bounds_;
}

bool GridView::on_right_click(Point local)
{
    if (!adapter_ || !on_cell_context_requested)
    {
        return false;
    }
    int idx = index_at(local);
    if (idx == kInvalidIndex || !adapter_->is_selectable(idx))
    {
        return false;
    }
    return on_cell_context_requested(idx);
}

void GridView::on_pointer_up(Point local, bool inside_self)
{
    ++long_press_gen_;
    if (long_press_fired_)
    {
        // The long press already acted on this press; don't also click.
        long_press_fired_ = false;
        pressed_index_ = kInvalidIndex;
        return;
    }
    if (scrollbar_on_pointer_up())
    {
        return;
    }
    int idx = inside_self ? index_at(local) : kInvalidIndex;
    if (pressed_index_ != kInvalidIndex && pressed_index_ == idx)
    {
        selected_index_ = idx;
        if (on_cell_clicked)
        {
            on_cell_clicked(idx);
        }
    }
    pressed_index_ = kInvalidIndex;
}

void GridView::scroll_cell_into_view_(int idx)
{
    if (!adapter_ || idx < 0 || static_cast<std::size_t>(idx) >= adapter_->count())
    {
        return;
    }
    const int c = cols(bounds_.w);
    if (c <= 0)
    {
        return;
    }
    const int row = idx / c;
    const float row_top = padding_.top + static_cast<float>(row) * (cell_h_ + v_spacing_);
    const float row_bottom = row_top + cell_h_;
    if (row_top < scroll_y_)
    {
        scroll_y_ = row_top;
    }
    else if (row_bottom > scroll_y_ + bounds_.h)
    {
        scroll_y_ = row_bottom - bounds_.h;
    }
    clamp_scroll();
}

bool GridView::on_key_down(const KeyEvent& e)
{
    // Gated on has_focus(): without it, this is reachable not only as the
    // genuinely tk-focused widget but also via Host::dispatch_key_down's
    // root-wide broadcast fallback (fired whenever the ACTUALLY focused
    // widget doesn't consume a key) — any other unfocused GridView in the
    // tree would silently move its own selection on a stray arrow key
    // meant elsewhere.
    if (!adapter_ || !has_focus())
    {
        return false;
    }
    int delta = 0;
    if (e.key == Key::Left)
    {
        delta = -1;
    }
    else if (e.key == Key::Right)
    {
        delta = 1;
    }
    else if (e.key == Key::Up)
    {
        delta = -cols(bounds_.w);
    }
    else if (e.key == Key::Down)
    {
        delta = cols(bounds_.w);
    }
    else if (e.key == Key::Enter || e.key == Key::Space)
    {
        if (selected_index_ < 0 || !adapter_->is_selectable(selected_index_))
        {
            return false;
        }
        if (chord_matches(cell_secondary_action_chord(), e) && on_cell_context_requested &&
            on_cell_context_requested(selected_index_))
        {
            return true;
        }
        if (on_cell_clicked)
        {
            on_cell_clicked(selected_index_);
        }
        return true;
    }
    else
    {
        return false;
    }

    const int n = static_cast<int>(adapter_->count());
    if (n == 0)
    {
        return false;
    }
    const int next = (selected_index_ < 0) ? (delta > 0 ? 0 : n - 1) : selected_index_ + delta;
    if (next < 0 || next >= n)
    {
        return false; // clamp at the edge — let it bubble, don't wrap
    }
    if (!adapter_->is_selectable(next))
    {
        return false;
    }
    set_selected_index(next);
    scroll_cell_into_view_(next);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────

void ListView::update_hover(Point local)
{
    int idx = index_at(local);
    if (idx == hovered_index_)
    {
        return;
    }
    hovered_index_ = idx;
}

bool ListView::on_pointer_move(Point local)
{
    update_hover(local);
    return true;
}

void ListView::on_pointer_leave()
{
    hovered_index_ = kInvalidIndex;
}

int ListView::next_selectable_(int from, int dir) const
{
    if (!adapter_)
    {
        return -1;
    }
    const int n = static_cast<int>(adapter_->count());
    if (n == 0)
    {
        return -1;
    }
    int idx = from;
    for (int step = 0; step < n; ++step)
    {
        idx = (idx < 0) ? (dir > 0 ? 0 : n - 1) : idx + dir;
        if (idx < 0 || idx >= n)
        {
            return -1;
        }
        if (adapter_->is_selectable(idx))
        {
            return idx;
        }
    }
    return -1;
}

void ListView::move_cursor_(int idx)
{
    set_selected_index(idx);
    if (adapter_ && idx >= 0)
    {
        cursor_key_ = adapter_->cursor_key(static_cast<std::size_t>(idx));
    }
}

bool ListView::on_key_down(const KeyEvent& e)
{
    // Gated on has_focus() — see GridView::on_key_down's comment above; same
    // root-broadcast exposure applies here (e.g. RoomListView's inner list
    // reacting to a stray arrow key intended for some other widget).
    if (!adapter_ || !has_focus())
    {
        return false;
    }
    if (e.key == Key::Up || e.key == Key::Down)
    {
        const int next = next_selectable_(selected_index_, e.key == Key::Down ? 1 : -1);
        if (next < 0)
        {
            return false; // already at the edge — let it bubble
        }
        move_cursor_(next);
        reveal_index(next);
        return true;
    }
    if (!e.ctrl && !e.alt && !e.meta && (e.key == Key::Home || e.key == Key::End))
    {
        const int n = static_cast<int>(adapter_->count());
        const int next = e.key == Key::Home ? next_selectable_(-1, 1) : next_selectable_(n, -1);
        if (next < 0)
        {
            return false;
        }
        move_cursor_(next);
        reveal_index(next);
        return true;
    }
    if (!e.ctrl && !e.alt && !e.meta && (e.key == Key::PageUp || e.key == Key::PageDown))
    {
        // Step by however many rows fit in the viewport (at least one),
        // stopping early at the last selectable row in that direction.
        const auto [first, last] = visible_range();
        const int page = std::max(1, last - first);
        const int dir = e.key == Key::PageDown ? 1 : -1;
        int target = selected_index_;
        for (int i = 0; i < page; ++i)
        {
            const int step = next_selectable_(target, dir);
            if (step < 0)
            {
                break;
            }
            target = step;
        }
        if (target < 0 || target == selected_index_)
        {
            return false; // at the edge — let the scroll fallback have it
        }
        move_cursor_(target);
        reveal_index(target);
        return true;
    }
    if (e.key == Key::Enter || e.key == Key::Space)
    {
        if (selected_index_ < 0 || !adapter_->is_selectable(selected_index_))
        {
            return false;
        }
        if (on_row_clicked)
        {
            on_row_clicked(selected_index_);
        }
        return true;
    }
    return false;
}

Rect ListView::context_anchor_rect() const
{
    if (!adapter_ || selected_index_ < 0 ||
        std::cmp_greater_equal(selected_index_, adapter_->count()))
    {
        return bounds_;
    }
    // Clamp to the viewport: a selection scrolled out of view still gets a
    // menu anchored on-screen, and the synthesised right-click must land
    // inside bounds_ for dispatch_right_click to reach this list at all.
    Rect r = row_world_rect(selected_index_);
    const float top = std::max(r.y, bounds_.y);
    const float bottom = std::min(r.y + r.h, bounds_.y + bounds_.h);
    if (bottom <= top)
    {
        return bounds_;
    }
    r.y = top;
    r.h = bottom - top;
    return r;
}

} // namespace tk
