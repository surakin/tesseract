#include "ImagePackEditorView.h"

#include "icons.h"
#include "tk/i18n.h"
#include "tk/theme.h"

#include <algorithm>

namespace tesseract::views
{

namespace
{
constexpr tesseract::PackUsage kUsageSlots[3] = {
    tesseract::PackUsage::Any, tesseract::PackUsage::Emoticon, tesseract::PackUsage::Sticker};
} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  ImagePackSectionList
// ─────────────────────────────────────────────────────────────────────────

ImagePackSectionList::ImagePackSectionList() = default;

void ImagePackSectionList::set_packs(const std::vector<StagedPack>* packs)
{
    packs_ = packs;
    refresh();
}

void ImagePackSectionList::set_active_pack_index(std::optional<std::size_t> idx)
{
    active_pack_index_ = idx;
}

void ImagePackSectionList::set_editing(
    std::optional<std::pair<std::size_t, std::size_t>> pack_and_tile)
{
    editing_ = pack_and_tile;
}

void ImagePackSectionList::set_editing_name(std::optional<std::size_t> pack_idx)
{
    editing_name_ = pack_idx;
}

void ImagePackSectionList::scroll_to_tile(std::size_t pack_idx, std::size_t tile_idx)
{
    const auto layout = compute_layout_(bounds_.w);
    if (bounds_.h <= 0.0f || pack_idx >= layout.size() || tile_idx >= layout[pack_idx].tiles.size())
    {
        return;
    }
    const tk::Rect& r = layout[pack_idx].tiles[tile_idx];
    scroll_y_ =
        std::clamp(scroll_y_, r.bottom() - bounds_.h, std::max(r.y, r.bottom() - bounds_.h));
    clamp_scroll();
}

void ImagePackSectionList::refresh()
{
    clamp_scroll();
}

std::vector<ImagePackSectionList::SectionLayout>
ImagePackSectionList::compute_layout_(float width) const
{
    std::vector<SectionLayout> out;
    if (!packs_)
    {
        return out;
    }

    float y = 0.0f;
    out.reserve(packs_->size());
    for (const auto& pack : *packs_)
    {
        SectionLayout sec;
        sec.top = y;
        sec.header_rect = {0.0f, y, width, kHeaderH};

        float x = width - kHeaderPadX;
        const float chip_d = kHeaderRemoveR * 2.0f;
        x -= chip_d;
        sec.remove_chip_rect = {x, y + (kHeaderH - chip_d) * 0.5f, chip_d, chip_d};
        for (int seg = 2; seg >= 0; --seg)
        {
            x -= kUsageSegGap + kUsageSegW;
            sec.usage_rect[seg] = {x, y + (kHeaderH - kUsageSegH) * 0.5f, kUsageSegW, kUsageSegH};
        }
        const float name_left = kActiveBarW + kHeaderPadX;
        sec.name_rect = {name_left, y, std::max(0.0f, x - kUsageSegGap - name_left), kHeaderH};

        y += kHeaderH;

        sec.tiles = layout_tile_row_(width, pack.images.size() + 1, y);
        const float grid_bottom = sec.tiles.back().y + kTileSize + kTilePad;
        y = grid_bottom + kSectionGap;

        sec.height = y - sec.top;
        out.push_back(std::move(sec));
    }
    return out;
}

float ImagePackSectionList::content_height() const
{
    const auto layout = compute_layout_(bounds_.w);
    if (layout.empty())
    {
        return 0.0f;
    }
    return layout.back().top + layout.back().height;
}

tk::Rect ImagePackSectionList::label_rect_at(std::size_t pack_idx, std::size_t tile_idx) const
{
    if (!packs_ || pack_idx >= packs_->size())
    {
        return {};
    }
    if (tile_idx >= (*packs_)[pack_idx].images.size())
    {
        return {};
    }
    const auto layout = compute_layout_(bounds_.w);
    if (pack_idx >= layout.size())
    {
        return {};
    }
    const auto& sec = layout[pack_idx];
    if (tile_idx >= sec.tiles.size())
    {
        return {};
    }
    const auto& r = sec.tiles[tile_idx];
    const tk::Rect world{bounds_.x + r.x, bounds_.y - scroll_y_ + r.y + kImageH, r.w, kLabelH};
    if (world.bottom() <= bounds_.y || world.y >= bounds_.y + bounds_.h)
    {
        return {}; // scrolled out of the viewport
    }
    return world;
}

tk::Rect ImagePackSectionList::name_rect_at(std::size_t pack_idx) const
{
    if (!packs_ || pack_idx >= packs_->size())
    {
        return {};
    }
    const auto layout = compute_layout_(bounds_.w);
    if (pack_idx >= layout.size())
    {
        return {};
    }
    const auto& sec = layout[pack_idx];
    const tk::Rect world{bounds_.x + sec.name_rect.x, bounds_.y - scroll_y_ + sec.name_rect.y,
                         sec.name_rect.w, sec.name_rect.h};
    if (world.bottom() <= bounds_.y || world.y >= bounds_.y + bounds_.h)
    {
        return {}; // scrolled out of the viewport
    }
    return world;
}

tk::Rect ImagePackSectionList::to_world_(const tk::Rect& r) const
{
    return {bounds_.x + r.x, bounds_.y - scroll_y_ + r.y, r.w, r.h};
}

std::size_t ImagePackSectionList::access_row_count() const
{
    access_rows_.clear();
    if (!packs_)
    {
        return 0;
    }
    static const char* const kUsageNames[3] = {tk::N_("Any"), tk::N_("Emoji"), tk::N_("Sticker")};
    auto* self = const_cast<ImagePackSectionList*>(this);
    const auto layout = compute_layout_(bounds_.w);
    for (std::size_t i = 0; i < packs_->size() && i < layout.size(); ++i)
    {
        const StagedPack& pack = (*packs_)[i];
        const SectionLayout& sec = layout[i];
        const std::string name =
            pack.display_name.empty() ? tk::tr("Unnamed pack") : pack.display_name;

        AccessRow header;
        header.name = tk::trf(tk::tr("Pack: {0}"), {name});
        header.rect = to_world_(sec.header_rect);
        header.state.selected = active_pack_index_ && *active_pack_index_ == i;
        header.activate = [self, i]
        {
            if (self->on_pack_header_clicked)
            {
                self->on_pack_header_clicked(i);
            }
        };
        access_rows_.push_back(std::move(header));

        if (can_edit_)
        {
            access_rows_.push_back({tk::Role::Button,
                                    tk::trf(tk::tr("Rename {0}"), {name}),
                                    to_world_(sec.name_rect),
                                    {},
                                    [self, i]
                                    {
                                        if (self->on_pack_name_clicked)
                                        {
                                            self->on_pack_name_clicked(i);
                                        }
                                    }});
            for (int seg = 0; seg < 3; ++seg)
            {
                AccessRow usage{tk::Role::RadioButton,
                                tk::tr(kUsageNames[seg]),
                                to_world_(sec.usage_rect[seg]),
                                {},
                                {}};
                usage.state.checked = pack.usage == kUsageSlots[seg];
                const tesseract::PackUsage u = kUsageSlots[seg];
                usage.activate = [self, i, u]
                {
                    if (self->on_pack_usage_changed)
                    {
                        self->on_pack_usage_changed(i, u);
                    }
                };
                access_rows_.push_back(std::move(usage));
            }
            access_rows_.push_back({tk::Role::Button,
                                    tk::trf(tk::tr("Remove pack {0}"), {name}),
                                    to_world_(sec.remove_chip_rect),
                                    {},
                                    [self, i]
                                    {
                                        if (self->on_pack_remove_requested)
                                        {
                                            self->on_pack_remove_requested(i);
                                        }
                                    }});
        }

        for (std::size_t t = 0; t < pack.images.size() && t < sec.tiles.size(); ++t)
        {
            const std::string sc = pack.images[t].shortcode.empty() ? tk::tr("(no shortcode)")
                                                                    : pack.images[t].shortcode;
            const tk::Rect tile = to_world_(sec.tiles[t]);
            if (!can_edit_)
            {
                access_rows_.push_back({tk::Role::Image, sc, tile, {}, {}});
                continue;
            }
            access_rows_.push_back({tk::Role::Button,
                                    tk::trf(tk::tr("Edit shortcode {0}"), {sc}),
                                    tile,
                                    {},
                                    [self, i, t]
                                    {
                                        if (self->on_tile_shortcode_clicked)
                                        {
                                            self->on_tile_shortcode_clicked(i, t);
                                        }
                                    }});
            access_rows_.push_back({tk::Role::Button,
                                    tk::trf(tk::tr("Remove {0}"), {sc}),
                                    tile,
                                    {},
                                    [self, i, t]
                                    {
                                        if (self->on_tile_remove_requested)
                                        {
                                            self->on_tile_remove_requested(i, t);
                                        }
                                    }});
        }
    }
    return access_rows_.size();
}

tk::Role ImagePackSectionList::access_role_for_widget_row(std::size_t i) const
{
    return i < access_rows_.size() ? access_rows_[i].role : tk::Role::None;
}

std::string ImagePackSectionList::access_name_for_widget_row(std::size_t i) const
{
    return i < access_rows_.size() ? access_rows_[i].name : std::string();
}

tk::AccessState ImagePackSectionList::access_state_for_widget_row(std::size_t i) const
{
    return i < access_rows_.size() ? access_rows_[i].state : tk::AccessState{};
}

bool ImagePackSectionList::access_activate_widget_row(std::size_t i)
{
    if (i >= access_rows_.size() || !access_rows_[i].activate)
    {
        return false;
    }
    // Copy: the callback may mutate the packs and rebuild the rows.
    auto act = access_rows_[i].activate;
    act();
    return true;
}

tk::Rect ImagePackSectionList::access_rect_for_widget_row(std::size_t i) const
{
    return i < access_rows_.size() ? access_rows_[i].rect : tk::Rect{};
}

std::optional<std::size_t> ImagePackSectionList::pack_at(tk::Point world) const
{
    if (!packs_)
    {
        return std::nullopt;
    }
    const tk::Point local{world.x - bounds_.x, world.y - bounds_.y};
    if (local.x < 0 || local.x >= bounds_.w || local.y < 0 || local.y >= bounds_.h)
    {
        return std::nullopt;
    }
    const auto layout = compute_layout_(bounds_.w);
    const float y_content = local.y + scroll_y_;
    for (std::size_t i = 0; i < layout.size(); ++i)
    {
        const auto& sec = layout[i];
        if (y_content >= sec.top && y_content < sec.top + sec.height)
        {
            return i;
        }
    }
    return std::nullopt;
}

tk::Size ImagePackSectionList::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void ImagePackSectionList::arrange(tk::LayoutCtx&, tk::Rect bounds)
{
    bounds_ = bounds;
    clamp_scroll();
}

bool ImagePackSectionList::on_wheel(tk::Point /*local*/, float /*dx*/, float dy, bool is_touchpad)
{
    return on_wheel_scroll(dy, is_touchpad);
}

bool ImagePackSectionList::on_pointer_down(tk::Point local)
{
    if (scrollbar_on_pointer_down(local))
    {
        return true;
    }
    if (!packs_)
    {
        return false;
    }

    const auto layout = compute_layout_(bounds_.w);
    const float y_content = local.y + scroll_y_;

    for (std::size_t i = 0; i < layout.size(); ++i)
    {
        const auto& sec = layout[i];
        if (y_content < sec.top || y_content >= sec.top + sec.height)
        {
            continue;
        }

        if (can_edit_)
        {
            const auto& cr = sec.remove_chip_rect;
            const float ccx = cr.x + cr.w * 0.5f;
            const float ccy = cr.y + cr.h * 0.5f;
            const float dx = local.x - ccx;
            const float dy = y_content - ccy;
            if ((dx * dx + dy * dy) <= (kHeaderRemoveR * kHeaderRemoveR))
            {
                if (on_pack_remove_requested)
                {
                    on_pack_remove_requested(i);
                }
                return true;
            }
        }
        if (can_edit_)
        {
            for (int seg = 0; seg < 3; ++seg)
            {
                const auto& sr = sec.usage_rect[seg];
                if (local.x >= sr.x && local.x < sr.x + sr.w && y_content >= sr.y &&
                    y_content < sr.y + sr.h)
                {
                    if (on_pack_usage_changed)
                    {
                        on_pack_usage_changed(i, kUsageSlots[seg]);
                    }
                    return true;
                }
            }
        }
        if (can_edit_)
        {
            const auto& nr = sec.name_rect;
            if (local.x >= nr.x && local.x < nr.x + nr.w && y_content >= nr.y &&
                y_content < nr.y + nr.h)
            {
                if (on_pack_name_clicked)
                {
                    on_pack_name_clicked(i);
                }
                return true;
            }
        }
        // Clicking anywhere else in the header (including a disabled
        // remove chip/usage toggle/name label when !can_edit_) still
        // selects this pack as active — read-only rooms can still expand/
        // browse a pack, just not mutate it.
        if (y_content < sec.top + kHeaderH)
        {
            if (on_pack_header_clicked)
            {
                on_pack_header_clicked(i);
            }
            return true;
        }

        const auto& images = (*packs_)[i].images;
        for (std::size_t t = 0; t < sec.tiles.size(); ++t)
        {
            const auto& r = sec.tiles[t];
            if (local.x < r.x || local.x >= r.x + r.w || y_content < r.y || y_content >= r.y + r.h)
            {
                continue;
            }
            if (t >= images.size())
            {
                break; // hint tile — not interactive
            }

            if (can_edit_)
            {
                if (hit_remove_chip_(local, y_content, r))
                {
                    if (on_tile_remove_requested)
                    {
                        on_tile_remove_requested(i, t);
                    }
                    return true;
                }
                if (y_content >= r.y + kImageH && y_content < r.y + kImageH + kLabelH)
                {
                    if (on_tile_shortcode_clicked)
                    {
                        on_tile_shortcode_clicked(i, t);
                    }
                    return true;
                }
            }
            break; // clicked the thumbnail itself — no-op
        }
        break; // point was in this section but not on any interactive element
    }
    return false;
}

void ImagePackSectionList::on_pointer_drag(tk::Point local)
{
    scrollbar_on_pointer_drag(local);
}

void ImagePackSectionList::on_pointer_up(tk::Point /*local*/, bool /*inside_self*/)
{
    scrollbar_on_pointer_up();
}

bool ImagePackSectionList::on_pointer_move(tk::Point local)
{
    if (!packs_)
    {
        return false;
    }
    const auto layout = compute_layout_(bounds_.w);
    const float y_content = local.y + scroll_y_;

    std::optional<std::pair<std::size_t, std::size_t>> new_hovered_tile;
    std::optional<std::size_t> new_hovered_header_remove;

    for (std::size_t i = 0; i < layout.size(); ++i)
    {
        const auto& sec = layout[i];
        if (y_content < sec.top || y_content >= sec.top + sec.height)
        {
            continue;
        }

        const auto& cr = sec.remove_chip_rect;
        const float ccx = cr.x + cr.w * 0.5f;
        const float ccy = cr.y + cr.h * 0.5f;
        const float dx = local.x - ccx;
        const float dy = y_content - ccy;
        if ((dx * dx + dy * dy) <= (kHeaderRemoveR * kHeaderRemoveR))
        {
            new_hovered_header_remove = i;
        }

        const auto& images = (*packs_)[i].images;
        for (std::size_t t = 0; t < images.size(); ++t)
        {
            const auto& r = sec.tiles[t];
            if (local.x >= r.x && local.x < r.x + r.w && y_content >= r.y &&
                y_content < r.y + kImageH)
            {
                new_hovered_tile = {i, t};
                break;
            }
        }
        break;
    }

    const bool changed = (new_hovered_tile != hovered_tile_) ||
                         (new_hovered_header_remove != hovered_header_remove_);
    hovered_tile_ = new_hovered_tile;
    hovered_header_remove_ = new_hovered_header_remove;
    return changed;
}

void ImagePackSectionList::on_pointer_leave()
{
    hovered_tile_.reset();
    hovered_header_remove_.reset();
}

void ImagePackSectionList::paint_header_(tk::PaintCtx& ctx, std::size_t pack_idx,
                                         const SectionLayout& sec, tk::Point origin, bool active,
                                         bool hovered_remove) const
{
    const auto& pal = ctx.theme.palette;
    const tk::Rect hdr{origin.x + sec.header_rect.x, origin.y + sec.header_rect.y,
                       sec.header_rect.w, sec.header_rect.h};
    ctx.canvas.fill_rect(hdr, active ? pal.subtle_hover : pal.sidebar_bg);
    if (active)
    {
        ctx.canvas.fill_rect({hdr.x, hdr.y, kActiveBarW, hdr.h}, pal.accent);
    }

    const auto& pack = (*packs_)[pack_idx];
    const bool editing_name = editing_name_ && *editing_name_ == pack_idx;
    if (!editing_name)
    {
        tk::TextStyle st;
        // No valign: D2D centers within an unset max_height (8192px) box,
        // pushing the text off-screen; it is centered manually below.
        st.role = tk::FontRole::UiSemibold;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = sec.name_rect.w;
        const std::string name =
            pack.display_name.empty() ? tk::tr("Unnamed pack") : pack.display_name;
        auto lay = ctx.factory.build_text(name, st);
        if (lay)
        {
            const tk::Rect nr{origin.x + sec.name_rect.x, origin.y + sec.name_rect.y,
                              sec.name_rect.w, sec.name_rect.h};
            const tk::Size sz = lay->measure();
            ctx.canvas.draw_text(*lay, {nr.x, nr.y + (nr.h - sz.h) * 0.5f}, pal.text_primary);
        }
    }

    static const char* const kSegLabels[3] = {tk::N_("Any"), tk::N_("Emoji"), tk::N_("Sticker")};
    for (int seg = 0; seg < 3; ++seg)
    {
        const tk::Rect sr{origin.x + sec.usage_rect[seg].x, origin.y + sec.usage_rect[seg].y,
                          sec.usage_rect[seg].w, sec.usage_rect[seg].h};
        const bool selected = pack.usage == kUsageSlots[seg];
        ctx.canvas.fill_rounded_rect(sr, 4.0f, selected ? pal.accent : pal.subtle_hover);
        // No halign/valign here — this is centered manually below via the
        // measured size, same as the remove-chip glyphs. Qt's own halign
        // math (canvas_qpainter.cpp) treats an unset max_width as an 8192px
        // sentinel box, not "natural text width" — setting halign::Center
        // without a real max_width shoves the glyph thousands of pixels off
        // to the side instead of leaving it in place.
        tk::TextStyle segst;
        segst.role = tk::FontRole::Small;
        auto seglay = ctx.factory.build_text(tk::tr(kSegLabels[seg]), segst);
        if (seglay)
        {
            const tk::Size sz = seglay->measure();
            ctx.canvas.draw_text(*seglay,
                                 {sr.x + (sr.w - sz.w) * 0.5f, sr.y + (sr.h - sz.h) * 0.5f},
                                 selected ? pal.text_on_accent : pal.text_secondary);
        }
    }

    // Remove chip — always visible when editable (a persistent header row,
    // unlike a tile in a dense grid, has no natural hover-to-discover
    // expectation). Hidden entirely without permission, same idiom as
    // RoomGeneralSection's fields collapsing to static/non-editable.
    if (can_edit_)
    {
        const tk::Rect cr{origin.x + sec.remove_chip_rect.x, origin.y + sec.remove_chip_rect.y,
                          sec.remove_chip_rect.w, sec.remove_chip_rect.h};
        ctx.canvas.fill_rounded_rect(cr, kHeaderRemoveR,
                                     hovered_remove ? pal.destructive_hover
                                                    : tk::Color::rgba(40, 40, 40, 220));
        header_remove_icon_.draw(ctx.canvas, ctx.factory, kCloseSvg, cr, 14.0f,
                                 tk::Color::rgb(0xffffff));
    }

    ctx.canvas.fill_rect({hdr.x, hdr.bottom() - 1.0f, hdr.w, 1.0f}, pal.separator);
}

void ImagePackSectionList::paint(tk::PaintCtx& ctx)
{
    ctx.canvas.fill_rect(bounds_, ctx.theme.palette.bg);
    step_kinetic();
    if (!packs_ || packs_->empty())
    {
        return;
    }

    const auto layout = compute_layout_(bounds_.w);
    {
        tk::ClipScope clip(ctx.canvas, bounds_);
        const tk::Point origin{bounds_.x, bounds_.y - scroll_y_};

        for (std::size_t i = 0; i < layout.size(); ++i)
        {
            const auto& sec = layout[i];
            if (origin.y + sec.top + sec.height <= bounds_.y ||
                origin.y + sec.top >= bounds_.y + bounds_.h)
            {
                continue;
            }

            const bool active = active_pack_index_ && *active_pack_index_ == i;
            const bool hdr_remove_hovered = hovered_header_remove_ && *hovered_header_remove_ == i;
            paint_header_(ctx, i, sec, origin, active, hdr_remove_hovered);

            if (native_drag_hover_pack_ && *native_drag_hover_pack_ == i)
            {
                tk::paint_native_drag_hover_highlight(
                    ctx, {origin.x, origin.y + sec.top, bounds_.w, sec.height});
            }

            const auto& images = (*packs_)[i].images;
            for (std::size_t t = 0; t < sec.tiles.size(); ++t)
            {
                const float tile_top = origin.y + sec.tiles[t].y;
                // Each tile asks for its image and shapes its label.
                if (tile_top + sec.tiles[t].h <= bounds_.y || tile_top >= bounds_.y + bounds_.h)
                {
                    continue;
                }
                if (t < images.size())
                {
                    const bool hovered = can_edit_ && hovered_tile_ && hovered_tile_->first == i &&
                                         hovered_tile_->second == t;
                    const bool is_editing =
                        editing_ && editing_->first == i && editing_->second == t;
                    paint_tile_shared_(ctx, images[t], sec.tiles[t], origin, hovered, is_editing);
                }
                else
                {
                    paint_hint_tile_shared_(ctx, sec.tiles[t], origin);
                }
            }
        }
    }
    paint_scrollbar(ctx);
}

// ─────────────────────────────────────────────────────────────────────────
//  ImagePackEditorView
// ─────────────────────────────────────────────────────────────────────────

ImagePackEditorView::ImagePackEditorView()
{
    if (host())
    {
        auto new_pack = tk::create_widget<tk::TextField>(this, kRowH);
        new_pack->set_placeholder(tk::tr("Pack name"));
        new_pack->set_accessible_name(tk::tr("New pack name"));
        new_pack->set_visible(false);
        new_pack->set_on_changed(
            [this](const std::string& t)
            {
                set_new_pack_name_text(t);
            });
        new_pack_name_field_ = add_child(std::move(new_pack));

        auto shortcode = tk::create_widget<tk::TextField>(this, kRowH);
        shortcode->set_compact(true);
        shortcode->set_role(tk::FontRole::Small);
        shortcode->set_accessible_name(tk::tr("Shortcode"));
        shortcode->set_visible(false);
        shortcode->set_on_changed(
            [this](const std::string& t)
            {
                set_editing_shortcode_text(t);
            });
        shortcode->set_on_submit(
            [this]()
            {
                commit_editing_shortcode();
            });
        // Leaving the field keeps what was typed (clicking Save is one way
        // out of it); only Escape drops it.
        shortcode->set_on_focus_changed(
            [this](bool focused)
            {
                if (!focused)
                {
                    commit_editing_shortcode();
                }
            });
        shortcode->push_popup_nav(
            [this](tk::NavKey k)
            {
                if (k != tk::NavKey::Escape)
                {
                    return false;
                }
                cancel_editing_shortcode();
                return true;
            });
        shortcode_field_ = add_child(std::move(shortcode));

        auto pack_name = tk::create_widget<tk::TextField>(this, kRowH);
        pack_name->set_compact(true);
        pack_name->set_role(tk::FontRole::UiSemibold);
        pack_name->set_accessible_name(tk::tr("Pack name"));
        pack_name->set_visible(false);
        pack_name->set_on_changed(
            [this](const std::string& t)
            {
                set_editing_pack_name_text(t);
            });
        pack_name->set_on_submit(
            [this]()
            {
                commit_editing_pack_name();
            });
        pack_name->set_on_focus_changed(
            [this](bool focused)
            {
                if (!focused)
                {
                    commit_editing_pack_name();
                }
            });
        pack_name_field_ = add_child(std::move(pack_name));

        auto paste_catcher = tk::create_widget<tk::TextArea>(this, 1.0f);
        paste_catcher->set_visible(false);
        paste_catcher->set_on_image_paste(
            [this](std::vector<std::uint8_t> bytes, std::string mime)
            {
                add_pending_image_to_active(std::move(bytes), std::move(mime));
            });
        paste_catcher_ = add_child(std::move(paste_catcher));
    }

    auto list = std::make_unique<ImagePackSectionList>();
    list_ = add_child(std::move(list));
    list_->set_packs(&packs_);
    list_->on_pack_header_clicked = [this](std::size_t idx)
    {
        select_active_pack_(idx);
    };
    list_->on_pack_name_clicked = [this](std::size_t idx)
    {
        begin_editing_pack_name_(idx);
    };
    list_->on_pack_usage_changed = [this](std::size_t idx, tesseract::PackUsage u)
    {
        if (idx < packs_.size())
        {
            packs_[idx].usage = u;
            dirty_ = true;
        }
    };
    list_->on_pack_remove_requested = [this](std::size_t idx)
    {
        remove_pack_(idx);
    };
    list_->on_tile_remove_requested = [this](std::size_t p, std::size_t t)
    {
        remove_tile_(p, t);
    };
    list_->on_tile_shortcode_clicked = [this](std::size_t p, std::size_t t)
    {
        begin_editing_shortcode_(p, t);
    };

    create_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Create"), std::function<void()>{}, tk::Button::Variant::Subtle));
    create_btn_->set_on_click(
        [this]()
        {
            if (!committing_ && can_edit_)
            {
                create_pack_();
            }
        });

    // Closed-by-default; same idiom as RoomSettingsView/RoomInfoPanel.
    set_visible(false);
}

ImagePackEditorView::~ImagePackEditorView() = default;

void ImagePackEditorView::open(std::string room_id)
{
    room_id_ = std::move(room_id);
    open_ = true;
    committing_ = false;
    dirty_ = false;
    // Placeholder — the host calls set_field_permissions() right after
    // open() with the real cached value, same as every other tab's
    // permission gate (see RoomSettingsView::open()'s general_/security_/
    // permissions_->set_field_permissions(false, ...) placeholders).
    can_edit_ = false;
    packs_.clear();
    removed_state_keys_.clear();
    active_pack_index_.reset();
    next_local_id_ = 0;
    new_pack_name_draft_.clear();
    if (new_pack_name_field_)
    {
        new_pack_name_field_->set_text("");
    }
    editing_.reset();
    editing_pack_name_.reset();

    list_->set_active_pack_index(std::nullopt);
    list_->set_can_edit(false);
    list_->set_editing(std::nullopt);
    list_->set_editing_name(std::nullopt);
    list_->refresh();

    create_btn_->set_enabled(false);

    set_visible(true);
    layout_changed_();
}

void ImagePackEditorView::close()
{
    if (!open_)
    {
        return;
    }
    open_ = false;
    editing_.reset();
    editing_pack_name_.reset();
    list_->set_editing(std::nullopt);
    list_->set_editing_name(std::nullopt);
    set_visible(false);
    layout_changed_();
}

void ImagePackEditorView::set_available_packs(std::vector<tesseract::ImagePack> packs)
{
    if (!open_)
    {
        return;
    }
    // As UserPackEditor::set_images(): staged changes outlive a pack update.
    if (dirty_ || committing_)
    {
        return;
    }
    dirty_ = false;
    packs_.clear();
    packs_.reserve(packs.size());
    for (auto& p : packs)
    {
        StagedPack sp;
        sp.is_new = false;
        sp.pack_id = p.id;
        sp.state_key = p.source_state_key;
        sp.display_name = p.display_name;
        sp.usage = p.usage;
        packs_.push_back(std::move(sp));
    }
    seeded_ = packs_;
    removed_state_keys_.clear();
    active_pack_index_ = packs_.empty() ? std::nullopt : std::optional<std::size_t>(0);
    editing_.reset();
    list_->set_active_pack_index(active_pack_index_);
    list_->set_editing(std::nullopt);
    list_->refresh();
    layout_changed_();

    if (on_pack_images_needed)
    {
        for (const auto& p : packs_)
        {
            on_pack_images_needed(p.pack_id);
        }
    }
}

void ImagePackEditorView::set_pack_images(std::string pack_id,
                                          std::vector<tesseract::ImagePackImage> images)
{
    for (auto& p : packs_)
    {
        if (p.pack_id != pack_id)
        {
            continue;
        }
        p.images.clear();
        p.images.reserve(images.size());
        for (auto& img : images)
        {
            StagedPackImage s;
            s.shortcode = std::move(img.shortcode);
            s.existing_url = std::move(img.url);
            s.body = std::move(img.body);
            s.info_json = std::move(img.info_json);
            s.usage = img.usage;
            s.favorite = img.favorite;
            p.images.push_back(std::move(s));
        }
        p.images_loaded = true;
        for (auto& seeded : seeded_)
        {
            if (seeded.pack_id == pack_id)
            {
                seeded = p;
            }
        }
        list_->refresh();
        layout_changed_();
        return;
    }
}

void ImagePackEditorView::set_image_provider(ImagePackImageProvider p)
{
    list_->set_image_provider(std::move(p));
}

void ImagePackEditorView::on_theme_changed(const tk::Theme& t)
{
    if (new_pack_name_field_)
    {
        new_pack_name_field_->set_text_color(t.palette.text_primary);
    }
    if (shortcode_field_)
    {
        shortcode_field_->set_text_color(t.palette.text_primary);
    }
    if (pack_name_field_)
    {
        pack_name_field_->set_text_color(t.palette.text_primary);
    }
}

void ImagePackEditorView::set_visible(bool v)
{
    tk::Widget::set_visible(v);
    if (!v)
    {
        if (new_pack_name_field_)
        {
            new_pack_name_field_->set_visible(false);
        }
        if (shortcode_field_)
        {
            shortcode_field_->set_visible(false);
        }
        if (pack_name_field_)
        {
            pack_name_field_->set_visible(false);
        }
        if (paste_catcher_)
        {
            paste_catcher_->set_visible(false);
        }
    }
}

tk::Rect ImagePackEditorView::new_pack_name_field_rect() const
{
    if (!open_ || committing_ || !can_edit_)
    {
        return {};
    }
    return new_pack_name_field_rect_;
}

void ImagePackEditorView::set_new_pack_name_text(std::string text)
{
    new_pack_name_draft_ = std::move(text);
}

tk::Rect ImagePackEditorView::shortcode_edit_rect() const
{
    if (!open_ || !editing_ || committing_ || !can_edit_)
    {
        return {};
    }
    return list_->label_rect_at(editing_->first, editing_->second);
}

std::string ImagePackEditorView::shortcode_edit_initial_text() const
{
    if (!editing_)
    {
        return {};
    }
    const auto [p, t] = *editing_;
    if (p >= packs_.size() || t >= packs_[p].images.size())
    {
        return {};
    }
    return packs_[p].images[t].shortcode;
}

void ImagePackEditorView::set_editing_shortcode_text(std::string text)
{
    if (!editing_)
    {
        return;
    }
    const auto [p, t] = *editing_;
    if (p >= packs_.size() || t >= packs_[p].images.size())
    {
        return;
    }
    packs_[p].images[t].shortcode = std::move(text);
}

// The hidden paste target only takes focus when it appears, so hand focus back
// after naming something: the next paste must still arrive.
void ImagePackEditorView::refocus_paste_catcher_()
{
    if (paste_catcher_ && paste_catcher_->visible())
    {
        paste_catcher_->set_focused(true);
    }
}

void ImagePackEditorView::commit_editing_shortcode()
{
    if (!editing_)
    {
        return;
    }
    dirty_ = true;
    editing_.reset();
    list_->set_editing(std::nullopt);
    layout_changed_();
    refocus_paste_catcher_();
}

void ImagePackEditorView::cancel_editing_shortcode()
{
    if (!editing_)
    {
        return;
    }
    const auto [p, t] = *editing_;
    if (p < packs_.size() && t < packs_[p].images.size())
    {
        packs_[p].images[t].shortcode = editing_shortcode_original_;
    }
    editing_.reset();
    list_->set_editing(std::nullopt);
    layout_changed_();
    refocus_paste_catcher_();
}

void ImagePackEditorView::begin_editing_shortcode_(std::size_t pack_idx, std::size_t tile_idx)
{
    if (pack_idx >= packs_.size() || tile_idx >= packs_[pack_idx].images.size())
    {
        return;
    }
    editing_ = {pack_idx, tile_idx};
    // The name field must not end up off screen.
    list_->scroll_to_tile(pack_idx, tile_idx);
    editing_shortcode_original_ = packs_[pack_idx].images[tile_idx].shortcode;
    if (shortcode_field_)
    {
        // Host::request_focus() requires visible_in_tree(), and arrange()
        // (which would otherwise flip this) hasn't run yet this frame — show
        // it explicitly first so the focus request below doesn't silently
        // no-op. The subsequent arrange() pass (triggered by
        // layout_changed_() below) redundantly re-shows/repositions it,
        // which is harmless.
        shortcode_field_->set_visible(true);
        shortcode_field_->set_text(editing_shortcode_original_);
        shortcode_field_->set_focused(true);
    }
    list_->set_editing(editing_);
    layout_changed_();
}

tk::Rect ImagePackEditorView::pack_name_edit_rect() const
{
    if (!open_ || !editing_pack_name_ || committing_ || !can_edit_)
    {
        return {};
    }
    return list_->name_rect_at(*editing_pack_name_);
}

std::string ImagePackEditorView::pack_name_edit_initial_text() const
{
    if (!editing_pack_name_ || *editing_pack_name_ >= packs_.size())
    {
        return {};
    }
    return packs_[*editing_pack_name_].display_name;
}

void ImagePackEditorView::set_editing_pack_name_text(std::string text)
{
    if (!editing_pack_name_ || *editing_pack_name_ >= packs_.size())
    {
        return;
    }
    packs_[*editing_pack_name_].display_name = std::move(text);
}

void ImagePackEditorView::commit_editing_pack_name()
{
    if (!editing_pack_name_)
    {
        return;
    }
    dirty_ = true;
    editing_pack_name_.reset();
    list_->set_editing_name(std::nullopt);
    layout_changed_();
    refocus_paste_catcher_();
}

void ImagePackEditorView::begin_editing_pack_name_(std::size_t pack_idx)
{
    if (pack_idx >= packs_.size())
    {
        return;
    }
    select_active_pack_(pack_idx);
    editing_pack_name_ = pack_idx;
    if (pack_name_field_)
    {
        // See begin_editing_shortcode_()'s identical comment on why
        // set_visible(true) must happen before set_focused() here.
        pack_name_field_->set_visible(true);
        pack_name_field_->set_text(packs_[pack_idx].display_name);
        pack_name_field_->set_focused(true);
    }
    list_->set_editing_name(editing_pack_name_);
    layout_changed_();
}

void ImagePackEditorView::remove_tile_(std::size_t pack_idx, std::size_t tile_idx)
{
    if (pack_idx >= packs_.size() || tile_idx >= packs_[pack_idx].images.size() || !can_edit_)
    {
        return;
    }
    auto& images = packs_[pack_idx].images;
    images.erase(images.begin() + static_cast<std::ptrdiff_t>(tile_idx));
    dirty_ = true;

    if (editing_ && editing_->first == pack_idx)
    {
        if (editing_->second == tile_idx)
        {
            editing_.reset();
            list_->set_editing(std::nullopt);
        }
        else if (editing_->second > tile_idx)
        {
            editing_->second -= 1;
            list_->set_editing(editing_);
        }
    }
    list_->refresh();
    layout_changed_();
}

void ImagePackEditorView::select_active_pack_(std::size_t idx)
{
    if (idx >= packs_.size())
    {
        return;
    }
    active_pack_index_ = idx;
    list_->set_active_pack_index(active_pack_index_);
    layout_changed_();
}

void ImagePackEditorView::remove_pack_(std::size_t idx)
{
    if (idx >= packs_.size() || !can_edit_)
    {
        return;
    }
    if (!packs_[idx].is_new)
    {
        removed_state_keys_.push_back(packs_[idx].state_key);
    }
    packs_.erase(packs_.begin() + static_cast<std::ptrdiff_t>(idx));
    dirty_ = true;

    if (active_pack_index_)
    {
        if (*active_pack_index_ == idx)
        {
            active_pack_index_.reset();
        }
        else if (*active_pack_index_ > idx)
        {
            *active_pack_index_ -= 1;
        }
    }
    if (editing_)
    {
        if (editing_->first == idx)
        {
            editing_.reset();
        }
        else if (editing_->first > idx)
        {
            editing_->first -= 1;
        }
    }
    if (editing_pack_name_)
    {
        if (*editing_pack_name_ == idx)
        {
            editing_pack_name_.reset();
        }
        else if (*editing_pack_name_ > idx)
        {
            *editing_pack_name_ -= 1;
        }
    }
    list_->set_active_pack_index(active_pack_index_);
    list_->set_editing(editing_);
    list_->set_editing_name(editing_pack_name_);
    list_->refresh();
    layout_changed_();
}

void ImagePackEditorView::create_pack_()
{
    StagedPack p;
    p.is_new = true;
    p.display_name = new_pack_name_draft_.empty() ? tk::tr("Unnamed pack") : new_pack_name_draft_;
    p.usage = tesseract::PackUsage::Any;
    packs_.push_back(std::move(p));
    active_pack_index_ = packs_.size() - 1;
    new_pack_name_draft_.clear();
    if (new_pack_name_field_)
    {
        new_pack_name_field_->set_text("");
    }
    ++new_pack_name_reset_gen_;
    dirty_ = true;

    list_->set_active_pack_index(active_pack_index_);
    list_->refresh();
    layout_changed_();
}

void ImagePackEditorView::add_pending_image_to_pack_(std::size_t pack_idx,
                                                     std::vector<std::uint8_t> bytes,
                                                     std::string mime, std::string filename)
{
    if (pack_idx >= packs_.size() || !can_edit_)
    {
        return;
    }
    StagedPackImage img;
    img.local_id = ++next_local_id_;
    img.pending_bytes = std::move(bytes);
    img.pending_mime = std::move(mime);
    if (!filename.empty())
    {
        img.shortcode = dedupe_pack_shortcode(packs_[pack_idx].images,
                                              suggest_pack_shortcode_from_filename(filename));
    }
    packs_[pack_idx].images.push_back(std::move(img));
    const std::size_t new_tile_idx = packs_[pack_idx].images.size() - 1;
    dirty_ = true;
    list_->refresh();

    if (on_pending_image_added)
    {
        const auto& staged_img = packs_[pack_idx].images[new_tile_idx];
        on_pending_image_added(staged_img.local_id, staged_img.pending_bytes,
                               staged_img.pending_mime);
    }
    begin_editing_shortcode_(pack_idx, new_tile_idx);
}

void ImagePackEditorView::add_pending_image_to_active(std::vector<std::uint8_t> bytes,
                                                      std::string mime)
{
    if (!open_ || !active_pack_index_)
    {
        return;
    }
    add_pending_image_to_pack_(*active_pack_index_, std::move(bytes), std::move(mime), {});
}

void ImagePackEditorView::add_pending_image_at(tk::Point world, std::vector<std::uint8_t> bytes,
                                               std::string mime, std::string filename)
{
    if (!open_)
    {
        return;
    }
    auto idx = list_->pack_at(world);
    if (!idx)
    {
        idx = active_pack_index_;
    }
    if (!idx)
    {
        return;
    }
    add_pending_image_to_pack_(*idx, std::move(bytes), std::move(mime), std::move(filename));
}

bool ImagePackEditorView::on_file_drop(tk::Point local, tk::FileDropPayload& payload)
{
    if (!open_)
    {
        return false;
    }
    const tk::Point world{bounds_.x + local.x, bounds_.y + local.y};
    auto idx = list_->pack_at(world);
    if (!idx)
    {
        idx = active_pack_index_;
    }
    if (!idx)
    {
        return false;
    }
    add_pending_image_to_pack_(*idx, std::move(payload.bytes), std::move(payload.mime),
                               std::move(payload.filename));
    return true;
}

bool ImagePackEditorView::on_native_drag_hover(tk::Point local)
{
    if (!open_)
    {
        return false;
    }
    const tk::Point world{bounds_.x + local.x, bounds_.y + local.y};
    auto idx = list_->pack_at(world);
    if (!idx)
    {
        idx = active_pack_index_;
    }
    if (!idx)
    {
        return false;
    }
    list_->set_native_drag_hover_pack(idx);
    return true;
}

void ImagePackEditorView::on_native_drag_leave()
{
    list_->set_native_drag_hover_pack(std::nullopt);
}

void ImagePackEditorView::set_tile_preview(std::uint64_t local_id, std::shared_ptr<tk::Image> image)
{
    for (auto& pack : packs_)
    {
        for (auto& img : pack.images)
        {
            if (img.local_id == local_id)
            {
                img.local_preview = std::move(image);
                list_->refresh();
                return;
            }
        }
    }
}

tk::Rect ImagePackEditorView::list_rect() const
{
    if (!open_ || !list_)
    {
        return {};
    }
    return list_->bounds();
}

void ImagePackEditorView::set_committing(bool committing)
{
    committing_ = committing;
    create_btn_->set_enabled(!committing_ && can_edit_);
    layout_changed_();
}

void ImagePackEditorView::set_field_permissions(bool can_edit)
{
    can_edit_ = can_edit;
    create_btn_->set_enabled(can_edit_ && !committing_);
    list_->set_can_edit(can_edit_);
    list_->refresh();
    layout_changed_();
}

ImagePackEditorResult ImagePackEditorView::build_result() const
{
    ImagePackEditorResult result;
    result.room_id = room_id_;
    for (const auto& pack : packs_)
    {
        if (pack.is_new || (pack.images_loaded && pack_changed_(pack)))
        {
            result.packs.push_back(pack);
        }
    }
    result.removed_state_keys = removed_state_keys_;
    return result;
}

bool ImagePackEditorView::pack_changed_(const StagedPack& pack) const
{
    const auto same_image = [](const StagedPackImage& a, const StagedPackImage& b)
    {
        return a.shortcode == b.shortcode && a.existing_url == b.existing_url && a.body == b.body &&
               a.usage == b.usage && a.pending_bytes == b.pending_bytes;
    };
    for (const auto& was : seeded_)
    {
        if (was.pack_id == pack.pack_id)
        {
            return pack.display_name != was.display_name || pack.usage != was.usage ||
                   !std::equal(pack.images.begin(), pack.images.end(), was.images.begin(),
                               was.images.end(), same_image);
        }
    }
    return true;
}

void ImagePackEditorView::layout_changed_() const
{
    if (on_layout_changed)
    {
        on_layout_changed();
    }
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size ImagePackEditorView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void ImagePackEditorView::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    // Not tk::Widget::arrange(lc, bounds) — see RoomSettingsView::arrange's
    // identical fix: its default recursively arranges every child (list_
    // included) with `bounds` unchanged before this method's real layout
    // (below) corrects it, which permanently — and wrongly — clamped
    // list_'s scroll_y_ against that too-tall, un-inset first pass.
    bounds_ = bounds;

    float y = bounds.y + kPadY;
    y += kLabelH + kLabelGap;

    const float create_w = 88.0f;
    const float field_w = std::max(0.0f, bounds.w - 2.0f * kPadX - create_w - kBtnGap);
    new_pack_name_field_rect_ = {bounds.x + kPadX, y, field_w, kRowH};
    if (create_btn_)
    {
        create_btn_->arrange(lc, {bounds.x + kPadX + field_w + kBtnGap, y, create_w, kRowH});
    }
    y += kRowH + kPadY;

    // No footer of our own to carve out — RoomSettingsView's shared
    // Accept/Cancel footer now reserves that space, so the list gets the
    // entire remaining height.
    const float list_h = std::max(0.0f, bounds.y + bounds.h - y);
    if (list_)
    {
        list_->arrange(lc, {bounds.x, y, bounds.w, list_h});
    }

    // Position/show the 3 self-owned fields — gating mirrors
    // new_pack_name_field_rect()/shortcode_edit_rect()/pack_name_edit_rect()'s
    // existing conditions, plus visible_in_tree(): SideTabView::arrange()
    // re-arranges every tab's content on each relayout, not just the
    // selected one, so without this a field left over from the last time
    // this view was the active tab would reshow itself here regardless of
    // the tab-switch handler's set_visible(false) (visibility isn't
    // cascaded down from a hidden ancestor automatically). list_ must
    // already be arranged (above) for label_rect_at()/name_rect_at() to be
    // valid.
    const bool fields_enabled = open_ && !committing_ && can_edit_ && visible_in_tree();
    if (new_pack_name_field_)
    {
        new_pack_name_field_->set_visible(fields_enabled);
        if (fields_enabled)
        {
            new_pack_name_field_->arrange(lc, new_pack_name_field_rect_);
        }
    }
    if (shortcode_field_)
    {
        const bool show = fields_enabled && editing_.has_value();
        shortcode_field_->set_visible(show);
        if (show)
        {
            shortcode_field_->arrange(lc, list_->label_rect_at(editing_->first, editing_->second));
        }
    }
    if (pack_name_field_)
    {
        const bool show = fields_enabled && editing_pack_name_.has_value();
        pack_name_field_->set_visible(show);
        if (show)
        {
            pack_name_field_->arrange(lc, list_->name_rect_at(*editing_pack_name_));
        }
    }

    // Invisible paste-catcher, scoped to whenever this view is open —
    // deliberately NOT gated by can_edit_/committing_ like the fields above
    // (mirrors add_pending_image_to_active's own lack of a permission
    // check, and the shell-owned precedent this replaces). Focused only on
    // the hidden->visible transition (detected via the field's own current
    // visible() before this call) so a real click into another field isn't
    // stolen back on a later relayout.
    if (paste_catcher_)
    {
        const bool was_visible = paste_catcher_->visible();
        paste_catcher_->set_visible(open_);
        if (open_)
        {
            const tk::Rect gr = list_->bounds();
            paste_catcher_->arrange(lc, {gr.x, gr.y, 1.0f, 1.0f});
            if (!was_visible)
            {
                paste_catcher_->set_focused(true);
            }
        }
    }
}

void ImagePackEditorView::paint(tk::PaintCtx& ctx)
{
    if (!open_)
    {
        return;
    }

    // A wheel scroll on list_ only repaints (ScrollableBase::on_wheel_scroll
    // never triggers a relayout), so these fields' last-arranged bounds go
    // stale relative to list_'s live scroll_y_. Mirrors KnownPacksList::
    // paint's identical fix.
    tk::LayoutCtx lc{ctx.factory, ctx.theme};
    if (editing_ && shortcode_field_)
    {
        shortcode_field_->arrange(lc, list_->label_rect_at(editing_->first, editing_->second));
    }
    if (editing_pack_name_ && pack_name_field_)
    {
        pack_name_field_->arrange(lc, list_->name_rect_at(*editing_pack_name_));
    }

    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;
    cv.fill_rect(bounds_, pal.bg);

    if (!new_pack_label_layout_)
    {
        tk::TextStyle st;
        st.role = tk::FontRole::Caption;
        st.halign = tk::TextHAlign::Leading;
        new_pack_label_layout_ = ctx.factory.build_text(tk::tr("New pack name"), st);
    }
    if (new_pack_label_layout_)
    {
        cv.draw_text(*new_pack_label_layout_, {bounds_.x + kPadX, bounds_.y + kPadY},
                     pal.text_secondary);
    }

    cv.stroke_rounded_rect(new_pack_name_field_rect_, 4.0f, pal.border);
    if (new_pack_name_field_ && new_pack_name_field_->visible())
    {
        new_pack_name_field_->paint(ctx);
    }

    if (create_btn_ && create_btn_->visible())
    {
        create_btn_->paint(ctx);
    }

    if (list_ && list_->visible())
    {
        if (packs_.empty())
        {
            tk::TextStyle st;
            st.role = tk::FontRole::Small;
            st.halign = tk::TextHAlign::Leading;
            auto lay = ctx.factory.build_text(
                tk::tr("No image packs yet \xe2\x80\x94 create one above."), st);
            if (lay)
            {
                cv.draw_text(*lay, {list_->bounds().x + kPadX, list_->bounds().y + kPadY},
                             pal.text_muted);
            }
        }
        else
        {
            list_->paint(ctx);
        }
    }

    if (editing_ && shortcode_field_ && shortcode_field_->visible())
    {
        shortcode_field_->paint(ctx);
    }
    if (editing_pack_name_ && pack_name_field_ && pack_name_field_->visible())
    {
        pack_name_field_->paint(ctx);
    }
}

} // namespace tesseract::views
