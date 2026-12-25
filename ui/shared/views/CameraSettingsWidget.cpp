#include "CameraSettingsWidget.h"

#include "tk/host.h"
#include "tk/i18n.h"

#include <algorithm>

namespace tesseract::views
{

namespace
{
constexpr float kCamSettingsCardMaxW = 600.0f;
constexpr float kCamSettingsMargin = 12.0f;
constexpr float kCamSettingsPad = 16.0f;
constexpr float kCamSettingsTitleH = 28.0f;
constexpr float kCamSettingsGap = 12.0f;
constexpr float kCamSettingsBtnW = 120.0f;
constexpr float kCamSettingsBtnH = 36.0f;
} // namespace

CameraSettingsWidget::CameraSettingsWidget()
{
    title_ = add_child(tk::create_widget<tk::Label>(this, tk::tr("Camera settings")));
    panel_ = add_child(tk::create_widget<CameraSettingsPanel>(this, binder_));
    close_btn_ = add_child(tk::create_widget<tk::Button>(
        this, tk::tr("Close"), std::function<void()>{}, tk::Button::Variant::Primary));
    close_btn_->set_on_click(
        [this]
        {
            close();
        });
    binder_.on_changed = [this](SettingKey key)
    {
        panel_->apply_change(key);
        if (on_setting_changed)
        {
            on_setting_changed(key);
        }
    };
}

void CameraSettingsWidget::open()
{
    open_ = true;
    set_visible(true);
    if (auto* h = host())
    {
        panel_->set_devices(h->enumerate_cameras());
    }
    binder_.reload();
    panel_->refresh();
    panel_->start_preview();
}

void CameraSettingsWidget::close()
{
    if (!open_)
    {
        return;
    }
    open_ = false;
    panel_->stop_preview();
    set_visible(false);
    if (on_close)
    {
        on_close();
    }
}

tk::Size CameraSettingsWidget::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void CameraSettingsWidget::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;
    const float card_w =
        std::max(0.0f, std::min(kCamSettingsCardMaxW, bounds.w - kCamSettingsMargin * 2.0f));
    const float inner_w = std::max(0.0f, card_w - kCamSettingsPad * 2.0f);
    const tk::Size panel = panel_->measure(ctx, {inner_w, bounds.h});
    const float card_h = kCamSettingsPad * 2.0f + kCamSettingsTitleH + kCamSettingsGap + panel.h +
                         kCamSettingsGap + kCamSettingsBtnH;
    card_ = {bounds.x + (bounds.w - card_w) * 0.5f,
             bounds.y + std::max(0.0f, (bounds.h - card_h) * 0.5f), card_w, card_h};

    float y = card_.y + kCamSettingsPad;
    title_->measure(ctx, {inner_w, kCamSettingsTitleH});
    title_->arrange(ctx, {card_.x + kCamSettingsPad, y, inner_w, kCamSettingsTitleH});
    y += kCamSettingsTitleH + kCamSettingsGap;
    panel_->arrange(ctx, {card_.x + kCamSettingsPad, y, inner_w, panel.h});
    y += panel.h + kCamSettingsGap;
    close_btn_->arrange(ctx, {card_.x + card_.w - kCamSettingsPad - kCamSettingsBtnW, y,
                              kCamSettingsBtnW, kCamSettingsBtnH});
}

void CameraSettingsWidget::paint(tk::PaintCtx& ctx)
{
    if (!open_)
    {
        return;
    }
    ctx.canvas.fill_rounded_rect(card_, 10.0f, ctx.theme.palette.bg);
    ctx.canvas.stroke_rounded_rect(card_, 10.0f, ctx.theme.palette.border, 1.0f);
    title_->paint(ctx);
    panel_->paint(ctx);
    close_btn_->paint(ctx);
}

bool CameraSettingsWidget::on_key_down(const tk::KeyEvent& e)
{
    if (e.key != tk::Key::Escape)
    {
        return false;
    }
    close();
    return true;
}

} // namespace tesseract::views
