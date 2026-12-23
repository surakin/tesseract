// Win32 screen capture backend for tk::ScreenCapture.
// Uses DXGI Desktop Duplication (IDXGIOutputDuplication) for full-monitor
// capture, and PrintWindow + DIB section for application window capture.
//
// Frames are captured at ~15 fps and delivered as I420 on a background thread.
// The BGRA output from DXGI is converted to I420 with a plain BT.601 loop.
//
// Permission model: DXGI Desktop Duplication requires no special privilege for
// the current user's desktop. Protected/elevated windows (UAC dialogs) appear
// black — this is a Windows security constraint, not a bug.

#include "platform/screen_capture.h"
#include "platform/pointer_composite.h"
#include "tk/i18n.h"
#include "tk/pixel_orientation.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "tesseract/win32/windows_enable.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include "tesseract/win32/windows_disable.h"
#include "tesseract/win32.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace
{

/// Software BGRA (B,G,R,A byte order) → I420 conversion using BT.601 full-range.
/// dst_y/dst_u/dst_v must be pre-allocated to exactly w*h, w_uv*h_uv each.
void bgra_to_i420(const std::uint8_t* bgra, std::uint32_t w, std::uint32_t h, std::uint8_t* dst_y,
                  std::uint8_t* dst_u, std::uint8_t* dst_v, std::uint32_t src_stride = 0)
{
    if (src_stride == 0)
    {
        src_stride = w * 4;
    }
    const std::uint32_t w_uv = (w + 1) / 2;
    for (std::uint32_t row = 0; row < h; ++row)
    {
        const std::uint8_t* src = bgra + row * src_stride;
        std::uint8_t* dy = dst_y + row * w;
        for (std::uint32_t col = 0; col < w; ++col, src += 4)
        {
            const int b = src[0], g = src[1], r = src[2];
            dy[col] = static_cast<std::uint8_t>(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
        }
    }
    for (std::uint32_t row = 0; row < h; row += 2)
    {
        const std::uint8_t* src = bgra + row * src_stride;
        std::uint8_t* du = dst_u + (row / 2) * w_uv;
        std::uint8_t* dv = dst_v + (row / 2) * w_uv;
        for (std::uint32_t col = 0; col < w; col += 2, src += 8)
        {
            const int b = src[0], g = src[1], r = src[2];
            du[col / 2] =
                static_cast<std::uint8_t>(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            dv[col / 2] = static_cast<std::uint8_t>(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }
}

/// Desktop Duplication hands out the panel's own orientation; this is how the
/// picture is turned to match the desktop.
tk::QuarterTransform upright_transform(DXGI_MODE_ROTATION rotation)
{
    switch (rotation)
    {
    case DXGI_MODE_ROTATION_ROTATE90:
        return {0, 1, -1, 0};
    case DXGI_MODE_ROTATION_ROTATE180:
        return {-1, 0, 0, -1};
    case DXGI_MODE_ROTATION_ROTATE270:
        return {0, -1, 1, 0};
    default:
        return {};
    }
}

/// Reads an acquired desktop texture into `out` as upright, tightly packed BGRA.
/// `staging` is (re)created to match the texture, which changes with the mode.
bool read_desktop_bgra(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* tex,
                       DXGI_MODE_ROTATION rotation, ID3D11Texture2D*& staging,
                       std::vector<std::uint8_t>& out, UINT& out_w, UINT& out_h)
{
    D3D11_TEXTURE2D_DESC desc{};
    tex->GetDesc(&desc);
    if (staging)
    {
        D3D11_TEXTURE2D_DESC have{};
        staging->GetDesc(&have);
        if (have.Width != desc.Width || have.Height != desc.Height || have.Format != desc.Format)
        {
            staging->Release();
            staging = nullptr;
        }
    }
    if (!staging)
    {
        D3D11_TEXTURE2D_DESC wanted{};
        wanted.Width = desc.Width;
        wanted.Height = desc.Height;
        wanted.MipLevels = 1;
        wanted.ArraySize = 1;
        wanted.Format = desc.Format;
        wanted.SampleDesc.Count = 1;
        wanted.Usage = D3D11_USAGE_STAGING;
        wanted.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&wanted, nullptr, &staging)))
        {
            return false;
        }
    }

    context->CopyResource(staging, tex);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)))
    {
        return false;
    }
    const tk::QuarterTransform turn = upright_transform(rotation);
    const auto size =
        tk::oriented_size(static_cast<int>(desc.Width), static_cast<int>(desc.Height), turn);
    out_w = static_cast<UINT>(size.first);
    out_h = static_cast<UINT>(size.second);
    out.resize(static_cast<std::size_t>(out_w) * out_h * 4);
    const auto* src = static_cast<const std::uint8_t*>(mapped.pData);
    if (turn.identity())
    {
        for (UINT row = 0; row < out_h; ++row)
        {
            std::memcpy(out.data() + static_cast<std::size_t>(row) * out_w * 4,
                        src + static_cast<std::size_t>(row) * mapped.RowPitch,
                        static_cast<std::size_t>(out_w) * 4);
        }
    }
    else
    {
        tk::orient_pixels(src, static_cast<int>(desc.Width), static_cast<int>(desc.Height),
                          mapped.RowPitch, turn, out.data(), static_cast<std::size_t>(out_w) * 4);
    }
    context->Unmap(staging, 0);
    return true;
}

/// Draws the mouse pointer into a capture of `hwnd` while it is over that window.
void draw_cursor_over(HWND hwnd, HDC dc, const RECT& window_rc)
{
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) ||
        GetAncestor(WindowFromPoint(ci.ptScreenPos), GA_ROOT) != hwnd)
    {
        return;
    }
    ICONINFO icon{};
    if (!GetIconInfo(ci.hCursor, &icon))
    {
        return;
    }
    DrawIconEx(dc, ci.ptScreenPos.x - window_rc.left - static_cast<int>(icon.xHotspot),
               ci.ptScreenPos.y - window_rc.top - static_cast<int>(icon.yHotspot), ci.hCursor, 0, 0,
               0, nullptr, DI_NORMAL);
    DeleteObject(icon.hbmMask);
    if (icon.hbmColor)
    {
        DeleteObject(icon.hbmColor);
    }
}

/// BGRA (B,G,R,A byte order) → RGBA (R,G,B,A byte order) swizzle, used for
/// thumbnails since tk::CanvasFactory::create_image_rgba expects RGBA order
/// (unlike the I420 path above, which stays in BGRA-derived YUV throughout).
void bgra_to_rgba(const std::uint8_t* bgra, std::uint32_t w, std::uint32_t h,
                  std::uint32_t src_stride, std::vector<std::uint8_t>& out)
{
    out.resize(static_cast<std::size_t>(w) * h * 4);
    for (std::uint32_t row = 0; row < h; ++row)
    {
        const std::uint8_t* src = bgra + static_cast<std::size_t>(row) * src_stride;
        std::uint8_t* dst = out.data() + static_cast<std::size_t>(row) * w * 4;
        for (std::uint32_t col = 0; col < w; ++col, src += 4, dst += 4)
        {
            dst[0] = src[2]; // R
            dst[1] = src[1]; // G
            dst[2] = src[0]; // B
            dst[3] = src[3]; // A
        }
    }
}

class ScreenCaptureWin32 : public tk::ScreenCapture
{
public:
    ~ScreenCaptureWin32() override
    {
        stop();
    }

    std::vector<tk::ScreenSource> enumerate_sources() override
    {
        std::vector<tk::ScreenSource> sources;
        // Enumerate monitors via DXGI adapter output enumeration.
        IDXGIFactory1* factory = nullptr;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        {
            return sources;
        }
        IDXGIAdapter1* adapter = nullptr;
        for (UINT ai = 0; factory->EnumAdapters1(ai, &adapter) != DXGI_ERROR_NOT_FOUND; ++ai)
        {
            IDXGIOutput* output = nullptr;
            for (UINT oi = 0; adapter->EnumOutputs(oi, &output) != DXGI_ERROR_NOT_FOUND; ++oi)
            {
                DXGI_OUTPUT_DESC desc{};
                if (SUCCEEDED(output->GetDesc(&desc)))
                {
                    // id = "monitor:<adapter>:<output>"
                    std::string id = "monitor:" + std::to_string(ai) + ":" + std::to_string(oi);
                    sources.push_back(
                        {id, tk::trf(tk::tr("Display {0}"), {std::to_string(sources.size() + 1)}),
                         false});
                }
                output->Release();
            }
            adapter->Release();
        }
        factory->Release();

        // Enumerate visible, non-minimized top-level windows.
        EnumWindows(
            [](HWND hwnd, LPARAM lp) -> BOOL
            {
                auto* list = reinterpret_cast<std::vector<tk::ScreenSource>*>(lp);
                if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
                {
                    return TRUE;
                }
                WCHAR title[256] = {};
                GetWindowTextW(hwnd, title, 256);
                if (title[0] == L'\0')
                {
                    return TRUE;
                }
                // Windows that look visible but would capture black: cloaked ones
                // (suspended apps, other virtual desktops), tool windows and the
                // desktop itself. The taskbar is skipped too.
                BOOL cloaked = FALSE;
                DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
                WCHAR cls[64] = {};
                GetClassNameW(hwnd, cls, 64);
                if (cloaked || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) ||
                    wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0)
                {
                    return TRUE;
                }
                int n = WideCharToMultiByte(CP_UTF8, 0, title, -1, nullptr, 0, nullptr, nullptr);
                std::string name(static_cast<std::size_t>(n - 1), '\0');
                WideCharToMultiByte(CP_UTF8, 0, title, -1, name.data(), n, nullptr, nullptr);
                std::string id = "window:" + std::to_string(reinterpret_cast<std::uintptr_t>(hwnd));
                list->push_back({id, name, true});
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&sources));
        return sources;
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
        if (running_.load())
        {
            return;
        }
        running_.store(true);
        thread_ = std::thread(
            [this]
            {
                capture_loop_();
            });
    }

    void stop() override
    {
        if (!running_.exchange(false))
        {
            return;
        }
        if (thread_.joinable())
        {
            thread_.join();
        }
    }

    bool capture_thumbnail(const std::string& source_id, std::vector<std::uint8_t>& out_rgba,
                           std::uint32_t& out_w, std::uint32_t& out_h) override
    {
        if (source_id.rfind("window:", 0) == 0)
        {
            return capture_window_thumbnail_(source_id, out_rgba, out_w, out_h);
        }
        return capture_monitor_thumbnail_(source_id, out_rgba, out_w, out_h);
    }

private:
    void capture_loop_()
    {
        capture_frames_();
        // stop() clears running_ before it joins, so a loop that ends while
        // still marked running ended on its own: a failed duplication, a
        // closed window, or a setup step that did not succeed.
        if (running_.load())
        {
            report_failure_();
        }
    }

    void capture_frames_()
    {
        std::string sid;
        {
            std::lock_guard<std::mutex> lk(mu_);
            sid = source_id_;
        }

        // Parse source id to determine monitor vs window.
        if (sid.rfind("window:", 0) == 0)
        {
            capture_window_loop_(sid);
            return;
        }

        // Default: capture first monitor (or the one specified).
        UINT adapter_idx = 0, output_idx = 0;
        if (sid.rfind("monitor:", 0) == 0)
        {
            // "monitor:<ai>:<oi>"
            auto rest = sid.substr(8);
            auto colon = rest.find(':');
            if (colon != std::string::npos)
            {
                adapter_idx = static_cast<UINT>(std::stoul(rest.substr(0, colon)));
                output_idx = static_cast<UINT>(std::stoul(rest.substr(colon + 1)));
            }
        }

        // Resolve the adapter and output first: the device has to be created on
        // the adapter that owns the output, or DuplicateOutput fails (or the
        // wrong GPU's output is duplicated on a multi-GPU machine).
        IDXGIFactory1* factory = nullptr;
        CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        IDXGIAdapter1* target_adapter = nullptr;
        if (factory)
        {
            factory->EnumAdapters1(adapter_idx, &target_adapter);
        }
        if (factory)
        {
            factory->Release();
        }

        // Create D3D11 device on that adapter (an explicit adapter needs the
        // UNKNOWN driver type).
        ID3D11Device* d3d_dev = nullptr;
        ID3D11DeviceContext* d3d_ctx = nullptr;
        D3D_FEATURE_LEVEL feature_level;
        if (FAILED(D3D11CreateDevice(
                target_adapter, target_adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d3d_dev, &feature_level, &d3d_ctx)))
        {
            if (target_adapter)
            {
                target_adapter->Release();
            }
            return;
        }

        IDXGIDevice* dxgi_dev = nullptr;
        IDXGIAdapter* dxgi_adapter = nullptr;
        IDXGIOutput* dxgi_output = nullptr;
        IDXGIOutput1* dxgi_out1 = nullptr;
        IDXGIOutputDuplication* duplication = nullptr;

        d3d_dev->QueryInterface(IID_PPV_ARGS(&dxgi_dev));
        dxgi_dev->GetAdapter(&dxgi_adapter);

        if (target_adapter)
        {
            target_adapter->EnumOutputs(output_idx, &dxgi_output);
            target_adapter->Release();
        }
        else
        {
            dxgi_adapter->EnumOutputs(0, &dxgi_output);
        }

        if (!dxgi_output || FAILED(dxgi_output->QueryInterface(IID_PPV_ARGS(&dxgi_out1))) ||
            FAILED(dxgi_out1->DuplicateOutput(d3d_dev, &duplication)))
        {
            if (dxgi_out1)
            {
                dxgi_out1->Release();
            }
            if (dxgi_output)
            {
                dxgi_output->Release();
            }
            if (dxgi_adapter)
            {
                dxgi_adapter->Release();
            }
            if (dxgi_dev)
            {
                dxgi_dev->Release();
            }
            d3d_ctx->Release();
            d3d_dev->Release();
            return;
        }

        DXGI_OUTDUPL_DESC dup_desc{};
        duplication->GetDesc(&dup_desc);
        ID3D11Texture2D* staging = nullptr;
        std::vector<std::uint8_t> bgra_buf;
        std::vector<std::uint8_t> i420_buf;

        // ~15 fps: AcquireNextFrame returns as soon as anything changes, so wait
        // out the rest of the slot first. Changes made meanwhile arrive together.
        // The desktop image has no pointer: keep a clean copy and draw it on.
        std::vector<std::uint8_t> shown_buf;
        std::vector<std::uint8_t> shape_buf;
        DXGI_OUTDUPL_POINTER_SHAPE_INFO shape_info{};
        DXGI_OUTDUPL_POINTER_POSITION pointer{};
        UINT w = 0, h = 0;
        constexpr DWORD frame_ms = 67;
        auto next_frame = std::chrono::steady_clock::now();
        int failed_reopens = 0;
        bool sent = false;
        while (running_.load())
        {
            std::this_thread::sleep_until(next_frame);
            if (!duplication)
            {
                const HRESULT reopened = dxgi_out1->DuplicateOutput(d3d_dev, &duplication);
                if (FAILED(reopened))
                {
                    duplication = nullptr;
                    // Refused for as long as a UAC prompt or the lock screen is
                    // up; anything else is given about ten seconds.
                    if (reopened != E_ACCESSDENIED && ++failed_reopens > 50)
                    {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    continue;
                }
                failed_reopens = 0;
                sent = false;
                duplication->GetDesc(&dup_desc);
            }

            IDXGIResource* res = nullptr;
            DXGI_OUTDUPL_FRAME_INFO fi{};
            HRESULT hr = duplication->AcquireNextFrame(frame_ms, &fi, &res);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            {
                continue;
            }
            if (hr == DXGI_ERROR_ACCESS_LOST)
            {
                // Routine: desktop switch, mode change, full-screen app.
                duplication->Release();
                duplication = nullptr;
                continue;
            }
            if (FAILED(hr))
            {
                break;
            }

            const bool pointer_changed = fi.LastMouseUpdateTime.QuadPart != 0;
            if (pointer_changed)
            {
                pointer = fi.PointerPosition;
            }
            if (fi.PointerShapeBufferSize != 0)
            {
                shape_buf.resize(fi.PointerShapeBufferSize);
                UINT used = 0;
                if (FAILED(duplication->GetFramePointerShape(fi.PointerShapeBufferSize,
                                                             shape_buf.data(), &used, &shape_info)))
                {
                    shape_buf.clear();
                }
            }
            // Only the pointer moved: the desktop image is the one already read.
            const bool unchanged = sent && fi.LastPresentTime.QuadPart == 0;
            bool fresh = false;
            ID3D11Texture2D* tex = nullptr;
            if (!unchanged && SUCCEEDED(res->QueryInterface(IID_PPV_ARGS(&tex))))
            {
                fresh = read_desktop_bgra(d3d_dev, d3d_ctx, tex, dup_desc.Rotation, staging,
                                          bgra_buf, w, h);
                tex->Release();
            }
            if (fresh || (unchanged && pointer_changed))
            {
                shown_buf = bgra_buf;
                if (pointer.Visible && !shape_buf.empty())
                {
                    const auto kind = shape_info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME
                                          ? tk::PointerShapeKind::Monochrome
                                      : shape_info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR
                                          ? tk::PointerShapeKind::Color
                                          : tk::PointerShapeKind::MaskedColor;
                    tk::composite_pointer(
                        shown_buf.data(), static_cast<int>(w), static_cast<int>(h),
                        {kind, static_cast<int>(shape_info.Width),
                         static_cast<int>(shape_info.Height), shape_info.Pitch, shape_buf.data()},
                        pointer.Position.x, pointer.Position.y);
                }
                const UINT w_uv = (w + 1) / 2;
                const UINT h_uv = (h + 1) / 2;
                i420_buf.resize(static_cast<std::size_t>(w) * h +
                                static_cast<std::size_t>(w_uv) * h_uv * 2);
                std::uint8_t* dst_y = i420_buf.data();
                std::uint8_t* dst_u = dst_y + static_cast<std::size_t>(w) * h;
                std::uint8_t* dst_v = dst_u + static_cast<std::size_t>(w_uv) * h_uv;
                bgra_to_i420(shown_buf.data(), w, h, dst_y, dst_u, dst_v);
                tk::ScreenCapture::FrameCallback cb;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    cb = callback_;
                }
                if (cb)
                {
                    tk::ScreenCapture::Frame f;
                    f.y = dst_y;
                    f.u = dst_u;
                    f.v = dst_v;
                    f.width = w;
                    f.height = h;
                    f.stride_y = w;
                    f.stride_u = w_uv;
                    f.stride_v = w_uv;
                    cb(f);
                    sent = true;
                    next_frame =
                        std::chrono::steady_clock::now() + std::chrono::milliseconds(frame_ms);
                }
            }
            if (res)
            {
                res->Release();
            }
            duplication->ReleaseFrame();
        }

        if (staging)
        {
            staging->Release();
        }
        if (duplication)
        {
            duplication->Release();
        }
        dxgi_out1->Release();
        dxgi_output->Release();
        dxgi_adapter->Release();
        dxgi_dev->Release();
        d3d_ctx->Release();
        d3d_dev->Release();
    }

    void capture_window_loop_(const std::string& sid)
    {
        // Parse HWND from "window:<decimal_ptr>"
        HWND hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(std::stoull(sid.substr(7))));
        if (!IsWindow(hwnd))
        {
            return;
        }

        constexpr DWORD frame_ms = 67;
        while (running_.load())
        {
            if (!IsWindow(hwnd))
            {
                return; // closed: capture_loop_() reports it
            }
            // PrintWindow waits on the target, and stop() joins this thread.
            if (!IsWindowVisible(hwnd) || IsHungAppWindow(hwnd))
            {
                Sleep(frame_ms);
                continue;
            }
            RECT client_rc{};
            GetClientRect(hwnd, &client_rc);
            const UINT cw = static_cast<UINT>(client_rc.right - client_rc.left);
            const UINT ch = static_cast<UINT>(client_rc.bottom - client_rc.top);
            RECT window_rc{};
            GetWindowRect(hwnd, &window_rc);
            const UINT ww = static_cast<UINT>(window_rc.right - window_rc.left);
            const UINT wh = static_cast<UINT>(window_rc.bottom - window_rc.top);
            if (cw == 0 || ch == 0 || ww == 0 || wh == 0)
            {
                Sleep(frame_ms);
                continue;
            }

            // Offset of the client area within the full window rect (title
            // bar + borders), used to crop after rendering full content below.
            POINT client_origin{0, 0};
            ClientToScreen(hwnd, &client_origin);
            const int off_x = std::clamp(static_cast<int>(client_origin.x - window_rc.left), 0,
                                         static_cast<int>(ww) - 1);
            const int off_y = std::clamp(static_cast<int>(client_origin.y - window_rc.top), 0,
                                         static_cast<int>(wh) - 1);
            const UINT crop_w = std::min(cw, ww - static_cast<UINT>(off_x));
            const UINT crop_h = std::min(ch, wh - static_cast<UINT>(off_y));

            HDC hdc_win = GetDC(hwnd);
            HDC hdc_mem = CreateCompatibleDC(hdc_win);
            HBITMAP bmp =
                CreateCompatibleBitmap(hdc_win, static_cast<int>(ww), static_cast<int>(wh));
            const HGDIOBJ previous = SelectObject(hdc_mem, bmp);
            // PW_RENDERFULLCONTENT (Win8.1+) is required for GPU-composited
            // windows (browsers, Electron, D3D/D2D apps) — plain PW_CLIENTONLY
            // renders black for these since they don't paint through GDI. This
            // flag renders the entire window (including non-client chrome), so
            // the client area is cropped out below using off_x/off_y.
            PrintWindow(hwnd, hdc_mem, PW_RENDERFULLCONTENT);
            draw_cursor_over(hwnd, hdc_mem, window_rc);

            BITMAPINFOHEADER bih{};
            bih.biSize = sizeof(bih);
            bih.biWidth = static_cast<LONG>(ww);
            bih.biHeight = -static_cast<LONG>(wh); // top-down
            bih.biPlanes = 1;
            bih.biBitCount = 32;
            bih.biCompression = BI_RGB;

            std::vector<std::uint8_t> bgra_buf(ww * wh * 4);
            GetDIBits(hdc_mem, bmp, 0, wh, bgra_buf.data(), reinterpret_cast<BITMAPINFO*>(&bih),
                      DIB_RGB_COLORS);

            const UINT w_uv = (crop_w + 1) / 2;
            const UINT h_uv = (crop_h + 1) / 2;
            std::vector<std::uint8_t> i420_buf(crop_w * crop_h + 2 * w_uv * h_uv);
            std::uint8_t* dst_y = i420_buf.data();
            std::uint8_t* dst_u = dst_y + crop_w * crop_h;
            std::uint8_t* dst_v = dst_u + w_uv * h_uv;
            const std::uint8_t* crop_src =
                bgra_buf.data() + (static_cast<std::size_t>(off_y) * ww + off_x) * 4;
            bgra_to_i420(crop_src, crop_w, crop_h, dst_y, dst_u, dst_v, ww * 4);

            tk::ScreenCapture::FrameCallback cb;
            {
                std::lock_guard<std::mutex> lk(mu_);
                cb = callback_;
            }
            if (cb)
            {
                tk::ScreenCapture::Frame f;
                f.y = dst_y;
                f.u = dst_u;
                f.v = dst_v;
                f.width = crop_w;
                f.height = crop_h;
                f.stride_y = crop_w;
                f.stride_u = w_uv;
                f.stride_v = w_uv;
                cb(f);
            }

            SelectObject(hdc_mem, previous); // a selected bitmap is not deleted

            DeleteObject(bmp);
            DeleteDC(hdc_mem);
            ReleaseDC(hwnd, hdc_win);
            Sleep(frame_ms);
        }
    }

    /// One-shot version of capture_window_loop_'s body: same
    /// GetDC/PrintWindow(PW_RENDERFULLCONTENT)/GetDIBits/crop sequence, run
    /// once instead of in a loop, producing RGBA instead of I420.
    bool capture_window_thumbnail_(const std::string& sid, std::vector<std::uint8_t>& out_rgba,
                                   std::uint32_t& out_w, std::uint32_t& out_h)
    {
        HWND hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(std::stoull(sid.substr(7))));
        if (!IsWindow(hwnd) || !IsWindowVisible(hwnd))
        {
            return false;
        }

        if (IsHungAppWindow(hwnd))
        {
            return false;
        }

        RECT client_rc{};
        GetClientRect(hwnd, &client_rc);
        const UINT cw = static_cast<UINT>(client_rc.right - client_rc.left);
        const UINT ch = static_cast<UINT>(client_rc.bottom - client_rc.top);
        RECT window_rc{};
        GetWindowRect(hwnd, &window_rc);
        const UINT ww = static_cast<UINT>(window_rc.right - window_rc.left);
        const UINT wh = static_cast<UINT>(window_rc.bottom - window_rc.top);
        if (cw == 0 || ch == 0 || ww == 0 || wh == 0)
        {
            return false;
        }

        POINT client_origin{0, 0};
        ClientToScreen(hwnd, &client_origin);
        const int off_x = std::clamp(static_cast<int>(client_origin.x - window_rc.left), 0,
                                     static_cast<int>(ww) - 1);
        const int off_y = std::clamp(static_cast<int>(client_origin.y - window_rc.top), 0,
                                     static_cast<int>(wh) - 1);
        const UINT crop_w = std::min(cw, ww - static_cast<UINT>(off_x));
        const UINT crop_h = std::min(ch, wh - static_cast<UINT>(off_y));

        HDC hdc_win = GetDC(hwnd);
        HDC hdc_mem = CreateCompatibleDC(hdc_win);
        HBITMAP bmp = CreateCompatibleBitmap(hdc_win, static_cast<int>(ww), static_cast<int>(wh));
        const HGDIOBJ previous = SelectObject(hdc_mem, bmp);
        PrintWindow(hwnd, hdc_mem, PW_RENDERFULLCONTENT);

        BITMAPINFOHEADER bih{};
        bih.biSize = sizeof(bih);
        bih.biWidth = static_cast<LONG>(ww);
        bih.biHeight = -static_cast<LONG>(wh);
        bih.biPlanes = 1;
        bih.biBitCount = 32;
        bih.biCompression = BI_RGB;

        std::vector<std::uint8_t> bgra_buf(static_cast<std::size_t>(ww) * wh * 4);
        GetDIBits(hdc_mem, bmp, 0, wh, bgra_buf.data(), reinterpret_cast<BITMAPINFO*>(&bih),
                  DIB_RGB_COLORS);

        SelectObject(hdc_mem, previous); // a selected bitmap is not deleted

        DeleteObject(bmp);
        DeleteDC(hdc_mem);
        ReleaseDC(hwnd, hdc_win);

        const std::uint8_t* crop_src =
            bgra_buf.data() + (static_cast<std::size_t>(off_y) * ww + off_x) * 4;
        bgra_to_rgba(crop_src, crop_w, crop_h, ww * 4, out_rgba);
        out_w = crop_w;
        out_h = crop_h;
        return true;
    }

    /// One-shot version of capture_loop_'s DXGI Desktop Duplication setup:
    /// same device/duplication/staging-texture sequence, but only through the
    /// first successful AcquireNextFrame (retried a few times — DXGI's first
    /// acquire after a fresh DuplicateOutput reliably returns the full
    /// desktop but can need a couple of attempts), producing RGBA instead of
    /// I420, with every COM interface released before returning.
    bool capture_monitor_thumbnail_(const std::string& sid, std::vector<std::uint8_t>& out_rgba,
                                    std::uint32_t& out_w, std::uint32_t& out_h)
    {
        UINT adapter_idx = 0, output_idx = 0;
        if (sid.rfind("monitor:", 0) == 0)
        {
            auto rest = sid.substr(8);
            auto colon = rest.find(':');
            if (colon != std::string::npos)
            {
                adapter_idx = static_cast<UINT>(std::stoul(rest.substr(0, colon)));
                output_idx = static_cast<UINT>(std::stoul(rest.substr(colon + 1)));
            }
        }

        // Same ordering as the capture path: the device lives on the output's adapter.
        IDXGIFactory1* factory = nullptr;
        CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        IDXGIAdapter1* target_adapter = nullptr;
        if (factory)
        {
            factory->EnumAdapters1(adapter_idx, &target_adapter);
        }
        if (factory)
        {
            factory->Release();
        }

        ID3D11Device* d3d_dev = nullptr;
        ID3D11DeviceContext* d3d_ctx = nullptr;
        D3D_FEATURE_LEVEL feature_level;
        if (FAILED(D3D11CreateDevice(
                target_adapter, target_adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d3d_dev, &feature_level, &d3d_ctx)))
        {
            if (target_adapter)
            {
                target_adapter->Release();
            }
            return false;
        }

        IDXGIDevice* dxgi_dev = nullptr;
        IDXGIAdapter* dxgi_adapter = nullptr;
        IDXGIOutput* dxgi_output = nullptr;
        IDXGIOutput1* dxgi_out1 = nullptr;
        IDXGIOutputDuplication* duplication = nullptr;

        d3d_dev->QueryInterface(IID_PPV_ARGS(&dxgi_dev));
        dxgi_dev->GetAdapter(&dxgi_adapter);

        if (target_adapter)
        {
            target_adapter->EnumOutputs(output_idx, &dxgi_output);
            target_adapter->Release();
        }
        else
        {
            dxgi_adapter->EnumOutputs(0, &dxgi_output);
        }

        if (!dxgi_output || FAILED(dxgi_output->QueryInterface(IID_PPV_ARGS(&dxgi_out1))) ||
            FAILED(dxgi_out1->DuplicateOutput(d3d_dev, &duplication)))
        {
            if (dxgi_out1)
            {
                dxgi_out1->Release();
            }
            if (dxgi_output)
            {
                dxgi_output->Release();
            }
            if (dxgi_adapter)
            {
                dxgi_adapter->Release();
            }
            if (dxgi_dev)
            {
                dxgi_dev->Release();
            }
            d3d_ctx->Release();
            d3d_dev->Release();
            return false;
        }

        DXGI_OUTDUPL_DESC dup_desc{};
        duplication->GetDesc(&dup_desc);
        ID3D11Texture2D* staging = nullptr;
        std::vector<std::uint8_t> bgra_buf;
        bool ok = false;
        for (int attempt = 0; attempt < 5 && !ok; ++attempt)
        {
            IDXGIResource* res = nullptr;
            DXGI_OUTDUPL_FRAME_INFO fi{};
            HRESULT hr = duplication->AcquireNextFrame(200, &fi, &res);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            {
                continue;
            }
            if (FAILED(hr))
            {
                break;
            }

            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(res->QueryInterface(IID_PPV_ARGS(&tex))))
            {
                UINT w = 0, h = 0;
                if (read_desktop_bgra(d3d_dev, d3d_ctx, tex, dup_desc.Rotation, staging, bgra_buf,
                                      w, h))
                {
                    bgra_to_rgba(bgra_buf.data(), w, h, w * 4, out_rgba);
                    out_w = w;
                    out_h = h;
                    ok = true;
                }
                tex->Release();
            }
            res->Release();
            duplication->ReleaseFrame();
        }
        if (staging)
        {
            staging->Release();
        }

        duplication->Release();
        dxgi_out1->Release();
        dxgi_output->Release();
        dxgi_adapter->Release();
        dxgi_dev->Release();
        d3d_ctx->Release();
        d3d_dev->Release();
        return ok;
    }

    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex mu_;
    std::string source_id_;
    tk::ScreenCapture::FrameCallback callback_;
};

} // namespace

namespace tk
{

std::unique_ptr<ScreenCapture> make_screen_capture_win32()
{
    // Require DXGI 1.2 (Win8+): verify IDXGIOutput1 is accessible.
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    {
        return nullptr;
    }
    IDXGIAdapter1* adapter = nullptr;
    bool have_output1 = false;
    if (SUCCEEDED(factory->EnumAdapters1(0, &adapter)))
    {
        IDXGIOutput* out = nullptr;
        if (SUCCEEDED(adapter->EnumOutputs(0, &out)))
        {
            IDXGIOutput1* out1 = nullptr;
            have_output1 = SUCCEEDED(out->QueryInterface(IID_PPV_ARGS(&out1)));
            if (out1)
            {
                out1->Release();
            }
            out->Release();
        }
        adapter->Release();
    }
    factory->Release();
    if (!have_output1)
    {
        return nullptr;
    }
    return std::make_unique<ScreenCaptureWin32>();
}

} // namespace tk
