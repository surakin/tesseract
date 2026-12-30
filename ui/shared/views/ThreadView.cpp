#include "ThreadView.h"

#include "icons.h"
#include "tk/i18n.h"
#include "tk/theme.h"

#include <algorithm>
#include <memory>
#include <span>
#include <utility>

namespace tesseract::views
{

ThreadView::ThreadView()
{
    auto msg = std::make_unique<MessageListView>();
    msg->set_thread_button_visible(false);
    // Unlike the main room timeline, a thread's initial subscribe_thread
    // batch is a fixed-size fetch with no viewport awareness — opt out of
    // autofill_only_when_empty so ListView::arrange() keeps asking for more
    // (via on_near_top -> RoomPane::paginate_thread_back_) until the panel
    // is filled or history is exhausted, same as ThreadListView already does.
    msg->set_autofill_only_when_empty(false);
    message_list_ = add_child(std::move(msg));

    // Find-in-thread search bar — embedded directly as the header, visible
    // from construction. No close/paginate chrome of its own: the panel's
    // own "×" (close_btn_ below) is the sole close affordance, and searching
    // a thread whose older replies haven't loaded yet just searches what's
    // currently loaded — paginate_thread_back_ backfills independently as
    // the user scrolls, same as the main room's search.
    auto bar = tk::create_widget<RoomSearchBar>(this);
    search_bar_ = add_child(std::move(bar));
    search_bar_->set_show_close_button(false);
    search_bar_->set_show_paginate(false);
    search_bar_->set_visible(true);
    // grab_focus=false: this bar becomes visible as a side effect of the
    // thread panel opening, not because the user asked to search — focus
    // should stay on the composer, not jump into the find field.
    search_bar_->open(/*grab_focus=*/false);

    // Added after message_list_/search_bar_ so it sits topmost in the child
    // list: dispatch_pointer_down walks children in reverse, so the close
    // button claims clicks on its bounds before they reach the search bar or
    // message list, and paint() walks forward so it paints over them.
    // The label_ passed below is only internal scaffolding (mirrors
    // ComposeBar's identical convention) — the actual glyph is a Lucide
    // kCloseSvg icon drawn in paint(), and the accessible name is set
    // explicitly since the raw × glyph isn't one.
    auto close = tk::create_widget<tk::Button>(this,
                                               "\xC3\x97", // U+00D7 ×
                                               std::function<void()>{}, tk::Button::Variant::Icon);
    close->set_accessible_name(tk::tr("Close"));
    close_btn_ = add_child(std::move(close));
    close_btn_->set_on_click(
        [this]
        {
            if (on_close)
            {
                on_close();
            }
        });

    // Follow toggle (MSC4306): hidden until set_follow_state() reports the
    // server supports thread subscriptions. Draws its own icon like the
    // ThreadListView header buttons.
    auto follow = tk::create_widget<tk::ToggleButton>(this, std::string{});
    follow_btn_ = add_child(std::move(follow));
    follow_btn_->set_visible(false);
    follow_btn_->set_on_toggled(
        [this](bool follow_now)
        {
            if (on_follow_toggled)
            {
                on_follow_toggled(follow_now);
            }
        });
    set_follow_state(false, false);
}

void ThreadView::set_follow_state(bool supported, bool following)
{
    follow_supported_ = supported;
    following_ = following;
    if (!follow_btn_)
    {
        return;
    }
    follow_btn_->set_visible(supported);
    follow_btn_->set_checked(following);
    follow_btn_->set_icon(following ? std::span<const std::uint8_t>(kBellSvg)
                                    : std::span<const std::uint8_t>(kBellOffSvg),
                          18.0f);
    follow_btn_->set_accessible_name(following ? tk::tr("Unfollow thread")
                                               : tk::tr("Follow thread"));
}

void ThreadView::reset_search()
{
    if (search_bar_)
    {
        search_bar_->clear_query();
    }
}

namespace
{

void strip_thread_fields(MessageRowData& r)
{
    r.thread_root_id.clear();
    r.is_thread_root = false;
    r.thread_reply_count = 0;
    r.thread_latest_sender_name.clear();
    r.thread_latest_body.clear();
    r.thread_latest_ts = 0;
}

} // namespace

void ThreadView::set_messages(std::vector<MessageRowData> rows, bool room_switch)
{
    for (auto& r : rows)
    {
        strip_thread_fields(r);
    }
    if (message_list_)
    {
        message_list_->set_messages(std::move(rows), room_switch);
    }
}

void ThreadView::insert_message(std::size_t index, MessageRowData row)
{
    strip_thread_fields(row);
    if (message_list_)
    {
        message_list_->insert_message(index, std::move(row));
    }
}

void ThreadView::update_message(std::size_t index, MessageRowData row)
{
    strip_thread_fields(row);
    if (message_list_)
    {
        message_list_->update_message(index, std::move(row));
    }
}

void ThreadView::remove_message(std::size_t index)
{
    if (message_list_)
    {
        message_list_->remove_message(index);
    }
}

void ThreadView::append_messages(std::vector<MessageRowData> rows)
{
    for (auto& r : rows)
    {
        strip_thread_fields(r);
    }
    if (message_list_)
    {
        message_list_->append_messages(std::move(rows));
    }
}

void ThreadView::prepend_messages(std::vector<MessageRowData> rows)
{
    for (auto& r : rows)
    {
        strip_thread_fields(r);
    }
    if (message_list_)
    {
        message_list_->prepend_messages(std::move(rows));
    }
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size ThreadView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    // Fill whatever space the parent allots.
    return constraints;
}

void ThreadView::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    // Each child is placed once below: arranging the list at the full height
    // first would move its scroll position by the header's height.
    bounds_ = bounds;

    if (close_btn_)
    {
        const float cx = bounds.x + bounds.w - kCloseSz - kCloseInset;
        const float cy = bounds.y + (kHeaderH - kCloseSz) * 0.5f;
        close_btn_->arrange(lc, {cx, cy, kCloseSz, kCloseSz});
    }
    float follow_w = 0.0f;
    if (follow_btn_ && follow_btn_->visible())
    {
        const float fx = bounds.x + bounds.w - 2.0f * kCloseSz - kCloseInset - kHeaderGap;
        const float fy = bounds.y + (kHeaderH - kCloseSz) * 0.5f;
        follow_btn_->arrange(lc, {fx, fy, kCloseSz, kCloseSz});
        follow_w = kCloseSz + kHeaderGap;
    }
    if (search_bar_)
    {
        // The find bar IS the header — it fills the header row up to (but
        // not overlapping) the panel's own close button. Its own close/
        // paginate chrome is hidden (see the constructor), so its
        // right-aligned content (count/up-down) already flushes right
        // against this narrowed width instead of leaving a gap.
        const float bar_w =
            std::max(0.0f, bounds.w - kCloseSz - kCloseInset - kHeaderGap - follow_w);
        search_bar_->arrange(lc, {bounds.x, bounds.y, bar_w, kHeaderH});
    }
    if (message_list_)
    {
        // Message list sits below the header row.
        const float list_top = bounds.y + kHeaderH;
        const float list_h = std::max(0.0f, bounds.bottom() - list_top);
        message_list_->arrange(lc, {bounds.x, list_top, bounds.w, list_h});
    }
}

// ── paint ─────────────────────────────────────────────────────────────────

void ThreadView::paint_before_children(tk::PaintCtx& ctx)
{
    // Panel background — painted under the message list so empty / small
    // thread lists don't reveal the parent surface behind them.
    ctx.canvas.fill_rect(bounds_, ctx.theme.palette.bg);

    // Header band spans the full row (search bar + close button) with one
    // background fill and one separator line. RoomSearchBar paints its own
    // chrome_bg/separator too, but only across its own width (narrowed to
    // leave room for close_btn_ — see arrange()); without this, the close
    // button would sit on the plain panel bg with no separator under it,
    // reading as a disconnected control instead of part of the same header.
    const tk::Rect header{bounds_.x, bounds_.y, bounds_.w, kHeaderH};
    ctx.canvas.fill_rect(header, ctx.theme.palette.chrome_bg);
    ctx.canvas.fill_rect({bounds_.x, bounds_.y + kHeaderH - 1.0f, bounds_.w, 1.0f},
                         ctx.theme.palette.separator);
}

void ThreadView::paint_after_children(tk::PaintCtx& ctx)
{
    // tk::Button(Icon) only paints its hover/press background — the icon
    // is expected to be drawn by the parent (mirroring RoomInfoPanel /
    // ComposeBar). Draw the Lucide close icon centred inside the button.
    if (close_btn_ && close_btn_->visible())
    {
        constexpr float kCloseIconPx = 18.0f;
        const tk::Color tint = close_btn_->hovered() ? ctx.theme.palette.text_primary
                                                     : ctx.theme.palette.text_secondary;
        close_icon_.draw(ctx.canvas, ctx.factory, kCloseSvg, close_btn_->bounds(), kCloseIconPx,
                         tint);
    }
}

} // namespace tesseract::views
