// Win32 video capture backend for tk::VideoCapture.
// Uses Media Foundation IMFSourceReader in async (callback) mode.
//
// I420 mode (calls path): requests MFVideoFormat_I420, falls back to NV12
// with software de-interleave. Used by rtc_push_video_frame_i420.
//
// BGRA mode (selfie / CameraWidget): requests MFVideoFormat_ARGB32 (stored
// B,G,R,A in little-endian memory — i.e., native BGRA). The Video Processor
// MFT (enabled via MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING) handles
// the YUV→ARGB32 conversion; the Color Converter DSP (ENABLE_VIDEO_PROCESSING)
// does NOT support ARGB32 output and must not be used here.
//
// Frames are delivered on the MF reader thread via OnReadSample; the
// FrameCallback / BgraCallback must be thread-safe.
//
// Errors: a camera held by another app usually activates fine and only fails
// once streaming starts, as a failed OnReadSample (device locked / hardware
// MFT failed to start). That source is dead — re-issuing ReadSample just
// fails again forever — so the first failure is reported and reading stops.

#include "platform/video_capture.h"

#include <tesseract/settings.h>

#include "tesseract/win32/windows_enable.h"
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include "tesseract/win32/windows_disable.h"
#include "tesseract/win32.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

namespace
{
// The SDK declares this as a negative enumerator; the reader APIs take a DWORD.
constexpr DWORD kFirstVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

std::string mf_subtype_name(const GUID& sub)
{
    struct Map
    {
        const GUID* guid;
        const char* name;
    };
    static const Map kMap[] = {
        {&MFVideoFormat_MJPG, "MJPG"},     {&MFVideoFormat_YUY2, "YUY2"},
        {&MFVideoFormat_NV12, "NV12"},     {&MFVideoFormat_I420, "I420"},
        {&MFVideoFormat_IYUV, "IYUV"},     {&MFVideoFormat_UYVY, "UYVY"},
        {&MFVideoFormat_RGB24, "RGB24"},   {&MFVideoFormat_RGB32, "RGB32"},
        {&MFVideoFormat_ARGB32, "ARGB32"},
    };
    for (const auto& entry : kMap)
    {
        if (IsEqualGUID(sub, *entry.guid))
        {
            return entry.name;
        }
    }
    // Standard MF FourCC GUIDs encode the 4CC in Data1 with Data2==0, Data3==0x0010.
    if (sub.Data2 == 0x0000 && sub.Data3 == 0x0010)
    {
        char buf[5] = {
            static_cast<char>(sub.Data1 & 0xFFu),
            static_cast<char>((sub.Data1 >> 8) & 0xFFu),
            static_cast<char>((sub.Data1 >> 16) & 0xFFu),
            static_cast<char>((sub.Data1 >> 24) & 0xFFu),
            '\0',
        };
        bool printable = true;
        for (int i = 0; i < 4; ++i)
        {
            if (!std::isprint(static_cast<unsigned char>(buf[i])))
            {
                printable = false;
                break;
            }
        }
        if (printable)
        {
            std::string s(buf);
            while (!s.empty() && s.back() == ' ')
            {
                s.pop_back();
            }
            return s;
        }
    }
    return {};
}

HRESULT activate_mf_source(const std::string& pref, IMFMediaSource** out_source)
{
    *out_source = nullptr;
    IMFAttributes* dev_attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&dev_attrs, 1);
    if (FAILED(hr))
    {
        return hr;
    }
    dev_attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                       MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(dev_attrs, &devices, &count);
    dev_attrs->Release();
    if (FAILED(hr) || count == 0)
    {
        return count == 0 ? MF_E_NOT_FOUND : hr;
    }

    UINT32 selected = 0;
    if (!pref.empty())
    {
        int n = MultiByteToWideChar(CP_UTF8, 0, pref.c_str(), -1, nullptr, 0);
        if (n > 1)
        {
            std::wstring wpref(static_cast<std::size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, pref.c_str(), -1, wpref.data(), n);
            wpref.resize(static_cast<std::size_t>(n - 1));
            for (UINT32 i = 0; i < count; ++i)
            {
                WCHAR* sym = nullptr;
                UINT32 sym_len = 0;
                if (SUCCEEDED(devices[i]->GetAllocatedString(
                        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &sym, &sym_len)))
                {
                    bool match = (wpref == sym);
                    CoTaskMemFree(sym);
                    if (match)
                    {
                        selected = i;
                        break;
                    }
                }
            }
        }
    }

    hr = devices[selected]->ActivateObject(IID_PPV_ARGS(out_source));
    for (UINT32 i = 0; i < count; ++i)
    {
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    return hr;
}

// Converts NV12 (Y + interleaved UV) → I420 (Y + planar U + planar V).
void nv12_to_i420(const std::uint8_t* src_y, std::uint32_t src_stride_y, const std::uint8_t* src_uv,
                  std::uint32_t src_stride_uv, std::uint32_t w, std::uint32_t h,
                  std::uint8_t* dst_y, std::uint8_t* dst_u, std::uint8_t* dst_v)
{
    for (std::uint32_t row = 0; row < h; ++row)
    {
        std::memcpy(dst_y + row * w, src_y + row * src_stride_y, w);
    }

    const std::uint32_t h_uv = (h + 1) / 2;
    const std::uint32_t w_uv = (w + 1) / 2;
    for (std::uint32_t row = 0; row < h_uv; ++row)
    {
        const std::uint8_t* uv = src_uv + row * src_stride_uv;
        std::uint8_t* u = dst_u + row * w_uv;
        std::uint8_t* v = dst_v + row * w_uv;
        for (std::uint32_t col = 0; col < w_uv; ++col)
        {
            u[col] = uv[col * 2];
            v[col] = uv[col * 2 + 1];
        }
    }
}

// HRESULT_FROM_WIN32 is an inline function in current SDKs, so it can't be a
// case label — hence the if-chain.
tk::VideoCapture::Error classify_hr(HRESULT hr)
{
    using Error = tk::VideoCapture::Error;
    if (hr == MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED || hr == MF_E_HW_MFT_FAILED_START_STREAMING ||
        hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || hr == HRESULT_FROM_WIN32(ERROR_BUSY))
    {
        return Error::Busy;
    }
    if (hr == E_ACCESSDENIED)
    {
        return Error::PermissionDenied;
    }
    if (hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED ||
        hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) ||
        hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
    {
        return Error::NoDevice;
    }
    return Error::Failed;
}

class VideoCaptureWin32;

// What Media Foundation holds. It can outlive the capture (a late Release, or
// an OnFlush after stop() gave up waiting), so it is refcounted on its own and
// cut loose when the capture goes.
class ReaderCallback : public IMFSourceReaderCallback
{
public:
    explicit ReaderCallback(VideoCaptureWin32* owner) : owner_(owner)
    {
    }

    // Returns once no call into the owner is running.
    void detach()
    {
        std::lock_guard lock(mutex_);
        owner_ = nullptr;
    }

    // IUnknown
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return InterlockedIncrement(&ref_count_);
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG n = InterlockedDecrement(&ref_count_);
        if (n == 0)
        {
            delete this;
        }
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (riid == IID_IUnknown || riid == IID_IMFSourceReaderCallback)
        {
            *ppv = static_cast<IMFSourceReaderCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    // IMFSourceReaderCallback
    HRESULT STDMETHODCALLTYPE OnEvent(DWORD, IMFMediaEvent*) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnFlush(DWORD) override;
    HRESULT STDMETHODCALLTYPE OnReadSample(HRESULT hr, DWORD stream_index, DWORD stream_flags,
                                           LONGLONG timestamp, IMFSample* sample) override;

private:
    virtual ~ReaderCallback() = default;

    LONG ref_count_ = 1;
    // Recursive: a frame or error handler may tear the capture down.
    std::recursive_mutex mutex_;
    VideoCaptureWin32* owner_;
};

class VideoCaptureWin32 : public tk::VideoCapture
{
public:
    VideoCaptureWin32()
    {
        events_.Attach(new ReaderCallback(this));
    }
    ~VideoCaptureWin32() override
    {
        stop();
        events_->detach();
    }

    void on_flush()
    {
        {
            std::lock_guard<std::mutex> lk(mu_);
            flush_done_ = true;
        }
        flush_cv_.notify_all();
    }

    void on_read_sample(HRESULT hr, DWORD stream_flags, IMFSample* sample)
    {
        if (running_.load() && (FAILED(hr) || (stream_flags & MF_SOURCE_READERF_ERROR)))
        {
            // Dead source: stop reading (no ReadSample re-issue) and report.
            // stop() still releases the reader when the owner reacts.
            report_error_(FAILED(hr) ? classify_hr(hr) : Error::Failed);
            return;
        }
        if (running_.load() && (stream_flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
        {
            // The device changed format mid-stream: the frame size is stale.
            IMFMediaType* changed = nullptr;
            if (reader_ && SUCCEEDED(reader_->GetCurrentMediaType(kFirstVideoStream, &changed)) &&
                changed)
            {
                MFGetAttributeSize(changed, MF_MT_FRAME_SIZE, &frame_w_, &frame_h_);
                changed->Release();
            }
        }
        if (!running_.load() || !sample)
        {
            if (reader_ && running_.load())
            {
                reader_->ReadSample(kFirstVideoStream, 0, nullptr, nullptr, nullptr, nullptr);
            }
            return;
        }

        IMFMediaBuffer* buf = nullptr;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)))
        {
            BYTE* data = nullptr;
            DWORD max_len = 0, cur_len = 0;
            if (SUCCEEDED(buf->Lock(&data, &max_len, &cur_len)))
            {
                if (bgra_mode_)
                {
                    deliver_bgra_(reinterpret_cast<std::uint8_t*>(data), cur_len);
                }
                else
                {
                    deliver_i420_(reinterpret_cast<std::uint8_t*>(data), cur_len);
                }
                buf->Unlock();
            }
            buf->Release();
        }

        if (reader_ && running_.load())
        {
            reader_->ReadSample(kFirstVideoStream, 0, nullptr, nullptr, nullptr, nullptr);
        }
    }

    void set_callback(tk::VideoCapture::FrameCallback cb) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        callback_ = std::move(cb);
        bgra_mode_ = false;
    }

    void set_bgra_callback(tk::VideoCapture::BgraCallback cb) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        bgra_callback_ = std::move(cb);
        bgra_mode_ = true;
    }

    void start() override
    {
        if (running_.load())
        {
            return;
        }
        clear_error_();

        IMFAttributes* attrs = nullptr;
        MFCreateAttributes(&attrs, 3);
        attrs->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, events_.Get());
        // MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING inserts the Video
        // Processor MFT, which supports ARGB32 output. The basic
        // MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING uses the Color Converter DSP
        // which does NOT list ARGB32 as a supported output type, so
        // SetCurrentMediaType(ARGB32) silently falls back to the camera's native
        // packed-YUV format with that flag.
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);

        const auto& settings = tesseract::Settings::instance();
        IMFMediaSource* source = nullptr;
        HRESULT hr = activate_mf_source(settings.camera_device_id, &source);
        if (!source)
        {
            attrs->Release();
            report_error_(hr == MF_E_NOT_FOUND ? Error::NoDevice
                                               : (FAILED(hr) ? classify_hr(hr) : Error::Failed));
            return;
        }

        hr = MFCreateSourceReaderFromMediaSource(source, attrs, &reader_);
        if (FAILED(hr))
        {
            source->Shutdown();
        }
        source->Release();
        attrs->Release();
        if (FAILED(hr))
        {
            reader_ = nullptr;
            report_error_(classify_hr(hr));
            return;
        }

        std::uint32_t width = 640;
        std::uint32_t height = 480;
        const bool has_res = tk::parse_camera_resolution(settings.camera_resolution, width, height);

        if (has_res || !settings.camera_pixel_format.empty())
        {
            IMFMediaType* best_native = nullptr;
            for (DWORD idx = 0;; ++idx)
            {
                IMFMediaType* nt = nullptr;
                if (FAILED(reader_->GetNativeMediaType(kFirstVideoStream, idx, &nt)))
                {
                    break;
                }
                UINT32 nw = 0;
                UINT32 nh = 0;
                GUID sub = GUID_NULL;
                MFGetAttributeSize(nt, MF_MT_FRAME_SIZE, &nw, &nh);
                nt->GetGUID(MF_MT_SUBTYPE, &sub);
                const bool res_ok = !has_res || (nw == width && nh == height);
                const bool fmt_ok = settings.camera_pixel_format.empty() ||
                                    mf_subtype_name(sub) == settings.camera_pixel_format;
                if (res_ok && fmt_ok)
                {
                    best_native = nt;
                    break;
                }
                nt->Release();
            }
            if (best_native)
            {
                reader_->SetCurrentMediaType(kFirstVideoStream, nullptr, best_native);
                best_native->Release();
            }
        }

        IMFMediaType* type = nullptr;
        MFCreateMediaType(&type);
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);

        if (bgra_mode_)
        {
            // Request ARGB32 (at selected resolution, or native if Auto).
            // MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING (set on attrs)
            // inserts the Video Processor MFT which supports ARGB32 output.
            if (has_res)
            {
                MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height);
            }
            type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_ARGB32);
            hr = reader_->SetCurrentMediaType(kFirstVideoStream, nullptr, type);
        }
        else
        {
            // I420 for the RTC path — request selected resolution (or 640×480) at 30 fps.
            MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height);
            MFSetAttributeRatio(type, MF_MT_FRAME_RATE, 30, 1);
            type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_I420);
            use_nv12_ = false;
            hr = reader_->SetCurrentMediaType(kFirstVideoStream, nullptr, type);
            if (FAILED(hr))
            {
                type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                hr = reader_->SetCurrentMediaType(kFirstVideoStream, nullptr, type);
                use_nv12_ = true;
            }
        }
        type->Release();
        if (FAILED(hr))
        {
            // Reading on would hand whatever the device sends to code that
            // expects the format asked for.
            // stop() does nothing before running_ is set, so give the camera
            // back here.
            reader_->Release();
            reader_ = nullptr;
            report_error_(classify_hr(hr));
            return;
        }

        // Record the actual frame geometry.
        IMFMediaType* actual = nullptr;
        reader_->GetCurrentMediaType(kFirstVideoStream, &actual);
        if (actual)
        {
            MFGetAttributeSize(actual, MF_MT_FRAME_SIZE, &frame_w_, &frame_h_);
            actual->Release();
        }

        running_.store(true);
        hr = reader_->ReadSample(kFirstVideoStream, 0, nullptr, nullptr, nullptr, nullptr);
        if (FAILED(hr))
        {
            report_error_(classify_hr(hr));
        }
    }

    void stop() override
    {
        if (!running_.exchange(false))
        {
            return;
        }
        if (reader_)
        {
            // Flush() is asynchronous in callback mode: it returns
            // immediately and only signals real completion via OnFlush().
            // Releasing the reader before that arrives lets MF's own
            // threadpool (RTWorkQ) tear down in-flight stream/attribute
            // objects concurrently with our Release(), which is a
            // use-after-free — the bounded wait here closes that race.
            // The timeout is a safety net in case a misbehaving driver
            // never calls back at all.
            {
                std::lock_guard<std::mutex> lk(mu_);
                flush_done_ = false;
            }
            reader_->Flush(kFirstVideoStream);
            {
                std::unique_lock<std::mutex> lk(mu_);
                flush_cv_.wait_for(lk, std::chrono::seconds(2),
                                   [this]
                                   {
                                       return flush_done_;
                                   });
            }
            reader_->Release();
            reader_ = nullptr;
        }
    }

private:
    void deliver_bgra_(const std::uint8_t* raw, DWORD len)
    {
        const std::uint32_t w = frame_w_;
        const std::uint32_t h = frame_h_;
        tk::VideoCapture::BgraCallback bgra_cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            bgra_cb = bgra_callback_;
        }
        if (!bgra_cb)
        {
            return;
        }

        // MFVideoFormat_ARGB32 contiguous buffer: B,G,R,A per pixel,
        // stride = w*4 for the constrained 640x480 format we requested.
        const std::uint32_t expected = w * h * 4;
        if (len < expected)
        {
            return;
        }
        bgra_cb(raw, w, h);
    }

    void deliver_i420_(const std::uint8_t* raw, DWORD len)
    {
        const std::uint32_t w = frame_w_;
        const std::uint32_t h = frame_h_;
        const std::uint32_t h_uv = (h + 1) / 2;
        const std::uint32_t w_uv = (w + 1) / 2;
        // I420 and NV12 hold the same amount: a full luma plane and two
        // quarter-size chroma planes.
        if (len < static_cast<std::uint64_t>(w) * h + 2ull * w_uv * h_uv)
        {
            return;
        }

        tk::VideoCapture::FrameCallback cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            cb = callback_;
        }
        if (!cb)
        {
            return;
        }

        if (!use_nv12_)
        {
            tk::VideoCapture::Frame f;
            f.y = raw;
            f.u = raw + w * h;
            f.v = raw + w * h + w_uv * h_uv;
            f.width = w;
            f.height = h;
            f.stride_y = w;
            f.stride_u = w_uv;
            f.stride_v = w_uv;
            cb(f);
        }
        else
        {
            const std::uint8_t* src_y = raw;
            const std::uint8_t* src_uv = raw + w * h;

            const std::size_t i420_size = w * h + 2 * w_uv * h_uv;
            i420_buf_.resize(i420_size);
            std::uint8_t* dst_y = i420_buf_.data();
            std::uint8_t* dst_u = dst_y + w * h;
            std::uint8_t* dst_v = dst_u + w_uv * h_uv;

            nv12_to_i420(src_y, w, src_uv, w, w, h, dst_y, dst_u, dst_v);

            tk::VideoCapture::Frame f;
            f.y = dst_y;
            f.u = dst_u;
            f.v = dst_v;
            f.width = w;
            f.height = h;
            f.stride_y = w;
            f.stride_u = w_uv;
            f.stride_v = w_uv;
            cb(f);
        }
    }

    Microsoft::WRL::ComPtr<ReaderCallback> events_;
    std::atomic<bool> running_{false};
    bool bgra_mode_ = false;
    bool use_nv12_ = false;
    IMFSourceReader* reader_ = nullptr;
    std::uint32_t frame_w_ = 640;
    std::uint32_t frame_h_ = 480;

    std::mutex mu_;
    std::condition_variable flush_cv_;
    bool flush_done_ = false;
    tk::VideoCapture::FrameCallback callback_;
    tk::VideoCapture::BgraCallback bgra_callback_;
    std::vector<std::uint8_t> i420_buf_;
};

HRESULT ReaderCallback::OnFlush(DWORD)
{
    std::lock_guard lock(mutex_);
    if (owner_)
    {
        owner_->on_flush();
    }
    return S_OK;
}

HRESULT ReaderCallback::OnReadSample(HRESULT hr, DWORD /*stream_index*/, DWORD stream_flags,
                                     LONGLONG /*timestamp*/, IMFSample* sample)
{
    std::lock_guard lock(mutex_);
    if (owner_)
    {
        owner_->on_read_sample(hr, stream_flags, sample);
    }
    return S_OK;
}

} // namespace

namespace tk
{

std::unique_ptr<VideoCapture> make_video_capture_win32()
{
    IMFAttributes* attrs = nullptr;
    if (FAILED(MFCreateAttributes(&attrs, 1)))
    {
        return nullptr;
    }
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFEnumDeviceSources(attrs, &devices, &count);
    attrs->Release();
    if (FAILED(hr) || count == 0)
    {
        return nullptr;
    }
    for (UINT32 i = 0; i < count; ++i)
    {
        devices[i]->Release();
    }
    CoTaskMemFree(devices);

    return std::make_unique<VideoCaptureWin32>();
}

CameraCapabilities probe_camera_capabilities_win32(const std::string& device_id)
{
    CameraCapabilities caps;
    const HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_init = (hr_com == S_OK || hr_com == S_FALSE);
    const bool mf_init = SUCCEEDED(MFStartup(MF_VERSION));

    if (mf_init)
    {
        IMFMediaSource* source = nullptr;
        if (SUCCEEDED(activate_mf_source(device_id, &source)) && source)
        {
            IMFSourceReader* reader = nullptr;
            if (SUCCEEDED(MFCreateSourceReaderFromMediaSource(source, nullptr, &reader)) && reader)
            {
                std::vector<
                    std::pair<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>>
                    modes;
                for (DWORD idx = 0;; ++idx)
                {
                    IMFMediaType* nt = nullptr;
                    if (FAILED(reader->GetNativeMediaType(kFirstVideoStream, idx, &nt)))
                    {
                        break;
                    }
                    GUID sub = GUID_NULL;
                    std::string name;
                    if (SUCCEEDED(nt->GetGUID(MF_MT_SUBTYPE, &sub)))
                    {
                        name = mf_subtype_name(sub);
                    }
                    auto mode = std::find_if(modes.begin(), modes.end(),
                                             [&](const auto& m)
                                             {
                                                 return m.first == name;
                                             });
                    if (mode == modes.end())
                    {
                        mode = modes.insert(modes.end(), {name, {}});
                    }
                    UINT32 w = 0;
                    UINT32 h = 0;
                    if (SUCCEEDED(MFGetAttributeSize(nt, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 &&
                        h > 0)
                    {
                        std::pair<std::uint32_t, std::uint32_t> d{w, h};
                        if (std::find(mode->second.begin(), mode->second.end(), d) ==
                            mode->second.end())
                        {
                            mode->second.push_back(d);
                        }
                    }
                    nt->Release();
                }
                for (auto& m : modes)
                {
                    caps.formats.push_back(
                        {m.first, format_camera_resolutions(std::move(m.second))});
                }
                reader->Release();
            }
            else
            {
                source->Shutdown();
            }
            source->Release();
        }
        MFShutdown();
    }

    if (com_init)
    {
        CoUninitialize();
    }
    return caps;
}

} // namespace tk
