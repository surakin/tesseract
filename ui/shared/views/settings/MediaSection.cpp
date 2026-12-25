#include "MediaSection.h"

#include "SettingsGroup.h"

#include "tk/canvas.h"
#include "tk/form_layout.h"
#include "tk/host.h"
#include "tk/i18n.h"
#include "tk/layout.h"
#include "tesseract/settings.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace tesseract::views
{

namespace
{
using MP = tesseract::Settings::MediaPreviews;
} // namespace

MediaSection::MediaSection(SettingBinder& binder)
{
    using S = tesseract::Settings;
    const auto& s = S::instance();

    // ── Media ───────────────────────────────────────────────────────────────
    auto* group = add_group(tk::tr("Media"));

    // MSC4278 media_previews.
    group->add_widget(tk::create_widget<tk::Label>(this, tk::tr("Media previews")));
    auto combo = tk::create_widget<tk::ComboBox>(this);
    combo->set_options({
        {tk::tr("Always"), "on"},
        {tk::tr("In private rooms only"), "private"},
        {tk::tr("Never"), "off"},
    });
    previews_combo_ = group->add_widget(std::move(combo));
    binder.bind<MP>(previews_combo_, &S::media_previews, SettingKey::MediaPreviews,
                    {{MP::On, "on"}, {MP::Private, "private"}, {MP::Off, "off"}});

    auto prefetch_cb = tk::create_widget<tk::CheckButton>(
        this, tk::tr("Pre-load full images while scrolling"), s.prefetch_full_media);
    prefetch_cb_ = group->add_widget(std::move(prefetch_cb));
    binder.bind(prefetch_cb_, &S::prefetch_full_media, SettingKey::Prefetch);

    auto external_cb = tk::create_widget<tk::CheckButton>(
        this, tk::tr("Open images, videos and files in the system's default viewer"),
        s.open_media_externally);
    open_external_cb_ = group->add_widget(std::move(external_cb));
    binder.bind(open_external_cb_, &S::open_media_externally, SettingKey::OpenExternal);

    // ── Audio devices ───────────────────────────────────────────────────────
    auto* audio_group = add_group(tk::tr("Audio devices"));
    auto* audio_form = audio_group->add_widget(tk::create_widget<tk::FormLayout>(this));
    audio_form->set_label_gap(8.0f).set_spacing(8.0f);

    auto mic_combo = tk::create_widget<tk::ComboBox>(this);
    mic_combo->set_options({{tk::tr("System default"), ""}});
    audio_input_combo_ = audio_form->add_row(tk::tr("Microphone"), std::move(mic_combo));
    binder.bind(audio_input_combo_, &S::audio_input_device_id, SettingKey::AudioInput);

    auto spk_combo = tk::create_widget<tk::ComboBox>(this);
    spk_combo->set_options({{tk::tr("System default"), ""}});
    audio_output_combo_ = audio_form->add_row(tk::tr("Speaker"), std::move(spk_combo));
    binder.bind(audio_output_combo_, &S::audio_output_device_id, SettingKey::AudioOutput);

    // ── Camera ──────────────────────────────────────────────────────────────
    auto* cam_group = add_group(tk::tr("Camera"));
    camera_panel_ = cam_group->add_widget(tk::create_widget<CameraSettingsPanel>(this, binder));
}

MediaSection::~MediaSection()
{
    stop_camera_preview();
}

void MediaSection::set_audio_input_devices(std::vector<tk::DeviceListing> devices)
{
    audio_input_combo_->set_options(make_device_options(devices));
}

void MediaSection::set_audio_output_devices(std::vector<tk::DeviceListing> devices)
{
    audio_output_combo_->set_options(make_device_options(devices));
}

void MediaSection::set_camera_devices(std::vector<tk::DeviceListing> devices)
{
    camera_panel_->set_devices(std::move(devices));
}

void MediaSection::set_camera_capabilities(const tk::CameraCapabilities& caps)
{
    camera_panel_->set_capabilities(caps);
}

void MediaSection::set_selected_audio_input(const std::string& id)
{
    audio_input_combo_->set_selected_value(id);
}

void MediaSection::set_selected_audio_output(const std::string& id)
{
    audio_output_combo_->set_selected_value(id);
}

void MediaSection::set_selected_camera(const std::string& id)
{
    camera_panel_->camera_combo()->set_selected_value(id);
}

void MediaSection::set_selected_camera_resolution(const std::string& res)
{
    camera_panel_->resolution_combo()->set_selected_value(res);
}

void MediaSection::set_selected_camera_pixel_format(const std::string& fmt)
{
    camera_panel_->pixel_format_combo()->set_selected_value(fmt);
}

bool MediaSection::camera_preview_active() const
{
    return camera_panel_->preview_active();
}

void MediaSection::start_camera_preview()
{
    camera_panel_->start_preview();
}

void MediaSection::restart_camera_preview_if_active()
{
    camera_panel_->restart_preview_if_active();
}

void MediaSection::stop_camera_preview()
{
    camera_panel_->stop_preview();
}

} // namespace tesseract::views
