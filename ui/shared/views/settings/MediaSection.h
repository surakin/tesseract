#pragma once

// Settings panel section: "Media & Calls" tab. Three groups:
//   "Media"         - "Media previews" selector (MSC4278 media_previews:
//                     off / private / on), "Pre-load full images while
//                     scrolling" and "Open in the system viewer" checkboxes
//   "Audio devices" - microphone and speaker selectors
//   "Camera"        - camera device, resolution, and pixel format selectors,
//                     plus an on-demand live camera preview
// The MSC4278 row mirrors the global m.media_preview_config account-data event;
// its change callback writes it back through the shell. Reads initial state
// from Settings::instance().

#include "SettingBinder.h"
#include "SettingsPage.h"

#include "platform/video_capture.h"
#include "tk/combobox.h"
#include "tk/controls.h"
#include "tk/device_listing.h"

#include <tesseract/settings.h>

#include <functional>
#include <string>
#include <vector>

namespace tesseract::views
{

class CameraPreviewWidget;

class MediaSection : public SettingsPage
{
public:
    explicit MediaSection(SettingBinder& binder);
    ~MediaSection() override;

    // ── Capture device selection ──────────────────────────────────────────
    // Populate combos. Prepends "System default" (value="") automatically.
    // Does not change the stored selection.
    void set_audio_input_devices(std::vector<tk::DeviceListing> devices);
    void set_audio_output_devices(std::vector<tk::DeviceListing> devices);
    void set_camera_devices(std::vector<tk::DeviceListing> devices);
    void set_camera_capabilities(const tk::CameraCapabilities& caps);

    // Silently pre-select a value. Does not fire the binder. (The stored ids
    // are bound to Settings; these remain for shells that re-select after
    // rebuilding the option list.)
    void set_selected_audio_input(const std::string& id);
    void set_selected_audio_output(const std::string& id);
    void set_selected_camera(const std::string& id);
    void set_selected_camera_resolution(const std::string& res);
    void set_selected_camera_pixel_format(const std::string& fmt);

    void restart_camera_preview_if_active();
    void stop_camera_preview();

    // ComboBox accessors used by tests to simulate user selections.
    tk::ComboBox* audio_input_combo() const
    {
        return audio_input_combo_;
    }
    tk::ComboBox* audio_output_combo() const
    {
        return audio_output_combo_;
    }
    tk::ComboBox* camera_combo() const
    {
        return camera_combo_;
    }
    tk::ComboBox* camera_resolution_combo() const
    {
        return resolution_combo_;
    }
    tk::ComboBox* camera_pixel_format_combo() const
    {
        return pixel_format_combo_;
    }
    tk::Button* camera_preview_button() const
    {
        return preview_btn_;
    }

private:
    tk::ComboBox* previews_combo_ = nullptr;
    tk::CheckButton* prefetch_cb_ = nullptr;
    tk::CheckButton* open_external_cb_ = nullptr;

    tk::ComboBox* audio_input_combo_ = nullptr;
    tk::ComboBox* audio_output_combo_ = nullptr;
    tk::ComboBox* camera_combo_ = nullptr;
    tk::ComboBox* resolution_combo_ = nullptr;
    tk::ComboBox* pixel_format_combo_ = nullptr;
    CameraPreviewWidget* preview_widget_ = nullptr;
    tk::Button* preview_btn_ = nullptr;
};

} // namespace tesseract::views
