// GStreamer video capture backend for tk::VideoCapture.
// Used by both the GTK4 and Qt6 Linux shells.
//
// I420 pipeline (calls path):
//   v4l2src ! videoconvert ! videoscale !
//   video/x-raw,format=I420,width=640,height=480 ! appsink
//
// BGRA pipeline (selfie / CameraWidget path):
//   v4l2src ! videoconvert ! videoscale !
//   video/x-raw,format=BGRA,width=640,height=480 ! appsink
//
// Which pipeline is built depends on which callback is registered before
// start().  Only one callback type is active at a time.
//
// Frames are delivered on a GStreamer streaming thread; the FrameCallback /
// BgraCallback must be thread-safe.
//
// Errors: v4l2src is a live source, so a device held by another process does
// not fail set_state(PLAYING) — the failure surfaces later as an ERROR
// message on the pipeline bus, posted from the streaming thread. Nobody runs
// a GMainLoop over this bus (the Qt6 shell has none), so a sync handler
// classifies errors on the posting thread and drops every message, which
// also keeps the bus queue from growing unbounded.

#include "platform/video_capture.h"

#include <tesseract/settings.h>

#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video.h>

#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace
{

std::string fourcc_to_string(std::uint32_t f)
{
    char buf[5] = {
        static_cast<char>(f & 0xFFu),
        static_cast<char>((f >> 8) & 0xFFu),
        static_cast<char>((f >> 16) & 0xFFu),
        static_cast<char>((f >> 24) & 0xFFu),
        '\0',
    };
    std::string s(buf);
    while (!s.empty() && s.back() == ' ')
    {
        s.pop_back();
    }
    return s;
}

const char* fourcc_to_gst_format(const std::string& fourcc)
{
    struct Map
    {
        const char* v4l2;
        const char* gst;
    };
    static constexpr Map kMap[] = {
        {"YUYV", "YUY2"}, {"YU12", "I420"}, {"YV12", "YV12"}, {"NV12", "NV12"},
        {"NV21", "NV21"}, {"UYVY", "UYVY"}, {"RGB3", "RGB"},  {"BGR3", "BGR"},
    };
    for (const auto& entry : kMap)
    {
        if (fourcc == entry.v4l2)
        {
            return entry.gst;
        }
    }
    return nullptr;
}

bool has_jpegdec()
{
    GstElementFactory* f = gst_element_factory_find("jpegdec");
    if (!f)
    {
        return false;
    }
    gst_object_unref(f);
    return true;
}

std::uint32_t read_usb_speed_mbps(const char* dev_path)
{
    if (!dev_path)
    {
        return 0;
    }
    const char* slash = std::strrchr(dev_path, '/');
    const char* dev_name = slash ? slash + 1 : dev_path;
    if (!*dev_name)
    {
        return 0;
    }
    std::string speed_path = std::string("/sys/class/video4linux/") + dev_name + "/device/../speed";
    std::ifstream in(speed_path);
    std::uint32_t speed = 0;
    if (in >> speed)
    {
        return speed;
    }
    return 0;
}

bool parse_resolution(const std::string& s, std::uint32_t& w, std::uint32_t& h)
{
    unsigned pw = 0;
    unsigned ph = 0;
    int consumed = 0;
    if (!s.empty() && std::sscanf(s.c_str(), "%ux%u%n", &pw, &ph, &consumed) == 2 &&
        static_cast<std::size_t>(consumed) == s.size() && pw > 0 && ph > 0 && pw <= 7680 &&
        ph <= 4320)
    {
        w = pw;
        h = ph;
        return true;
    }
    return false;
}

class VideoCaptureGst : public tk::VideoCapture
{
public:
    ~VideoCaptureGst() override
    {
        stop();
    }

    void start() override
    {
        if (running_)
        {
            return;
        }
        clear_error_();

        const char* format = bgra_mode_ ? "BGRA" : "I420";
        const auto& settings = tesseract::Settings::instance();
        const std::string& cam_pref = settings.camera_device_id;

        std::uint32_t width = 640;
        std::uint32_t height = 480;
        parse_resolution(settings.camera_resolution, width, height);

        const tk::CameraCapabilities caps = tk::probe_camera_capabilities_gst(cam_pref);
        const bool mjpg_supported =
            has_jpegdec() && std::find(caps.pixel_formats.begin(), caps.pixel_formats.end(),
                                       "MJPG") != caps.pixel_formats.end();

        bool use_mjpg = false;
        const char* raw_gst_fmt = nullptr;
        if (!settings.camera_pixel_format.empty())
        {
            if (settings.camera_pixel_format == "MJPG" || settings.camera_pixel_format == "JPEG")
            {
                use_mjpg = has_jpegdec();
            }
            else
            {
                raw_gst_fmt = fourcc_to_gst_format(settings.camera_pixel_format);
            }
        }
        else if (mjpg_supported)
        {
            // Auto-select MJPG over raw YUV when USB link speed is <= 480 Mbps
            // (USB 2.0 or unknown) or when resolution exceeds 640x480, where
            // uncompressed YUV often hits bandwidth limits or driver quirks.
            const bool high_res = (static_cast<std::uint64_t>(width) * height) > (640ull * 480ull);
            const bool usb2_or_unknown = caps.usb_speed_mbps <= 480u;
            use_mjpg = high_res || usb2_or_unknown;
        }

        // Build pipeline with a named v4l2src; set the device property
        // programmatically after parsing to avoid pipeline injection.
        gchar* desc = nullptr;
        if (use_mjpg)
        {
            desc = g_strdup_printf("v4l2src name=cam_src ! "
                                   "image/jpeg,width=%u,height=%u;image/jpeg ! jpegdec ! "
                                   "videoconvert ! videoscale ! "
                                   "video/x-raw,format=%s,width=%u,height=%u ! "
                                   "appsink name=vsink emit-signals=true max-buffers=2 drop=true",
                                   width, height, format, width, height);
        }
        else if (raw_gst_fmt)
        {
            desc = g_strdup_printf("v4l2src name=cam_src ! "
                                   "video/x-raw,format=%s,width=%u,height=%u;video/x-raw ! "
                                   "videoconvert ! videoscale ! "
                                   "video/x-raw,format=%s,width=%u,height=%u ! "
                                   "appsink name=vsink emit-signals=true max-buffers=2 drop=true",
                                   raw_gst_fmt, width, height, format, width, height);
        }
        else
        {
            desc = g_strdup_printf("v4l2src name=cam_src ! videoconvert ! videoscale ! "
                                   "video/x-raw,format=%s,width=%u,height=%u ! "
                                   "appsink name=vsink emit-signals=true max-buffers=2 drop=true",
                                   format, width, height);
        }

        GError* err = nullptr;
        pipeline_ = gst_parse_launch(desc, &err);
        g_free(desc);

        if (pipeline_ && !cam_pref.empty())
        {
            GstElement* src_elem = gst_bin_get_by_name(GST_BIN(pipeline_), "cam_src");
            if (src_elem)
            {
                g_object_set(src_elem, "device", cam_pref.c_str(), nullptr);
                gst_object_unref(src_elem);
            }
        }

        if (!pipeline_ || err)
        {
            if (err)
            {
                g_warning("tesseract video capture: gst_parse_launch failed: %s", err->message);
                g_error_free(err);
            }
            else
            {
                g_warning("tesseract video capture: gst_parse_launch returned null");
            }
            if (pipeline_)
            {
                gst_object_unref(pipeline_);
                pipeline_ = nullptr;
            }
            report_error_(Error::Failed);
            return;
        }

        if (GstBus* bus = gst_element_get_bus(pipeline_))
        {
            gst_bus_set_sync_handler(bus, on_bus_sync_, this, nullptr);
            gst_object_unref(bus);
        }

        sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "vsink");
        if (!sink_)
        {
            g_warning("tesseract video capture: could not find appsink element");
            release_pipeline_();
            report_error_(Error::Failed);
            return;
        }

        g_signal_connect(sink_, "new-sample", G_CALLBACK(on_new_sample_), this);

        GstStateChangeReturn ret = gst_element_set_state(pipeline_, GST_STATE_PLAYING);
        if (ret == GST_STATE_CHANGE_FAILURE)
        {
            g_warning("tesseract video capture: pipeline failed to reach PLAYING state");
            // The bus handler has usually already reported a specific cause
            // (no device / busy); this generic one is dropped in that case.
            report_error_(Error::Failed);
            gst_element_set_state(pipeline_, GST_STATE_NULL);
            gst_object_unref(sink_);
            sink_ = nullptr;
            release_pipeline_();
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

        if (pipeline_)
        {
            gst_element_set_state(pipeline_, GST_STATE_NULL);
            if (sink_)
            {
                gst_object_unref(sink_);
                sink_ = nullptr;
            }
            release_pipeline_();
        }
    }

    void set_callback(tk::VideoCapture::FrameCallback cb) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        callback_ = std::move(cb);
        if (callback_)
        {
            bgra_mode_ = false;
        }
    }

    void set_bgra_callback(tk::VideoCapture::BgraCallback cb) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        bgra_callback_ = std::move(cb);
        if (bgra_callback_)
        {
            bgra_mode_ = true;
        }
    }

private:
    // Detaches the bus handler (it holds a raw `this`) and drops the pipeline.
    void release_pipeline_()
    {
        if (GstBus* bus = gst_element_get_bus(pipeline_))
        {
            gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
            gst_object_unref(bus);
        }
        gst_object_unref(pipeline_);
        pipeline_ = nullptr;
    }

    static Error classify_(const GError* err, const gchar* debug)
    {
        // v4l2src only carries errno text ("Device or resource busy",
        // "Permission denied") in the debug string, and a device another
        // process is streaming from can fail as a buffer-pool/allocation
        // error rather than GST_RESOURCE_ERROR_BUSY — so check the text first.
        std::string text = err && err->message ? err->message : "";
        if (debug)
        {
            text.append(" ").append(debug);
        }
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c)
                       {
                           return static_cast<char>(std::tolower(c));
                       });
        if (text.find("busy") != std::string::npos)
        {
            return Error::Busy;
        }
        if (text.find("permission denied") != std::string::npos)
        {
            return Error::PermissionDenied;
        }

        if (err && err->domain == GST_RESOURCE_ERROR)
        {
            switch (err->code)
            {
            case GST_RESOURCE_ERROR_BUSY:
                return Error::Busy;
            case GST_RESOURCE_ERROR_NOT_AUTHORIZED:
                return Error::PermissionDenied;
            case GST_RESOURCE_ERROR_NOT_FOUND:
            case GST_RESOURCE_ERROR_OPEN_READ:
            case GST_RESOURCE_ERROR_OPEN_READ_WRITE:
                return Error::NoDevice;
            default:
                break;
            }
        }
        return Error::Failed;
    }

    static GstBusSyncReply on_bus_sync_(GstBus*, GstMessage* msg, gpointer user_data)
    {
        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR)
        {
            auto* self = static_cast<VideoCaptureGst*>(user_data);
            GError* err = nullptr;
            gchar* debug = nullptr;
            gst_message_parse_error(msg, &err, &debug);
            g_warning("tesseract video capture: %s (%s)", err ? err->message : "?",
                      debug ? debug : "");
            self->report_error_(classify_(err, debug));
            if (err)
            {
                g_error_free(err);
            }
            g_free(debug);
        }
        return GST_BUS_DROP;
    }

    static GstFlowReturn on_new_sample_(GstElement* sink, gpointer user_data)
    {
        auto* self = static_cast<VideoCaptureGst*>(user_data);

        GstSample* sample = gst_app_sink_pull_sample(GST_APP_SINK(sink));
        if (!sample)
        {
            return GST_FLOW_OK;
        }

        GstCaps* caps = gst_sample_get_caps(sample);
        GstBuffer* buf = gst_sample_get_buffer(sample);
        GstVideoInfo info;
        if (!caps || !buf || !gst_video_info_from_caps(&info, caps))
        {
            gst_sample_unref(sample);
            return GST_FLOW_OK;
        }

        GstVideoFrame vframe;
        if (gst_video_frame_map(&vframe, &info, buf, GST_MAP_READ))
        {
            const auto w = static_cast<std::uint32_t>(GST_VIDEO_INFO_WIDTH(&info));
            const auto h = static_cast<std::uint32_t>(GST_VIDEO_INFO_HEIGHT(&info));

            if (self->bgra_mode_)
            {
                tk::VideoCapture::BgraCallback bgra_cb;
                {
                    std::lock_guard<std::mutex> lk(self->mu_);
                    bgra_cb = self->bgra_callback_;
                }
                if (bgra_cb && w > 0 && h > 0)
                {
                    const auto* src =
                        static_cast<const std::uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&vframe, 0));
                    const auto stride =
                        static_cast<std::size_t>(GST_VIDEO_FRAME_PLANE_STRIDE(&vframe, 0));
                    const std::size_t row_bytes = static_cast<std::size_t>(w) * 4;
                    if (stride == row_bytes)
                    {
                        bgra_cb(src, w, h);
                    }
                    else
                    {
                        std::vector<std::uint8_t> tight(row_bytes * h);
                        for (std::uint32_t y = 0; y < h; ++y)
                        {
                            std::memcpy(tight.data() + y * row_bytes, src + y * stride, row_bytes);
                        }
                        bgra_cb(tight.data(), w, h);
                    }
                }
            }
            else
            {
                tk::VideoCapture::FrameCallback cb;
                {
                    std::lock_guard<std::mutex> lk(self->mu_);
                    cb = self->callback_;
                }
                if (cb && w > 0 && h > 0)
                {
                    tk::VideoCapture::Frame f{};
                    f.y = static_cast<const std::uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&vframe, 0));
                    f.u = static_cast<const std::uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&vframe, 1));
                    f.v = static_cast<const std::uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&vframe, 2));
                    f.width = w;
                    f.height = h;
                    f.stride_y =
                        static_cast<std::uint32_t>(GST_VIDEO_FRAME_PLANE_STRIDE(&vframe, 0));
                    f.stride_u =
                        static_cast<std::uint32_t>(GST_VIDEO_FRAME_PLANE_STRIDE(&vframe, 1));
                    f.stride_v =
                        static_cast<std::uint32_t>(GST_VIDEO_FRAME_PLANE_STRIDE(&vframe, 2));
                    cb(f);
                }
            }
            gst_video_frame_unmap(&vframe);
        }

        gst_sample_unref(sample);
        return GST_FLOW_OK;
    }

    bool running_ = false;
    bool bgra_mode_ = false;
    GstElement* pipeline_ = nullptr;
    GstElement* sink_ = nullptr;
    std::mutex mu_;
    tk::VideoCapture::FrameCallback callback_;
    tk::VideoCapture::BgraCallback bgra_callback_;
};

} // namespace

namespace tk
{

std::unique_ptr<VideoCapture> make_video_capture_gst()
{
    // Quick check: if v4l2src element is not installed, don't even try.
    GstElementFactory* f = gst_element_factory_find("v4l2src");
    if (!f)
    {
        return nullptr;
    }
    gst_object_unref(f);
    return std::make_unique<VideoCaptureGst>();
}

CameraCapabilities probe_camera_capabilities_gst(const std::string& device_id)
{
    CameraCapabilities caps;
    const char* path = device_id.empty() ? "/dev/video0" : device_id.c_str();
    caps.usb_speed_mbps = read_usb_speed_mbps(path);

    int fd = ::open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
    {
        return caps;
    }

    std::vector<std::pair<std::uint32_t, std::uint32_t>> dims;
    v4l2_fmtdesc fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    while (::ioctl(fd, VIDIOC_ENUM_FMT, &fmt) == 0)
    {
        std::string fourcc = fourcc_to_string(fmt.pixelformat);
        if (!fourcc.empty() && std::find(caps.pixel_formats.begin(), caps.pixel_formats.end(),
                                         fourcc) == caps.pixel_formats.end())
        {
            caps.pixel_formats.push_back(fourcc);
        }

        v4l2_frmsizeenum fsize{};
        fsize.pixel_format = fmt.pixelformat;
        while (::ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fsize) == 0)
        {
            if (fsize.type == V4L2_FRMSIZE_TYPE_DISCRETE)
            {
                std::pair<std::uint32_t, std::uint32_t> d{fsize.discrete.width,
                                                          fsize.discrete.height};
                if (std::find(dims.begin(), dims.end(), d) == dims.end())
                {
                    dims.push_back(d);
                }
            }
            else if (fsize.type == V4L2_FRMSIZE_TYPE_STEPWISE ||
                     fsize.type == V4L2_FRMSIZE_TYPE_CONTINUOUS)
            {
                static constexpr std::pair<std::uint32_t, std::uint32_t> kCommon[] = {
                    {320, 240}, {640, 480}, {800, 600}, {1280, 720}, {1920, 1080},
                };
                for (const auto& c : kCommon)
                {
                    if (c.first >= fsize.stepwise.min_width &&
                        c.first <= fsize.stepwise.max_width &&
                        c.second >= fsize.stepwise.min_height &&
                        c.second <= fsize.stepwise.max_height &&
                        std::find(dims.begin(), dims.end(), c) == dims.end())
                    {
                        dims.push_back(c);
                    }
                }
                break;
            }
            ++fsize.index;
        }
        ++fmt.index;
    }
    ::close(fd);

    std::sort(dims.begin(), dims.end(),
              [](const auto& a, const auto& b)
              {
                  const std::uint64_t area_a = static_cast<std::uint64_t>(a.first) * a.second;
                  const std::uint64_t area_b = static_cast<std::uint64_t>(b.first) * b.second;
                  if (area_a != area_b)
                  {
                      return area_a < area_b;
                  }
                  return a.first < b.first;
              });

    for (const auto& d : dims)
    {
        caps.resolutions.push_back(std::to_string(d.first) + "x" + std::to_string(d.second));
    }
    return caps;
}

} // namespace tk
