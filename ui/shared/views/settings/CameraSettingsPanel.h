#pragma once

// Camera settings: device, resolution and pixel format on the left, a live
// preview on the right. Used by the "Media & Calls" settings tab and by the
// call lobby's CameraSettingsWidget.

#include "SettingBinder.h"

#include "platform/video_capture.h"
#include "tk/combobox.h"
#include "tk/device_listing.h"
#include "tk/form_layout.h"
#include "tk/widget.h"

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace tesseract::views
{

class CameraPreviewWidget;

// "System default" (value="") followed by the listed devices.
std::vector<tk::ComboBox::Option>
make_device_options(const std::vector<tk::DeviceListing>& devices);

class CameraSettingsPanel : public tk::Widget
{
protected:
    explicit CameraSettingsPanel(SettingBinder& binder);
    TK_WIDGET_FACTORY_FRIEND(CameraSettingsPanel)

public:
    ~CameraSettingsPanel() override;

    // Prepends "System default" (value="").
    void set_devices(std::vector<tk::DeviceListing> devices);
    // Offers what the camera supports, keeping the stored selection.
    void set_capabilities(tk::CameraCapabilities caps);
    // Selects the stored device and probes it.
    void refresh();
    // Call after one of the Camera* settings changed: updates the lists, drops
    // a selection the camera no longer offers and restarts a live preview.
    void apply_change(SettingKey key);

    bool preview_active() const;
    void start_preview();
    void restart_preview_if_active();
    void stop_preview();
    // Releases the camera while the window is hidden; a started preview
    // resumes when this is cleared.
    void set_suspended(bool suspended);

    tk::ComboBox* camera_combo() const
    {
        return camera_combo_;
    }
    tk::ComboBox* resolution_combo() const
    {
        return resolution_combo_;
    }
    tk::ComboBox* pixel_format_combo() const
    {
        return pixel_format_combo_;
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;

private:
    void update_resolution_options_();
    // Probes off the UI thread; `then` gets the answer on it, unless a later
    // probe replaced this one or the panel is gone.
    void probe_(const std::string& device_id, std::function<void(tk::CameraCapabilities)> then);
    void finish_change_(SettingKey key, bool restart_preview);

    tk::CameraCapabilities caps_;
    tk::FormLayout* form_ = nullptr;
    tk::ComboBox* camera_combo_ = nullptr;
    tk::ComboBox* resolution_combo_ = nullptr;
    tk::ComboBox* pixel_format_combo_ = nullptr;
    CameraPreviewWidget* preview_ = nullptr;

    // The probe's way back: cleared by the destructor, so a late answer
    // touches neither the panel nor its host.
    struct Link
    {
        std::mutex mutex;
        CameraSettingsPanel* panel = nullptr;
    };
    std::shared_ptr<Link> link_ = std::make_shared<Link>();
    unsigned probe_serial_ = 0;
    // A probe for a newly picked device is out, with the preview to resume.
    bool resume_preview_ = false;
};

} // namespace tesseract::views
