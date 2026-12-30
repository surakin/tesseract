// GStreamer screen capture backend for tk::ScreenCapture.
// X11 only. On Wayland the portal backend (screen_capture_portal.cpp) is used
// instead; this file is the fallback.
//
// Whole screen: ximagesrc ! videoconvert ! video/x-raw,format=I420 ! appsink
// One window: x11_window_capture.cpp, on a thread of its own.
//
// Frames are delivered at ~15 fps on a GStreamer streaming thread.
#include "platform/linux/i420_layout.h"
#include "platform/linux/x11_window_capture.h"
#include "platform/screen_capture.h"
#include "tk/i18n.h"

#include <gst/gst.h>
#include <gst/app/gstappsink.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr char kWindowPrefix[] = "window:";

// The X window a source id names; 0 for the screen.
std::uint32_t window_of(const std::string& source_id)
{
    std::uint32_t id = 0;
    if (source_id.starts_with(kWindowPrefix))
    {
        std::from_chars(source_id.data() + sizeof(kWindowPrefix) - 1,
                        source_id.data() + source_id.size(), id);
    }
    return id;
}

// BT.601 studio range, as ximagesrc ! videoconvert gives for the screen.
void bgra_to_i420(const std::vector<std::uint8_t>& bgra, int w, int h, const tk::I420Layout& layout,
                  std::uint8_t* out)
{
    for (int y = 0; y < h; y += 2)
    {
        for (int x = 0; x < w; x += 2)
        {
            int r = 0, g = 0, b = 0;
            for (int dy = 0; dy < 2; ++dy)
            {
                for (int dx = 0; dx < 2; ++dx)
                {
                    const auto* p =
                        bgra.data() + (static_cast<std::size_t>(y + dy) * w + x + dx) * 4;
                    out[static_cast<std::size_t>(y + dy) * layout.stride_y + x + dx] =
                        static_cast<std::uint8_t>(
                            ((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) >> 8) + 16);
                    b += p[0];
                    g += p[1];
                    r += p[2];
                }
            }
            r /= 4;
            g /= 4;
            b /= 4;
            const std::size_t uv = static_cast<std::size_t>(y / 2) * layout.stride_uv + x / 2;
            out[layout.offset_u + uv] =
                static_cast<std::uint8_t>(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            out[layout.offset_v + uv] =
                static_cast<std::uint8_t>(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }
}

class ScreenCaptureGst : public tk::ScreenCapture
{
public:
    ~ScreenCaptureGst() override
    {
        stop();
    }

    std::vector<tk::ScreenSource> enumerate_sources() override
    {
        std::vector<tk::ScreenSource> sources{
            {"screen:0", std::string(tk::tr("Entire Screen")), false}};
        for (auto& w : tk::x11::list_windows())
        {
            sources.push_back({kWindowPrefix + std::to_string(w.id), std::move(w.title), true});
        }
        return sources;
    }

    bool capture_thumbnail(const std::string& source_id, std::vector<std::uint8_t>& out_rgba,
                           std::uint32_t& out_w, std::uint32_t& out_h) override
    {
        auto grabber = tk::x11::WindowGrabber::open(window_of(source_id));
        std::vector<std::uint8_t> bgra;
        int w = 0, h = 0;
        if (!grabber || grabber->grab(bgra, w, h) != tk::x11::Grab::Ok)
        {
            return false;
        }
        const int step = std::max({1, (w + 319) / 320, (h + 199) / 200});
        out_w = static_cast<std::uint32_t>(std::max(1, w / step));
        out_h = static_cast<std::uint32_t>(std::max(1, h / step));
        out_rgba.resize(static_cast<std::size_t>(out_w) * out_h * 4);
        for (std::uint32_t y = 0; y < out_h; ++y)
        {
            for (std::uint32_t x = 0; x < out_w; ++x)
            {
                const auto* from =
                    bgra.data() + (static_cast<std::size_t>(y * step) * w + x * step) * 4;
                auto* to = out_rgba.data() + (static_cast<std::size_t>(y) * out_w + x) * 4;
                to[0] = from[2];
                to[1] = from[1];
                to[2] = from[0];
                to[3] = 0xFF;
            }
        }
        return true;
    }

    bool confirm_single_source() const override
    {
        return true; // X11 has no consent dialog of its own
    }

    void set_source(const std::string& source_id) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        source_id_ = source_id;
    }

    void set_callback(tk::ScreenCapture::FrameCallback cb) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        callback_ = std::move(cb);
    }

    void start() override
    {
        if (running_)
        {
            return;
        }

        std::string sid;
        {
            std::lock_guard<std::mutex> lk(mu_);
            sid = source_id_;
        }

        if (sid.starts_with(kWindowPrefix))
        {
            start_window_(window_of(sid));
            return;
        }

        GError* err = nullptr;
        gchar* desc = g_strdup("ximagesrc name=xsrc use-damage=false ! videoconvert ! "
                               "video/x-raw,format=I420,framerate=15/1 ! "
                               "appsink name=ssink emit-signals=true max-buffers=2 drop=true");

        pipeline_ = gst_parse_launch(desc, &err);
        g_free(desc);

        if (!pipeline_ || err)
        {
            if (err)
            {
                g_error_free(err);
            }
            if (pipeline_)
            {
                gst_object_unref(pipeline_);
                pipeline_ = nullptr;
            }
            report_failure_();
            return;
        }

        sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "ssink");
        if (!sink_)
        {
            gst_object_unref(pipeline_);
            pipeline_ = nullptr;
            report_failure_();
            return;
        }

        g_signal_connect(sink_, "new-sample", G_CALLBACK(on_new_sample_), this);
        // There is no main loop on this thread, so watch the bus where the
        // messages are posted.
        failed_once_ = false;
        GstBus* bus = gst_element_get_bus(pipeline_);
        gst_bus_set_sync_handler(bus, &ScreenCaptureGst::on_bus_message_, this, nullptr);
        gst_object_unref(bus);

        GstStateChangeReturn ret = gst_element_set_state(pipeline_, GST_STATE_PLAYING);
        if (ret == GST_STATE_CHANGE_FAILURE)
        {
            gst_object_unref(sink_);
            sink_ = nullptr;
            gst_object_unref(pipeline_);
            pipeline_ = nullptr;
            report_failure_();
            return;
        }

        running_ = true;
    }

    void stop() override
    {
        if (!running_)
        {
            return;
        }
        running_ = false;
        if (window_thread_.joinable())
        {
            {
                std::lock_guard<std::mutex> lk(mu_);
                stop_window_ = true;
            }
            stop_cv_.notify_all();
            window_thread_.join();
        }
        if (pipeline_)
        {
            gst_element_set_state(pipeline_, GST_STATE_NULL);
            if (sink_)
            {
                gst_object_unref(sink_);
                sink_ = nullptr;
            }
            gst_object_unref(pipeline_);
            pipeline_ = nullptr;
        }
    }

private:
    void start_window_(std::uint32_t id)
    {
        // Id 0 would mean the whole screen, which is not what was asked for.
        auto grabber = id != 0 ? tk::x11::WindowGrabber::open(id) : nullptr;
        if (!grabber)
        {
            report_failure_();
            return;
        }
        grabber->hold();
        stop_window_ = false;
        running_ = true;
        window_thread_ = std::thread(
            [this, grabber = std::move(grabber)]
            {
                run_window_(*grabber);
            });
    }

    void run_window_(tk::x11::WindowGrabber& grabber)
    {
        std::vector<std::uint8_t> bgra;
        std::vector<std::uint8_t> i420;
        tk::ScreenCapture::Frame frame{};
        auto next = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lk(mu_);
        while (!stop_window_)
        {
            lk.unlock();
            int w = 0, h = 0;
            const auto got = grabber.grab(bgra, w, h);
            if (got == tk::x11::Grab::Gone)
            {
                report_failure_();
                return;
            }
            if (got == tk::x11::Grab::Ok)
            {
                const auto layout = tk::i420_default_layout(w, h);
                i420.resize(layout.offset_v + layout.stride_uv * (h / 2));
                bgra_to_i420(bgra, w, h, layout, i420.data());
                frame.y = i420.data();
                frame.u = i420.data() + layout.offset_u;
                frame.v = i420.data() + layout.offset_v;
                frame.width = static_cast<std::uint32_t>(w);
                frame.height = static_cast<std::uint32_t>(h);
                frame.stride_y = static_cast<std::uint32_t>(layout.stride_y);
                frame.stride_u = static_cast<std::uint32_t>(layout.stride_uv);
                frame.stride_v = static_cast<std::uint32_t>(layout.stride_uv);
            }
            lk.lock();
            const auto cb = callback_;
            lk.unlock();
            // While the window is hidden its last picture is sent again.
            if (cb && frame.y)
            {
                cb(frame);
            }
            next = std::max(next + std::chrono::milliseconds(66), std::chrono::steady_clock::now());
            lk.lock();
            stop_cv_.wait_until(lk, next,
                                [this]
                                {
                                    return stop_window_;
                                });
        }
    }

    // The captured window or display went away, or the source gave up.
    static GstBusSyncReply on_bus_message_(GstBus*, GstMessage* msg, gpointer user_data)
    {
        auto* self = static_cast<ScreenCaptureGst*>(user_data);
        if ((GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR ||
             GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS) &&
            !self->failed_once_.exchange(true))
        {
            self->report_failure_();
        }
        return GST_BUS_PASS;
    }

    static GstFlowReturn on_new_sample_(GstElement* sink, gpointer user_data)
    {
        auto* self = static_cast<ScreenCaptureGst*>(user_data);
        GstSample* sample = gst_app_sink_pull_sample(GST_APP_SINK(sink));
        if (!sample)
        {
            return GST_FLOW_OK;
        }

        GstCaps* caps = gst_sample_get_caps(sample);
        GstStructure* s = gst_caps_get_structure(caps, 0);
        int width = 0, height = 0;
        gst_structure_get_int(s, "width", &width);
        gst_structure_get_int(s, "height", &height);

        GstBuffer* buf = gst_sample_get_buffer(sample);
        GstMapInfo map;
        if (gst_buffer_map(buf, &map, GST_MAP_READ))
        {
            tk::ScreenCapture::FrameCallback cb;
            {
                std::lock_guard<std::mutex> lk(self->mu_);
                cb = self->callback_;
            }
            if (cb)
            {
                const auto w = static_cast<std::uint32_t>(width);
                const auto h = static_cast<std::uint32_t>(height);
                const auto layout = tk::i420_default_layout(w, h);

                tk::ScreenCapture::Frame f{};
                f.y = map.data;
                f.u = map.data + layout.offset_u;
                f.v = map.data + layout.offset_v;
                f.width = w;
                f.height = h;
                f.stride_y = static_cast<std::uint32_t>(layout.stride_y);
                f.stride_u = static_cast<std::uint32_t>(layout.stride_uv);
                f.stride_v = static_cast<std::uint32_t>(layout.stride_uv);
                cb(f);
            }
            gst_buffer_unmap(buf, &map);
        }
        gst_sample_unref(sample);
        return GST_FLOW_OK;
    }

    bool running_ = false;
    std::atomic<bool> failed_once_{false};
    GstElement* pipeline_ = nullptr;
    GstElement* sink_ = nullptr;
    std::mutex mu_;
    std::string source_id_;
    tk::ScreenCapture::FrameCallback callback_;
    std::thread window_thread_;
    std::condition_variable stop_cv_;
    bool stop_window_ = false; // guarded by mu_
};

} // namespace

namespace tk
{

std::unique_ptr<ScreenCapture> make_screen_capture_gst()
{
    GstElementFactory* xi = gst_element_factory_find("ximagesrc");
    if (!xi)
    {
        return nullptr;
    }
    gst_object_unref(xi);
    return std::make_unique<ScreenCaptureGst>();
}

} // namespace tk
