#include "CameraSettingsPanel.h"

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/host.h"
#include "tk/i18n.h"
#include "tesseract/paths.h"
#include "tesseract/settings.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace tesseract::views
{

namespace
{
constexpr float kCamPanelPreviewMaxW = 240.0f;
constexpr float kCamPanelPreviewAspect = 150.0f / 240.0f;
constexpr float kCamPanelPreviewShare = 0.42f;
constexpr float kCamPanelColumnGap = 16.0f;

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
float preview_width(float total)
{
    return std::max(0.0f, std::min(kCamPanelPreviewMaxW, total * kCamPanelPreviewShare));
}
} // namespace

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
        if (!suspended_)
        {
            open_();
        }
    }

    void set_suspended(bool suspended)
    {
        if (suspended == suspended_)
        {
            return;
        }
        suspended_ = suspended;
        if (!active_)
        {
            return;
        }
        if (suspended_)
        {
            release_();
        }
        else
        {
            open_();
        }
    }

private:
    void open_()
    {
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

        // Frames and errors arrive on the capture thread; one repaint is queued
        // at a time.
        auto redraw = [h = host(), weak = tk::track(this),
                       queued = std::make_shared<std::atomic<bool>>(false)]
        {
            if (!h || queued->exchange(true))
            {
                return;
            }
            h->post_to_ui(
                [weak, queued]
                {
                    queued->store(false);
                    if (auto self = weak.lock(); self && self->host())
                    {
                        self->host()->request_repaint();
                    }
                });
        };
        capture_->set_bgra_callback(
            [this, redraw](const std::uint8_t* bgra, std::uint32_t w, std::uint32_t h)
            {
                {
                    std::lock_guard<std::mutex> lk(frame_mu_);
                    last_bgra_.assign(bgra, bgra + static_cast<std::size_t>(w) * h * 4);
                    frame_w_ = w;
                    frame_h_ = h;
                }
                redraw();
            });
        capture_->set_error_callback(
            [redraw](tk::VideoCapture::Error)
            {
                redraw();
            });

        capture_->start();
        check_error_();
    }

    void release_()
    {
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

public:
    void stop()
    {
        active_ = false;
        release_();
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
    bool suspended_ = false;
    tk::VideoCapture::Error error_ = tk::VideoCapture::Error::None;
    std::unique_ptr<tk::VideoCapture> capture_;
    std::mutex frame_mu_;
    std::vector<std::uint8_t> last_bgra_;
    std::uint32_t frame_w_ = 0;
    std::uint32_t frame_h_ = 0;
};

CameraSettingsPanel::CameraSettingsPanel(SettingBinder& binder)
{
    using S = tesseract::Settings;

    form_ = add_child(tk::create_widget<tk::FormLayout>(this));
    form_->set_label_gap(8.0f).set_spacing(8.0f);

    auto cam = tk::create_widget<tk::ComboBox>(this);
    cam->set_options({{tk::tr("System default"), ""}});
    camera_combo_ = form_->add_row(tk::tr("Device"), std::move(cam));
    binder.bind(camera_combo_, &S::camera_device_id, SettingKey::Camera);

    auto res = tk::create_widget<tk::ComboBox>(this);
    res->set_options({{tk::tr("Auto"), ""}});
    res->set_enabled(false);
    resolution_combo_ = form_->add_row(tk::tr("Resolution"), std::move(res));
    binder.bind(resolution_combo_, &S::camera_resolution, SettingKey::CameraResolution);

    auto fmt = tk::create_widget<tk::ComboBox>(this);
    fmt->set_options({{tk::tr("Auto"), ""}});
    fmt->set_enabled(false);
    pixel_format_combo_ = form_->add_row(tk::tr("Pixel format"), std::move(fmt));
    binder.bind(pixel_format_combo_, &S::camera_pixel_format, SettingKey::CameraPixelFormat);

    preview_ = add_child(tk::create_widget<CameraPreviewWidget>(this));
    link_->panel = this;
}

CameraSettingsPanel::~CameraSettingsPanel()
{
    std::lock_guard lock(link_->mutex);
    link_->panel = nullptr;
}

void CameraSettingsPanel::probe_(const std::string& device_id,
                                 std::function<void(tk::CameraCapabilities)> then)
{
    const unsigned serial = ++probe_serial_;
    tk::probe_camera_capabilities_async(
        device_id,
        [link = link_, serial, then = std::move(then)](tk::CameraCapabilities caps)
        {
            // Held across the post so the panel (and its host) can't go.
            std::lock_guard lock(link->mutex);
            if (!link->panel || !link->panel->host())
            {
                return;
            }
            link->panel->host()->post_to_ui(
                [link, serial, then, caps = std::move(caps)]
                {
                    // On the UI thread, where the panel is destroyed.
                    auto* panel = link->panel;
                    if (panel && serial == panel->probe_serial_)
                    {
                        then(caps);
                    }
                });
        });
}

void CameraSettingsPanel::set_devices(std::vector<tk::DeviceListing> devices)
{
    camera_combo_->set_options(make_device_options(devices));
}

void CameraSettingsPanel::set_capabilities(tk::CameraCapabilities caps)
{
    caps_ = std::move(caps);
    const auto& s = tesseract::Settings::instance();
    const auto formats = caps_.pixel_formats();
    pixel_format_combo_->set_options(make_cap_options(formats, tk::tr("Auto")));
    pixel_format_combo_->set_enabled(!formats.empty());
    pixel_format_combo_->set_selected_value(s.camera_pixel_format);
    update_resolution_options_();
}

void CameraSettingsPanel::update_resolution_options_()
{
    const auto& s = tesseract::Settings::instance();
    const auto sizes = caps_.resolutions_for(s.camera_pixel_format);
    resolution_combo_->set_options(make_cap_options(sizes, tk::tr("Auto")));
    resolution_combo_->set_enabled(!sizes.empty());
    resolution_combo_->set_selected_value(s.camera_resolution);
}

void CameraSettingsPanel::refresh()
{
    const auto& id = tesseract::Settings::instance().camera_device_id;
    camera_combo_->set_selected_value(id);
    const bool resume = std::exchange(resume_preview_, false);
    probe_(id,
           [this, resume](tk::CameraCapabilities caps)
           {
               set_capabilities(std::move(caps));
               if (resume)
               {
                   preview_->start();
               }
           });
}

void CameraSettingsPanel::apply_change(SettingKey key)
{
    if (key != SettingKey::Camera && key != SettingKey::CameraResolution &&
        key != SettingKey::CameraPixelFormat)
    {
        return;
    }
    if (key == SettingKey::Camera)
    {
        // Release the old device before probing the new one: both run in order
        // on the camera thread.
        resume_preview_ = resume_preview_ || preview_active();
        preview_->stop();
        probe_(tesseract::Settings::instance().camera_device_id,
               [this, key](tk::CameraCapabilities caps)
               {
                   caps_ = std::move(caps);
                   finish_change_(key, std::exchange(resume_preview_, false));
               });
        return;
    }
    finish_change_(key, preview_active());
}

void CameraSettingsPanel::finish_change_(SettingKey key, bool restart_preview)
{
    auto& s = tesseract::Settings::instance();
    const auto offered = [](const std::vector<std::string>& list, const std::string& v)
    {
        return v.empty() || std::find(list.begin(), list.end(), v) != list.end();
    };
    const std::string old_format = s.camera_pixel_format;
    const std::string old_resolution = s.camera_resolution;

    if (key == SettingKey::Camera && !offered(caps_.pixel_formats(), s.camera_pixel_format))
    {
        s.camera_pixel_format.clear();
    }
    if (key != SettingKey::CameraResolution)
    {
        if (!offered(caps_.resolutions_for(s.camera_pixel_format), s.camera_resolution))
        {
            s.camera_resolution.clear();
        }
        set_capabilities(std::move(caps_));
    }
    // The change that brought us here was saved before the probe answered.
    if (s.camera_pixel_format != old_format || s.camera_resolution != old_resolution)
    {
        s.save_to_disk(tesseract::config_dir());
    }
    if (restart_preview)
    {
        preview_->start();
    }
}

bool CameraSettingsPanel::preview_active() const
{
    return preview_->active();
}

void CameraSettingsPanel::start_preview()
{
    if (!preview_->active())
    {
        preview_->start();
    }
}

void CameraSettingsPanel::restart_preview_if_active()
{
    if (preview_->active())
    {
        preview_->start();
    }
}

void CameraSettingsPanel::stop_preview()
{
    resume_preview_ = false;
    if (preview_->active())
    {
        preview_->stop();
    }
}

void CameraSettingsPanel::set_suspended(bool suspended)
{
    preview_->set_suspended(suspended);
}

tk::Size CameraSettingsPanel::measure(tk::LayoutCtx& ctx, tk::Size constraints)
{
    const float pw = preview_width(constraints.w);
    const tk::Size form =
        form_->measure(ctx, {constraints.w - pw - kCamPanelColumnGap, constraints.h});
    return {constraints.w, std::max(form.h, pw * kCamPanelPreviewAspect)};
}

void CameraSettingsPanel::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;
    const float pw = preview_width(bounds.w);
    const float form_w = std::max(0.0f, bounds.w - pw - kCamPanelColumnGap);
    const tk::Size form = form_->measure(ctx, {form_w, bounds.h});
    form_->arrange(ctx, {bounds.x, bounds.y, form_w, form.h});
    preview_->arrange(ctx, {bounds.x + bounds.w - pw, bounds.y, pw, pw * kCamPanelPreviewAspect});
}

} // namespace tesseract::views
