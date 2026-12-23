// Off-thread GIF-strip MP4 frame extractor — Win32 Media Foundation backend.
//
// Uses IMFSourceReader (synchronous ReadSample loop) — the same mechanism
// already used in video_win32.cpp's streaming decode thread. All COM and MF
// calls happen on the calling thread; CoInitializeEx is invoked internally so
// the caller does not need to initialise COM first.
//
// Pixel repacking follows the same stride/alignment strategy as video_win32.cpp
// to avoid diagonal shearing caused by GPU row-padding.

#include "platform/video_decode.h"

// Keep NOMINMAX / WIN32_LEAN_AND_MEAN consistent with the rest of the Win32
// targets (set by the toolkit's CMake definitions).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "tesseract/win32.h"
#include "tesseract/win32/windows_enable.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include "tesseract/win32/windows_disable.h"
#include <stdint.h>
#include <algorithm>
#include <cstring>
#include <vector>

#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "shlwapi.lib")

namespace tk
{

namespace
{
constexpr int kMaxFrames = 300;

// Common GPU row-alignment values used by Media Foundation decoders.
static const UINT kAligns[] = {64u, 128u, 256u, 512u, 1024u, 2048u, 4096u};

static VideoFrame rotate_bgra(VideoFrame src, UINT32 deg)
{
    if (deg == 0 || src.w <= 0 || src.h <= 0)
    {
        return src;
    }
    const int sw = src.w, sh = src.h;
    VideoFrame out;
    out.delay_ms = src.delay_ms;
    if (deg == 180)
    {
        out.w = sw;
        out.h = sh;
        out.bgra.resize(src.bgra.size());
        for (int y = 0; y < sh; ++y)
        {
            for (int x = 0; x < sw; ++x)
            {
                const auto* s = src.bgra.data() + (static_cast<std::size_t>(y) * sw + x) * 4;
                auto* d = out.bgra.data() +
                          (static_cast<std::size_t>(sh - 1 - y) * sw + (sw - 1 - x)) * 4;
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = s[3];
            }
        }
    }
    else // 90 or 270
    {
        out.w = sh; // dimensions swap
        out.h = sw;
        out.bgra.resize(static_cast<std::size_t>(out.w) * out.h * 4);
        for (int sy = 0; sy < sh; ++sy)
        {
            for (int sx = 0; sx < sw; ++sx)
            {
                const auto* s = src.bgra.data() + (static_cast<std::size_t>(sy) * sw + sx) * 4;
                int dx, dy;
                if (deg == 90)
                {
                    dx = sh - 1 - sy;
                    dy = sx;
                }
                else // 270
                {
                    dx = sy;
                    dy = sw - 1 - sx;
                }
                auto* d = out.bgra.data() + (static_cast<std::size_t>(dy) * out.w + dx) * 4;
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = s[3];
            }
        }
    }
    return out;
}

} // namespace

DecodedVideoFrames decode_video_frames(const std::uint8_t* data, std::size_t size, int max_w,
                                       int max_h, int max_frames)
{
    const int frame_cap = max_frames > 0 ? max_frames : kMaxFrames;
    DecodedVideoFrames result;
    if (!data || size == 0)
    {
        return result;
    }

    // COM must be initialised on this thread for MF APIs. Calling with
    // COINIT_MULTITHREADED is safe even if it was already initialised on this
    // thread with the same mode (returns S_FALSE and still functions).
    // Declared before the ComPtrs below, so they are released while COM is
    // still up.
    struct ComScope
    {
        bool initialised = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        ~ComScope()
        {
            if (initialised)
            {
                CoUninitialize();
            }
        }
    } com_scope;

    // Wrap the raw bytes in an IStream / IMFByteStream.
    Microsoft::WRL::ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data), static_cast<UINT>(size)));
    if (!stream)
    {
        return result;
    }

    Microsoft::WRL::ComPtr<IMFByteStream> mf_stream;
    if (FAILED(MFCreateMFByteStreamOnStream(stream.Get(), mf_stream.GetAddressOf())))
    {
        return result;
    }

    // Enable software video processing (colour conversion, etc.).
    Microsoft::WRL::ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(attrs.GetAddressOf(), 2);
    if (attrs)
    {
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromByteStream(mf_stream.Get(), attrs.Get(),
                                                  reader.GetAddressOf())))
    {
        return result;
    }

    // Request RGB32 output (BGRX on Windows — alpha byte is 0x00, treated as
    // opaque on the D2D side).
    Microsoft::WRL::ComPtr<IMFMediaType> video_type;
    MFCreateMediaType(video_type.GetAddressOf());
    if (video_type)
    {
        video_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        video_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                    nullptr, video_type.Get());
    }

    Microsoft::WRL::ComPtr<IMFMediaType> actual_type;
    if (FAILED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                           actual_type.GetAddressOf())))
    {
        return result;
    }

    UINT32 frame_w = 0, frame_h = 0;
    MFGetAttributeSize(actual_type.Get(), MF_MT_FRAME_SIZE, &frame_w, &frame_h);
    if (frame_w == 0 || frame_h == 0)
    {
        return result;
    }

    // Query rotation metadata. The attribute lives on the native source type;
    // fall back to the output type in case the decoder propagates it there.
    UINT32 rotation_deg = 0;
    {
        Microsoft::WRL::ComPtr<IMFMediaType> native_type;
        if (SUCCEEDED(
                reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                           0, native_type.GetAddressOf())))
        {
            native_type->GetUINT32(MF_MT_VIDEO_ROTATION, &rotation_deg);
        }
        if (rotation_deg == 0)
        {
            actual_type->GetUINT32(MF_MT_VIDEO_ROTATION, &rotation_deg);
        }
        rotation_deg %= 360;
    }

    // Default stride from the media type (signed: negative → bottom-up buffer).
    LONG src_stride = static_cast<LONG>(frame_w) * 4;
    {
        UINT32 s32 = 0;
        if (SUCCEEDED(actual_type->GetUINT32(MF_MT_DEFAULT_STRIDE, &s32)))
        {
            src_stride = static_cast<LONG>(static_cast<INT32>(s32));
        }
    }

    // Per-frame delay from the declared frame rate.
    int frame_delay_ms = 33; // 30 fps fallback
    {
        UINT32 fps_num = 0, fps_den = 0;
        if (SUCCEEDED(
                MFGetAttributeRatio(actual_type.Get(), MF_MT_FRAME_RATE, &fps_num, &fps_den)) &&
            fps_num > 0 && fps_den > 0)
        {
            const int ms = static_cast<int>(static_cast<UINT64>(fps_den) * 1000u / fps_num);
            if (ms >= 1 && ms <= 500)
            {
                frame_delay_ms = ms;
            }
        }
    }

    UINT dst_stride = frame_w * 4u;

    // Read frames synchronously, up to frame_cap.
    while (static_cast<int>(result.frames.size()) < frame_cap)
    {
        DWORD stream_idx = 0, flags = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> sample;
        const HRESULT hr =
            reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0,
                               &stream_idx, &flags, &ts, sample.GetAddressOf());

        if (FAILED(hr))
        {
            break;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
        {
            break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
        {
            // The stream changed resolution: the sizes read above are stale.
            Microsoft::WRL::ComPtr<IMFMediaType> changed;
            if (FAILED(reader->GetCurrentMediaType(
                    static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                    changed.GetAddressOf())) ||
                FAILED(MFGetAttributeSize(changed.Get(), MF_MT_FRAME_SIZE, &frame_w, &frame_h)) ||
                frame_w == 0 || frame_h == 0)
            {
                break;
            }
            UINT32 s32 = 0;
            src_stride = SUCCEEDED(changed->GetUINT32(MF_MT_DEFAULT_STRIDE, &s32))
                             ? static_cast<LONG>(static_cast<INT32>(s32))
                             : static_cast<LONG>(frame_w) * 4;
            dst_stride = frame_w * 4u;
        }
        if (!sample)
        {
            continue;
        }

        // Try Lock2D on the primary buffer first (preserves original stride
        // metadata). Fall back to ConvertToContiguousBuffer + flat lock.
        BYTE* src_ptr = nullptr;
        LONG pitch = 0;
        bool locked_2d = false;

        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        Microsoft::WRL::ComPtr<IMF2DBuffer> buf2d;
        {
            Microsoft::WRL::ComPtr<IMFMediaBuffer> direct;
            if (SUCCEEDED(sample->GetBufferByIndex(0, direct.GetAddressOf())))
            {
                Microsoft::WRL::ComPtr<IMF2DBuffer> d2d;
                if (SUCCEEDED(direct->QueryInterface(d2d.GetAddressOf())))
                {
                    // Lock2D reports no length, so check the buffer holds a
                    // whole frame before reading one out of it.
                    DWORD held = 0;
                    if (SUCCEEDED(d2d->GetContiguousLength(&held)) &&
                        held >= static_cast<std::uint64_t>(dst_stride) * frame_h &&
                        SUCCEEDED(d2d->Lock2D(&src_ptr, &pitch)))
                    {
                        buf = std::move(direct);
                        buf2d = std::move(d2d);
                        locked_2d = true;
                    }
                }
            }
        }

        DWORD flat_len = 0;
        if (!locked_2d)
        {
            if (FAILED(sample->ConvertToContiguousBuffer(buf.ReleaseAndGetAddressOf())))
            {
                continue;
            }
            if (FAILED(buf->Lock(&src_ptr, nullptr, &flat_len)))
            {
                continue;
            }

            // Derive stride from buffer length (same heuristic as video_win32.cpp).
            const UINT target = dst_stride;
            UINT abs_p = 0;
            if (flat_len % frame_h == 0)
            {
                abs_p = flat_len / frame_h;
            }
            else
            {
                for (UINT al : kAligns)
                {
                    const UINT s = (target + al - 1u) / al * al;
                    if (flat_len % s == 0 && flat_len / s >= frame_h)
                    {
                        abs_p = s;
                        break;
                    }
                }
                if (abs_p == 0)
                {
                    abs_p = target;
                }
            }
            pitch = (src_stride < 0) ? -static_cast<LONG>(abs_p) : static_cast<LONG>(abs_p);
        }

        const UINT abs_pitch = pitch < 0 ? static_cast<UINT>(-pitch) : static_cast<UINT>(pitch);
        const bool pitch_ok = abs_pitch >= dst_stride &&
                              (locked_2d || static_cast<std::uint64_t>(abs_pitch) * frame_h <=
                                                static_cast<std::uint64_t>(flat_len));
        if (!pitch_ok)
        {
            if (locked_2d)
            {
                buf2d->Unlock2D();
            }
            else
            {
                buf->Unlock();
            }
            continue;
        }

        // Repack into a tightly-packed BGRA row buffer.
        VideoFrame f;
        f.w = static_cast<int>(frame_w);
        f.h = static_cast<int>(frame_h);
        f.delay_ms = frame_delay_ms;
        f.bgra.resize(static_cast<std::size_t>(dst_stride) * frame_h);

        // Lock2D already returns the top row, whatever the sign of the pitch.
        // A flat bottom-up buffer starts with the last row instead.
        const BYTE* src_base = (!locked_2d && pitch < 0)
                                   ? src_ptr + static_cast<std::size_t>(abs_pitch) * (frame_h - 1)
                                   : src_ptr;
        for (UINT y = 0; y < frame_h; ++y)
        {
            const BYTE* src_row = src_base + static_cast<ptrdiff_t>(y) * pitch;
            std::memcpy(f.bgra.data() + static_cast<std::size_t>(y) * dst_stride, src_row,
                        dst_stride);
        }

        if (locked_2d)
        {
            buf2d->Unlock2D();
        }
        else
        {
            buf->Unlock();
        }

        if (rotation_deg != 0)
        {
            f = rotate_bgra(std::move(f), rotation_deg);
        }

        // Scale to the preview cell size so the cached frames stay small.
        result.frames.push_back(downscale_bgra(std::move(f), max_w, max_h));
    }
    return result;
}

} // namespace tk
