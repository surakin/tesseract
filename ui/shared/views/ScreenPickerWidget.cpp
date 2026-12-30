#include "ScreenPickerWidget.h"
#include "tk/i18n.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace tesseract::views
{

namespace
{
constexpr float kPad = 24.0f;
constexpr float kHdrH = 48.0f;
constexpr float kTileW = 220.0f;
constexpr float kTileH = 140.0f;
constexpr float kScreenPickerGap = 16.0f;
constexpr float kScreenPickerBtnW = 100.0f;
constexpr float kScreenPickerBtnH = 36.0f;

constexpr tk::Color kBackdrop{0, 0, 0, 180};
constexpr tk::Color kCardBg{30, 30, 30, 245};
constexpr tk::Color kCardBd{80, 80, 80, 180};
constexpr tk::Color kTileNorm{50, 50, 50, 255};
constexpr tk::Color kTileHov{60, 80, 120, 255};
constexpr tk::Color kTileBdN{70, 70, 70, 255};
constexpr tk::Color kTileBdH{90, 130, 200, 255};
constexpr tk::Color kTextTitle{220, 220, 220, 255};
constexpr tk::Color kTextLabel{200, 200, 200, 255};

// The dialog is always dark; High Contrast uses the theme palette instead.
struct PickerColours
{
    tk::Color backdrop, card_bg, card_bd, tile_norm, tile_hov, tile_bd_n, tile_bd_h, text_title,
        text_label;
};

PickerColours picker_colours(const tk::Theme& theme)
{
    if (!theme.high_contrast)
    {
        return {kBackdrop, kCardBg,  kCardBd,    kTileNorm, kTileHov,
                kTileBdN,  kTileBdH, kTextTitle, kTextLabel};
    }
    const auto& p = theme.palette;
    return {p.bg,     p.chrome_bg, p.border,       p.bg,          p.bg,
            p.border, p.accent,    p.text_primary, p.text_primary};
}
} // namespace

ScreenPickerWidget::ScreenPickerWidget(std::vector<tk::ScreenSource> sources)
    : sources_(std::move(sources))
{
    auto btn = tk::create_widget<tk::Button>(this, tk::tr("Cancel"), std::function<void()>{},
                                             tk::Button::Variant::Subtle);
    cancel_btn_ = add_child(std::move(btn));
    // Move the callback to a local before invoking — the callback will call
    // unmount_screen_picker() which destroys `this`, so on_cancelled must not
    // be accessed after the call. std::exchange rather than std::move: a
    // moved-from std::function isn't guaranteed empty (libc++ keeps small
    // callables), and the callback must fire only once.
    cancel_btn_->set_on_click(
        [this]
        {
            auto cb = std::exchange(on_cancelled, nullptr);
            if (cb)
            {
                cb();
            }
        });
    tile_rects_.resize(sources_.size());
    thumbs_.resize(sources_.size());

    int screen_no = 0;
    for (std::size_t i = 0; i < sources_.size(); ++i)
    {
        auto* t = add_child(tk::create_widget<tk::KeyboardTarget>(this));
        // Monitors are numbered so several aren't all just "Screen"; the
        // platform's own monitor name, when it has one, goes in the
        // description.
        if (sources_[i].is_window)
        {
            t->set_accessible_name(sources_[i].display_name);
        }
        else
        {
            t->set_accessible_name(tk::trf(tk::tr("Screen {0}"), {std::to_string(++screen_no)}));
            t->set_accessible_description(sources_[i].display_name);
        }
        t->on_activate = [this, i]
        {
            // Same as a tile click: the callback unmounts (destroys) us.
            auto cb = std::exchange(on_source_selected, nullptr);
            if (cb)
            {
                cb(sources_[i].id);
            }
        };
        tile_targets_.push_back(t);
    }
}

ScreenPickerWidget::~ScreenPickerWidget()
{
    // Liveness token for the background thumbnail worker (see alive_token()):
    // any thumbnail that arrives after this point must be dropped.
    invalidate_weak_self();
}

void ScreenPickerWidget::set_thumbnail(std::size_t index, std::vector<std::uint8_t> rgba,
                                       std::uint32_t w, std::uint32_t h)
{
    if (index >= thumbs_.size())
    {
        return;
    }
    TileThumb& t = thumbs_[index];
    t.rgba = std::move(rgba);
    t.w = w;
    t.h = h;
    t.image.reset(); // rebuild lazily in paint()
    // Caller (ShellBase) triggers the repaint after this call, mirroring the
    // generic request_relayout_() hook used throughout that file.
}

tk::Size ScreenPickerWidget::measure(tk::LayoutCtx& ctx, tk::Size constraints)
{
    if (cancel_btn_)
    {
        cancel_btn_->measure(ctx, {kScreenPickerBtnW, kScreenPickerBtnH});
    }
    return constraints;
}

void ScreenPickerWidget::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;

    header_rect_ = tk::Rect{bounds.x + kPad, bounds.y + kPad, bounds.w - kPad * 2.0f, kHdrH};

    const int icols =
        std::max(1, static_cast<int>(std::floor((bounds.w - kPad * 2.0f + kScreenPickerGap) /
                                                (kTileW + kScreenPickerGap))));
    const float fcols = static_cast<float>(icols);
    const float grid_w = fcols * (kTileW + kScreenPickerGap) - kScreenPickerGap;
    const float grid_x = bounds.x + (bounds.w - grid_w) / 2.0f;
    const float grid_y = header_rect_.y + kHdrH + kScreenPickerGap;

    grid_rect_ = tk::Rect{grid_x, grid_y, grid_w,
                          bounds.h - (grid_y - bounds.y) - kScreenPickerBtnH - kPad * 2.0f};

    const int nrows =
        sources_.empty() ? 0 : (static_cast<int>(sources_.size()) + icols - 1) / icols;
    content_h_ = nrows > 0
                     ? static_cast<float>(nrows) * (kTileH + kScreenPickerGap) - kScreenPickerGap
                     : 0.0f;
    clamp_scroll();

    for (std::size_t i = 0; i < sources_.size(); ++i)
    {
        const float col = static_cast<float>(static_cast<int>(i) % icols);
        const float row = static_cast<float>(static_cast<int>(i) / icols);
        tile_rects_[i] = tk::Rect{grid_x + col * (kTileW + kScreenPickerGap),
                                  grid_y + row * (kTileH + kScreenPickerGap), kTileW, kTileH};
    }

    if (cancel_btn_)
    {
        cancel_btn_->arrange(ctx, tk::Rect{bounds.x + bounds.w - kPad - kScreenPickerBtnW,
                                           bounds.y + bounds.h - kPad - kScreenPickerBtnH,
                                           kScreenPickerBtnW, kScreenPickerBtnH});
    }
}

void ScreenPickerWidget::paint_before_children(tk::PaintCtx& ctx)
{
    const tk::Rect& b = bounds_;

    step_kinetic();

    const PickerColours col = picker_colours(ctx.theme);
    ctx.canvas.fill_rect(b, col.backdrop);

    const tk::Rect card{b.x + kPad, b.y + kPad, b.w - kPad * 2.0f, b.h - kPad * 2.0f};
    ctx.canvas.fill_rect(card, col.card_bg);
    ctx.canvas.stroke_rect(card, col.card_bd, 1.0f);

    if (layout_factory_ != &ctx.factory)
    {
        layout_factory_ = &ctx.factory;
        title_layout_.reset();
        for (auto& t : thumbs_)
        {
            t.label.reset();
        }
    }

    {
        tk::TextStyle ts{};
        ts.role = tk::FontRole::SenderName;
        if (!title_layout_)
        {
            title_layout_ = ctx.factory.build_text(tk::tr("Select what to share"), ts);
        }
        if (auto* layout = title_layout_.get())
        {
            const tk::Size sz = layout->measure();
            const float ty = header_rect_.y + (header_rect_.h - sz.h) * 0.5f;
            ctx.canvas.draw_text(*layout, {header_rect_.x, ty}, col.text_title);
        }
    }

    // Factory changed (e.g. surface recreated) — drop cached images so they
    // get rebuilt against the new factory below, mirroring QRGrantView.
    if (image_factory_ != &ctx.factory)
    {
        image_factory_ = &ctx.factory;
        for (auto& t : thumbs_)
        {
            t.image.reset();
        }
    }

    {
        tk::ClipScope clip(ctx.canvas, grid_rect_);

        for (std::size_t i = 0; i < sources_.size(); ++i)
        {
            // Apply scroll offset to the stored (unscrolled) tile position.
            tk::Rect r = tile_rects_[i];
            r.y -= scroll_y_;
            if (i < tile_targets_.size())
            {
                tile_targets_[i]->set_target_rect(r);
            }

            // Skip tiles entirely outside the viewport.
            if (r.y + r.h <= grid_rect_.y || r.y >= grid_rect_.y + grid_rect_.h)
            {
                continue;
            }

            const bool hov = std::cmp_equal(i, hovered_idx_);

            ctx.canvas.fill_rect(r, hov ? col.tile_hov : col.tile_norm);

            TileThumb& thumb = thumbs_[i];
            if (thumb.w > 0 && thumb.h > 0)
            {
                if (!thumb.image && !thumb.rgba.empty())
                {
                    thumb.image = ctx.factory.create_image_rgba(
                        thumb.rgba.data(), static_cast<int>(thumb.w), static_cast<int>(thumb.h));
                }
                if (thumb.image)
                {
                    // Centre-fit preserving aspect ratio, same math as CameraWidget's preview.
                    const float img_w = static_cast<float>(thumb.w);
                    const float img_h = static_cast<float>(thumb.h);
                    const float scale = std::min(r.w / img_w, r.h / img_h);
                    const float dw = img_w * scale;
                    const float dh = img_h * scale;
                    const tk::Rect fit{r.x + (r.w - dw) * 0.5f, r.y + (r.h - dh) * 0.5f, dw, dh};
                    ctx.canvas.draw_image(*thumb.image, fit);
                }
            }

            ctx.canvas.stroke_rect(r, hov ? col.tile_bd_h : col.tile_bd_n,
                                   ctx.theme.high_contrast && hov ? 3.0f : 1.5f);

            if (!thumb.label || thumb.label_w != r.w)
            {
                // Numbered like the accessible names, so monitors can be told
                // apart.
                std::string label = sources_[i].display_name;
                if (!sources_[i].is_window)
                {
                    int number = 1;
                    for (std::size_t k = 0; k < i; ++k)
                    {
                        number += sources_[k].is_window ? 0 : 1;
                    }
                    label = tk::trf(tk::tr("Screen {0}"), {std::to_string(number)});
                }
                tk::TextStyle ts{};
                ts.role = tk::FontRole::Body;
                ts.trim = tk::TextTrim::Ellipsis;
                ts.max_width = r.w - 16.0f;
                thumb.label = ctx.factory.build_text(label, ts);
                thumb.label_w = r.w;
            }
            if (auto* lbl = thumb.label.get())
            {
                const tk::Size sz = lbl->measure();
                const tk::Point lp{r.x + 8.0f, r.y + r.h - sz.h - 8.0f};
                if (ctx.theme.high_contrast)
                {
                    // The label sits over the thumbnail: give it a solid plate.
                    ctx.canvas.fill_rect({lp.x - 4.0f, lp.y - 2.0f, sz.w + 8.0f, sz.h + 4.0f},
                                         ctx.theme.palette.bg);
                }
                ctx.canvas.draw_text(*lbl, lp, col.text_label);
            }
        }
    }
    paint_scrollbar(ctx);
}

bool ScreenPickerWidget::on_pointer_down(tk::Point local)
{
    // Scrollbar thumb wins over any tile beneath it.
    if (scrollbar_on_pointer_down(local))
    {
        return true;
    }

    pressed_tile_idx_ = tile_at_(local);
    // Always claim capture (return true), including clicks outside any tile,
    // so this modal eats every click and nothing falls through to whatever is
    // behind it. The actual selection fires on pointer-up (below) since the
    // host clears pressed_widget_ before that call, making it safe for the
    // callback to destroy this widget (same idiom as Button::on_pointer_up).
    return true;
}

int ScreenPickerWidget::tile_at_(tk::Point local) const
{
    const tk::Point world{bounds_.x + local.x, bounds_.y + local.y};
    for (std::size_t i = 0; i < tile_rects_.size(); ++i)
    {
        const tk::Rect& r = tile_rects_[i];
        const float vy = r.y - scroll_y_; // visual (scrolled) top
        // Ignore tiles scrolled outside the grid viewport.
        if (vy + r.h <= grid_rect_.y || vy >= grid_rect_.y + grid_rect_.h)
        {
            continue;
        }
        if (world.x >= r.x && world.x < r.x + r.w && world.y >= vy && world.y < vy + r.h)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool ScreenPickerWidget::on_pointer_move(tk::Point local)
{
    const int idx = tile_at_(local);
    if (idx == hovered_idx_)
    {
        return false;
    }
    hovered_idx_ = idx;
    return true;
}

void ScreenPickerWidget::on_pointer_leave()
{
    hovered_idx_ = -1;
}

bool ScreenPickerWidget::on_wheel(tk::Point /*local*/, float /*dx*/, float dy, bool is_touchpad)
{
    on_wheel_scroll(dy, is_touchpad);
    // Return true regardless of whether scroll changed: this modal always
    // consumes wheel events so they don't fall through to the room view below.
    return true;
}

void ScreenPickerWidget::on_pointer_drag(tk::Point local)
{
    scrollbar_on_pointer_drag(local);
    // Host always calls request_repaint() after on_pointer_drag.
}

void ScreenPickerWidget::on_pointer_up(tk::Point /*local*/, bool inside_self)
{
    if (scrollbar_on_pointer_up())
    {
        return;
    }
    const int idx = pressed_tile_idx_;
    pressed_tile_idx_ = -1;
    if (idx < 0 || !inside_self)
    {
        return;
    }
    // Move to a local before calling — unmount_screen_picker() will destroy
    // `this` (and on_source_selected with it) during the call.
    auto cb = std::exchange(on_source_selected, nullptr);
    if (cb)
    {
        cb(sources_[static_cast<std::size_t>(idx)].id);
    }
}

} // namespace tesseract::views
