#include "platform/video_capture.h"

#include "tk/i18n.h"

#include <algorithm>
#include <cstdio>

namespace tk
{

namespace
{
std::function<std::unique_ptr<VideoCapture>()>& test_factory()
{
    static std::function<std::unique_ptr<VideoCapture>()> f;
    return f;
}
} // namespace

std::unique_ptr<VideoCapture> VideoCapture::create()
{
    if (test_factory())
    {
        return test_factory()();
    }
#if defined(__linux__)
    return make_video_capture_gst();
#elif defined(__APPLE__)
    return make_video_capture_macos();
#elif defined(_WIN32)
    return make_video_capture_win32();
#else
    return nullptr;
#endif
}

CameraCapabilities VideoCapture::probe_capabilities(const std::string& device_id)
{
    if (test_factory())
    {
        return {};
    }
#if defined(__linux__)
    return probe_camera_capabilities_gst(device_id);
#elif defined(__APPLE__)
    return probe_camera_capabilities_macos(device_id);
#elif defined(_WIN32)
    return probe_camera_capabilities_win32(device_id);
#else
    (void)device_id;
    return {};
#endif
}

bool parse_camera_resolution(const std::string& s, std::uint32_t& w, std::uint32_t& h)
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

std::vector<std::string>
format_camera_resolutions(std::vector<std::pair<std::uint32_t, std::uint32_t>> dims)
{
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
    std::vector<std::string> out;
    out.reserve(dims.size());
    for (const auto& d : dims)
    {
        out.push_back(std::to_string(d.first) + "x" + std::to_string(d.second));
    }
    return out;
}

void VideoCapture::set_factory_for_testing(std::function<std::unique_ptr<VideoCapture>()> factory)
{
    test_factory() = std::move(factory);
}

void VideoCapture::set_error_callback(ErrorCallback cb)
{
    std::lock_guard<std::mutex> lk(error_cb_mu_);
    error_cb_ = std::move(cb);
}

void VideoCapture::report_error_(Error e)
{
    if (e == Error::None)
    {
        return;
    }
    Error expected = Error::None;
    if (!error_.compare_exchange_strong(expected, e, std::memory_order_acq_rel))
    {
        return;
    }
    ErrorCallback cb;
    {
        std::lock_guard<std::mutex> lk(error_cb_mu_);
        cb = error_cb_;
    }
    if (cb)
    {
        cb(e);
    }
}

std::string VideoCapture::describe(Error e)
{
    switch (e)
    {
    case Error::None:
        return {};
    case Error::NoDevice:
        return tr("No camera found.");
    case Error::Busy:
        return tr("The camera is being used by another app.");
    case Error::PermissionDenied:
        return tr("Camera access is blocked. Check your system privacy settings.");
    case Error::Failed:
        break;
    }
    return tr("The camera could not be started.");
}

} // namespace tk
