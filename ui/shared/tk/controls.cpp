#include "controls.h"

#include "tk/host.h"
#include "tk/loading_spinner.h"
#include "tk/status_icons.h"

#include <tesseract/visual.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace tk
{

// ─────────────────────────────────────────────────────────────────────────
//  Label
// ─────────────────────────────────────────────────────────────────────────

void Label::invalidate_cache()
{
    cached_.reset();
    cached_max_w_ = -2;
    if (host())
    {
        host()->mark_needs_relayout();
    }
}

// One place builds the layout, so measure() and paint() agree on the clamp.
void Label::rebuild_(CanvasFactory& factory, float max_w, float max_h)
{
    TextStyle st{};
    st.role = role_;
    st.halign = halign_;
    st.wrap = wrap_;
    st.trim = trim_;
    st.max_width = max_w;
    st.max_height = max_h;
    cached_ = factory.build_text(text_, st);
    cached_max_w_ = max_w;
    cached_max_h_ = max_h;
    const Size s = cached_ ? cached_->measure() : Size{};
    cached_size_ = {std::max(s.w, min_size_.w), std::max(s.h, min_size_.h)};
}

Size Label::measure(LayoutCtx& ctx, Size constraints)
{
    float max_w = constraints.w > 0 ? constraints.w : -1.0f;
    if (cached_ && cached_max_w_ == max_w)
    {
        return cached_size_;
    }
    rebuild_(ctx.factory, max_w, constraints.h > 0 ? constraints.h : -1.0f);
    return cached_size_;
}

void Label::paint(PaintCtx& ctx)
{
    // Rebuild whenever the arranged width changes, not just when there's no
    // cache yet — callers that only ever call arrange() (never measure())
    // between resizes, e.g. RoomHeader's name/topic labels, would otherwise
    // keep painting text laid out (and ellipsis-trimmed) for the very first
    // width forever, ignoring every subsequent resize.
    const float max_w = bounds_.w > 0 ? bounds_.w : -1.0f;
    if (!cached_ || cached_max_w_ != max_w)
    {
        rebuild_(ctx.factory, max_w, cached_max_h_);
    }
    if (!cached_)
    {
        return;
    }
    const auto& pal = ctx.theme.palette;
    const Color tone_colour = tone_ == Tone::Error    ? pal.text_error
                              : tone_ == Tone::Notice ? pal.notice_text
                                                      : pal.text_primary;
    Color c = colour_.value_or(tone_colour);
    ctx.canvas.draw_text(*cached_, {bounds_.x, bounds_.y}, c);
}

// ─────────────────────────────────────────────────────────────────────────
//  Separator
// ─────────────────────────────────────────────────────────────────────────

Size Separator::measure(LayoutCtx&, Size constraints)
{
    if (orientation_ == Orientation::Horizontal)
    {
        return {constraints.w > 0 ? constraints.w : 1, thickness_};
    }
    return {thickness_, constraints.h > 0 ? constraints.h : 1};
}

void Separator::paint(PaintCtx& ctx)
{
    Color c = colour_.value_or(ctx.theme.palette.separator);
    ctx.canvas.fill_rect(bounds_, c);
}

// ─────────────────────────────────────────────────────────────────────────
//  Button
// ─────────────────────────────────────────────────────────────────────────

namespace
{

constexpr float kControlsBtnRadius = tesseract::visual::kRadiusSM;
constexpr float kBtnHPad = 16.0f;
constexpr float kBtnVPad = 6.0f;
constexpr float kBtnMinHeight = 32.0f;
constexpr float kBtnIconPad = 6.0f;
constexpr float kBtnIconMinSize = 28.0f;
constexpr float kBtnIconLabelGap = 8.0f;

TextStyle button_text_style()
{
    // Leading + Top so the cached layout draws at its natural origin.
    // Button::paint then offsets that origin to centre the glyph inside
    // bounds_. If we asked for Center/Center here instead, the Qt
    // backend would re-centre the text inside its layout rect — whose
    // max_height defaults to 8192 px — and the glyph would end up
    // thousands of pixels below the button.
    TextStyle st{};
    st.role = FontRole::UiSemibold;
    st.halign = TextHAlign::Leading;
    st.valign = TextVAlign::Top;
    return st;
}

// Pick fill colour given the current variant + interactive state.
Color button_fill(Button::Variant v, const Theme& th, bool enabled, bool hovered, bool pressed)
{
    if (!enabled)
    {
        if (th.high_contrast)
        {
            // An outlined button; the outline is painted in Button::paint.
            return (v == Button::Variant::Primary || v == Button::Variant::Destructive)
                       ? th.palette.bg
                       : Color::rgba(0, 0, 0, 0);
        }
        if (v == Button::Variant::Primary)
        {
            return th.palette.accent.with_alpha(120);
        }
        if (v == Button::Variant::Destructive)
        {
            return th.palette.destructive.with_alpha(120);
        }
        return Color::rgba(0, 0, 0, 0);
    }
    switch (v)
    {
    case Button::Variant::Primary:
        if (pressed)
        {
            return th.palette.accent_pressed;
        }
        if (hovered)
        {
            return th.palette.accent_hover;
        }
        return th.palette.accent;
    case Button::Variant::Subtle:
        if (pressed)
        {
            return th.palette.subtle_pressed;
        }
        if (hovered)
        {
            return th.palette.subtle_hover;
        }
        return Color::rgba(0, 0, 0, 0);
    case Button::Variant::Icon:
        if (pressed)
        {
            return th.palette.subtle_pressed;
        }
        if (hovered)
        {
            return th.palette.subtle_hover;
        }
        return Color::rgba(0, 0, 0, 0);
    case Button::Variant::Destructive:
        if (pressed)
        {
            return th.palette.destructive_pressed;
        }
        if (hovered)
        {
            return th.palette.destructive_hover;
        }
        return th.palette.destructive;
    case Button::Variant::Link:
        return Color::rgba(0, 0, 0, 0);
    }
    return th.palette.accent;
}

Color button_text(Button::Variant v, const Theme& th, bool enabled)
{
    if (!enabled)
    {
        return th.palette.text_disabled;
    }
    if (v == Button::Variant::Primary || v == Button::Variant::Destructive)
    {
        return th.palette.text_on_accent;
    }
    if (v == Button::Variant::Link)
    {
        return th.palette.link;
    }
    return th.palette.text_primary;
}

} // namespace

Size Button::measure(LayoutCtx& ctx, Size /*constraints*/)
{
    if (variant_ == Variant::Icon)
    {
        float side = std::max({min_size_.w, min_size_.h, kBtnIconMinSize});
        return {side, side};
    }

    if (!cached_)
    {
        TextStyle st = button_text_style();
        // No max_width clamp — button labels are single-line and the
        // Qt/D2D/Cairo backends all clip drawText to the layout rect, so
        // a tight max_width here would slice the glyph for any button
        // whose `min_size` is smaller than `cached_w + 2 * kBtnHPad` (the
        // 40 × 40 emoji button in the compose bar is the canonical case).
        st.max_width = -1.0f;
        cached_ = ctx.factory.build_text(label_, st);
        if (cached_)
        {
            cached_size_ = cached_->measure();
        }
    }
    float content_w = cached_size_.w;
    float content_h = cached_size_.h;
    if (const float slot = leading_slot_px_(); slot > 0.0f)
    {
        content_w += slot + kBtnIconLabelGap;
        content_h = std::max(content_h, slot);
    }
    float w = content_w + kBtnHPad * 2;
    float h = std::max(content_h + kBtnVPad * 2, kBtnMinHeight);
    return {std::max(w, min_size_.w), std::max(h, min_size_.h)};
}

void Button::paint(PaintCtx& ctx)
{
    Color fill;
    if (!enabled_ || pressed())
    {
        // Disabled has its own flat fill; pressed is a deliberate,
        // immediate action (like selection elsewhere) — neither eases.
        if (fill_override_ && enabled_)
        {
            fill = fill_override_->pressed;
        }
        else
        {
            fill = button_fill(variant_, ctx.theme, enabled_, hovered(), pressed());
        }
    }
    else
    {
        const float fade = hover_fade();
        Color base, hov;
        if (fill_override_)
        {
            base = fill_override_->rest;
            hov = fill_override_->hover;
        }
        else
        {
            base = button_fill(variant_, ctx.theme, enabled_, false, false);
            hov = button_fill(variant_, ctx.theme, enabled_, true, false);
        }
        fill = Color::lerp(base, hov, fade);
    }
    ctx.canvas.fill_rounded_rect(bounds_, corner_radius_.value_or(kControlsBtnRadius), fill);

    if (ctx.theme.high_contrast)
    {
        // High Contrast has no tinted hover fills, so state is shown by outline.
        const bool filled = variant_ == Variant::Primary || variant_ == Variant::Destructive;
        if (!enabled_ && filled)
        {
            ctx.canvas.stroke_rounded_rect(bounds_, corner_radius_.value_or(kControlsBtnRadius),
                                           ctx.theme.palette.text_disabled, 1.0f);
        }
        else if (enabled_ && (pressed() || hovered()) &&
                 (variant_ == Variant::Subtle || variant_ == Variant::Icon))
        {
            ctx.canvas.stroke_rounded_rect(bounds_, corner_radius_.value_or(kControlsBtnRadius),
                                           ctx.theme.palette.accent, pressed() ? 3.0f : 2.0f);
        }
    }

    if (!paints_content())
    {
        return;
    }
    if (!icon_svg_.empty() && !icon_leading_)
    {
        // Any variant may self-paint an icon over its fill (Primary/
        // Destructive keep their colored pill; Icon/Subtle stay
        // transparent-at-rest). Tint mirrors button_text()'s variant-aware
        // rule so an icon reads correctly against an accent-colored
        // background (text_on_accent) as well as a plain one (text_primary).
        Color tint = icon_color_override_.value_or(button_text(variant_, ctx.theme, enabled_));
        icon_cache_.draw(ctx.canvas, ctx.factory, icon_svg_, bounds_, icon_logical_px_, tint);
        return;
    }
    if (variant_ == Variant::Icon)
    {
        return; // Icon variant with no icon set — nothing to paint on top of the fill.
    }

    if (!cached_)
    {
        TextStyle st = button_text_style();
        st.max_width = -1.0f; // see Button::measure for why
        cached_ = ctx.factory.build_text(label_, st);
        if (cached_)
        {
            cached_size_ = cached_->measure();
        }
    }
    if (!cached_)
    {
        return;
    }
    Color text_color = button_text(variant_, ctx.theme, enabled_);
    if (variant_ == Variant::Link && enabled_ && (pressed() || hovered()) &&
        !ctx.theme.high_contrast)
    {
        text_color = pressed() ? ctx.theme.palette.accent_pressed : ctx.theme.palette.accent_hover;
    }
    const float slot = leading_slot_px_();
    // Centre the whole icon + gap + label group, so a leading-icon button
    // lines up with plain-label buttons of the same width.
    const float icon_w = slot > 0.0f ? slot + kBtnIconLabelGap : 0.0f;
    float tx = bounds_.x + (bounds_.w - cached_size_.w - icon_w) * 0.5f;
    float ty = bounds_.y + (bounds_.h - cached_size_.h) * 0.5f;
    if (leading_image_)
    {
        ctx.canvas.draw_image(*leading_image_,
                              {tx, bounds_.y + (bounds_.h - slot) * 0.5f, slot, slot});
        tx += icon_w;
    }
    else if (icon_leading_ && !icon_svg_.empty())
    {
        // Same tint as the label (see the icon-only branch above).
        Color tint = icon_color_override_.value_or(text_color);
        icon_cache_.draw(ctx.canvas, ctx.factory, icon_svg_,
                         {tx, bounds_.y, icon_logical_px_, bounds_.h}, icon_logical_px_, tint);
        tx += icon_w;
    }
    else if (slot > 0.0f)
    {
        ctx.canvas.draw_initials_circle(
            leading_monogram_, {tx + slot * 0.5f, bounds_.y + bounds_.h * 0.5f}, slot,
            ctx.theme.palette.avatar_initials_bg, ctx.theme.palette.avatar_initials_text,
            AvatarText::Literal);
        tx += icon_w;
    }
    ctx.canvas.draw_text(*cached_, {tx, ty}, text_color);
    if (variant_ == Variant::Link && enabled_ && hovered())
    {
        const float uy = ty + cached_size_.h - 1.0f;
        ctx.canvas.draw_line({tx, uy}, {tx + cached_size_.w, uy}, text_color, 1.0f);
    }
}

Color Button::content_color(const Theme& theme) const
{
    return icon_color_override_.value_or(button_text(variant_, theme, enabled_));
}

void BusyButton::set_busy(bool busy)
{
    if (busy == busy_)
    {
        return;
    }
    busy_ = busy;
    if (busy_)
    {
        busy_start_ = std::chrono::steady_clock::now();
    }
    if (auto* h = host())
    {
        h->request_repaint();
    }
}

ToggleButton& ToggleButton::set_checked(bool checked)
{
    if (checked != checked_)
    {
        checked_ = checked;
        if (auto* h = host())
        {
            h->request_repaint();
        }
    }
    return *this;
}

void ToggleButton::toggle_()
{
    checked_ = !checked_;
    if (auto* h = host())
    {
        h->request_repaint();
    }
    if (auto cb = on_toggled_)
    {
        cb(checked_);
    }
}

void ToggleButton::paint(PaintCtx& ctx)
{
    // Selected background first: Button::paint then layers its own
    // (transparent-at-rest) fill and the hover/press tint over it.
    if (checked_)
    {
        ctx.canvas.fill_rounded_rect(bounds_, kControlsBtnRadius,
                                     ctx.theme.palette.sidebar_selected);
    }
    // High Contrast: the selected fill is Highlight, so the accent tint would
    // vanish; use the on-selection colour.
    set_icon_color_override(
        checked_ ? std::optional<Color>(ctx.theme.high_contrast
                                            ? ctx.theme.palette.selected_text
                                            : checked_tint_.value_or(ctx.theme.palette.accent))
                 : unchecked_tint_);
    Button::paint(ctx);
}

void BusyButton::paint(PaintCtx& ctx)
{
    Button::paint(ctx);
    if (!busy_)
    {
        return;
    }
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - busy_start_)
                                .count();
    const float phase = static_cast<float>(elapsed_ms % 1000) / 1000.0f;
    const float side = std::min(bounds_.w, bounds_.h);
    const float radius = side * 0.22f;
    const float dot_r = std::max(1.5f, side * 0.05f);
    draw_spinner_dots(ctx.canvas, {bounds_.x + bounds_.w * 0.5f, bounds_.y + bounds_.h * 0.5f},
                      phase, radius, dot_r, content_color(ctx.theme));
    if (auto* h = host())
    {
        h->request_repaint();
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  SwitchButton
// ─────────────────────────────────────────────────────────────────────────

namespace
{
constexpr float kSwTrackW = 36.0f;
constexpr float kSwTrackH = 20.0f;
constexpr float kSwKnobD = 16.0f;
constexpr float kSwKnobPad = 2.0f;
} // namespace

Size SwitchButton::measure(LayoutCtx& ctx, Size constraints)
{
    // The whole label, apart from paint()'s trimmed one: a trimmed layout
    // would report its own width as the natural one.
    if (!natural_)
    {
        TextStyle st = button_text_style();
        st.max_width = -1.0f;
        natural_ = ctx.factory.build_text(label_, st);
        if (natural_)
        {
            natural_size_ = natural_->measure();
        }
    }
    float w = (constraints.w > 0) ? constraints.w : natural_size_.w + kBtnHPad + kSwTrackW;
    float h = std::max(natural_size_.h + kBtnVPad * 2, kBtnMinHeight);
    return {w, h};
}

void SwitchButton::paint(PaintCtx& ctx)
{
    const auto& pal = ctx.theme.palette;

    if (enabled_ && hovered_)
    {
        ctx.canvas.fill_rounded_rect(bounds_, kControlsBtnRadius, pal.subtle_hover);
    }

    // Label — left-aligned, vertically centred.
    // Trimmed to what the track leaves.
    const float label_w = std::max(0.0f, bounds_.w - kSwTrackW - kBtnHPad);
    if (!cached_ || label_w_ != label_w)
    {
        TextStyle st = button_text_style();
        st.trim = TextTrim::Ellipsis;
        st.max_width = label_w;
        cached_ = ctx.factory.build_text(label_, st);
        label_w_ = label_w;
        if (cached_)
        {
            cached_size_ = cached_->measure();
        }
    }
    if (cached_)
    {
        float ly = bounds_.y + (bounds_.h - cached_size_.h) * 0.5f;
        ctx.canvas.draw_text(*cached_, {bounds_.x, ly},
                             enabled_ ? pal.text_primary : pal.text_disabled);
    }

    // Switch track + knob — right-aligned.
    float track_x = bounds_.x + bounds_.w - kSwTrackW;
    float track_y = bounds_.y + (bounds_.h - kSwTrackH) * 0.5f;
    Rect track{track_x, track_y, kSwTrackW, kSwTrackH};
    ctx.canvas.fill_rounded_rect(track, kSwTrackH * 0.5f,
                                 checked_ ? pal.accent : pal.subtle_pressed);

    float knob_x =
        checked_ ? (track_x + kSwTrackW - kSwKnobPad - kSwKnobD) : (track_x + kSwKnobPad);
    float knob_y = track_y + (kSwTrackH - kSwKnobD) * 0.5f;
    Rect knob{knob_x, knob_y, kSwKnobD, kSwKnobD};
    ctx.canvas.fill_rounded_rect(knob, kSwKnobD * 0.5f, pal.text_on_accent);
    ctx.canvas.stroke_rounded_rect(knob, kSwKnobD * 0.5f, pal.border, 1.0f);
}

bool SwitchButton::on_pointer_down(Point /*local*/)
{
    if (!enabled_)
    {
        return false;
    }
    pressed_ = true;
    return true;
}

void SwitchButton::on_pointer_up(Point /*local*/, bool inside_self)
{
    bool was_pressed = pressed_;
    pressed_ = false;
    if (was_pressed && inside_self && enabled_)
    {
        checked_ = !checked_;
        if (on_change)
        {
            auto cb = on_change; // copy: handler may rebuild parent
            cb(checked_);
        }
    }
}

bool SwitchButton::on_pointer_move(Point /*local*/)
{
    if (!enabled_)
    {
        return false;
    }
    if (!hovered_)
    {
        hovered_ = true;
        return true;
    }
    return false;
}

void SwitchButton::on_pointer_leave()
{
    hovered_ = false;
    pressed_ = false;
}

// ─────────────────────────────────────────────────────────────────────────
//  ProgressBar
// ─────────────────────────────────────────────────────────────────────────

namespace
{
constexpr float kProgressTrackH = 6.0f;
constexpr float kProgressRadius = 3.0f;
constexpr float kProgressLabelGap = 6.0f;
constexpr float kProgressMinW = 120.0f;
// Full sweep cycle for indeterminate mode, and the sweep chunk's width as
// a fraction of the track — matches the ~1s cadence loading_spinner.h's
// dot rotation already uses for "something is happening" indicators.
constexpr float kProgressSweepMs = 1200.0f;
constexpr float kProgressChunkFrac = 0.3f;
} // namespace

void ProgressBar::set_progress(float value01)
{
    indeterminate_ = false;
    value_ = std::clamp(value01, 0.0f, 1.0f);
}

void ProgressBar::set_indeterminate()
{
    indeterminate_ = true;
}

ProgressBar& ProgressBar::set_label(std::string text)
{
    if (text != label_)
    {
        label_ = std::move(text);
        label_layout_.reset();
    }
    return *this;
}

Size ProgressBar::measure(LayoutCtx& ctx, Size constraints)
{
    float w = constraints.w > 0 ? constraints.w : kProgressMinW;
    float h = kProgressTrackH;
    if (!label_.empty())
    {
        if (!label_layout_)
        {
            TextStyle st{};
            st.role = FontRole::Caption;
            st.max_width = -1.0f;
            label_layout_ = ctx.factory.build_text(label_, st);
            if (label_layout_)
            {
                label_size_ = label_layout_->measure();
            }
        }
        h += label_size_.h + kProgressLabelGap;
    }
    return {w, h};
}

void ProgressBar::paint(PaintCtx& ctx)
{
    const auto& pal = ctx.theme.palette;

    float track_y = bounds_.y;
    if (!label_.empty())
    {
        if (!label_layout_)
        {
            TextStyle st{};
            st.role = FontRole::Caption;
            st.max_width = -1.0f;
            label_layout_ = ctx.factory.build_text(label_, st);
            if (label_layout_)
            {
                label_size_ = label_layout_->measure();
            }
        }
        if (label_layout_)
        {
            ctx.canvas.draw_text(*label_layout_, {bounds_.x, bounds_.y}, pal.text_muted);
        }
        track_y = bounds_.y + label_size_.h + kProgressLabelGap;
    }

    Rect track{bounds_.x, track_y, bounds_.w, kProgressTrackH};
    ctx.canvas.fill_rounded_rect(track, kProgressRadius, pal.subtle_pressed);

    if (indeterminate_)
    {
        const float elapsed_ms =
            std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start_time_)
                .count();
        const float phase = std::fmod(elapsed_ms, kProgressSweepMs) / kProgressSweepMs;
        const float chunk_w = bounds_.w * kProgressChunkFrac;
        const float x = track.x - chunk_w + phase * (track.w + chunk_w);
        Rect chunk{std::max(x, track.x), track.y,
                   std::min(chunk_w, track.x + track.w - std::max(x, track.x)), kProgressTrackH};
        if (chunk.w > 0.0f)
        {
            ctx.canvas.fill_rounded_rect(chunk, kProgressRadius, pal.accent);
        }

        // Self-drive the animation: schedule the next frame while
        // indeterminate, matching the media viewer's loading-spinner
        // idiom (see loading_spinner.h's doc comment) — just via the
        // built-in host() accessor since this is an ordinary child widget.
        if (host())
        {
            host()->request_repaint();
        }
    }
    else if (value_ > 0.0f)
    {
        Rect fill{track.x, track.y, track.w * value_, kProgressTrackH};
        ctx.canvas.fill_rounded_rect(fill, kProgressRadius, pal.accent);
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  CheckButton
// ─────────────────────────────────────────────────────────────────────────

namespace
{

constexpr float kCbBoxSize = 18.0f;
constexpr float kCbBoxRad = 4.0f;
constexpr float kCbBorder = 1.5f;
constexpr float kCbGap = 10.0f;
constexpr float kCbMinH = 36.0f;
constexpr float kCbHoverRad = 4.0f;

} // namespace

CheckButton::CheckButton(std::string label, bool checked)
    : label_(std::move(label)), checked_(checked)
{
}

void CheckButton::set_checked(bool checked)
{
    checked_ = checked;
}

void CheckButton::set_font_role(FontRole role)
{
    font_role_ = role;
    label_layout_.reset();
    cached_max_w_ = -2.0f;
}

Size CheckButton::measure(LayoutCtx& ctx, Size constraints)
{
    float avail_w = constraints.w > 0 ? constraints.w - kCbBoxSize - kCbGap : -1.0f;
    if (avail_w <= 0.0f)
    {
        avail_w = -1.0f;
    }

    if (!label_layout_ || cached_max_w_ != avail_w)
    {
        TextStyle st{};
        st.role = font_role_;
        st.halign = TextHAlign::Leading;
        st.valign = TextVAlign::Top;
        st.trim = TextTrim::Ellipsis;
        st.max_width = avail_w;
        label_layout_ = ctx.factory.build_text(label_, st);
        cached_max_w_ = avail_w;
        label_size_ = label_layout_ ? label_layout_->measure() : Size{};
    }

    float h = std::max({kCbBoxSize, label_size_.h, min_height_ < 0.0f ? kCbMinH : min_height_});
    float w = constraints.w > 0 ? constraints.w : kCbBoxSize + kCbGap + label_size_.w;
    return {w, h};
}

void CheckButton::arrange(LayoutCtx& /*ctx*/, Rect bounds)
{
    bounds_ = bounds;
    float avail_w = std::max(0.0f, bounds.w - kCbBoxSize - kCbGap);
    if (cached_max_w_ != avail_w)
    {
        label_layout_.reset();
        cached_max_w_ = -2.0f;
    }
}

void CheckButton::paint(PaintCtx& ctx)
{
    const auto& pal = ctx.theme.palette;

    if (enabled_ && (hovered_ || pressed_))
    {
        Color bg = pressed_ ? pal.subtle_pressed : pal.subtle_hover;
        ctx.canvas.fill_rounded_rect(bounds_, kCbHoverRad, bg);
    }

    float box_y = bounds_.y + (bounds_.h - kCbBoxSize) * 0.5f;
    Rect box{bounds_.x, box_y, kCbBoxSize, kCbBoxSize};

    if (checked_)
    {
        ctx.canvas.fill_rounded_rect(box, kCbBoxRad, pal.accent);
        // Same Lucide check (and size) as the round picker checkboxes.
        check_icon_.draw(ctx.canvas, ctx.factory, check_icon_svg(), box, 12.0f, pal.text_on_accent);
    }
    else
    {
        ctx.canvas.fill_rounded_rect(box, kCbBoxRad, Color::rgba(0, 0, 0, 0));
        ctx.canvas.stroke_rounded_rect(box, kCbBoxRad, pal.border, kCbBorder);
    }

    if (!label_layout_)
    {
        float avail_w = std::max(0.0f, bounds_.w - kCbBoxSize - kCbGap);
        TextStyle st{};
        st.role = font_role_;
        st.halign = TextHAlign::Leading;
        st.valign = TextVAlign::Top;
        st.trim = TextTrim::Ellipsis;
        st.max_width = avail_w;
        label_layout_ = ctx.factory.build_text(label_, st);
        label_size_ = label_layout_ ? label_layout_->measure() : Size{};
        cached_max_w_ = avail_w;
    }
    if (label_layout_)
    {
        float lx = bounds_.x + kCbBoxSize + kCbGap;
        float ly = bounds_.y + (bounds_.h - label_size_.h) * 0.5f;
        ctx.canvas.draw_text(*label_layout_, {lx, ly},
                             enabled_ ? pal.text_primary : pal.text_disabled);
    }
}

bool CheckButton::on_pointer_down(Point /*local*/)
{
    if (!enabled_)
    {
        return false;
    }
    pressed_ = true;
    return true;
}

void CheckButton::on_pointer_up(Point /*local*/, bool inside_self)
{
    bool was = pressed_;
    pressed_ = false;
    if (was && inside_self && enabled_)
    {
        checked_ = !checked_;
        if (on_change)
        {
            on_change(checked_);
        }
    }
}

bool CheckButton::on_pointer_move(Point /*local*/)
{
    if (!enabled_)
    {
        return false;
    }
    if (!hovered_)
    {
        hovered_ = true;
        if (on_hover_enter)
        {
            on_hover_enter();
        }
        return true;
    }
    return false;
}

void CheckButton::on_pointer_leave()
{
    bool was_hovered = hovered_;
    hovered_ = false;
    pressed_ = false;
    if (was_hovered && on_hover_leave)
    {
        on_hover_leave();
    }
}

} // namespace tk
