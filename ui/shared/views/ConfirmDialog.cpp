#include "ConfirmDialog.h"

#include "media_utils.h" // rect_contains
#include "text_util.h"

#include "tk/theme.h"

#include <algorithm>
#include <utility>

namespace tesseract::views
{

ConfirmDialog::ConfirmDialog()
{
    // Two child buttons; their roles are reassigned every open() so the
    // labels and variant track the caller's Options.
    confirm_btn_ = add_child(tk::create_widget<tk::Button>(this, "", std::function<void()>{},
                                                           tk::Button::Variant::Primary));
    cancel_btn_ = add_child(tk::create_widget<tk::Button>(this, "", std::function<void()>{},
                                                          tk::Button::Variant::Subtle));

    secondary_btn_ = add_child(tk::create_widget<tk::Button>(this, "", std::function<void()>{},
                                                             tk::Button::Variant::Subtle));
    secondary_btn_->set_visible(false);
    secondary_btn_->set_on_click(
        [this]()
        {
            auto cb = std::move(opts_.on_secondary);
            opts_.on_dismiss = nullptr;
            close();
            if (cb)
            {
                cb();
            }
        });

    confirm_btn_->set_on_click(
        [this]()
        {
            // Capture the callbacks locally before close() so re-entrant open()
            // calls inside on_confirm_ see the new state, not the previous one.
            const bool secret = opts_.password_field;
            if (secret && (!reason_field_ || reason_field_->text().empty()))
            {
                return;
            }
            auto cb = std::move(on_confirm_);
            auto password_cb =
                secret ? std::move(opts_.on_password) : std::function<void(std::string)>{};
            std::string password = secret ? reason_field_->text() : std::string();
            opts_.on_dismiss = nullptr;
            auto reason_cb = opts_.reason_field ? std::move(opts_.on_reason)
                                                : std::function<void(std::string)>{};
            std::string reason = reason_field_ ? text::trim(reason_field_->text()) : std::string();
            close();
            if (reason_cb)
            {
                reason_cb(std::move(reason));
            }
            if (password_cb)
            {
                password_cb(std::move(password));
            }
            if (cb)
            {
                cb();
            }
        });

    if (host())
    {
        auto field = tk::create_widget<tk::TextField>(this, kFieldH);
        field->set_on_submit(
            [this]()
            {
                confirm();
            });
        field->push_popup_nav(
            [this](tk::NavKey k)
            {
                if (k != tk::NavKey::Escape)
                {
                    return false;
                }
                cancel();
                return true;
            });
        field->set_visible(false);
        reason_field_ = add_child(std::move(field));
    }
    cancel_btn_->set_on_click(
        [this]()
        {
            cancel();
        });

    // Closed-by-default overlay. Same idiom as RoomInfoPanel: tying widget
    // visibility to the open state lets the widget tree's hit-test walk
    // past us entirely when idle so the underlying buttons stay clickable.
    set_visible(false);
}

void ConfirmDialog::open(Options opts, std::function<void()> on_confirm)
{
    const bool was_open = open_;
    // Whoever opened the dialog being replaced still waits for an answer.
    auto displaced = was_open ? std::move(opts_.on_cancel) : std::function<void()>{};

    // Replacing a dialog that is up dismisses it.
    auto replaced = std::move(opts_.on_dismiss);
    opts_.on_dismiss = nullptr;
    if (was_open && replaced)
    {
        replaced();
    }

    opts_ = std::move(opts);
    on_confirm_ = std::move(on_confirm);
    open_ = true;
    set_visible(true);
    press_backdrop_ = false;

    // Push the labels + variant onto the buttons so they paint correctly
    // before the first arrange(). Layouts depend on theme/factory and are
    // rebuilt lazily inside paint().
    confirm_btn_->set_label(opts_.confirm_label);
    confirm_btn_->set_variant(opts_.destructive ? tk::Button::Variant::Destructive
                                                : tk::Button::Variant::Primary);
    cancel_btn_->set_label(opts_.cancel_label);
    cancel_btn_->set_visible(!opts_.cancel_label.empty());
    secondary_btn_->set_label(opts_.secondary_label);
    secondary_btn_->set_visible(!opts_.secondary_label.empty());

    title_layout_.reset();
    body_layout_.reset();

    if (reason_field_)
    {
        reason_field_->set_text("");
        reason_field_->set_password(opts_.password_field);
        reason_field_->set_placeholder(opts_.password_field ? tk::tr("Password")
                                                            : opts_.reason_placeholder);
        const bool field = opts_.reason_field || opts_.password_field;
        reason_field_->set_visible(field);
        if (field)
        {
            reason_field_->set_focused(true);
        }
    }

    // Tell the shell to re-query rect accessors, so the compose text area
    // hides while the dialog is up. Skip the fire when we were already open so
    // back-to-back open() calls don't churn the shell layout.
    if (!was_open && on_layout_changed)
    {
        on_layout_changed();
    }
    if (displaced)
    {
        displaced();
    }
}

void ConfirmDialog::confirm()
{
    if (open_ && confirm_btn_)
    {
        confirm_btn_->click();
    }
}

void ConfirmDialog::cancel()
{
    auto cb = std::move(opts_.on_cancel);
    close();
    if (cb)
    {
        cb();
    }
}

void ConfirmDialog::close()
{
    const bool was_open = open_;
    open_ = false;
    set_visible(false);
    on_confirm_ = nullptr;
    opts_.on_reason = nullptr;
    opts_.on_secondary = nullptr;
    auto dismissed = std::move(opts_.on_dismiss);
    opts_.on_dismiss = nullptr;
    press_backdrop_ = false;
    if (reason_field_)
    {
        reason_field_->set_focused(false);
        reason_field_->set_text(""); // don't keep a password around
        reason_field_->set_visible(false);
    }
    if (was_open && on_layout_changed)
    {
        on_layout_changed();
    }
    if (was_open && dismissed)
    {
        dismissed();
    }
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size ConfirmDialog::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints; // fills the entire surface
}

void ConfirmDialog::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    tk::Widget::arrange(lc, bounds);

    backdrop_rect_ = bounds;

    const bool has_secondary = !opts_.secondary_label.empty();
    const float card_w = std::min(has_secondary ? kCardWWide : kCardW, bounds.w);
    const float text_w = card_w - kCardPad * 2.0f;

    // Build the text layouts here (not lazily in paint) so the card height
    // tracks the real wrapped body height instead of a fixed estimate that
    // clipped anything past ~4 lines. Cleared on every open().
    if (!title_layout_)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Title;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = text_w;
        title_layout_ = lc.factory.build_text(opts_.title, st);
    }
    float body_h = 0.0f;
    if (!opts_.body.empty())
    {
        if (!body_layout_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.wrap = true;
            st.max_width = text_w;
            body_layout_ = lc.factory.build_text(opts_.body, st);
        }
        if (body_layout_)
        {
            body_h = body_layout_->measure().h;
        }
    }
    const float title_h = title_layout_ ? std::max(title_layout_->measure().h, kTitleH) : kTitleH;

    const bool show_field = (opts_.reason_field || opts_.password_field) && reason_field_;

    // Card grows to fit the content, but never taller than the surface.
    const float card_h = kCardPad * 2 + title_h +
                         (opts_.body.empty() ? 0.0f : (kTitleGap + body_h)) +
                         (show_field ? kTitleGap + kFieldH : 0.0f) + kBodyGap + kBtnH;
    const float clamped_h = std::min(card_h, bounds.h);
    card_rect_ = {bounds.x + (bounds.w - card_w) * 0.5f, bounds.y + (bounds.h - clamped_h) * 0.5f,
                  card_w, clamped_h};

    // Buttons sit at the bottom-right of the card, cancel left of confirm.
    const float btns_y = card_rect_.y + card_rect_.h - kCardPad - kBtnH;
    const float btn_w_min = 88.0f;

    // Measure both labels so the buttons size to fit, with a floor of 88 px.
    tk::Size confirm_sz =
        confirm_btn_ ? confirm_btn_->measure(lc, {-1.0f, kBtnH}) : tk::Size{btn_w_min, kBtnH};
    tk::Size cancel_sz =
        cancel_btn_ ? cancel_btn_->measure(lc, {-1.0f, kBtnH}) : tk::Size{btn_w_min, kBtnH};
    const float confirm_w = std::max(confirm_sz.w, btn_w_min);
    const float cancel_w = std::max(cancel_sz.w, btn_w_min);

    const float confirm_x = card_rect_.x + card_rect_.w - kCardPad - confirm_w;
    const float cancel_x = confirm_x - kBtnGap - cancel_w;

    // Order, left to right: Cancel, [secondary], Confirm. Without a
    // secondary button the row is unchanged.
    float secondary_w = 0.0f;
    if (has_secondary && secondary_btn_)
    {
        secondary_w = std::max(secondary_btn_->measure(lc, {-1.0f, kBtnH}).w, btn_w_min);
    }
    const float secondary_x = confirm_x - kBtnGap - secondary_w;
    const float cancel_left = has_secondary ? secondary_x - kBtnGap - cancel_w : cancel_x;
    if (has_secondary && secondary_btn_)
    {
        secondary_btn_->arrange(lc, {secondary_x, btns_y, secondary_w, kBtnH});
    }
    if (cancel_btn_)
    {
        cancel_btn_->arrange(lc, {cancel_left, btns_y, cancel_w, kBtnH});
    }
    if (confirm_btn_)
    {
        confirm_btn_->arrange(lc, {confirm_x, btns_y, confirm_w, kBtnH});
    }

    // Reason field sits directly above the button row.
    if (show_field)
    {
        reason_field_->arrange(
            lc, {card_rect_.x + kCardPad, btns_y - kBodyGap - kFieldH, text_w, kFieldH});
    }
}

void ConfirmDialog::on_theme_changed(const tk::Theme& t)
{
    tk::Widget::on_theme_changed(t);
    if (reason_field_)
    {
        reason_field_->set_text_color(t.palette.text_primary);
    }
}

// ── paint ─────────────────────────────────────────────────────────────────

void ConfirmDialog::paint_before_children(tk::PaintCtx& ctx)
{
    if (!open_)
    {
        return;
    }

    auto& cv = ctx.canvas;
    const auto& pal = ctx.theme.palette;

    // 1. Semi-transparent backdrop.
    cv.fill_rect(backdrop_rect_, tk::Color{0, 0, 0, 120});

    // 2. Card background + 1 px border.
    cv.fill_rounded_rect(card_rect_, 8.0f, pal.chrome_bg);
    cv.stroke_rounded_rect(card_rect_, 8.0f, pal.border, 1.0f);

    const float text_x = card_rect_.x + kCardPad;
    const float text_w = card_rect_.w - kCardPad * 2.0f;
    float y = card_rect_.y + kCardPad;

    // 3. Title.
    if (!title_layout_)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Title;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = text_w;
        title_layout_ = ctx.factory.build_text(opts_.title, st);
    }
    if (title_layout_)
    {
        cv.draw_text(*title_layout_, {text_x, y}, pal.text_primary);
        y += std::max(title_layout_->measure().h, kTitleH);
    }

    // 4. Body (wraps to multiple lines; clipped to card to stay tidy).
    if (!opts_.body.empty())
    {
        y += kTitleGap;
        if (!body_layout_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.wrap = true;
            st.max_width = text_w;
            // Don't let the body push the buttons off-card.
            const float max_body_h = card_rect_.y + card_rect_.h - kCardPad - kBtnH - kBodyGap - y;
            st.max_height = std::max(0.0f, max_body_h);
            body_layout_ = ctx.factory.build_text(opts_.body, st);
        }
        if (body_layout_)
        {
            const float field_h = ((opts_.reason_field || opts_.password_field) && reason_field_)
                                      ? kTitleGap + kFieldH
                                      : 0.0f;
            tk::ClipScope clip(cv, {card_rect_.x, card_rect_.y, card_rect_.w,
                                    card_rect_.h - kCardPad - kBtnH - kBodyGap - field_h});
            cv.draw_text(*body_layout_, {text_x, y}, pal.text_secondary);
        }
    }
}

// ── pointer events ────────────────────────────────────────────────────────

bool ConfirmDialog::on_pointer_down(tk::Point local)
{
    if (!open_)
    {
        return false;
    }

    const tk::Point w{local.x + bounds().x, local.y + bounds().y};

    // Child buttons had their turn already. Take the rest of the card too:
    // nothing behind a modal may see the click.
    if (rect_contains(card_rect_, w))
    {
        return true;
    }

    // Backdrop click: consume and remember so on_pointer_up can dismiss.
    press_backdrop_ = true;
    return true;
}

void ConfirmDialog::on_pointer_up(tk::Point local, bool inside_self)
{
    if (!press_backdrop_)
    {
        return;
    }
    press_backdrop_ = false;
    if (!inside_self)
    {
        return;
    }

    const tk::Point w{local.x + bounds().x, local.y + bounds().y};
    if (!rect_contains(card_rect_, w))
    {
        cancel();
    }
}

} // namespace tesseract::views
