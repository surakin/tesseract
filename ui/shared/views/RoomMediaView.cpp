#include "RoomMediaView.h"

#include "icons.h"
#include "media_utils.h"

#include "tk/i18n.h"
#include "tk/list_view.h"
#include "tk/theme.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <unordered_set>
#include <utility>

namespace tesseract::views
{

namespace
{

bool is_media_row(const MessageRowData& r)
{
    return r.kind == MessageRowData::Kind::Image || r.kind == MessageRowData::Kind::Video;
}

// Grid cells are single pictures and videos: a gallery message becomes one row
// per such item, with the id "event_id#NNN" (as the media index stores them).
std::vector<MessageRowData> expand_galleries(std::vector<MessageRowData> rows)
{
    std::vector<MessageRowData> out;
    out.reserve(rows.size());
    for (auto& r : rows)
    {
        if (r.kind != MessageRowData::Kind::Gallery)
        {
            out.push_back(std::move(r));
            continue;
        }
        for (std::size_t i = 0; i < r.gallery_items.size(); ++i)
        {
            const auto& item = r.gallery_items[i];
            using Kind = MessageRowData::GalleryItemRow::Kind;
            if (item.kind != Kind::Image && item.kind != Kind::Video)
            {
                continue;
            }
            MessageRowData cell;
            cell.kind = item.kind == Kind::Image ? MessageRowData::Kind::Image
                                                 : MessageRowData::Kind::Video;
            char suffix[24];
            std::snprintf(suffix, sizeof(suffix), "#%03zu", i);
            cell.event_id = r.event_id + suffix;
            cell.sender = r.sender;
            cell.sender_name = r.sender_name;
            cell.sender_avatar_url = r.sender_avatar_url;
            cell.is_own = r.is_own;
            cell.timestamp_ms = r.timestamp_ms;
            cell.body = item.body;
            cell.source = item.source;
            cell.thumbnail = item.thumbnail;
            cell.media_w = item.media_w;
            cell.media_h = item.media_h;
            cell.video_mime = item.mime_type;
            cell.duration_ms = item.duration_ms;
            cell.blurhash = item.blurhash;
            cell.image_animated = item.animated;
            out.push_back(std::move(cell));
        }
    }
    return out;
}

// The id of the event a cell belongs to.
std::string event_of(const std::string& cell_id)
{
    return cell_id.substr(0, cell_id.find('#'));
}

struct MonthKey
{
    std::string key; // "2026-03" — sortable/comparable, locale-independent
    std::tm when{};  // to format the header, only when the month changes
};

MonthKey compute_month_key(std::uint64_t timestamp_ms)
{
    std::time_t t = static_cast<std::time_t>(timestamp_ms / 1000);
    std::tm tm_val{};
#if defined(_WIN32)
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    char key_buf[32];
    std::snprintf(key_buf, sizeof(key_buf), "%04d-%02d", tm_val.tm_year + 1900, tm_val.tm_mon + 1);
    // TRANSLATORS: month header pattern, see tk::format_date.
    return {std::string(key_buf), tm_val};
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  Adapter — bridges tk::ListView to RoomMediaView's month-header /
//  media-strip row model.
// ─────────────────────────────────────────────────────────────────────────

class RoomMediaView::Adapter : public tk::ListAdapter, public tk::ListAdapterAccessibility
{
public:
    explicit Adapter(RoomMediaView& owner) : owner_(owner)
    {
    }

    std::size_t count() const override
    {
        return owner_.rows_.size();
    }

    float measure_row_height(std::size_t index, tk::LayoutCtx&, float) override
    {
        if (index >= owner_.rows_.size())
        {
            return 0.0f;
        }
        return owner_.rows_[index].kind == MediaGridRow::Kind::MonthHeader
                   ? kMonthHeaderH
                   : (RoomMediaView::kCellSize + RoomMediaView::kCellSpacing);
    }

    void paint_row(std::size_t index, tk::PaintCtx& ctx, tk::Rect bounds, bool /*selected*/,
                   bool hovered) override
    {
        owner_.paint_grid_row_(index, ctx, bounds, hovered);
    }

    bool is_selectable(std::size_t index) const override
    {
        return index < owner_.rows_.size() &&
               owner_.rows_[index].kind == MediaGridRow::Kind::MediaStrip;
    }

    std::string row_key(std::size_t index) const override
    {
        if (index >= owner_.rows_.size())
        {
            return {};
        }
        const auto& r = owner_.rows_[index];
        return r.kind == MediaGridRow::Kind::MonthHeader
                   ? ("month:" + r.month_key)
                   : ("strip:" + r.month_key + ":" + std::to_string(r.strip_index));
    }

    static constexpr float kMonthHeaderH = 28.0f;

    // ── tk::ListAdapterAccessibility ───────────────────────────────────
    // One StaticText node per month header; each thumbnail strip is a group
    // whose children are the individual thumbnails (see
    // access_subtree_for_row), each opening that item like a click.
    tk::Role access_role_for_row(std::size_t index) const override
    {
        if (index >= owner_.rows_.size())
        {
            return tk::Role::None;
        }
        return owner_.rows_[index].kind == MediaGridRow::Kind::MonthHeader ? tk::Role::StaticText
                                                                           : tk::Role::Group;
    }
    std::vector<tk::AccessNode> access_subtree_for_row(std::size_t index) const override
    {
        std::vector<tk::AccessNode> out;
        if (index >= owner_.rows_.size())
        {
            return out;
        }
        const auto& r = owner_.rows_[index];
        if (r.kind != MediaGridRow::Kind::MediaStrip)
        {
            return out;
        }
        const tk::Rect row_rect =
            owner_.list_ ? owner_.list_->row_world_rect(static_cast<int>(index)) : tk::Rect{};
        for (std::size_t i = 0; i < r.items.size(); ++i)
        {
            const MessageRowData& item = r.items[i];
            tk::AccessNode n;
            n.role = tk::Role::Button;
            n.name = item.sender_name.empty()
                         ? message_access_body(item)
                         : tk::trf(tk::tr("{0}, from {1}"),
                                   {message_access_body(item), item.sender_name});
            n.rect = {row_rect.x + kPadX + static_cast<float>(i) * (kCellSize + kCellSpacing),
                      row_rect.y, kCellSize, kCellSize};
            RoomMediaView* owner = &owner_;
            const std::string event_id = item.event_id;
            n.activate = [owner, event_id]
            {
                for (const auto& row : owner->rows_)
                {
                    for (const auto& it : row.items)
                    {
                        if (it.event_id == event_id)
                        {
                            owner->activate_item_(it);
                            return true;
                        }
                    }
                }
                return false;
            };
            out.push_back(std::move(n));
        }
        return out;
    }
    std::string access_name_for_row(std::size_t index) const override
    {
        if (index >= owner_.rows_.size())
        {
            return {};
        }
        const auto& r = owner_.rows_[index];
        if (r.kind == MediaGridRow::Kind::MonthHeader)
        {
            return r.month_label;
        }
        const std::string count =
            tk::trf(tk::trn("{0} item", "{0} items", static_cast<long>(r.items.size())),
                    {std::to_string(r.items.size())});
        return r.month_label.empty() ? count : tk::trf(tk::tr("{0}, {1}"), {count, r.month_label});
    }
    bool access_activate_row(std::size_t index) override
    {
        if (index >= owner_.rows_.size())
        {
            return false;
        }
        const auto& r = owner_.rows_[index];
        if (r.kind != MediaGridRow::Kind::MediaStrip || r.items.empty())
        {
            return false;
        }
        owner_.activate_item_(r.items.front()); // opens the first thumbnail
        return true;
    }

private:
    RoomMediaView& owner_;
};

// ─────────────────────────────────────────────────────────────────────────
//  MediaGridList — a tk::ListView that resolves a click to a (row, column)
//  cell instead of just a row index. tk::ListView::on_row_clicked only
//  reports which row was pressed+released; a MediaStrip row holds several
//  cells, so we need the pointer's x-position too. Overriding on_pointer_up
//  (rather than relying on the base's private pressed_index_) means we track
//  our own press row and accept "release lands on the same row" as the
//  click condition — slightly more permissive than the base class's exact
//  press==release-row check, but sufficient for a thumbnail grid.
// ─────────────────────────────────────────────────────────────────────────

class MediaGridList : public tk::ListView
{
public:
    explicit MediaGridList(RoomMediaView& owner) : owner_(owner)
    {
    }

    bool on_pointer_down(tk::Point local) override
    {
        press_row_ = index_at(local);
        return tk::ListView::on_pointer_down(local);
    }

    void on_pointer_up(tk::Point local, bool inside_self) override
    {
        const int row_idx = inside_self ? index_at(local) : -1;
        if (row_idx >= 0 && row_idx == press_row_)
        {
            const tk::Point world{local.x + bounds().x, local.y + bounds().y};
            owner_.handle_cell_pointer_up_(static_cast<std::size_t>(row_idx), world);
        }
        press_row_ = -1;
        tk::ListView::on_pointer_up(local, inside_self);
    }

    // Keyboard: Up/Down (base) move between thumbnail strips, Left/Right
    // move a cell cursor along a strip (wrapping onto the neighbouring
    // strip), Enter/Space opens that thumbnail — the same per-cell
    // activation the accessibility subtree exposes.
    bool on_key_down(const tk::KeyEvent& e) override
    {
        if (!has_focus() || e.ctrl || e.alt || e.meta)
        {
            return tk::ListView::on_key_down(e);
        }
        if (e.key == tk::Key::Left || e.key == tk::Key::Right)
        {
            const int dir = e.key == tk::Key::Right ? 1 : -1;
            int row = selected_index();
            if (row < 0)
            {
                // Cold start: first strip, first cell.
                tk::ListView::on_key_down({tk::Key::Home});
                cell_ = 0;
                return true;
            }
            const int n = static_cast<int>(cells_(row).size());
            if (cell_ + dir >= 0 && cell_ + dir < n)
            {
                cell_ += dir;
            }
            else
            {
                // Hop to the neighbouring strip (base Up/Down skips month
                // headers), landing on its nearest end.
                const int before = selected_index();
                tk::ListView::on_key_down({dir > 0 ? tk::Key::Down : tk::Key::Up});
                if (selected_index() != before)
                {
                    cell_ =
                        dir > 0
                            ? 0
                            : std::max(0, static_cast<int>(cells_(selected_index()).size()) - 1);
                }
            }
            if (auto* h = host())
            {
                h->request_repaint();
            }
            return true;
        }
        if (e.key == tk::Key::Enter || e.key == tk::Key::Space)
        {
            auto cells = cells_(selected_index());
            if (cell_ >= 0 && std::cmp_less(cell_, cells.size()) &&
                cells[static_cast<std::size_t>(cell_)].activate)
            {
                cells[static_cast<std::size_t>(cell_)].activate();
                return true;
            }
        }
        const int before = selected_index();
        const bool handled = tk::ListView::on_key_down(e);
        if (selected_index() != before)
        {
            cell_ =
                std::min(cell_, std::max(0, static_cast<int>(cells_(selected_index()).size()) - 1));
        }
        return handled;
    }

    void paint_own_focus_ring(tk::PaintCtx& ctx) override
    {
        auto cells = cells_(selected_index());
        if (cell_ >= 0 && std::cmp_less(cell_, cells.size()))
        {
            tk::paint_focus_ring(ctx, cells[static_cast<std::size_t>(cell_)].rect, 6.0f);
        }
        else
        {
            tk::ListView::paint_own_focus_ring(ctx);
        }
    }

private:
    std::vector<tk::AccessNode> cells_(int row) const
    {
        if (row < 0 || !owner_.adapter_)
        {
            return {};
        }
        return owner_.adapter_->access_subtree_for_row(static_cast<std::size_t>(row));
    }

    RoomMediaView& owner_;
    int press_row_ = -1;
    int cell_ = 0;
};

// ─────────────────────────────────────────────────────────────────────────
//  RoomMediaView
// ─────────────────────────────────────────────────────────────────────────

RoomMediaView::RoomMediaView() : adapter_(std::make_unique<Adapter>(*this))
{
    set_visible(false);

    auto list = std::make_unique<MediaGridList>(*this);
    list->set_adapter(adapter_.get());
    list->set_anchor_content_bottom(true);
    // Without this, ListView::arrange()'s "fill on open" autofill re-fires
    // on_near_top unconditionally on every relayout whenever the grid's
    // content is shorter than the viewport (see list_view.cpp) — which a
    // media-sparse room's gallery, with only a handful of items, never
    // outgrows. Combined with the shell's retry/accumulate pagination loop
    // (ShellBase::on_media_view_load_older_), that fired an unbounded chain
    // of paginate_back_async rounds as fast as each one completed. Mirrors
    // MessageListView's identical fix for the main timeline: only autofill
    // while genuinely empty (the open()/set_media() bootstrap case); further
    // rounds are the user's own scroll via the latched on_near_top path.
    list->set_autofill_only_when_empty(true);
    list->on_near_top = [this]
    {
        if (on_load_older_media)
        {
            on_load_older_media(room_id_);
        }
    };
    list_ = add_child(std::move(list));

    auto close_button = tk::create_widget<tk::Button>(this, std::string{}, std::function<void()>{},
                                                      tk::Button::Variant::Icon);
    close_button->set_icon(kCloseSvg, 20.0f);
    close_button->set_accessible_name(tk::tr("Close"));
    close_btn_ = add_child(std::move(close_button));
    close_btn_->set_on_click(
        [this]
        {
            close();
        });

    auto show_all = tk::create_widget<tk::Button>(this, tk::tr("Show all"), std::function<void()>{},
                                                  tk::Button::Variant::Subtle);
    show_all_btn_ = add_child(std::move(show_all));
    show_all_btn_->set_visible(false);
    show_all_btn_->set_on_click(
        [this]
        {
            reveal_all();
        });
}

bool RoomMediaView::item_hidden_(const MessageRowData& item) const
{
    return !show_all_ && hidden_ && hidden_(event_of(item.event_id), item.is_own);
}

void RoomMediaView::reveal_all()
{
    show_all_ = true;
    if (show_all_btn_)
    {
        show_all_btn_->set_visible(false);
    }
    if (auto* h = host())
    {
        h->request_repaint();
    }
}

void RoomMediaView::activate_event(const std::string& event_id)
{
    for (const auto& item : items_)
    {
        if (item.event_id == event_id)
        {
            activate_item_(item);
            return;
        }
    }
}

RoomMediaView::~RoomMediaView() = default;

void RoomMediaView::open(std::string room_id, std::string room_name)
{
    room_id_ = std::move(room_id);
    room_name_ = std::move(room_name);
    title_layout_.reset();
    items_.clear();
    rows_.clear();
    reached_start_ = false;
    show_all_ = false;
    is_open_ = true;
    set_visible(true);
    if (list_)
    {
        list_->invalidate_data();
        list_->scroll_to_bottom();
    }
}

void RoomMediaView::close()
{
    if (!is_open_)
    {
        return;
    }
    is_open_ = false;
    set_visible(false);
    // Defense in depth: the arrange-time autofill can still call on_near_top
    // (hence on_load_older_media(room_id_)) after close, since this widget
    // keeps getting arranged while hidden. Clearing room_id_ makes any such
    // stale call harmless even if a future caller reaches on_load_older_media
    // without going through RoomPane's own media_view_room_id_ check
    // (RoomPane::on_media_view_load_older_).
    room_id_.clear();
    if (on_close)
    {
        on_close();
    }
}

void RoomMediaView::set_media(std::vector<MessageRowData> rows)
{
    rows = expand_galleries(std::move(rows));
    items_.clear();
    items_.reserve(rows.size());
    // The gallery is fed from several sources now (persistent media index +
    // the live room timeline), so dedup by event id — the same image can
    // legitimately arrive from more than one of them.
    std::unordered_set<std::string> seen;
    seen.reserve(rows.size());
    for (auto& r : rows)
    {
        if (!is_media_row(r))
        {
            continue;
        }
        if (!r.event_id.empty() && !seen.insert(r.event_id).second)
        {
            continue;
        }
        items_.push_back(std::move(r));
    }
    if (list_)
    {
        list_->preserve_top_through(
            [this]
            {
                rebuild_rows_();
            });
        list_->reset_near_top_latch();
    }
}

void RoomMediaView::prepend_media(std::vector<MessageRowData> rows)
{
    rows = expand_galleries(std::move(rows));
    if (rows.empty())
    {
        return;
    }
    std::unordered_set<std::string> seen;
    seen.reserve(items_.size());
    for (const auto& it : items_)
    {
        if (!it.event_id.empty())
        {
            seen.insert(it.event_id);
        }
    }
    std::vector<MessageRowData> filtered;
    filtered.reserve(rows.size());
    for (auto& r : rows)
    {
        if (!is_media_row(r))
        {
            continue;
        }
        if (!r.event_id.empty() && !seen.insert(r.event_id).second)
        {
            continue;
        }
        filtered.push_back(std::move(r));
    }
    if (filtered.empty())
    {
        return;
    }
    items_.insert(items_.begin(), std::make_move_iterator(filtered.begin()),
                  std::make_move_iterator(filtered.end()));
    if (list_)
    {
        list_->preserve_top_through(
            [this]
            {
                rebuild_rows_();
            });
        list_->reset_near_top_latch();
    }
}

void RoomMediaView::append_live_media(MessageRowData row)
{
    if (row.kind == MessageRowData::Kind::Gallery)
    {
        for (auto& cell : expand_galleries({std::move(row)}))
        {
            append_live_media(std::move(cell));
        }
        return;
    }
    if (!is_media_row(row))
    {
        return;
    }
    if (!row.event_id.empty())
    {
        for (const auto& it : items_)
        {
            if (it.event_id == row.event_id)
            {
                return;
            }
        }
    }
    items_.push_back(std::move(row));
    if (list_)
    {
        list_->preserve_top_through(
            [this]
            {
                rebuild_rows_();
            });
    }
}

void RoomMediaView::remove_media(const std::string& event_id)
{
    if (event_id.empty())
    {
        return;
    }
    const std::string cell_prefix = event_id + "#"; // gallery cells
    const auto removed =
        std::erase_if(items_,
                      [&](const MessageRowData& it)
                      {
                          return it.event_id == event_id || it.event_id.starts_with(cell_prefix);
                      });
    if (removed && list_)
    {
        list_->preserve_top_through(
            [this]
            {
                rebuild_rows_();
            });
    }
}

void RoomMediaView::update_media(const MessageRowData& row)
{
    if (!is_media_row(row) && row.kind != MessageRowData::Kind::Gallery)
    {
        remove_media(row.event_id);
    }
}

bool RoomMediaView::content_fills_viewport() const
{
    return list_ && list_->content_height() >= list_->bounds().h;
}

std::size_t RoomMediaView::estimated_capacity() const
{
    if (!list_ || list_->bounds().h <= 0.0f)
    {
        return 0;
    }
    const int rows =
        std::max(1, static_cast<int>(std::ceil(list_->bounds().h / (kCellSize + kCellSpacing))));
    return static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols_);
}

std::vector<tk::MediaPrefetchKey> RoomMediaView::collect_prefetchable_media_keys() const
{
    std::vector<tk::MediaPrefetchKey> keys;
    if (!list_)
    {
        return keys;
    }
    auto [first, last] = list_->visible_range();
    if (last < first)
    {
        return keys;
    }
    for (int i = first; i <= last && static_cast<std::size_t>(i) < rows_.size(); ++i)
    {
        const auto& row = rows_[static_cast<std::size_t>(i)];
        if (row.kind != MediaGridRow::Kind::MediaStrip)
        {
            continue;
        }
        for (const auto& item : row.items)
        {
            // Mirrors paint_cell_'s key derivation above.
            std::string key = item.thumbnail
                                  ? item.thumbnail->fetch_token()
                                  : (item.source ? item.source->fetch_token() : std::string{});
            if (!key.empty() && !item_hidden_(item))
            {
                keys.push_back({tk::CacheKey::thumbnail(key, static_cast<int>(kCellSize),
                                                        static_cast<int>(kCellSize)),
                                tk::MediaKind::MediaThumbnail});
            }
        }
    }
    return keys;
}

void RoomMediaView::set_reached_start(bool reached_start)
{
    reached_start_ = reached_start;
    // Called once per completed pagination round for this gallery,
    // including "dry" rounds that found no media (prepend_media() is only
    // called when a batch actually contains media, so a dry round would
    // otherwise never re-arm the latch). Without this, on_near_top would
    // stay latched after the first firing and never fire again for a
    // follow-up scroll gesture once a round comes back empty.
    if (list_)
    {
        list_->reset_near_top_latch();
    }
}

void RoomMediaView::set_image_provider(ImageProvider p)
{
    image_provider_ = std::move(p);
}

void RoomMediaView::rebuild_rows_()
{
    // Sort oldest-first before bucketing so months come out older-to-newer
    // (and items within a month oldest-to-newest) regardless of the order
    // set_media()/prepend_media()/append_live_media() happened to add them
    // in — the bucketing below only detects a month *change* by scanning
    // forward, so it silently produces wrong (or duplicated, if the same
    // month appears twice non-contiguously) grouping unless items_ is
    // already fully sorted. std::stable_sort keeps same-timestamp items
    // (e.g. two images in one batch) in their arrival order.
    std::stable_sort(items_.begin(), items_.end(),
                     [](const MessageRowData& a, const MessageRowData& b)
                     {
                         return a.timestamp_ms < b.timestamp_ms;
                     });

    rows_.clear();
    const int cols = std::max(1, cols_);
    std::string cur_month_key;
    std::string cur_month_label;
    int strip_idx_in_month = 0;
    std::vector<MessageRowData>* cur_strip = nullptr;

    for (const auto& item : items_)
    {
        const MonthKey mk = compute_month_key(item.timestamp_ms);
        if (mk.key != cur_month_key)
        {
            cur_month_key = mk.key;
            strip_idx_in_month = 0;
            MediaGridRow hdr;
            hdr.kind = MediaGridRow::Kind::MonthHeader;
            hdr.month_key = mk.key;
            // TRANSLATORS: month header pattern, see tk::format_date.
            cur_month_label = tk::format_date(mk.when, tk::tr("%B %Y"));
            hdr.month_label = cur_month_label;
            rows_.push_back(std::move(hdr));
            cur_strip = nullptr;
        }
        if (!cur_strip || cur_strip->size() >= static_cast<std::size_t>(cols))
        {
            MediaGridRow strip;
            strip.kind = MediaGridRow::Kind::MediaStrip;
            strip.month_key = cur_month_key;
            strip.month_label = cur_month_label;
            strip.strip_index = strip_idx_in_month++;
            rows_.push_back(std::move(strip));
            cur_strip = &rows_.back().items;
        }
        cur_strip->push_back(item);
    }

    if (list_)
    {
        list_->invalidate_data();
    }
}

void RoomMediaView::handle_cell_pointer_up_(std::size_t row_idx, tk::Point world)
{
    if (row_idx >= rows_.size() || !list_)
    {
        return;
    }
    const auto& row = rows_[row_idx];
    if (row.kind != MediaGridRow::Kind::MediaStrip || row.items.empty())
    {
        return;
    }
    const tk::Rect rrect = list_->row_world_rect(static_cast<int>(row_idx));
    if (rrect.w <= 0.0f)
    {
        return;
    }
    // Only a click on a cell activates it. The padding, the gap between
    // cells and the blank space after a strip's last cell do nothing.
    const float x = world.x - rrect.x - kPadX;
    const float stride = kCellSize + kCellSpacing;
    if (x < 0.0f)
    {
        return;
    }
    const auto col = static_cast<std::size_t>(x / stride);
    if (col >= row.items.size() || x - static_cast<float>(col) * stride >= kCellSize)
    {
        return;
    }
    activate_item_(row.items[col]);
}

void RoomMediaView::activate_item_(const MessageRowData& item)
{
    if (item_hidden_(item))
    {
        if (on_reveal)
        {
            on_reveal(event_of(item.event_id));
        }
        if (auto* h = host())
        {
            h->request_repaint();
        }
        return;
    }
    if (item.kind == MessageRowData::Kind::Video)
    {
        if (!on_video_clicked)
        {
            return;
        }
        MessageListView::VideoHit hit;
        hit.event_id = event_of(item.event_id);
        hit.source = item.source;
        hit.thumbnail = item.thumbnail;
        hit.mime_type = item.video_mime;
        hit.natural_w = item.media_w;
        hit.natural_h = item.media_h;
        hit.duration_ms = item.duration_ms;
        hit.autoplay = item.video_autoplay;
        hit.loop = item.video_loop;
        hit.no_audio = item.video_no_audio;
        hit.hide_controls = item.video_hide_controls;
        hit.gif = item.video_gif;
        on_video_clicked(hit);
    }
    else if (item.kind == MessageRowData::Kind::Image)
    {
        if (!on_image_clicked)
        {
            return;
        }
        MessageListView::ImageHit hit;
        hit.event_id = event_of(item.event_id);
        hit.source = item.source;
        hit.thumbnail = item.thumbnail;
        hit.body = item.body;
        hit.natural_w = item.media_w;
        hit.natural_h = item.media_h;
        on_image_clicked(hit);
    }
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size RoomMediaView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void RoomMediaView::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    // Not the base arrange: laying the list out at full height first moves a
    // bottom-anchored list, and near the top the second pass can't move it back.
    bounds_ = bounds;

    if (close_btn_)
    {
        const float cx = bounds.x + bounds.w - kCloseSz - kCloseInset;
        const float cy = bounds.y + (kHeaderH - kCloseSz) * 0.5f;
        close_btn_->arrange(lc, {cx, cy, kCloseSz, kCloseSz});
    }
    if (show_all_btn_)
    {
        show_all_btn_->set_visible(std::any_of(items_.begin(), items_.end(),
                                               [this](const MessageRowData& item)
                                               {
                                                   return item_hidden_(item);
                                               }));
        const tk::Size sz = show_all_btn_->measure(lc, {bounds.w, kCloseSz});
        show_all_btn_->arrange(lc, {bounds.x + bounds.w - kCloseSz - kCloseInset * 2.0f - sz.w,
                                    bounds.y + (kHeaderH - sz.h) * 0.5f, sz.w, sz.h});
    }

    const int new_cols =
        std::max(1, static_cast<int>((bounds.w - kPadX * 2.0f) / (kCellSize + kCellSpacing)));
    if (new_cols != cols_)
    {
        cols_ = new_cols;
        rebuild_rows_();
    }

    if (list_)
    {
        const float list_top = bounds.y + kHeaderH;
        const float list_h = std::max(0.0f, bounds.bottom() - list_top);
        list_->arrange(lc, {bounds.x, list_top, bounds.w, list_h});
    }
}

bool RoomMediaView::on_wheel(tk::Point /*local*/, float /*dx*/, float /*dy*/, bool /*is_touchpad*/)
{
    // Unconditionally consume wheel events over the gallery while it's
    // open — list_ already handles its own scrolling via the normal
    // child-dispatch path (checked before this fallback fires); without
    // this, a wheel event over a short/empty/header-only viewport (where
    // list_->on_wheel has nothing to scroll and declines) falls through to
    // whatever is underneath, scrolling the room timeline behind the
    // gallery. Mirrors MessageSearchView::on_wheel.
    return is_open_;
}

// ── paint ─────────────────────────────────────────────────────────────────
//
// Genuine override, kept intentionally: the body strictly alternates
// between painting list_ and drawing an empty/loading placeholder based on
// rows_.empty(), NOT list_->visible() (which stays permanently true — see
// list_'s lack of any set_visible() call) — so it can't become a plain
// paint_children() call without separately keeping list_'s visibility in
// sync with rows_ at every mutation site, a bigger behavioral change than
// this pass warrants. close_btn_ still paints last, after that branch.
void RoomMediaView::paint(tk::PaintCtx& ctx)
{
    if (!is_open_)
    {
        return;
    }

    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;

    cv.fill_rect(bounds_, pal.bg);

    // Header strip.
    const tk::Rect header_rect{bounds_.x, bounds_.y, bounds_.w, kHeaderH};
    cv.fill_rect(header_rect, pal.chrome_bg);
    cv.fill_rect({bounds_.x, bounds_.y + kHeaderH - 1.0f, bounds_.w, 1.0f}, pal.separator);

    const float title_button =
        show_all_btn_ && show_all_btn_->visible() ? show_all_btn_->bounds().w + kCloseInset : 0.0f;
    const float title_w =
        std::max(0.0f, bounds_.w - kPadX * 2.0f - kCloseSz - kCloseInset - title_button);
    if (!title_layout_ || title_w != title_w_)
    {
        title_w_ = title_w;
        tk::TextStyle st{};
        st.role = tk::FontRole::Title;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = title_w;
        title_layout_ =
            ctx.factory.build_text(tk::trf(tk::tr("Media \xE2\x80\x94 {0}"), {room_name_}), st);
    }
    if (title_layout_)
    {
        const tk::Size sz = title_layout_->measure();
        cv.draw_text(*title_layout_, {bounds_.x + kPadX, bounds_.y + (kHeaderH - sz.h) * 0.5f},
                     pal.text_primary);
    }

    // Body: either the list, or an empty/loading placeholder.
    if (rows_.empty())
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Body;
        const std::string msg = reached_start_ ? tk::tr("No media in this room yet")
                                               : tk::tr("Loading media\xE2\x80\xA6");
        auto lo = ctx.factory.build_text(msg, st);
        if (lo)
        {
            const tk::Size sz = lo->measure();
            const tk::Rect body{bounds_.x, bounds_.y + kHeaderH, bounds_.w,
                                std::max(0.0f, bounds_.h - kHeaderH)};
            cv.draw_text(*lo, {body.x + (body.w - sz.w) * 0.5f, body.y + (body.h - sz.h) * 0.5f},
                         pal.text_muted);
        }
    }
    else if (list_ && list_->visible())
    {
        list_->paint(ctx);
    }

    if (show_all_btn_ && show_all_btn_->visible())
    {
        show_all_btn_->paint(ctx);
    }

    // Close button — painted last so it always reads above the grid. Now
    // self-contained (Button::set_icon), no manual glyph draw needed.
    if (close_btn_ && close_btn_->visible())
    {
        close_btn_->paint(ctx);
    }
}

void RoomMediaView::on_theme_changed(const tk::Theme& t)
{
    // The close glyph was always drawn in text_secondary (never the
    // Button-default text_primary/text_muted), so it needs an explicit
    // override — set here (once per theme apply) rather than every paint,
    // since it's a fixed color, not state-dependent.
    hidden_label_.reset();
    if (close_btn_)
    {
        close_btn_->set_icon_color_override(t.palette.text_secondary);
    }
}

void RoomMediaView::paint_grid_row_(std::size_t index, tk::PaintCtx& ctx, tk::Rect bounds,
                                    bool hovered)
{
    if (index >= rows_.size())
    {
        return;
    }
    auto& row = rows_[index];
    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;

    if (row.kind == MediaGridRow::Kind::MonthHeader)
    {
        cv.fill_rect(bounds, pal.bg);
        if (!row.label_layout)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Small;
            st.halign = tk::TextHAlign::Leading;
            row.label_layout = ctx.factory.build_text(row.month_label, st);
        }
        if (row.label_layout)
        {
            cv.draw_text(
                *row.label_layout,
                {bounds.x + kPadX, bounds.y + (bounds.h - row.label_layout->measure().h) * 0.5f},
                pal.text_muted);
        }
        return;
    }

    // MediaStrip — a row-level hover tint (not per-cell; see MediaGridList's
    // doc comment on the simplified click/press model).
    cv.fill_rect(bounds, hovered ? pal.subtle_hover : pal.bg);
    if (hovered)
    {
        tk::paint_hc_hover_outline(cv, ctx.theme, bounds);
    }
    for (std::size_t i = 0; i < row.items.size(); ++i)
    {
        const float cx = bounds.x + kPadX + static_cast<float>(i) * (kCellSize + kCellSpacing);
        const tk::Rect cell{cx, bounds.y, kCellSize, kCellSize};
        paint_cell_(ctx, cell, row.items[i]);
    }
}

void RoomMediaView::paint_cell_(tk::PaintCtx& ctx, tk::Rect cell, const MessageRowData& item)
{
    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;

    tk::ClipScope clip(cv, cell);
    cv.fill_rect(cell, pal.subtle_hover);

    if (item_hidden_(item))
    {
        if (!hidden_label_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Small;
            st.halign = tk::TextHAlign::Center;
            st.wrap = true;
            st.max_width = cell.w - 8.0f;
            hidden_label_ = ctx.factory.build_text(tk::tr("Click to show"), st);
        }
        if (hidden_label_)
        {
            cv.draw_text(*hidden_label_,
                         {cell.x + 4.0f, cell.y + (cell.h - hidden_label_->measure().h) * 0.5f},
                         pal.text_muted);
        }
        return;
    }

    const std::string key = item.thumbnail
                                ? item.thumbnail->fetch_token()
                                : (item.source ? item.source->fetch_token() : std::string{});
    const tk::Image* img = (image_provider_ && !key.empty()) ? image_provider_(key) : nullptr;
    if (img && img->width() > 0 && img->height() > 0)
    {
        const tk::Size fitted = fit_media(static_cast<float>(img->width()),
                                          static_cast<float>(img->height()), cell.w, cell.h);
        const tk::Rect dst{cell.x + (cell.w - fitted.w) * 0.5f, cell.y + (cell.h - fitted.h) * 0.5f,
                           fitted.w, fitted.h};
        cv.draw_image(*img, dst);
    }

    if (item.kind == MessageRowData::Kind::Video)
    {
        if (!video_badge_glyph_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Title;
            video_badge_glyph_ = ctx.factory.build_text("\xE2\x96\xB6", st); // ▶
        }
        if (video_badge_glyph_)
        {
            const tk::Size sz = video_badge_glyph_->measure();
            const tk::Rect badge{cell.x + (cell.w - sz.w) * 0.5f - 8.0f,
                                 cell.y + (cell.h - sz.h) * 0.5f - 4.0f, sz.w + 16.0f, sz.h + 8.0f};
            cv.fill_rounded_rect(badge, 6.0f, tk::Color::rgba(0, 0, 0, 140));
            cv.draw_text(*video_badge_glyph_,
                         {cell.x + (cell.w - sz.w) * 0.5f, cell.y + (cell.h - sz.h) * 0.5f},
                         tk::Color::rgba(255, 255, 255, 255));
        }
    }
}

} // namespace tesseract::views
