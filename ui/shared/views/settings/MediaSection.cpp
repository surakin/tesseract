#include "MediaSection.h"

#include "SettingsGroup.h"

#include "tk/canvas.h"
#include "tk/form_layout.h"
#include "tk/host.h"
#include "tk/i18n.h"
#include "tk/layout.h"
#include "tesseract/settings.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tesseract::views
{

namespace
{
using MP = tesseract::Settings::MediaPreviews;

std::vector<tk::ComboBox::Option> make_device_options(const std::vector<tk::DeviceListing>& devices)
{
    std::vector<tk::ComboBox::Option> opts;
    opts.push_back({tk::tr("System default"), ""});
    for (const auto& d : devices)
    {
        opts.push_back({d.display_name, d.id});
    }
    return opts;
}

std::vector<tk::ComboBox::Option> make_cap_options(const std::vector<std::string>& items,
                                                   std::string auto_label)
{
    std::vector<tk::ComboBox::Option> opts;
    opts.push_back({std::move(auto_label), ""});
    for (const auto& item : items)
    {
        opts.push_back({item, item});
    }
    return opts;
}
} // namespace

class CameraPreviewWidget : public tk::Widget
{
public:
    CameraPreviewWidget() = default;
    ~CameraPreviewWidget() override
    {
        stop();
    }

    bool active() const
    {
        return active_;
    }

    void start()
    {
        stop();
        active_ = true;
        error_ = tk::VideoCapture::Error::None;
        {
            std::lock_guard<std::mutex> lk(frame_mu_);
            last_bgra_.clear();
            frame_w_ = 0;
            frame_h_ = 0;
        }

        capture_ = tk::VideoCapture::create();
        if (!capture_)
        {
            error_ = tk::VideoCapture::Error::NoDevice;
            return;
        }

        capture_->set_bgra_callback(
            [this](const std::uint8_t* bgra, std::uint32_t w, std::uint32_t h)
            {
                std::lock_guard<std::mutex> lk(frame_mu_);
                last_bgra_.assign(bgra, bgra + static_cast<std::size_t>(w) * h * 4);
                frame_w_ = w;
                frame_h_ = h;
            });

        capture_->start();
        check_error_();
    }

    void stop()
    {
        active_ = false;
        if (capture_)
        {
            capture_->stop();
            capture_.reset();
        }
        error_ = tk::VideoCapture::Error::None;
        std::lock_guard<std::mutex> lk(frame_mu_);
        last_bgra_.clear();
        frame_w_ = 0;
        frame_h_ = 0;
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override
    {
        const float w = std::min(240.0f, constraints.w > 0.0f ? constraints.w : 240.0f);
        return {w, 150.0f};
    }

    void paint_before_children(tk::PaintCtx& ctx) override
    {
        const tk::Rect b = bounds_;
        const tk::Color bg = active_ ? tk::Color::rgba(0, 0, 0, 210) : ctx.theme.palette.chip_bg;
        ctx.canvas.fill_rounded_rect(b, 8.0f, bg);
        ctx.canvas.stroke_rounded_rect(b, 8.0f, ctx.theme.palette.border, 1.0f);

        if (!active_)
        {
            paint_centered_text_(ctx, tk::tr("Preview off"), ctx.theme.palette.text_muted);
            return;
        }

        check_error_();
        if (error_ != tk::VideoCapture::Error::None)
        {
            paint_centered_text_(ctx, tk::VideoCapture::describe(error_),
                                 tk::Color::rgba(255, 255, 255, 230));
            return;
        }

        bool drew = false;
        {
            std::lock_guard<std::mutex> lk(frame_mu_);
            if (!last_bgra_.empty() && frame_w_ > 0 && frame_h_ > 0)
            {
                const float cam_w = static_cast<float>(frame_w_);
                const float cam_h = static_cast<float>(frame_h_);
                const float scale = std::min(b.w / cam_w, b.h / cam_h);
                const float pw = cam_w * scale;
                const float ph = cam_h * scale;
                const tk::Rect dst{b.x + (b.w - pw) * 0.5f, b.y + (b.h - ph) * 0.5f, pw, ph};
                ctx.canvas.push_clip_rounded_rect(b, 8.0f);
                ctx.canvas.draw_bgra_premult_pixels(last_bgra_.data(), frame_w_, frame_h_, dst,
                                                    /*flip_h=*/true);
                ctx.canvas.pop_clip();
                drew = true;
            }
        }

        if (!drew)
        {
            paint_centered_text_(ctx, tk::tr("Starting camera..."),
                                 tk::Color::rgba(255, 255, 255, 180));
        }

        if (ctx.host)
        {
            ctx.host->request_repaint();
        }
    }

private:
    void check_error_()
    {
        if (!capture_ || error_ != tk::VideoCapture::Error::None)
        {
            return;
        }
        const auto err = capture_->error();
        if (err == tk::VideoCapture::Error::None)
        {
            return;
        }
        error_ = err;
        capture_->stop();
        capture_.reset();
    }

    void paint_centered_text_(tk::PaintCtx& ctx, const std::string& text, tk::Color color) const
    {
        tk::TextStyle st;
        st.role = tk::FontRole::Caption;
        st.halign = tk::TextHAlign::Leading;
        st.valign = tk::TextVAlign::Top;
        st.max_width = std::max(0.0f, bounds_.w - 16.0f);
        if (auto lo = ctx.factory.build_text(text, st))
        {
            const tk::Size sz = lo->measure();
            ctx.canvas.draw_text(
                *lo, {bounds_.x + (bounds_.w - sz.w) * 0.5f, bounds_.y + (bounds_.h - sz.h) * 0.5f},
                color);
        }
    }

    bool active_ = false;
    tk::VideoCapture::Error error_ = tk::VideoCapture::Error::None;
    std::unique_ptr<tk::VideoCapture> capture_;
    std::mutex frame_mu_;
    std::vector<std::uint8_t> last_bgra_;
    std::uint32_t frame_w_ = 0;
    std::uint32_t frame_h_ = 0;
};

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
    auto* cam_form = cam_group->add_widget(tk::create_widget<tk::FormLayout>(this));
    cam_form->set_label_gap(8.0f).set_spacing(8.0f);

    auto cam_combo = tk::create_widget<tk::ComboBox>(this);
    cam_combo->set_options({{tk::tr("System default"), ""}});
    camera_combo_ = cam_form->add_row(tk::tr("Device"), std::move(cam_combo));
    binder.bind(camera_combo_, &S::camera_device_id, SettingKey::Camera);

    auto res_combo = tk::create_widget<tk::ComboBox>(this);
    res_combo->set_options({{tk::tr("Auto"), ""}});
    res_combo->set_enabled(false);
    resolution_combo_ = cam_form->add_row(tk::tr("Resolution"), std::move(res_combo));
    binder.bind(resolution_combo_, &S::camera_resolution, SettingKey::CameraResolution);

    auto fmt_combo = tk::create_widget<tk::ComboBox>(this);
    fmt_combo->set_options({{tk::tr("Auto"), ""}});
    fmt_combo->set_enabled(false);
    pixel_format_combo_ = cam_form->add_row(tk::tr("Pixel format"), std::move(fmt_combo));
    binder.bind(pixel_format_combo_, &S::camera_pixel_format, SettingKey::CameraPixelFormat);

    auto preview_row = tk::create_widget<tk::HBox>(this);
    preview_row->set_spacing(12.0f).set_cross(tk::Cross::Center);
    auto preview = tk::create_widget<CameraPreviewWidget>(this);
    preview_widget_ = preview_row->add_child(std::move(preview));

    auto btn = tk::create_widget<tk::Button>(this, tk::tr("Preview"));
    btn->set_on_click(
        [this]
        {
            if (!preview_widget_ || !preview_btn_)
            {
                return;
            }
            if (preview_widget_->active())
            {
                stop_camera_preview();
            }
            else
            {
                preview_widget_->start();
                preview_btn_->set_label(tk::tr("Stop preview"));
            }
        });
    preview_btn_ = preview_row->add_child(std::move(btn));
    cam_group->add_widget(std::move(preview_row));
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
    camera_combo_->set_options(make_device_options(devices));
}

void MediaSection::set_camera_capabilities(const tk::CameraCapabilities& caps)
{
    resolution_combo_->set_options(make_cap_options(caps.resolutions, tk::tr("Auto")));
    resolution_combo_->set_enabled(!caps.resolutions.empty());
    pixel_format_combo_->set_options(make_cap_options(caps.pixel_formats, tk::tr("Auto")));
    pixel_format_combo_->set_enabled(!caps.pixel_formats.empty());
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
    camera_combo_->set_selected_value(id);
}

void MediaSection::set_selected_camera_resolution(const std::string& res)
{
    resolution_combo_->set_selected_value(res);
}

void MediaSection::set_selected_camera_pixel_format(const std::string& fmt)
{
    pixel_format_combo_->set_selected_value(fmt);
}

void MediaSection::restart_camera_preview_if_active()
{
    if (preview_widget_ && preview_widget_->active())
    {
        preview_widget_->start();
    }
}

void MediaSection::stop_camera_preview()
{
    if (preview_widget_ && preview_widget_->active())
    {
        preview_widget_->stop();
    }
    if (preview_btn_)
    {
        preview_btn_->set_label(tk::tr("Preview"));
    }
}

} // namespace tesseract::views
