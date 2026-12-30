#include "MediaOverlayBase.h"
#include "icons.h"

#include "tk/host.h"
#include "tk/i18n.h"
#include "tk/svg.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>

namespace tesseract::views
{

static constexpr float kCloseBtnS = 36.0f;             // close / save button square size
static constexpr float kMediaOverlayBtnIconPx = 20.0f; // logical icon size inside a button

// Full-screen chrome auto-hides after this long without pointer activity.
static constexpr auto kChromeHideAfter = std::chrono::milliseconds(2500);

// Fixed, backdrop-tuned fill states for the chrome buttons — the scrim is
// always near-black regardless of the app's light/dark theme, so these
// bypass tk::Button's default theme-driven fill (see Button::FillOverride).
static constexpr tk::Color kDarkPillFillRest = tk::Color::rgba(0, 0, 0, 160);
static constexpr tk::Color kDarkPillFillHover = tk::Color::rgba(60, 60, 60, 185);
static constexpr tk::Color kDarkPillFillPressed = tk::Color::rgba(95, 95, 95, 200);

// ── construction ─────────────────────────────────────────────────────────

void MediaOverlayBase::add_tooltip_(tk::Button* b)
{
    b->set_on_hover_enter(
        [this, b]
        {
            if (host())
            {
                host()->show_tooltip(b, b->access_name(), b->bounds());
            }
        });
    b->set_on_hover_leave(
        [this, b]
        {
            if (host())
            {
                host()->hide_tooltip(b);
            }
        });
}

MediaOverlayBase::MediaOverlayBase()
{
    // label_ is empty on all three (the icon is drawn separately via
    // draw_icon_/paint_chrome_buttons_) — without an explicit accessible
    // name, a screen reader would announce each as an unlabeled button.
    auto close =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    close->set_accessible_name(tk::tr("Close"));
    close_btn_ = add_child(std::move(close));
    add_tooltip_(close_btn_);
    close_btn_->set_on_click(
        [this]
        {
            dismiss_();
        });
    close_btn_->set_fill_override(
        tk::Button::FillOverride{kDarkPillFillRest, kDarkPillFillHover, kDarkPillFillPressed});

    auto save =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    save->set_accessible_name(tk::tr("Save"));
    save_btn_ = add_child(std::move(save));
    add_tooltip_(save_btn_);
    save_btn_->set_on_click(
        [this]
        {
            fire_save_();
        });
    save_btn_->set_fill_override(
        tk::Button::FillOverride{kDarkPillFillRest, kDarkPillFillHover, kDarkPillFillPressed});

    auto copy =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    copy->set_accessible_name(tk::tr("Copy"));
    copy_btn_ = add_child(std::move(copy));
    add_tooltip_(copy_btn_);
    copy_btn_->set_on_click(
        [this]
        {
            if (wants_copy_button_())
            {
                fire_copy_();
            }
        });
    copy_btn_->set_fill_override(
        tk::Button::FillOverride{kDarkPillFillRest, kDarkPillFillHover, kDarkPillFillPressed});

    auto ext =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    ext->set_accessible_name(tk::tr("Open in default viewer"));
    external_btn_ = add_child(std::move(ext));
    add_tooltip_(external_btn_);
    external_btn_->set_on_click(
        [this]
        {
            if (wants_external_button_())
            {
                fire_external_();
            }
        });
    external_btn_->set_fill_override(
        tk::Button::FillOverride{kDarkPillFillRest, kDarkPillFillHover, kDarkPillFillPressed});

    auto fs =
        tk::create_widget<tk::Button>(this, "", std::function<void()>{}, tk::Button::Variant::Icon);
    fs->set_accessible_name(tk::tr("Full screen"));
    fullscreen_btn_ = add_child(std::move(fs));
    add_tooltip_(fullscreen_btn_);
    fullscreen_btn_->set_on_click(
        [this]
        {
            toggle_fullscreen_();
        });
    fullscreen_btn_->set_fill_override(
        tk::Button::FillOverride{kDarkPillFillRest, kDarkPillFillHover, kDarkPillFillPressed});
}

// ── repaint / full-screen ────────────────────────────────────────────────

void MediaOverlayBase::set_repaint_requester(std::function<void()> fn)
{
    repaint_requester_ = std::move(fn);
}

void MediaOverlayBase::request_repaint_()
{
    if (repaint_requester_)
    {
        repaint_requester_();
    }
}

void MediaOverlayBase::note_activity_()
{
    chrome_visible_ = true;
    last_activity_ = std::chrono::steady_clock::now();
}

void MediaOverlayBase::toggle_fullscreen_()
{
    fullscreen_ = !fullscreen_;
    fullscreen_icon_.reset(); // glyph swaps between ⤢ (enter) and ⤡ (exit)
    if (fullscreen_btn_)
    {
        fullscreen_btn_->set_accessible_name(fullscreen_ ? tk::tr("Exit full screen")
                                                         : tk::tr("Full screen"));
    }
    note_activity_();
    if (on_request_fullscreen)
    {
        on_request_fullscreen(fullscreen_);
    }
    on_fullscreen_changed_(fullscreen_);
    request_repaint_();
}

void MediaOverlayBase::leave_fullscreen_()
{
    if (!fullscreen_)
    {
        return;
    }
    fullscreen_ = false;
    fullscreen_icon_.reset();
    if (fullscreen_btn_)
    {
        fullscreen_btn_->set_accessible_name(tk::tr("Full screen"));
    }
    chrome_visible_ = true;
    if (on_request_fullscreen)
    {
        on_request_fullscreen(false);
    }
    on_fullscreen_changed_(false);
}

bool MediaOverlayBase::any_chrome_hovered_() const
{
    return (close_btn_ && close_btn_->hovered()) || (save_btn_ && save_btn_->hovered()) ||
           (copy_btn_ && copy_btn_->hovered()) || (external_btn_ && external_btn_->hovered()) ||
           (fullscreen_btn_ && fullscreen_btn_->hovered()) || extra_chrome_hovered_();
}

bool MediaOverlayBase::on_pointer_move(tk::Point /*local*/)
{
    const bool was_hidden = fullscreen_ && !chrome_visible_;
    note_activity_();
    if (was_hidden)
    {
        request_repaint_();
    }
    return was_hidden;
}

// ── layout ───────────────────────────────────────────────────────────────

void MediaOverlayBase::refresh_chrome_autohide_()
{
    // Full-screen chrome auto-hide: drop the cluster once the pointer has been
    // idle, unless it is parked on one of the buttons.
    if (fullscreen_ && chrome_visible_ && !any_chrome_hovered_() &&
        std::chrono::steady_clock::now() - last_activity_ >= kChromeHideAfter)
    {
        chrome_visible_ = false;
    }
}

void MediaOverlayBase::schedule_autohide_check_()
{
    tk::Host* h = host();
    if (!h)
    {
        request_repaint_();
        return;
    }
    if (autohide_check_pending_)
    {
        return;
    }
    autohide_check_pending_ = true;
    // Activity since the last check moves the deadline; a pointer parked on a
    // button keeps the chrome, and is looked at again a full period later.
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        kChromeHideAfter - (std::chrono::steady_clock::now() - last_activity_));
    if (left.count() <= 0)
    {
        left = std::chrono::duration_cast<std::chrono::milliseconds>(kChromeHideAfter);
    }
    h->post_delayed(static_cast<int>(left.count()) + 1,
                    [weak = tk::track(this)]
                    {
                        if (auto self = weak.lock())
                        {
                            self->autohide_check_pending_ = false;
                            self->refresh_chrome_autohide_();
                            self->request_repaint_();
                        }
                    });
}

void MediaOverlayBase::layout_chrome_(tk::LayoutCtx& lc, tk::Rect b)
{
    refresh_chrome_autohide_();

    close_btn_->arrange(lc, {b.x + b.w - (kCloseBtnS + 8.0f), b.y + 8.0f, kCloseBtnS, kCloseBtnS});
    save_btn_->arrange(
        lc, {close_btn_->bounds().x - kCloseBtnS - 4.0f, b.y + 8.0f, kCloseBtnS, kCloseBtnS});
    const bool want_copy = wants_copy_button_();
    float next_x = save_btn_->bounds().x;
    if (want_copy)
    {
        copy_btn_->arrange(lc, {next_x - kCloseBtnS - 4.0f, b.y + 8.0f, kCloseBtnS, kCloseBtnS});
        next_x = copy_btn_->bounds().x;
    }
    const bool want_external = wants_external_button_();
    if (want_external)
    {
        external_btn_->arrange(lc,
                               {next_x - kCloseBtnS - 4.0f, b.y + 8.0f, kCloseBtnS, kCloseBtnS});
        next_x = external_btn_->bounds().x;
    }
    fullscreen_btn_->arrange(lc, {next_x - kCloseBtnS - 4.0f, b.y + 8.0f, kCloseBtnS, kCloseBtnS});

    const bool show = is_open_ && chrome_shown_();
    close_btn_->set_visible(show);
    save_btn_->set_visible(show);
    copy_btn_->set_visible(show && want_copy);
    external_btn_->set_visible(show && want_external);
    fullscreen_btn_->set_visible(show);
}

// ── paint ────────────────────────────────────────────────────────────────

void MediaOverlayBase::paint_scrim_(tk::PaintCtx& ctx)
{
    ctx.canvas.fill_rect(bounds(), tk::Color::rgba(0, 0, 0, 210));
}

void MediaOverlayBase::draw_icon_(tk::PaintCtx& ctx, tk::Rect box, float logical_px,
                                  std::unique_ptr<tk::Image>& cache,
                                  std::span<const std::uint8_t> svg, tk::Color tint) const
{
    auto& cv = ctx.canvas;
    if (!cache)
    {
        cache = tk::rasterize_svg(
            ctx.factory, svg, std::max(1, static_cast<int>(std::lround(logical_px * icon_scale_))),
            tint);
    }
    if (cache)
    {
        cv.draw_image(*cache, {box.x + (box.w - logical_px) * 0.5f,
                               box.y + (box.h - logical_px) * 0.5f, logical_px, logical_px});
    }
}

void MediaOverlayBase::sync_icon_scale_(tk::PaintCtx& ctx)
{
    // Lucide icons are rasterized at physical-pixel resolution and tinted; the
    // cache is invalidated whenever the canvas DPI scale changes.
    const float icon_scale = ctx.canvas.scale_factor();
    if (icon_scale != icon_scale_)
    {
        icon_scale_ = icon_scale;
        close_icon_.reset();
        save_icon_.reset();
        copy_icon_.reset();
        external_icon_.reset();
        fullscreen_icon_.reset();
        on_icon_scale_changed_();
    }
}

void MediaOverlayBase::paint_chrome_buttons_(tk::PaintCtx& ctx)
{
    auto& cv = ctx.canvas;

    sync_icon_scale_(ctx);

    const tk::Color icon_tint = tk::Color::rgba(255, 255, 255, 220);

    // × close button. Button's own fill (via FillOverride) draws the full
    // resting/hover/pressed pill; the clip only shapes it into a circle.
    {
        tk::ClipScope clip(cv, close_btn_->bounds(), kCloseBtnS * 0.5f);
        close_btn_->paint(ctx);
    }
    draw_icon_(ctx, close_btn_->bounds(), kMediaOverlayBtnIconPx, close_icon_, kCloseSvg,
               icon_tint);

    // ⬇ save button
    {
        tk::ClipScope clip(cv, save_btn_->bounds(), kCloseBtnS * 0.5f);
        save_btn_->paint(ctx);
    }
    draw_icon_(ctx, save_btn_->bounds(), kMediaOverlayBtnIconPx, save_icon_, kDownloadSvg,
               icon_tint);

    // ⧉ copy-to-clipboard button (image overlay only)
    if (wants_copy_button_())
    {
        {
            tk::ClipScope clip(cv, copy_btn_->bounds(), kCloseBtnS * 0.5f);
            copy_btn_->paint(ctx);
        }
        draw_icon_(ctx, copy_btn_->bounds(), kMediaOverlayBtnIconPx, copy_icon_, kCopySvg,
                   icon_tint);
    }

    // ↗ open in the system's default app
    if (wants_external_button_())
    {
        {
            tk::ClipScope clip(cv, external_btn_->bounds(), kCloseBtnS * 0.5f);
            external_btn_->paint(ctx);
        }
        draw_icon_(ctx, external_btn_->bounds(), kMediaOverlayBtnIconPx, external_icon_,
                   kOpenInTabSvg, icon_tint);
    }

    // ⤢ / ⤡ full-screen toggle
    {
        tk::ClipScope clip(cv, fullscreen_btn_->bounds(), kCloseBtnS * 0.5f);
        fullscreen_btn_->paint(ctx);
    }
    const std::span<const std::uint8_t> fs_svg = fullscreen_
                                                     ? std::span<const std::uint8_t>{kMinimizeSvg}
                                                     : std::span<const std::uint8_t>{kExpandSvg};
    draw_icon_(ctx, fullscreen_btn_->bounds(), kMediaOverlayBtnIconPx, fullscreen_icon_, fs_svg,
               icon_tint);

    // While the chrome is still shown in full-screen, check the auto-hide
    // timer again once it could have run out, even without pointer events.
    if (fullscreen_ && chrome_visible_)
    {
        schedule_autohide_check_();
    }
}

// ── dismiss ──────────────────────────────────────────────────────────────

void MediaOverlayBase::dismiss_()
{
    // Clear is_open_ (and run on_close()) *before* asking the shell to leave
    // full-screen. Leaving full-screen triggers a synchronous relayout/paint
    // in some shells; if the overlay were still "open" that paint would draw
    // the image one more time — and with zoom state already half-reset by the
    // subclass it renders at 1:1, a brief "zoom-in" flash for oversized
    // images. paint() early-returns once is_open_ is false, so the ordering
    // makes that frame impossible.
    const bool was_fullscreen = fullscreen_;
    fullscreen_ = false;
    fullscreen_icon_.reset();
    if (fullscreen_btn_)
    {
        fullscreen_btn_->set_accessible_name(tk::tr("Full screen"));
    }
    chrome_visible_ = true;
    is_open_ = false;
    if (on_close)
    {
        on_close();
    }
    // Closing the overlay always restores the window: leaving full-screen is
    // never a separate step the user has to take.
    if (was_fullscreen && on_request_fullscreen)
    {
        on_request_fullscreen(false);
    }
}

// ── pointer dispatch ───────────────────────────────────────────────────────

bool MediaOverlayBase::handle_pointer_down_(tk::Point local)
{
    if (!is_open_)
    {
        return false;
    }

    note_activity_();

    // Only reached when no chrome button claimed the press first (real
    // tk::Button children get first refusal via Widget::dispatch_pointer_down).
    const tk::Point w{local.x + bounds().x, local.y + bounds().y};

    // Forward to the subclass content; if it declines, treat as outside tap.
    if (on_content_pointer_down_(w, local))
    {
        return true;
    }
    press_outside_ = true;
    return true;
}

void MediaOverlayBase::handle_pointer_up_(tk::Point local, bool inside_self)
{
    const tk::Point w{local.x + bounds().x, local.y + bounds().y};

    if (on_content_pointer_up_(w, local, inside_self))
    {
        return;
    }
    if (press_outside_)
    {
        press_outside_ = false;
        if (inside_self)
        {
            dismiss_();
        }
        return;
    }
}

} // namespace tesseract::views
