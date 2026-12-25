#pragma once

// The camera settings as a card of its own, for use outside Settings (the
// call lobby). Changes are stored at once; on_setting_changed lets the owner
// persist them. The preview runs while it is open.

#include "views/settings/CameraSettingsPanel.h"
#include "views/settings/SettingBinder.h"

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/widget.h"

#include <functional>

namespace tesseract::views
{

class CameraSettingsWidget : public tk::Widget
{
protected:
    CameraSettingsWidget();
    TK_WIDGET_FACTORY_FRIEND(CameraSettingsWidget)

public:
    void open();
    void close();
    bool is_open() const
    {
        return open_;
    }
    void set_suspended(bool suspended)
    {
        panel_->set_suspended(suspended);
    }

    std::function<void(SettingKey)> on_setting_changed;
    std::function<void()> on_close;

    CameraSettingsPanel* panel() const
    {
        return panel_;
    }
    tk::Button* close_button() const
    {
        return close_btn_;
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint(tk::PaintCtx&) override;
    bool on_key_down(const tk::KeyEvent& e) override;

private:
    bool open_ = false;
    tk::Rect card_{};
    SettingBinder binder_;
    tk::Label* title_ = nullptr;
    CameraSettingsPanel* panel_ = nullptr;
    tk::Button* close_btn_ = nullptr;
};

} // namespace tesseract::views
