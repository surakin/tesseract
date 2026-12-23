#include "host_win32.h"
#include "anim_image_cache.h"
#include "i18n.h"
#include "canvas_d2d.h"
#include "controls.h"
#include "win32_accessible.h"
#include "emoji_segmentation.h"
#include "pill.h"
#include "pixmap_cache.h"
#include "tk/image_sniff.h"
#include "platform/win32/dropped_files_win32.h"

#include "tesseract/win32/windows_enable.h"
#include <BetterText/BetterText.h> // includes <windows.h> itself
#include "tesseract/win32/windows_disable.h"

#include <tesseract/settings.h>

#include "tesseract/win32/windows_enable.h"
#include <commctrl.h>
#include <d2d1.h>         // ID2D1HwndRenderTarget, D2D1_RENDER_TARGET_PROPERTIES
#include <d2d1_1.h>       // ID2D1Factory1, ID2D1DeviceContext, ID2D1Bitmap1
#include <d2d1_1helper.h> // D2D1::BitmapProperties1
#include <d3d11.h>        // ID3D11Device (for swap chain creation)
#include <dxgi1_2.h>      // IDXGISwapChain1, IDXGIFactory2
#include <dwrite.h>       // IDWriteTextFormat, DWRITE_FONT_WEIGHT_* enums
#include <dwrite_2.h>     // IDWriteFactory2::CreateTextFormat
#include <windowsx.h>     // GET_X_LPARAM / GET_Y_LPARAM
#include "tesseract/win32/windows_disable.h"

// Typography flags added in later Windows 10 SDKs; define if absent.
#ifndef TO_DEFAULTCOLOREMOJI
#define TO_DEFAULTCOLOREMOJI 0x1000
#endif
#ifndef TO_DISPLAYFONTCOLOR
#define TO_DISPLAYFONTCOLOR 0x2000
#endif
#include "tesseract/win32/windows_enable.h"
#include <wincodec.h>
#include <objidl.h>
#include <ole2.h>     // RegisterDragDrop / IDropTarget
#include <shellapi.h> // CF_HDROP / DragQueryFileW
#include <shlwapi.h>
#include <shlobj.h>
#include <shobjidl.h> // IDataObjectAsyncCapability
#include <wrl/client.h>
#include <initguid.h>
#include <netlistmgr.h>
#include "tesseract/win32/windows_disable.h"

// Device enumeration: WASAPI (audio) + Media Foundation (camera).
#include "tesseract/win32/windows_enable.h"
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mfapi.h>
#include <mfidl.h>
#include "tesseract/win32/windows_disable.h"

#include <atomic>
#include <memory>
#include <chrono>
#include <optional>
#include <thread>

#include <algorithm>
#include <map>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <new>
#include <vector>

namespace tk::win32
{

// ─────────────────────────────────────────────────────────────────────────
//  Process-wide D2D backend + post-to-UI message
// ─────────────────────────────────────────────────────────────────────────

// External linkage (declared in host_win32.h). The WIC factory is STA-bound;
// see host_win32.h for the threading contract.
d2d::Backend& backend_singleton()
{
    static d2d::Backend instance;
    return instance;
}

// UTF-8 <-> UTF-16 converters. External linkage (declared in host_win32.h) —
// win32_accessible.cpp needs these too, and giving each .cpp its own
// anonymous-namespace copy breaks a unity build, which concatenates every
// unnamed namespace in the unit into one and duplicate-defines the symbol.
std::wstring utf8_to_wide(const std::string& s)
{
    if (s.empty())
    {
        return {};
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(const std::wstring& s)
{
    if (s.empty())
    {
        return {};
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0,
                                nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr,
                        nullptr);
    return out;
}

namespace
{

// One registered window message per process for the post_to_ui channel.
// The lParam is a heap-allocated std::function<void()>* that the
// receiving WndProc invokes and frees.
UINT post_to_ui_message()
{
    static UINT msg = RegisterWindowMessageW(L"tk_post_to_ui");
    return msg;
}

// Posts `fn` to `hwnd`'s UI thread from any thread. Captures nothing but the
// handle, so a window that died meanwhile just fails the post and the heap
// copy is freed.
void post_to_hwnd(HWND hwnd, std::function<void()> fn)
{
    auto* heap = new std::function<void()>(std::move(fn));
    if (!PostMessageW(hwnd, post_to_ui_message(), 0, reinterpret_cast<LPARAM>(heap)))
    {
        delete heap;
    }
}

// Process-wide font for native EDIT overlays — sized to FontRole::Body so
// text input fields render at the same size as message body text.
// On systems without "Segoe UI Variable Text" (pre-Win11) GDI silently
// substitutes "Segoe UI" at the same size, which is visually identical.
HFONT body_font()
{
    static HFONT cached = []() -> HFONT
    {
        const int pt = tk::font_role_pt(tk::FontRole::Body, tk::d2d::win32_system_base_pt());
        HDC hdc = GetDC(nullptr);
        int h = -MulDiv(pt, GetDeviceCaps(hdc, LOGPIXELSY), 72);
        ReleaseDC(nullptr, hdc);
        LOGFONTW lf{};
        lf.lfHeight = h;
        lf.lfWeight = FW_REGULAR;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        lf.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
        wcscpy_s(lf.lfFaceName, L"Segoe UI Variable Text");
        HFONT font = CreateFontIndirectW(&lf);
        return font ? font : reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }();
    return cached;
}

// ── Clipboard image extraction ────────────────────────────────────────────
//
// Read CF_DIBV5 or CF_DIB from the Windows clipboard, decode through WIC,
// and re-encode as PNG so the shared layer doesn't need to understand DIB
// memory layouts. The output mime is always "image/png" because we lose
// the source identity when transcoding from a DIB.
inline bool clipboard_image_to_png(IWICImagingFactory* wic, HWND owner,
                                   std::vector<std::uint8_t>& out)
{
    if (!OpenClipboard(owner))
    {
        return false;
    }
    struct CloseGuard
    {
        ~CloseGuard()
        {
            CloseClipboard();
        }
    } guard;

    UINT fmt = 0;
    if (IsClipboardFormatAvailable(CF_DIBV5))
    {
        fmt = CF_DIBV5;
    }
    else if (IsClipboardFormatAvailable(CF_DIB))
    {
        fmt = CF_DIB;
    }
    else
    {
        return false;
    }

    HGLOBAL hg = GetClipboardData(fmt);
    if (!hg)
    {
        return false;
    }
    SIZE_T sz = GlobalSize(hg);
    void* data = GlobalLock(hg);
    if (!data || sz == 0)
    {
        if (data)
        {
            GlobalUnlock(hg);
        }
        return false;
    }

    // A CF_DIB/CF_DIBV5 payload starts with a BITMAPINFOHEADER (or V5
    // header) followed by colour table + pixel data. WIC's
    // CreateDecoderFromStream needs a full BMP file (with file header).
    // Synthesize a 14-byte BITMAPFILEHEADER in front of the DIB.
    std::vector<std::uint8_t> bmp;
    bmp.resize(sizeof(BITMAPFILEHEADER) + sz);
    BITMAPFILEHEADER* bfh = reinterpret_cast<BITMAPFILEHEADER*>(bmp.data());
    bfh->bfType = 0x4D42; // 'BM'
    bfh->bfSize = static_cast<DWORD>(bmp.size());
    bfh->bfReserved1 = 0;
    bfh->bfReserved2 = 0;

    const BITMAPINFOHEADER* bih = reinterpret_cast<const BITMAPINFOHEADER*>(data);
    DWORD header_size = bih->biSize;
    // Colour table for paletted / bitfields formats.
    DWORD palette_bytes = 0;
    if (bih->biBitCount <= 8)
    {
        DWORD entries = bih->biClrUsed ? bih->biClrUsed : (1u << bih->biBitCount);
        palette_bytes = entries * sizeof(RGBQUAD);
    }
    else if (bih->biCompression == BI_BITFIELDS && header_size == sizeof(BITMAPINFOHEADER))
    {
        // Only the plain 40-byte header keeps its masks outside the header;
        // V4/V5 headers embed them, so adding 12 here would skew the offset.
        palette_bytes = 3 * sizeof(DWORD);
    }
    bfh->bfOffBits = sizeof(BITMAPFILEHEADER) + header_size + palette_bytes;
    std::memcpy(bmp.data() + sizeof(BITMAPFILEHEADER), data, sz);
    GlobalUnlock(hg);

    using Microsoft::WRL::ComPtr;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.GetAddressOf())))
    {
        return false;
    }
    if (FAILED(stream->InitializeFromMemory(bmp.data(), static_cast<DWORD>(bmp.size()))))
    {
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                            decoder.GetAddressOf())))
    {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())))
    {
        return false;
    }

    // Encode to PNG into an in-memory IStream.
    ComPtr<IStream> mem_stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, mem_stream.GetAddressOf())))
    {
        return false;
    }
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())))
    {
        return false;
    }
    if (FAILED(encoder->Initialize(mem_stream.Get(), WICBitmapEncoderNoCache)))
    {
        return false;
    }
    ComPtr<IWICBitmapFrameEncode> out_frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(out_frame.GetAddressOf(), props.GetAddressOf())))
    {
        return false;
    }
    if (FAILED(out_frame->Initialize(nullptr)))
    {
        return false;
    }
    if (FAILED(out_frame->WriteSource(frame.Get(), nullptr)))
    {
        return false;
    }
    if (FAILED(out_frame->Commit()))
    {
        return false;
    }
    if (FAILED(encoder->Commit()))
    {
        return false;
    }

    // Read the encoded bytes back from the stream.
    HGLOBAL h_out = nullptr;
    if (FAILED(GetHGlobalFromStream(mem_stream.Get(), &h_out)) || !h_out)
    {
        return false;
    }
    SIZE_T n = GlobalSize(h_out);
    void* p = GlobalLock(h_out);
    if (!p || n == 0)
    {
        if (p)
        {
            GlobalUnlock(h_out);
        }
        return false;
    }
    out.assign(static_cast<const std::uint8_t*>(p), static_cast<const std::uint8_t*>(p) + n);
    GlobalUnlock(h_out);
    return true;
}

namespace wd = tesseract::win32_drop;

// ── UTF-8 byte offset to UTF-16 code unit count ──────────────────────────
// Used by BetterTextArea for replace_range().
// Returns the number of UTF-16 code units in the first `byte_offset` bytes
// of `utf8`; clamped to [0, utf8.size()].
int utf8_byte_to_utf16_len(const std::string& utf8, int byte_offset)
{
    byte_offset = std::clamp(byte_offset, 0, static_cast<int>(utf8.size()));
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), byte_offset, nullptr, 0);
    return wlen < 0 ? 0 : wlen;
}

// ── WASAPI device enumeration helper ─────────────────────────────────────
//
// Enumerates active endpoints for the given data-flow direction (eCapture for
// microphones, eRender for speakers). Used by Host::enumerate_audio_inputs()
// and Host::enumerate_audio_outputs().

std::vector<tk::DeviceListing> enumerate_wasapi_endpoints(EDataFlow flow)
{
    std::vector<tk::DeviceListing> result;
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator))))
    {
        return result;
    }

    IMMDeviceCollection* collection = nullptr;
    if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)))
    {
        enumerator->Release();
        return result;
    }

    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i)
    {
        IMMDevice* device = nullptr;
        if (FAILED(collection->Item(i, &device)))
        {
            continue;
        }

        LPWSTR id_raw = nullptr;
        device->GetId(&id_raw);

        IPropertyStore* props = nullptr;
        device->OpenPropertyStore(STGM_READ, &props);
        PROPVARIANT pv;
        PropVariantInit(&pv);
        std::wstring friendly;
        if (props && SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) &&
            pv.vt == VT_LPWSTR)
        {
            friendly = pv.pwszVal;
        }
        PropVariantClear(&pv);
        if (props)
        {
            props->Release();
        }

        if (id_raw)
        {
            tk::DeviceListing entry;
            entry.id = wide_to_utf8(id_raw);
            CoTaskMemFree(id_raw);
            entry.display_name = friendly.empty() ? entry.id : wide_to_utf8(friendly);
            result.push_back(std::move(entry));
        }
        device->Release();
    }
    collection->Release();
    enumerator->Release();
    return result;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  Win32TextAreaBase — internal base stored in Host::areas_by_id_
// ─────────────────────────────────────────────────────────────────────────
//
// Both BetterTextField and BetterTextArea below inherit from this so the
// Host can store either in areas_by_id_ and call notify_changed() uniformly.

class Win32TextAreaBase
{
public:
    virtual ~Win32TextAreaBase()
    {
        // Erase this control's areas_by_id_ entry before it becomes a
        // dangling pointer. `id` is captured by value when
        // Host::make_text_field()/make_text_area() calls
        // set_on_destroyed() right after construction — NOT derived here
        // via ctrl_id(), since calling a (pure) virtual from a base-class
        // destructor after the most-derived part has already unwound is
        // undefined behavior.
        if (on_destroyed_)
        {
            on_destroyed_();
        }
    }
    virtual void notify_changed() = 0;
    virtual int ctrl_id() const = 0;
    virtual HWND hwnd() const = 0;
    virtual void on_theme_changed(const Theme& /*t*/)
    {
    }

    void set_on_destroyed(std::function<void()> cb)
    {
        on_destroyed_ = std::move(cb);
    }

    // Wired by Host::make_text_field()/make_text_area() to the enclosing
    // Host's set_cursor() — see Cursor::IBeam's doc comment (host_win32.h)
    // and NativeTextField::set_hovering() (host.h) for the full rationale.
    // Stored here (not duplicated per subclass) since both
    // BetterTextField::set_hovering() and BetterTextArea::set_hovering()
    // need it identically.
    void set_on_hover_changed(std::function<void(bool)> cb)
    {
        on_hover_changed_ = std::move(cb);
    }

protected:
    std::function<void(bool)> on_hover_changed_;

private:
    std::function<void()> on_destroyed_;
};

// ─────────────────────────────────────────────────────────────────────────
//  BetterTextField / BetterTextArea — BetterText-backed NativeTextField /
//  NativeTextArea (see third_party/bettertext)
// ─────────────────────────────────────────────────────────────────────────
//
// Both wrap a BETTERTEXT_CLASS_NAME child HWND. BetterText owns its own D3D11
// device + DXGI swap chain per HWND and renders itself entirely through
// BetterTextXxx() calls. The control posts nothing to its parent on its own
// (no WM_COMMAND/WM_NOTIFY); text-changed and Enter notifications arrive
// through a per-control BetterTextSetNotifyCallback.

namespace
{

std::uint32_t bt_rgba(tk::Color c)
{
    return (static_cast<std::uint32_t>(c.r) << 24) | (static_cast<std::uint32_t>(c.g) << 16) |
           (static_cast<std::uint32_t>(c.b) << 8) | static_cast<std::uint32_t>(c.a);
}

BetterTextTheme bt_theme_from_palette(const tk::Palette& p, tk::Color background)
{
    BetterTextTheme theme{};
    theme.background_rgba = bt_rgba(background);
    theme.foreground_rgba = bt_rgba(p.text_primary);
    theme.selection_rgba = bt_rgba(p.selection);
    theme.caret_rgba = bt_rgba(p.text_primary);
    theme.placeholder_rgba = bt_rgba(p.text_muted);
    return theme;
}

void bt_apply_default_font(HWND hwnd, tk::FontRole role = tk::FontRole::Body)
{
    // A user family (font_config.h) replaces the Segoe default. The style
    // struct only borrows the pointer for the call.
    const std::string_view user = tk::font_role_family(role);
    const std::wstring family =
        user.empty() ? std::wstring(L"Segoe UI Variable Text") : utf8_to_wide(std::string(user));
    BetterTextTextStyle style{};
    style.font_family = family.c_str();
    style.font_size =
        static_cast<float>(tk::font_role_pt(role, tk::d2d::win32_system_base_pt())) * (96.f / 72.f);
    style.font_weight = tk::font_role_is_semibold(role) ? FW_SEMIBOLD : FW_REGULAR;
    style.italic = FALSE;
    style.underline = FALSE;
    BetterTextSetDefaultTextStyle(hwnd, &style);
}

void bt_register_control_once()
{
    static bool registered =
        BetterTextRegisterControl(reinterpret_cast<HINSTANCE>(GetModuleHandleW(nullptr))) != FALSE;
    (void)registered;
}

// Inline size for a custom-emoji image run in the compose box — roughly one
// line height, matching how a Unicode emoji glyph sits inline with body text.
constexpr float kInlineEmoticonSizeDip = 20.0f;

// URI prefix used to distinguish synthetic mention-pill image runs from real
// mxc:// emoticon URIs when enumerating BetterText's image runs (see
// BetterTextArea::composer_draft / mention_runs_). Never resolved as media.
constexpr wchar_t kMentionUriPrefix[] = L"tesseract-mention:";

struct MentionPillBitmap
{
    Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
    tk::ImageRef pill_ref; // pins the entry in the mention-pill cache alive
    float width_dip = 0.f;
    float height_dip = 0.f;
    // Distance from the top of the bitmap to the line's baseline (i.e. the
    // ascent portion of height_dip) — passed to BetterTextInsertImageUri's
    // display_baseline so the pill's real descent (height_dip - ascent_dip)
    // is reserved below the baseline instead of the whole bitmap sitting
    // above it.
    float ascent_dip = 0.f;
};

// Small, dedicated mark-and-sweep cache for rasterized mention-pill bitmaps
// (tk::PixmapCache — same class/eviction policy the app's network-media
// caches use, sized down since these are tiny synthetic renders). One
// process-wide instance: mention pills are keyed by their full visual
// content already (see pill_cache_key), so reuse across every BetterTextArea
// instance is both correct and desirable — mentioning the same user in two
// different compose boxes renders the bitmap once.
tk::PixmapCache& mention_pill_cache()
{
    static tk::PixmapCache cache(4u * 1024u * 1024u, std::chrono::seconds{30});
    return cache;
}

// Rasterizes (or reuses an already-cached identical) rounded-rect chip with
// centered text via the shared tk::pill.h renderer every platform uses — the
// D2D analogue of host_qt.cpp's QPainter-based render_pill(). `dpi_scale`
// oversamples the bitmap so the chip stays crisp on HiDPI displays (bitmap
// pixels = DIPs * dpi_scale); BetterTextInsertImageUri still wants the
// logical DIP size.
MentionPillBitmap render_mention_pill(const std::string& text, tk::PillKind kind,
                                      const tk::Image* avatar, const tk::MentionColors& colors,
                                      float dpi_scale)
{
    using Microsoft::WRL::ComPtr;
    MentionPillBitmap out;

    auto factory = d2d::make_factory(backend_singleton());
    if (!factory)
    {
        return out;
    }
    // Ascent/descent of the compose box's own body font (not the pill text
    // specifically) — the surrounding-line metrics render_pill_bitmap needs
    // so the pill never grows taller than the line it sits in. Deliberately
    // NOT tk::role_line_metrics() here: on this backend that always reports
    // the *entire* line height as ascent with zero descent (DWriteLayout's
    // ascent() intentionally returns the full measured height — see its
    // definition in canvas_d2d.cpp — which is right for centering
    // full-box glyphs like emoji, but useless for a caller that specifically
    // needs the real ascent/descent split). tk::d2d::real_line_metrics()
    // gets that real split directly from DirectWrite's own line metrics.
    const tk::d2d::RealLineMetrics lm =
        tk::d2d::real_line_metrics(backend_singleton(), FontRole::Body);
    if (lm.ascent <= 0.0f && lm.descent <= 0.0f)
    {
        return out;
    }
    const float ascent = lm.ascent;
    const float descent = lm.descent;

    tk::PillSpec spec;
    spec.text = text;
    spec.kind = kind;
    spec.image = avatar;
    // Reserve the leading-avatar slot's width even when `avatar` is still
    // null (not yet cached) — otherwise a mention inserted before its
    // avatar resolves gets a narrower pill, and refresh_mention_avatar()
    // (called once it does resolve) can only swap the bitmap's *content*,
    // not the width already fixed in BetterText's inline-object metrics, so
    // the avatar-including re-render would get squeezed into the original
    // no-avatar width. Matches PillSpec::reserve_leading_visual's own
    // rationale for the timeline's placeholder box. Both callers of this
    // helper (insert_mention/refresh_mention_avatar) only ever render a
    // composer-inserted mention, where a Room-kind pill is always a
    // genuine self-mention (unlike a received timeline pill's
    // pill_kind==Room ambiguity) — so both kinds always reserve the slot.
    spec.reserve_leading_visual = true;
    spec.bg = colors.bg;
    spec.fg = colors.fg;
    spec.initials_bg = colors.initials_bg;
    spec.initials_fg = colors.initials_fg;
    tk::ImageRef pinned = tk::render_pill_bitmap_cached(*factory, mention_pill_cache(), spec,
                                                        ascent, descent, dpi_scale);
    if (!pinned)
    {
        return out;
    }

    out.bitmap = ComPtr<IWICBitmap>(tk::d2d::to_native_image(*pinned));
    // width()/height() are in device pixels; BetterTextInsertImageUri wants
    // logical DIPs.
    out.width_dip = static_cast<float>(pinned->width()) / dpi_scale;
    out.height_dip = static_cast<float>(pinned->height()) / dpi_scale;
    out.ascent_dip = ascent;
    out.pill_ref = std::move(pinned);
    return out;
}

// Routes BetterText's emoji glyph fallback to the same bundled Noto Color
// Emoji font (and collection) the rest of the app already uses via
// d2d::Backend::build_emoji_fallback — instead of BetterText's own default
// (whatever the OS resolves for "Segoe UI Emoji"), which would otherwise
// look visually inconsistent with emoji everywhere else in the app. Both
// Tesseract's D2D backend and BetterText's own EnsureFactories() request
// DWRITE_FACTORY_TYPE_SHARED, so a collection built against one factory
// reference is valid to hand to layouts built against the other — no
// cross-factory copy needed. Stateless; one process-wide instance suffices.
class BetterTextNotoFontProvider final : public IBetterTextFontProvider
{
public:
    HRESULT CreateFontCollection(IDWriteFactory*, IDWriteFontCollection** collection) override
    {
        auto fac = d2d::factories(backend_singleton());
        if (!fac.noto_emoji_collection)
        {
            *collection = nullptr;
            return E_FAIL;
        }
        // EnsureEmojiFontCollection (BetterTextControl.cpp) Attach()es the
        // returned pointer, taking ownership of exactly one reference.
        fac.noto_emoji_collection->AddRef();
        *collection = fac.noto_emoji_collection;
        return S_OK;
    }

    const wchar_t* EmojiFallbackFamily() const override
    {
        return L"Noto Color Emoji";
    }
};

BetterTextNotoFontProvider& bt_noto_font_provider()
{
    static BetterTextNotoFontProvider instance;
    return instance;
}

} // namespace

IBetterTextFontProvider& noto_emoji_font_provider()
{
    return bt_noto_font_provider();
}

class BetterTextField : public NativeTextField, public Win32TextAreaBase
{
public:
    BetterTextField(HWND parent, int ctrl_id, const Theme* theme)
        : parent_(parent), id_(ctrl_id), theme_(theme)
    {
        bt_register_control_once();
        hwnd_ = CreateWindowExW(
            // Canvas-drawn-text spike (see NativeTextField::rendered_image()'s
            // doc comment in host.h). An earlier attempt used WS_EX_LAYERED +
            // SetLayeredWindowAttributes to hide hwnd_ while keeping it real/
            // focusable/hit-tested — reverted, it broke BetterText entirely
            // on real hardware. Root cause, confirmed by reading BetterText's
            // own source (third_party/bettertext/src/BetterTextControl.cpp,
            // CreateSwapChain()): it presents through a flip-model DXGI swap
            // chain (DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) bound directly to
            // hwnd_ via CreateSwapChainForHwnd — a combination Microsoft
            // documents as incompatible with layered-window presentation.
            // Confirmed by checking how Qt's own Windows QPA backend
            // (qwindowswindow.cpp, setWindowLayered/setWindowOpacity) handles
            // this: it only ever applies WS_EX_LAYERED to top-level windows,
            // never to a child HWND owning its own flip-model swap chain like
            // this one.
            0, BETTERTEXT_CLASS_NAME, L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 24, parent_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id_)),
            reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent_, GWLP_HINSTANCE)), nullptr);
        if (!hwnd_)
        {
            return;
        }
        // SetWindowRgn is a different mechanism from WS_EX_LAYERED — it only
        // clips what DWM composites from hwnd_'s already-rendered surface.
        // An empty region means hwnd_ paints nothing on screen
        // (tk::TextField::paint() draws rendered_image() instead — see
        // refresh_image() below, which reads pixels straight off
        // BetterText's offscreen render target via
        // BetterTextRequestCaptureBGRA()/BetterTextReadCaptureBGRA(),
        // independent of on-screen visibility).
        // The region does stop normal OS mouse hit-testing though, unlike
        // the old real-overlay behavior — see forward_pointer_down/drag/up
        // below for the SendMessage-based synthetic-click replacement.
        // SetWindowRgn takes ownership of the HRGN; do not delete it.
        SetWindowRgn(hwnd_, CreateRectRgn(0, 0, 0, 0), TRUE);
        // hwnd_ never actually reaches the screen (see above) — this also
        // switches the render target itself to an offscreen texture with no
        // swap chain at all (see BetterTextSetPresentEnabled's doc comment),
        // since on real hardware a flip-model swap chain's Present() can
        // still visibly flicker the whole top-level window even with an
        // empty region. Capture via
        // BetterTextRequestCaptureBGRA/BetterTextReadCaptureBGRA is
        // unaffected either way.
        BetterTextSetPresentEnabled(hwnd_, FALSE);
        BetterTextSetSingleLine(hwnd_, TRUE);
        bt_apply_default_font(hwnd_);
        BetterTextSetFontProvider(hwnd_, &bt_noto_font_provider());
        if (theme)
        {
            // Transparent background: BetterText's own D2D render target now
            // supports real per-pixel alpha (see CreateTargetBitmap in
            // third_party/bettertext and refresh_image()'s opaque=false
            // call below), so instead of painting a flat backdrop that has
            // to be colour-matched to whatever card the caller happens to
            // draw behind this field (the old approach — every
            // NativeTextField call site draws its own card using
            // compose_card_bg, e.g. "Search field card — same style as the
            // compose input" in RoomListView.cpp), the field can just paint
            // nothing and let that card show through directly, matching
            // how Qt/GTK's native controls already behave
            // (background: transparent stylesheet/CSS).
            BetterTextTheme bt =
                bt_theme_from_palette(theme->palette, theme->palette.compose_card_bg.with_alpha(0));
            BetterTextSetTheme(hwnd_, &bt);
        }
        SetWindowSubclass(hwnd_, &BetterTextField::subclass_proc, 1,
                          reinterpret_cast<DWORD_PTR>(this));
        BetterTextSetNotifyCallback(hwnd_, &BetterTextField::on_notify, this);
        access_ = std::make_unique<NativeEditAccessible>(hwnd_, make_access_callbacks_());
        // Caret rendering is owned by the canvas from here on (see
        // caret_rect()/caret_blink_visible() below) — permanently off so
        // Paint() never bakes a caret into the capture, and the blink timer
        // can toggle canvas-side visibility without ever needing to
        // recapture the whole control.
        BetterTextSetCaretVisible(hwnd_, FALSE);
        // Fields sit in fixed-height compact rows (e.g. the 28-DIP room
        // search card) — BetterText's 8-DIP default vertical padding alone
        // (16 DIP top+bottom) doesn't fit. Keep the 8-DIP horizontal inset
        // (matches the old EDIT's EM_SETMARGINS left/right margin) but shrink
        // vertical to 2 DIP, mirroring the old EDIT's tm.tmHeight + 4 budget.
        // Must happen before measuring line_h_dip_ below, which bakes it in.
        BetterTextSetPadding(hwnd_, 8.0f, 2.0f);
        // Single-line + no-wrap: the natural height never changes with
        // content, so measure it once up front for set_rect's centering math.
        line_h_dip_ = BetterTextGetContentHeight(hwnd_);
    }

    // ── Accessibility (see NativeEditAccessible) ─────────────────────────
    void set_accessible_name(std::string name) override
    {
        if (name == access_name_)
        {
            return;
        }
        std::string old = std::exchange(access_name_, std::move(name));
        if (access_)
        {
            access_->name_changed(old, access_name_);
        }
    }

    NativeEditAccessible::Callbacks make_access_callbacks_()
    {
        NativeEditAccessible::Callbacks cb;
        cb.name = [this]
        {
            return access_name_;
        };
        cb.text = [this]
        {
            return text();
        };
        cb.set_text = [this](const std::string& t)
        {
            set_text(t);
            notify_changed(); // an AT edit is a user edit
        };
        cb.password = [this]
        {
            return password_;
        };
        return cb;
    }

    ~BetterTextField() override
    {
        access_.reset(); // disconnect the UIA provider before the HWND goes
        if (hwnd_)
        {
            BetterTextSetNotifyCallback(hwnd_, nullptr, nullptr);
            RemoveWindowSubclass(hwnd_, &BetterTextField::subclass_proc, 1);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

    void set_rect(Rect r) override
    {
        if (!hwnd_)
        {
            return;
        }
        if (r.x == last_rect_.x && r.y == last_rect_.y && r.w == last_rect_.w &&
            r.h == last_rect_.h)
        {
            return;
        }
        // A pure position change (e.g. a scrolling ancestor re-arranging every
        // paint) doesn't alter the control's rendered pixels — only its size
        // does. Skip the expensive refresh_image() GPU readback in that case;
        // TextField::paint() re-reads rendered_image_rect() fresh every call,
        // so the existing cached_image_ lands at the new position for free.
        const bool size_changed = (r.w != last_rect_.w || r.h != last_rect_.h);
        last_rect_ = r;
        const float s = dip_scale();
        int x = static_cast<int>(std::floor(r.x * s));
        int w = static_cast<int>(std::round(r.w * s));
        int rh = static_cast<int>(std::round(r.h * s));
        int h = line_h_dip_ > 0.f ? static_cast<int>(std::round(line_h_dip_ * s)) : rh;
        // Never exceed the row the caller actually gave us — mirrors
        // BetterTextArea::set_rect's max_h fallback, so an unexpectedly
        // short row clips gracefully instead of painting over its border.
        h = std::min(h, rh);
        // std::lround, not truncating integer division — see
        // BetterTextArea::set_rect's identical fix.
        int y =
            static_cast<int>(std::floor(r.y * s)) + static_cast<int>(std::lround((rh - h) / 2.0f));
        SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        // Applied rect back in DIPs — see rendered_image_rect().
        applied_rect_ = {static_cast<float>(x) / s, static_cast<float>(y) / s,
                         static_cast<float>(w) / s, static_cast<float>(h) / s};
        if (size_changed)
        {
            refresh_image();
        }
    }

    // Force set_rect() past its rect-unchanged early-return above, which
    // otherwise suppresses SetWindowPos/ResizeRenderTarget on a pure DPI
    // change with no logical (DIP) relayout — see
    // tk::NativeTextField::invalidate_for_scale_change()'s doc comment in
    // host.h. Reuses set_rect()'s own geometry math (dip_scale() already
    // reads the current DPI live) rather than duplicating it.
    void invalidate_for_scale_change() override
    {
        Rect r = last_rect_;
        last_rect_ = {-1.f, -1.f, -1.f, -1.f};
        set_rect(r);
    }

    void set_text(std::string text) override
    {
        if (!hwnd_)
        {
            return;
        }
        // Room switching (MainWindow::on_room_selected) calls set_text("")
        // unconditionally on every switch, even when the box was already
        // empty — skip the expensive refresh_image() GPU readback when the
        // content isn't actually changing. BetterTextGetTextLength/GetText
        // are plain CPU-side queries, not a capture.
        if (text == this->text())
        {
            return;
        }
        suppress_changed_ = true;
        std::wstring w = utf8_to_wide(text);
        BetterTextSetText(hwnd_, w.c_str());
        suppress_changed_ = false;
        refresh_image();
    }
    std::string text() const override
    {
        if (!hwnd_)
        {
            return {};
        }
        int len = BetterTextGetTextLength(hwnd_);
        if (len <= 0)
        {
            return {};
        }
        std::wstring w(static_cast<std::size_t>(len), L'\0');
        BetterTextGetText(hwnd_, w.data(), len + 1);
        return wide_to_utf8(w);
    }
    void set_placeholder(std::string text) override
    {
        if (!hwnd_)
        {
            return;
        }
        // BetterTextSetPlaceholder only marks content_dirty (InvalidateRect
        // on a control that never actually appears on screen — see the
        // ctor's SetWindowRgn(empty) comment) — unlike BetterTextSetText, it
        // fires no Changed notification, so nothing re-captures the offscreen
        // render target on its own. Mirrors set_text()'s own trailing
        // refresh_image() call.
        BetterTextSetPlaceholder(hwnd_, utf8_to_wide(text).c_str());
        refresh_image();
    }
    void set_focused(bool focused) override
    {
        if (!hwnd_)
        {
            return;
        }
        if (focused)
        {
            SetFocus(hwnd_);
        }
        else if (parent_)
        {
            // Yield focus back to the surface HWND rather than leaving it on
            // this control — matches the bidirectional behaviour callers
            // (e.g. Host::request_focus() handing focus to a canvas widget)
            // expect from set_focused(false).
            SetFocus(parent_);
        }
    }
    void set_visible(bool visible) override
    {
        if (hwnd_)
        {
            ShowWindow(hwnd_, visible ? SW_SHOW : SW_HIDE);
        }
    }
    void set_font_role(tk::FontRole role) override
    {
        if (!hwnd_)
        {
            return;
        }
        bt_apply_default_font(hwnd_, role);
        BetterTextTextStyle base{};
        if (BetterTextGetDefaultTextStyle(hwnd_, &base))
        {
            // Restyle the existing text too, not just text typed from now on.
            const int64_t len = static_cast<int64_t>(utf8_to_wide(text()).size());
            suppress_changed_ = true;
            BetterTextSetDerivedTextStyle(hwnd_, 0, len, &base);
            suppress_changed_ = false;
        }
        refresh_image();
    }
    void set_enabled(bool enabled) override
    {
        if (hwnd_)
        {
            EnableWindow(hwnd_, enabled ? TRUE : FALSE);
        }
    }
    void set_password(bool password) override
    {
        password_ = password;
        if (!hwnd_)
        {
            return;
        }
        BetterTextSetPasswordMode(hwnd_, password ? TRUE : FALSE);
        refresh_image();
    }
    void set_on_changed(std::function<void(const std::string&)> cb) override
    {
        on_changed_ = std::move(cb);
    }
    void set_on_submit(std::function<void()> cb) override
    {
        on_submit_ = std::move(cb);
    }
    void set_on_popup_nav(std::function<bool(NavKey)> cb) override
    {
        popup_nav_ = std::move(cb);
    }
    void set_on_focus_changed(std::function<void(bool)> cb) override
    {
        on_focus_changed_ = std::move(cb);
    }
    void set_on_pointer_down(std::function<void()> cb) override
    {
        on_pointer_down_ = std::move(cb);
    }

    const tk::Image* rendered_image() const override
    {
        return cached_image_.get();
    }
    Rect rendered_image_rect() const override
    {
        return applied_rect_;
    }
    void set_on_repaint_needed(std::function<void(Rect)> cb) override
    {
        on_repaint_needed_ = std::move(cb);
    }
    // BetterTextSetCaretVisible(hwnd_, FALSE) in the ctor means Paint()
    // never draws a caret into the capture — the canvas draws its own,
    // driven by caret_rect()/caret_blink_visible() below, so it never has
    // to recapture the whole control just to blink.
    bool caret_owned_by_canvas() const override
    {
        return true;
    }
    bool caret_blink_visible() const override
    {
        return has_focus_ && caret_blink_visible_;
    }
    Rect caret_rect() const override
    {
        if (!hwnd_)
        {
            return {};
        }
        RECT r{};
        if (!BetterTextGetCaretRect(hwnd_, &r))
        {
            return {};
        }
        // BetterTextGetCaretRect's coordinates come straight out of
        // DirectWrite's HitTestTextPosition against a device context that
        // had SetDpi(dpi, dpi) applied (see BetterTextControl.cpp) — i.e.
        // they're already in the same true-DIP space applied_rect_ is in,
        // not hwnd_'s raw client pixels. Dividing by dip_scale() a second
        // time here used to shrink the caret rect by the DPI factor on any
        // non-100%-scaled display, so just offset by it directly.
        return {applied_rect_.x + static_cast<float>(r.left),
                applied_rect_.y + static_cast<float>(r.top), static_cast<float>(r.right - r.left),
                static_cast<float>(r.bottom - r.top)};
    }
    // See Cursor::IBeam's doc comment (host_win32.h) — hwnd_'s
    // SetWindowRgn(empty) means the OS never asks it for a cursor via
    // WM_SETCURSOR, so canvas-level hover (tk::TextField::on_pointer_move)
    // requests it explicitly instead, routed through the enclosing Host's
    // sticky-across-WM_SETCURSOR set_cursor() via on_hover_changed_ (wired
    // in make_text_field()).
    void set_hovering(bool hovering) override
    {
        if (on_hover_changed_)
        {
            on_hover_changed_(hovering);
        }
    }

    // ── Win32TextAreaBase — reused purely so this field re-themes on a
    // live light/dark toggle the same way BetterTextArea already does.
    void notify_changed() override
    {
        if (!suppress_changed_ && on_changed_)
        {
            on_changed_(text());
        }
    }
    int ctrl_id() const override
    {
        return id_;
    }
    HWND hwnd() const override
    {
        return hwnd_;
    }
    void on_theme_changed(const Theme& t) override
    {
        theme_ = &t;
        if (hwnd_)
        {
            // See the ctor's BetterTextSetTheme call — same transparent
            // background rationale, kept in sync on every theme change.
            BetterTextTheme bt =
                bt_theme_from_palette(t.palette, t.palette.compose_card_bg.with_alpha(0));
            BetterTextSetTheme(hwnd_, &bt);
            // The text is drawn from a captured frame.
            refresh_image();
        }
    }

private:
    static void on_notify(HWND, int event, void* user_data)
    {
        auto* self = static_cast<BetterTextField*>(user_data);
        if (event == BetterTextEvent_Changed)
        {
            self->refresh_image();
            if (!self->suppress_changed_ && self->on_changed_)
            {
                self->on_changed_(self->text());
            }
        }
        else if (event == BetterTextEvent_Submit)
        {
            if (self->on_submit_)
            {
                self->on_submit_();
            }
        }
    }

    // Captures hwnd_'s current rendering synchronously — reads pixels
    // straight off BetterText's offscreen render target (added to
    // third_party/bettertext for this) — independent of hwnd_'s on-screen
    // visibility, unlike the PrintWindow-based approach this replaced.
    // BetterTextRequestCaptureBGRA repaints (if dirty) and submits a GPU
    // copy; BetterTextReadCaptureBGRA blocks until that copy completes and
    // reads it. This control's render target is a single text field's
    // worth of pixels — a sub-millisecond copy on any hardware — so paying
    // for that blocking wait here, synchronously, is simpler and strictly
    // more correct than the non-blocking-poll-plus-retry-budget design this
    // replaced, which could run out of retries with the capture never
    // having completed (observed as text staying stale for several
    // keystrokes, or indefinitely during a rapid key-repeat flood, since
    // WM_TIMER — which drove those retries — is only delivered once the
    // message queue goes idle).
    void refresh_image()
    {
        if (!hwnd_)
        {
            return;
        }
        int w = 0, h = 0;
        if (!BetterTextRequestCaptureBGRA(hwnd_, &w, &h) || w <= 0 || h <= 0)
        {
            return;
        }
        pending_pixels_.resize(static_cast<std::size_t>(w) * h * 4);
        if (!BetterTextReadCaptureBGRA(hwnd_, pending_pixels_.data(),
                                       static_cast<int>(pending_pixels_.size()), &w, &h))
        {
            return;
        }
        // opaque=false: BetterTextReadCaptureBGRA's alpha byte is real
        // (premultiplied) coverage data whenever BetterText's D2D target
        // landed on D2D1_ALPHA_MODE_PREMULTIPLIED (see CreateTargetBitmap
        // in third_party/bettertext), which is what lets the field's own
        // transparent background (see the ctor's BetterTextSetTheme call)
        // show the canvas content behind it through instead of painting an
        // opaque backdrop. Falls back to forced-opaque bytes automatically
        // if the driver rejected PREMULTIPLIED — safe either way, since
        // alpha=255 straight and alpha=255 premultiplied are numerically
        // identical (RGB unchanged at full opacity).
        cached_image_ = d2d::make_image_from_bgra(backend_singleton(), pending_pixels_.data(), w, h,
                                                  /*opaque=*/false);
        if (on_repaint_needed_)
        {
            on_repaint_needed_(applied_rect_);
        }
    }

    // Scoped repaint over just the caret's own rect — see caret_rect()/
    // caret_blink_visible() above and the WM_SETFOCUS/WM_KILLFOCUS/
    // kBlinkTimerId handlers below, none of which need a capture.
    void notify_caret_repaint()
    {
        if (on_repaint_needed_)
        {
            on_repaint_needed_(caret_rect());
        }
    }

    // hwnd_'s SetWindowRgn(empty) (see ctor comment) stops it from receiving
    // real OS mouse messages, so tk::TextField forwards canvas-level clicks
    // here instead — translated into synthetic WM_* messages via
    // SendMessage, which BetterText's own WndProc (subclassed below) handles
    // identically to a real click, including caret placement from the
    // message's lParam-encoded position.
    void forward_pointer_down(Point world) override
    {
        if (!hwnd_)
        {
            return;
        }
        SetFocus(hwnd_);
        POINT p = to_local_px(world);
        // SendMessageW is synchronous — BetterText's WndProc has already
        // updated caret/selection state by the time it returns, so
        // refresh_image() immediately after picks up the new state. Without
        // this, a click or drag-select changes hwnd_'s internal state but
        // nothing tells the canvas to re-capture it — the click/selection
        // silently has no visible effect (only set_rect()/set_text()/the
        // Changed notification/focus/blink-timer paths call refresh_image()
        // otherwise, none of which fire on a bare click or drag).
        SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
        // BetterText's own WndProc just stole Win32 mouse capture onto hwnd_
        // via its internal SetCapture (see WM_LBUTTONDOWN in
        // BetterTextControl.cpp), overriding the Surface's own SetCapture
        // from on_pointer_down. Hand it back to the Surface so the real
        // WM_LBUTTONUP is delivered there and reaches Host::dispatch_pointer_up
        // — otherwise dispatch_pointer_up never clears pressed_widget_, and
        // dispatch_pointer_move's drag early-return never ends, permanently
        // suspending hover/cursor updates after the first click.
        if (GetCapture() == hwnd_)
        {
            SetCapture(parent_);
        }
        refresh_image();
    }
    void forward_pointer_drag(Point world) override
    {
        if (!hwnd_)
        {
            return;
        }
        POINT p = to_local_px(world);
        // Still forwarded eagerly, and synchronously — BetterText's WndProc
        // needs every move to keep the drag-selection's live extent correct
        // (see forward_pointer_down's comment on why SendMessageW is
        // synchronous). Only the resulting refresh_image() capture is
        // coalesced below.
        SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(p.x, p.y));
        // A fast drag-select can forward many WM_MOUSEMOVEs per rendered
        // frame; capturing on every single one is wasted work (each capture
        // reflects the very latest selection extent regardless of how many
        // moves preceded it). Coalesce into at most one refresh_image() per
        // short tick — mirrors Qt6/GTK4's request_capture() coalescing (see
        // their doc comments) via a short one-shot timer, since Win32 has no
        // idle-callback/singleShot(0) equivalent readily in scope here.
        if (!drag_refresh_pending_)
        {
            drag_refresh_pending_ = true;
            SetTimer(hwnd_, kDragCoalesceTimerId, 1, nullptr);
        }
    }
    void forward_pointer_up(Point world) override
    {
        if (!hwnd_)
        {
            return;
        }
        POINT p = to_local_px(world);
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
        // A pending coalesced drag capture is now stale (the drag just
        // ended) — cancel it and capture the final state directly instead
        // of waiting out the timer.
        if (drag_refresh_pending_)
        {
            KillTimer(hwnd_, kDragCoalesceTimerId);
            drag_refresh_pending_ = false;
        }
        refresh_image();
    }

    static LRESULT CALLBACK subclass_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR /*id*/, DWORD_PTR ref)
    {
        auto* self = reinterpret_cast<BetterTextField*>(ref);
        if (msg == WM_GETOBJECT && self->access_)
        {
            LRESULT r = 0;
            if (self->access_->handle_get_object(wParam, lParam, &r))
            {
                return r;
            }
        }
        // Up / Down / Escape navigation forwarded to a popup the field drives
        // (the Ctrl+K quick switcher), mirroring the multi-line variant.
        if (msg == WM_KEYDOWN && self->popup_nav_)
        {
            NavKey nk{};
            bool is_nav = true;
            if (wParam == VK_UP)
            {
                nk = NavKey::Up;
            }
            else if (wParam == VK_DOWN)
            {
                nk = NavKey::Down;
            }
            else if (wParam == VK_ESCAPE)
            {
                nk = NavKey::Escape;
            }
            else if (wParam == VK_TAB)
            {
                nk = (GetKeyState(VK_SHIFT) & 0x8000) ? NavKey::ShiftTab : NavKey::Tab;
            }
            else
            {
                is_nav = false;
            }
            // Copy to keep the closure alive across re-entrant mutation.
            auto nav = self->popup_nav_;
            if (is_nav && nav && nav(nk))
            {
                return 0;
            }
        }
        // TranslateMessage queues the WM_CHAR for VK_TAB *before* the
        // WM_KEYDOWN above is dispatched, so consuming the keydown alone
        // doesn't stop BetterText from inserting a literal tab character.
        // While popup_nav_ is installed (permanently, once a tk::TextField
        // wraps this control), swallow the tab WM_CHAR too — mirrors
        // BetterTextArea's identical guard.
        if (msg == WM_CHAR && self->popup_nav_ && wParam == VK_TAB)
        {
            return 0;
        }
        // See BetterTextArea's identical WM_CHAR handler for the full
        // rationale: BetterText's own HandleChar mutates the document via
        // BetterTextInsertText, whose synchronous NotifyChanged reentrantly
        // triggers on_notify's refresh_image() before HandleChar's own later
        // EnsureCaretVisibleHorizontally call (still further down inside
        // this same DefSubclassProc call) gets to correct scroll_x for the
        // just-typed character. Recapture again here, once HandleChar has
        // fully finished and scroll_x is settled.
        if (msg == WM_CHAR)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->refresh_image();
            return r;
        }
        // Arrow/Home/End/Ctrl+A move the caret and/or extend the selection
        // synchronously inside BetterText's own WndProc (HandleKeyDown in
        // BetterTextControl.cpp) before DefSubclassProc returns below — but
        // the caret is canvas-owned (see caret_rect()/caret_blink_visible()
        // above) and the selection highlight lives in the captured bitmap,
        // so nothing else notices either changed. Recapture immediately so
        // both show up right away, instead of waiting for the next blink
        // tick — which only repaints the caret's *current* rect, never the
        // stale one it just moved away from (the visible symptom: multiple
        // caret afterimages left behind while arrowing across a long line).
        if (msg == WM_KEYDOWN && (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP ||
                                  wParam == VK_DOWN || wParam == VK_HOME || wParam == VK_END ||
                                  (wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000))))
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            // Force the caret solid and restart the blink phase — without
            // this, a move that lands mid-"off" blink phase leaves the
            // caret invisible until the next tick, and rapid arrowing would
            // otherwise look like it's blinking while moving.
            self->caret_blink_visible_ = true;
            SetTimer(hwnd, kBlinkTimerId, 530, nullptr);
            self->refresh_image();
            return r;
        }
        if (msg == WM_GETDLGCODE)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            return r | DLGC_WANTALLKEYS;
        }
        if (msg == WM_SETFOCUS)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->has_focus_ = true;
            self->caret_blink_visible_ = true;
            // Caret is canvas-owned (see caret_rect()/caret_blink_visible()
            // below) — BetterTextSetCaretVisible/refresh_image() are
            // deliberately NOT called here; a scoped repaint over just the
            // caret's own rect is all that's needed to show it.
            self->notify_caret_repaint();
            // Drives caret blink: BetterText has no internal blink state
            // (unlike a real focused native widget on the other three
            // platforms, whose OS caret blinks on its own) and, since the
            // caret is canvas-owned, each tick only flips
            // caret_blink_visible_ and requests a scoped repaint of the
            // caret's own small rect — no capture, no GPU readback. Runs
            // only while focused, restarted fresh (phase reset to visible)
            // on every WM_SETFOCUS.
            SetTimer(hwnd, kBlinkTimerId, 530, nullptr);
            if (self->on_focus_changed_)
            {
                self->on_focus_changed_(true);
            }
            return r;
        }
        if (msg == WM_KILLFOCUS)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->has_focus_ = false;
            KillTimer(hwnd, kBlinkTimerId);
            // Scoped repaint to erase the caret (caret_blink_visible()
            // returns false once has_focus_ is false — see its doc
            // comment) — no capture needed, the control's own content
            // didn't change.
            self->notify_caret_repaint();
            if (self->on_focus_changed_)
            {
                self->on_focus_changed_(false);
            }
            return r;
        }
        if (msg == WM_TIMER && wParam == kBlinkTimerId)
        {
            self->caret_blink_visible_ = !self->caret_blink_visible_;
            self->notify_caret_repaint();
            return 0;
        }
        if (msg == WM_TIMER && wParam == kDragCoalesceTimerId)
        {
            KillTimer(hwnd, kDragCoalesceTimerId);
            self->drag_refresh_pending_ = false;
            self->refresh_image();
            return 0;
        }
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            if (self->on_pointer_down_)
            {
                self->on_pointer_down_();
            }
            return r;
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    float dip_scale() const
    {
        const float dpi = static_cast<float>(GetDpiForWindow(parent_));
        return dpi > 0.f ? dpi / 96.f : 1.f;
    }

    // `world` is in the same widget-tree (DIP) coordinate space as
    // set_rect()'s `r`; last_rect_ (also DIPs) is that same `r`, so
    // subtracting it and scaling to pixels maps world back to hwnd_'s own
    // client-local pixel coordinates — independent of hwnd_'s real screen
    // position, which SetWindowRgn(empty) never touches (see the ctor
    // comment), so this stays correct without needing GetWindowRect.
    POINT to_local_px(Point world) const
    {
        const float s = dip_scale();
        return POINT{static_cast<LONG>((world.x - last_rect_.x) * s),
                     static_cast<LONG>((world.y - last_rect_.y) * s)};
    }

    static constexpr UINT_PTR kBlinkTimerId = 0xBE77;
    // One-shot timer coalescing forward_pointer_drag()'s per-WM_MOUSEMOVE
    // refresh_image() calls — see its doc comment.
    static constexpr UINT_PTR kDragCoalesceTimerId = 0xBE79;
    // Current blink phase, flipped on each kBlinkTimerId tick and reset to
    // visible on every WM_SETFOCUS — see the WM_TIMER handler above.
    bool caret_blink_visible_ = true;
    // Guards kDragCoalesceTimerId — see forward_pointer_drag()'s doc comment.
    bool drag_refresh_pending_ = false;
    // Tracks WM_SETFOCUS/WM_KILLFOCUS — see caret_blink_visible() above,
    // which must never report visible while unfocused (Paint() itself would
    // never have drawn a native caret unfocused either, before this).
    bool has_focus_ = false;

    HWND parent_ = nullptr;
    HWND hwnd_ = nullptr;
    // UIA identity for hwnd_ (BetterText has none of its own).
    std::unique_ptr<NativeEditAccessible> access_;
    std::string access_name_;
    bool password_ = false;
    int id_ = 0;
    const Theme* theme_ = nullptr;
    float line_h_dip_ = 0.f;
    bool suppress_changed_ = false;
    Rect last_rect_ = {-1.f, -1.f, -1.f, -1.f};
    // Rect actually applied to hwnd_ (in DIPs) by the last set_rect() call —
    // see rendered_image_rect().
    Rect applied_rect_{};
    std::unique_ptr<tk::Image> cached_image_;
    // Reused scratch buffer for refresh_image()'s synchronous capture.
    std::vector<std::uint8_t> pending_pixels_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<bool(NavKey)> popup_nav_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
};

namespace
{
// Defined with the Surface's key handling.
KeyEvent translate_key_event(WPARAM vk, LPARAM lParam);
} // namespace

class BetterTextArea : public NativeTextArea, public Win32TextAreaBase
{
public:
    BetterTextArea(HWND parent, int ctrl_id, IWICImagingFactory* wic, const Theme* theme)
        : parent_(parent), id_(ctrl_id), wic_(wic), theme_(theme)
    {
        bt_register_control_once();
        hwnd_ = CreateWindowExW(
            // Canvas-drawn-text spike — see BetterTextField's ctor comment
            // for why WS_EX_LAYERED is unusable here (BetterText's flip-model
            // DXGI swap chain doesn't tolerate a layered HWND) and for
            // SetWindowRgn(empty)'s use below instead.
            0, BETTERTEXT_CLASS_NAME, L"", WS_CHILD | WS_VISIBLE, 0, 0, 200, 40, parent_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id_)),
            reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent_, GWLP_HINSTANCE)), nullptr);
        if (!hwnd_)
        {
            return;
        }
        // See BetterTextField's ctor comment — same rationale. SetWindowRgn
        // takes ownership of the HRGN; do not delete it.
        SetWindowRgn(hwnd_, CreateRectRgn(0, 0, 0, 0), TRUE);
        // See BetterTextField's ctor comment — same rationale.
        BetterTextSetPresentEnabled(hwnd_, FALSE);
        BetterTextSetSubmitOnEnter(hwnd_, TRUE);
        bt_apply_default_font(hwnd_);
        BetterTextSetFontProvider(hwnd_, &bt_noto_font_provider());
        if (theme_)
        {
            // See BetterTextField's ctor comment — same transparent-
            // background rationale.
            BetterTextTheme bt = bt_theme_from_palette(
                theme_->palette, theme_->palette.compose_card_bg.with_alpha(0));
            BetterTextSetTheme(hwnd_, &bt);
        }
        SetWindowSubclass(hwnd_, &BetterTextArea::subclass_proc, 1,
                          reinterpret_cast<DWORD_PTR>(this));
        BetterTextSetNotifyCallback(hwnd_, &BetterTextArea::on_notify, this);
        access_ = std::make_unique<NativeEditAccessible>(hwnd_, make_access_callbacks_());
        BetterTextSetImageProvider(hwnd_, &image_provider_);
        // See BetterTextField's ctor — same canvas-owned-caret rationale.
        BetterTextSetCaretVisible(hwnd_, FALSE);
    }

    // ── Accessibility (see NativeEditAccessible) ─────────────────────────
    void set_accessible_name(std::string name) override
    {
        if (name == access_name_)
        {
            return;
        }
        std::string old = std::exchange(access_name_, std::move(name));
        if (access_)
        {
            access_->name_changed(old, access_name_);
        }
    }

    NativeEditAccessible::Callbacks make_access_callbacks_()
    {
        NativeEditAccessible::Callbacks cb;
        cb.name = [this]
        {
            return access_name_;
        };
        cb.text = [this]
        {
            return text();
        };
        cb.set_text = [this](const std::string& t)
        {
            set_text(t);
            notify_changed(); // an AT edit is a user edit
        };
        cb.password = [this]
        {
            return false;
        };
        return cb;
    }

    ~BetterTextArea() override
    {
        access_.reset(); // disconnect the UIA provider before the HWND goes
        if (hwnd_)
        {
            BetterTextSetNotifyCallback(hwnd_, nullptr, nullptr);
            RemoveWindowSubclass(hwnd_, &BetterTextArea::subclass_proc, 1);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

    // ── NativeTextArea ────────────────────────────────────────────────────

    void set_rect(Rect r) override
    {
        if (!hwnd_)
        {
            return;
        }
        if (r.x == last_rect_.x && r.y == last_rect_.y && r.w == last_rect_.w &&
            r.h == last_rect_.h)
        {
            return;
        }
        // See BetterTextField::set_rect's comment — a pure position change
        // doesn't alter the rendered pixels, so skip refresh_image()'s GPU
        // readback unless the size actually changed.
        const bool size_changed = (r.w != last_rect_.w || r.h != last_rect_.h);
        // Content/placeholder height wraps to this control's width, so a
        // width change can make the last-reported natural_height() stale —
        // notably on the very first set_rect() after ensure_native_() just
        // created hwnd_ at its CreateWindowExW-hardcoded placeholder size
        // (see the ctor), against which the placeholder's initial
        // refresh_height() call may have measured a bogus wrap. Re-measure
        // once the real width is applied below instead of waiting for the
        // next text edit to correct it.
        const bool width_changed = (r.w != last_rect_.w);
        last_rect_ = r;
        const float s = dip_scale();
        const int rh = static_cast<int>(std::round(r.h * s));
        const int nh = static_cast<int>(std::round(natural_height() * s));
        // Never exceed the row the caller actually gave us — mirrors
        // BetterTextField::set_rect's identical fallback. No extra border
        // inset here (there used to be one): ComposeBar already sizes r.h to
        // exactly match natural_height() in the common case, so shrinking
        // rh any further before comparing against nh made nh<=max_h false
        // even for a perfectly-fitting box, permanently under-sizing the
        // control by a few px — enough to make DrawScrollbarThumb think a
        // single line of text overflows, and to flicker as sub-pixel
        // rounding tipped that razor-thin margin frame to frame.
        const int max_h = std::max(1, rh);
        const int h = (nh > 0 && nh <= max_h) ? nh : max_h;
        // std::lround, not truncating integer division: (rh - h) / 2 would
        // flip by 1px whenever (rh - h)'s parity changes between calls,
        // even when rh and h have barely moved.
        const int y =
            static_cast<int>(std::floor(r.y * s)) + static_cast<int>(std::lround((rh - h) / 2.0f));
        const int x = static_cast<int>(std::floor(r.x * s));
        const int w = static_cast<int>(std::round(r.w * s));
        SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        // Applied rect back in DIPs — see rendered_image_rect().
        applied_rect_ = {static_cast<float>(x) / s, static_cast<float>(y) / s,
                         static_cast<float>(w) / s, static_cast<float>(h) / s};
        if (width_changed)
        {
            refresh_height();
        }
        if (size_changed)
        {
            refresh_image();
        }
    }

    // See BetterTextField::invalidate_for_scale_change — same rationale,
    // mirrored here for the multi-line control.
    void invalidate_for_scale_change() override
    {
        Rect r = last_rect_;
        last_rect_ = {-1.f, -1.f, -1.f, -1.f};
        set_rect(r);
    }

    void set_text(std::string text) override
    {
        if (!hwnd_)
        {
            return;
        }
        // See BetterTextField::set_text's comment — room switching clears
        // the composer unconditionally on every switch even when it's
        // already empty; skip the expensive refresh_image() GPU readback
        // (and the rest of the reset work) when content isn't changing.
        if (text == this->text())
        {
            return;
        }
        suppress_changed_ = true;
        std::wstring w = utf8_to_wide(text);
        BetterTextSetText(hwnd_, w.c_str());
        suppress_changed_ = false;
        mention_runs_.clear();
        // No change notification follows, so size the emoji here.
        reformat_emoji_runs();
        refresh_height();
        refresh_image();
    }

    std::string text() const override
    {
        if (!hwnd_)
        {
            return {};
        }
        int len = BetterTextGetTextLength(hwnd_);
        if (len <= 0)
        {
            return {};
        }
        std::wstring w(static_cast<std::size_t>(len), L'\0');
        BetterTextGetText(hwnd_, w.data(), len + 1);
        return wide_to_utf8(w);
    }

    void set_placeholder(std::string text) override
    {
        if (hwnd_)
        {
            BetterTextSetPlaceholder(hwnd_, utf8_to_wide(text).c_str());
            // A placeholder can now wrap to multiple lines while the
            // document is empty (see LayoutHeight()'s placeholder branch),
            // so re-report natural_height() the same way set_text() does.
            refresh_height();
            // BetterTextSetPlaceholder only marks content_dirty — unlike
            // BetterTextSetText it fires no Changed notification, so nothing
            // re-captures the offscreen render target on its own. Mirrors
            // set_text()'s own trailing refresh_image() call.
            refresh_image();
        }
    }

    void set_focused(bool focused) override
    {
        if (!hwnd_)
        {
            return;
        }
        if (focused)
        {
            SetFocus(hwnd_);
        }
        else if (parent_)
        {
            // Yield focus back to the surface HWND — see BetterTextField's
            // identical set_focused(false) branch for why this matters.
            SetFocus(parent_);
        }
    }

    void set_visible(bool visible) override
    {
        visible_ = visible;
        if (hwnd_)
        {
            ShowWindow(hwnd_, visible ? SW_SHOW : SW_HIDE);
        }
    }
    bool visible() const override
    {
        return visible_;
    }

    void set_font_role(tk::FontRole role) override
    {
        if (!hwnd_)
        {
            return;
        }
        bt_apply_default_font(hwnd_, role);
        // reformat_emoji_runs() restyles the whole text with the default style
        // and re-sizes the emoji runs — the same pass every edit already runs,
        // so image runs (mention pills, emoticons) are untouched. Forced past
        // its "no emoji" early-out so plain text picks up the new font too.
        had_emoji_runs_ = true;
        reformat_emoji_runs();
        refresh_height();
        refresh_image();
    }
    void set_enabled(bool enabled) override
    {
        if (hwnd_)
        {
            EnableWindow(hwnd_, enabled ? TRUE : FALSE);
        }
    }

    float natural_height() const override
    {
        return hwnd_ ? BetterTextGetContentHeight(hwnd_) : 0.f;
    }

    void set_on_changed(std::function<void(const std::string&)> cb) override
    {
        on_changed_ = std::move(cb);
    }
    void set_on_submit(std::function<void()> cb) override
    {
        on_submit_ = std::move(cb);
    }
    void set_on_height_changed(std::function<void(float)> cb) override
    {
        on_height_changed_ = std::move(cb);
    }
    void set_on_image_paste(ImagePasteHandler cb) override
    {
        on_image_paste_ = std::move(cb);
    }
    void set_on_file_paste(FilePasteHandler cb) override
    {
        on_file_paste_ = std::move(cb);
    }
    void set_image_resolver(std::function<const tk::Image*(const std::string&)> fn) override
    {
        image_resolver_ = std::move(fn);
    }

    void insert_at_cursor(std::string text) override
    {
        if (!hwnd_)
        {
            return;
        }
        std::wstring w = utf8_to_wide(text);
        BetterTextInsertText(hwnd_, w.c_str());
    }

    tk::Rect cursor_rect() const override
    {
        return caret_rect();
    }

    void begin_edit_group() override
    {
        if (hwnd_)
        {
            BetterTextBeginUndoGroup(hwnd_);
        }
    }
    void end_edit_group() override
    {
        if (hwnd_)
        {
            BetterTextEndUndoGroup(hwnd_);
        }
    }

    void replace_range(int start, int end, std::string utf8_text) override
    {
        if (!hwnd_)
        {
            return;
        }
        std::string cur = text();
        int ws = utf8_byte_to_utf16_len(cur, start);
        int we = utf8_byte_to_utf16_len(cur, end);
        suppress_changed_ = true;
        BetterTextSetSelection(hwnd_, ws, we);
        std::wstring wide = utf8_to_wide(utf8_text);
        BetterTextInsertText(hwnd_, wide.c_str());
        suppress_changed_ = false;
        // The insert above runs under suppress_changed_, so on_notify()
        // never gets a chance to resize any emoji this inserted (e.g. the
        // shortcode popup replacing ":wave:" with 👋) — do it explicitly
        // here, before measuring height, instead of waiting for the next
        // keystroke. Likewise on_notify() never gets a chance to capture the
        // updated content into cached_image_/request a repaint — see
        // BetterTextArea::set_text's identical suppress_changed_ pattern —
        // so refresh_image() must be called explicitly here too, or the
        // glyph stays invisible until some later edit happens to trigger it.
        reformat_emoji_runs();
        if (on_changed_)
        {
            on_changed_(text());
        }
        refresh_height();
        refresh_image();
    }

    std::pair<int, int> selection_byte_range() const override
    {
        if (!hwnd_)
        {
            return {0, 0};
        }
        BetterTextSelection sel{};
        BetterTextGetSelection(hwnd_, &sel);
        const std::wstring w = utf8_to_wide(text());
        const auto bytes_to = [&w](int64_t units)
        {
            const int n =
                static_cast<int>(std::min<int64_t>(static_cast<int64_t>(w.size()), units));
            return static_cast<int>(
                WideCharToMultiByte(CP_UTF8, 0, w.c_str(), n, nullptr, 0, nullptr, nullptr));
        };
        return {bytes_to(std::min(sel.anchor, sel.caret)),
                bytes_to(std::max(sel.anchor, sel.caret))};
    }

    void set_selection_byte_range(int start, int end) override
    {
        if (!hwnd_)
        {
            return;
        }
        const std::string t = text();
        BetterTextSetSelection(hwnd_, utf8_byte_to_utf16_len(t, start),
                               utf8_byte_to_utf16_len(t, end));
        refresh_image();
    }

    void set_on_shortcut(ShortcutHandler fn) override
    {
        on_shortcut_ = std::move(fn);
    }

    void set_on_popup_nav(std::function<bool(NavKey)> fn) override
    {
        popup_nav_ = std::move(fn);
    }
    void set_on_focus_changed(std::function<void(bool)> cb) override
    {
        on_focus_changed_ = std::move(cb);
    }
    void set_on_pointer_down(std::function<void()> cb) override
    {
        on_pointer_down_ = std::move(cb);
    }
    void set_on_edit_last(std::function<bool()> fn) override
    {
        on_edit_last_ = std::move(fn);
    }

    const tk::Image* rendered_image() const override
    {
        return cached_image_.get();
    }
    Rect rendered_image_rect() const override
    {
        return applied_rect_;
    }
    void set_on_repaint_needed(std::function<void(Rect)> cb) override
    {
        on_repaint_needed_ = std::move(cb);
    }
    // See BetterTextField::caret_owned_by_canvas/caret_blink_visible/
    // caret_rect — same rationale and coordinate math, mirrored here for
    // the multi-line control (BetterTextGetCaretRect is the same API for
    // both single- and multi-line BetterText controls).
    bool caret_owned_by_canvas() const override
    {
        return true;
    }
    bool caret_blink_visible() const override
    {
        return has_focus_ && caret_blink_visible_;
    }
    Rect caret_rect() const override
    {
        if (!hwnd_)
        {
            return {};
        }
        RECT r{};
        if (!BetterTextGetCaretRect(hwnd_, &r))
        {
            return {};
        }
        // See BetterTextField::caret_rect's comment — already true-DIP
        // coordinates, not hwnd_'s raw client pixels, so no /dip_scale()
        // here either.
        return {applied_rect_.x + static_cast<float>(r.left),
                applied_rect_.y + static_cast<float>(r.top), static_cast<float>(r.right - r.left),
                static_cast<float>(r.bottom - r.top)};
    }
    // Scoped repaint over just the caret's own rect — see
    // BetterTextField::notify_caret_repaint.
    void notify_caret_repaint()
    {
        retry_pending_images_();
        if (on_repaint_needed_)
        {
            on_repaint_needed_(caret_rect());
        }
    }
    // See BetterTextField::set_hovering — same rationale.
    void set_hovering(bool hovering) override
    {
        if (on_hover_changed_)
        {
            on_hover_changed_(hovering);
        }
    }

    int cursor_byte_pos() const override
    {
        if (!hwnd_)
        {
            return 0;
        }
        BetterTextSelection sel{};
        BetterTextGetSelection(hwnd_, &sel);
        std::string t = text();
        std::wstring w = utf8_to_wide(t);
        int caret = static_cast<int>(std::min<int64_t>(static_cast<int64_t>(w.size()), sel.caret));
        return WideCharToMultiByte(CP_UTF8, 0, w.c_str(), caret, nullptr, 0, nullptr, nullptr);
    }

    void set_cursor_byte_pos(int byte_pos) override
    {
        if (!hwnd_)
        {
            return;
        }
        std::string t = text();
        int w = utf8_byte_to_utf16_len(t, byte_pos);
        BetterTextSetSelection(hwnd_, w, w);
    }

    // Real inline image run — same mechanism as insert_emoticon below, but the
    // bitmap is rendered synchronously right here (a rounded-rect chip with
    // centered text, via render_mention_pill()) rather than resolved from a
    // media uri, since a mention pill has no mxc:// content to fetch. The
    // rendered bitmap is cached in mention_runs_ keyed by a synthetic
    // "tesseract-mention:<n>" uri so resolve_image_uri() can hand it back
    // when BetterText's image provider asks for it, and so composer_draft()
    // can recover user_id/display_name/is_room for the run without needing
    // to parse anything back out of the rendered pixels.
    void insert_mention(int start, int end, const std::string& user_id,
                        const std::string& display_name, bool is_room,
                        const tk::Image* avatar) override
    {
        if (!hwnd_)
        {
            return;
        }
        const std::string visual = is_room ? "room" : display_name;
        const tk::PillKind kind = is_room ? tk::PillKind::Room : tk::PillKind::User;

        MentionPillBitmap pill =
            render_mention_pill(visual, kind, avatar, mention_colors_, dip_scale());
        if (!pill.bitmap)
        {
            // D2D/WIC failure — fall back to plain text so the mention is
            // never silently dropped (mirrors insert_emoticon's !image path).
            // No pill chrome here, so the '@' is the only visual cue left
            // that this is a mention — unlike `visual` (the pill's own
            // label), which drops it since the pill shape already conveys
            // that.
            replace_range(start, end, (is_room ? "@room" : "@" + display_name) + " ");
            return;
        }

        std::wstring uri = kMentionUriPrefix + std::to_wstring(mention_counter_++);
        mention_runs_[uri] = MentionRun{pill.bitmap, pill.pill_ref, user_id, display_name, is_room};

        std::string cur = text();
        int ws = utf8_byte_to_utf16_len(cur, start);
        int we = utf8_byte_to_utf16_len(cur, end);
        suppress_changed_ = true;
        BetterTextSetSelection(hwnd_, ws, we);
        BetterTextInsertImageUri(hwnd_, uri.c_str(), utf8_to_wide(display_name).c_str(),
                                 pill.width_dip, pill.height_dip, pill.ascent_dip);
        suppress_changed_ = false;
        if (on_changed_)
        {
            on_changed_(text());
        }
        refresh_height();
        // As in replace_range(): on_notify() never gets a chance to capture
        // the updated content into cached_image_ while suppress_changed_ was
        // set, so refresh_image() must be called explicitly here too.
        refresh_image();
    }

    // Re-rasterizes every still-present mention_runs_ entry for `user_id`
    // (there may be more than one) with `avatar` now included, and hands
    // BetterText the new bitmap for the SAME uri via
    // BetterTextNotifyImageResolved — same call insert_mention's own
    // resolve_image_uri() path uses, so this is indistinguishable from the
    // avatar having resolved before the pill was first inserted. No text
    // touched, so this is safe to call regardless of any editing that's
    // happened since insert_mention.
    void refresh_mention_avatar(const std::string& user_id, const tk::Image* avatar) override
    {
        if (!hwnd_ || !avatar)
        {
            return;
        }
        bool changed = false;
        for (auto& [uri, run] : mention_runs_)
        {
            if (run.is_room || run.user_id != user_id)
            {
                continue;
            }
            MentionPillBitmap pill = render_mention_pill(run.display_name, tk::PillKind::User,
                                                         avatar, mention_colors_, dip_scale());
            if (!pill.bitmap)
            {
                continue;
            }
            run.bitmap = pill.bitmap;
            run.pill_ref = pill.pill_ref;
            BetterTextNotifyImageResolved(hwnd_, 0, uri.c_str(), pill.bitmap.Get(), S_OK);
            changed = true;
        }
        if (changed)
        {
            refresh_image();
        }
    }

    // Mirrors refresh_mention_avatar above, but for every @room run
    // instead of matching a specific user id.
    void refresh_room_mention_avatar(const tk::Image* avatar) override
    {
        if (!hwnd_ || !avatar)
        {
            return;
        }
        bool changed = false;
        for (auto& [uri, run] : mention_runs_)
        {
            if (!run.is_room)
            {
                continue;
            }
            MentionPillBitmap pill = render_mention_pill("room", tk::PillKind::Room, avatar,
                                                         mention_colors_, dip_scale());
            if (!pill.bitmap)
            {
                continue;
            }
            run.bitmap = pill.bitmap;
            run.pill_ref = pill.pill_ref;
            BetterTextNotifyImageResolved(hwnd_, 0, uri.c_str(), pill.bitmap.Get(), S_OK);
            changed = true;
        }
        if (changed)
        {
            refresh_image();
        }
    }

    // Real inline image run (unlike Win32RichEditArea's plain-text fallback —
    // BetterText has no OLE-embedding conflict with the D2D swap chain, so
    // this renders an actual bitmap once set_image_resolver's callback
    // resolves `mxc_url`; see BetterTextInsertImageUri / resolve_image_uri).
    // `image` unused — resolution happens by uri, not by a caller-supplied
    // bitmap (kept in the signature to match the shared NativeTextArea
    // interface every platform's insertion implements).
    void insert_emoticon(int start, int end, const std::string& shortcode,
                         const std::string& mxc_url, const tk::Image*) override
    {
        if (!hwnd_)
        {
            return;
        }
        std::string cur = text();
        int ws = utf8_byte_to_utf16_len(cur, start);
        int we = utf8_byte_to_utf16_len(cur, end);
        suppress_changed_ = true;
        BetterTextSetSelection(hwnd_, ws, we);
        BetterTextInsertImageUri(hwnd_, utf8_to_wide(mxc_url).c_str(),
                                 utf8_to_wide(shortcode).c_str(), kInlineEmoticonSizeDip,
                                 kInlineEmoticonSizeDip);
        suppress_changed_ = false;
        if (on_changed_)
        {
            on_changed_(text());
        }
        refresh_height();
        // See insert_mention()'s comment: refresh_image() must be called
        // explicitly here too, since suppress_changed_ blocked on_notify().
        refresh_image();
    }

    std::vector<tesseract::MentionSeg> composer_draft() const override
    {
        std::string t = text();

        struct Special
        {
            std::size_t byte_start;
            std::size_t byte_len;
            tesseract::MentionSeg seg;
        };
        std::vector<Special> specials;

        // Mentions and custom-emoji are both real BetterText Image atoms now
        // (see insert_mention/insert_emoticon above), each rendered as one
        // U+FFFC (EF BF BC in UTF-8) placeholder in text().
        // BetterTextGetImageRunCount/Uri/AltText enumerate them in document
        // order, which matches the order their placeholders appear in `t` —
        // so the i-th run is always the i-th remaining FFFC occurrence. A
        // run's uri distinguishes the two kinds: mention_runs_ holds the ones
        // insert_mention created (keyed by its synthetic uri); anything else
        // is a real mxc:// emoticon uri.
        constexpr char kObjectReplacementUtf8[] = "\xEF\xBF\xBC";
        std::size_t image_pos = 0;
        const int image_count = BetterTextGetImageRunCount(hwnd_);
        for (int i = 0; i < image_count; ++i)
        {
            std::size_t at = t.find(kObjectReplacementUtf8, image_pos);
            if (at == std::string::npos)
            {
                break; // shouldn't happen — defensive
            }
            const int uri_len = BetterTextGetImageRunUriLength(hwnd_, i);
            std::wstring wuri(static_cast<std::size_t>(uri_len), L'\0');
            BetterTextGetImageRunUri(hwnd_, i, wuri.data(), uri_len + 1);

            tesseract::MentionSeg seg;
            if (auto mit = mention_runs_.find(wuri); mit != mention_runs_.end())
            {
                seg.kind = tesseract::MentionSeg::Kind::Mention;
                seg.user_id = mit->second.user_id;
                seg.display_name = mit->second.display_name;
                seg.is_room = mit->second.is_room;
            }
            else
            {
                const int alt_len = BetterTextGetImageRunAltTextLength(hwnd_, i);
                std::wstring walt(static_cast<std::size_t>(alt_len), L'\0');
                BetterTextGetImageRunAltText(hwnd_, i, walt.data(), alt_len + 1);
                seg.kind = tesseract::MentionSeg::Kind::Emoticon;
                seg.shortcode = wide_to_utf8(walt);
                seg.mxc_url = wide_to_utf8(wuri);
            }
            specials.push_back({at, sizeof(kObjectReplacementUtf8) - 1, std::move(seg)});
            image_pos = at + (sizeof(kObjectReplacementUtf8) - 1);
        }

        std::sort(specials.begin(), specials.end(),
                  [](const Special& a, const Special& b)
                  {
                      return a.byte_start < b.byte_start;
                  });

        std::vector<tesseract::MentionSeg> segs;
        auto push_text = [&](const std::string& s)
        {
            if (!s.empty())
            {
                tesseract::MentionSeg seg;
                seg.kind = tesseract::MentionSeg::Kind::Text;
                seg.text = s;
                segs.push_back(std::move(seg));
            }
        };
        std::size_t prev_end = 0;
        for (const auto& sp : specials)
        {
            if (sp.byte_start < prev_end || sp.byte_start > t.size())
            {
                continue; // overlap/out-of-range — ignore defensively
            }
            push_text(t.substr(prev_end, sp.byte_start - prev_end));
            segs.push_back(sp.seg);
            prev_end = sp.byte_start + sp.byte_len;
        }
        push_text(t.substr(std::min(prev_end, t.size())));
        return segs;
    }

    void set_mention_colors(const tk::MentionColors& colors) override
    {
        mention_colors_ = colors;
    }

    // ── Win32TextAreaBase ─────────────────────────────────────────────────

    void notify_changed() override
    {
        if (!suppress_changed_ && on_changed_)
        {
            on_changed_(text());
        }
    }
    int ctrl_id() const override
    {
        return id_;
    }
    HWND hwnd() const override
    {
        return hwnd_;
    }
    void on_theme_changed(const Theme& t) override
    {
        theme_ = &t;
        if (hwnd_)
        {
            // See BetterTextField's ctor comment — same transparent-
            // background rationale, kept in sync on every theme change.
            BetterTextTheme bt =
                bt_theme_from_palette(t.palette, t.palette.compose_card_bg.with_alpha(0));
            BetterTextSetTheme(hwnd_, &bt);
            // The text is drawn from a captured frame.
            refresh_image();
        }
    }

private:
    // Ctrl+V of files copied in Explorer ("Copy", not a drag) or from a
    // virtual folder (phone, zip, Outlook). A worker reads them (network
    // shares and cloud placeholders can block) and posts the payloads back
    // to the parent Host window; nothing is attached if none could be read.
    void paste_files_from_clipboard_()
    {
        HWND target = parent_;
        if (!target)
        {
            return;
        }
        std::weak_ptr<bool> alive = alive_;
        std::thread(
            [this, target, alive]()
            {
                auto result = std::make_shared<wd::ReadResult>(wd::read_clipboard());
                post_to_hwnd(target,
                             [this, alive, result]()
                             {
                                 // The area may be gone by the time we land.
                                 if (alive.expired() || !on_file_paste_ || result->files.empty())
                                 {
                                     return;
                                 }
                                 on_file_paste_(std::move(result->files));
                             });
            })
            .detach();
    }

    void refresh_height()
    {
        float h = natural_height();
        // CreateLayout() rebuilds the IDWriteTextLayout from scratch on
        // every call and can report a sub-pixel-different height between
        // two calls with the same visible line count (no line-count
        // change). Comparing raw floats let that noise ripple through
        // set_rect()'s (rh - h) / 2 centering and flip its parity by 1
        // physical pixel every keystroke; comparing at the same pixel
        // granularity actually used for positioning filters it out.
        const float s = dip_scale();
        if (std::round(h * s) != std::round(last_height_ * s) && on_height_changed_)
        {
            last_height_ = h;
            on_height_changed_(h);
        }
    }

    // Re-scan the text and reapply FontRole::InlineEmoji sizing to exactly
    // the current emoji runs, resetting the whole range to the default style
    // first — full reset-and-reapply on every change avoids tracking stale
    // ranges across undo/paste/IME edits. Skips restyling entirely when there
    // is no emoji now and none last time (the common case). The styling is
    // derived from the text, so it adds no undo steps. `base` is read fresh from BetterTextGetDefaultTextStyle, so
    // its foreground_rgba always matches the live default style and applying
    // it back never clobbers the theme-driven text colour (BetterText only
    // overrides colour for a run when that run's foreground_rgba differs
    // from the default's).
    //
    // Called only from on_notify()'s BetterTextEvent_Changed branch, inside
    // the `!suppress_changed_` guard — this function's own suppress_changed_
    // = true wrapping the BetterTextSetDerivedTextStyle calls below makes those
    // calls' own re-entrant Changed events land back in on_notify() with
    // suppress_changed_ already true, so they skip that guard (and thus
    // never re-enter reformat_emoji_runs()) without needing a second flag.
    void reformat_emoji_runs()
    {
        if (!hwnd_)
        {
            return;
        }
        std::string t = text();
        auto ranges = tk::find_emoji_byte_ranges(t);
        if (ranges.empty() && !had_emoji_runs_)
        {
            return; // nothing to apply, nothing stale to clear
        }

        BetterTextTextStyle base{};
        if (!BetterTextGetDefaultTextStyle(hwnd_, &base))
        {
            return;
        }
        std::wstring wide = utf8_to_wide(t);
        const int64_t total_len = static_cast<int64_t>(wide.size());

        suppress_changed_ = true;
        BetterTextSetDerivedTextStyle(hwnd_, 0, total_len, &base);

        if (!ranges.empty())
        {
            BetterTextTextStyle emoji = base;
            emoji.font_size = static_cast<float>(tk::font_role_pt(
                                  tk::FontRole::InlineEmoji, tk::d2d::win32_system_base_pt())) *
                              (96.f / 72.f);
            for (const auto& r : ranges)
            {
                int ws = utf8_byte_to_utf16_len(t, static_cast<int>(r.start_byte));
                int we = utf8_byte_to_utf16_len(t, static_cast<int>(r.end_byte));
                BetterTextSetDerivedTextStyle(hwnd_, ws, we - ws, &emoji);
            }
        }
        suppress_changed_ = false;
        had_emoji_runs_ = !ranges.empty();
    }

    static void on_notify(HWND, int event, void* user_data)
    {
        auto* self = static_cast<BetterTextArea*>(user_data);
        if (event == BetterTextEvent_Changed)
        {
            if (!self->suppress_changed_)
            {
                // Resize emoji runs BEFORE measuring height — refresh_height()
                // must see the corrected font sizes, or the reported height
                // lags one edit behind and the composer visibly jumps.
                self->reformat_emoji_runs();
                if (self->on_changed_)
                {
                    self->on_changed_(self->text());
                }
                self->refresh_height();
                self->refresh_image();
            }
        }
        else if (event == BetterTextEvent_Submit)
        {
            if (self->on_submit_)
            {
                self->on_submit_();
            }
        }
    }

    static LRESULT CALLBACK subclass_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR /*id*/, DWORD_PTR ref)
    {
        auto* self = reinterpret_cast<BetterTextArea*>(ref);
        if (msg == WM_GETOBJECT && self->access_)
        {
            LRESULT r = 0;
            if (self->access_->handle_get_object(wParam, lParam, &r))
            {
                return r;
            }
        }
        if (msg == WM_KEYDOWN)
        {
            self->swallow_control_char_ = false;
            if (self->on_shortcut_ && (GetKeyState(VK_CONTROL) & 0x8000) &&
                self->on_shortcut_(translate_key_event(wParam, lParam), true))
            {
                self->swallow_control_char_ = true;
                return 0;
            }
        }
        // TranslateMessage has already queued the control character for a
        // consumed shortcut (Ctrl+I would type a tab).
        if (msg == WM_CHAR && self->swallow_control_char_ && wParam < 0x20)
        {
            self->swallow_control_char_ = false;
            return 0;
        }
        if (msg == WM_KEYDOWN && self->popup_nav_)
        {
            NativeTextArea::NavKey nk{};
            bool is_nav = true;
            if (wParam == VK_UP)
            {
                nk = NativeTextArea::NavKey::Up;
            }
            else if (wParam == VK_DOWN)
            {
                nk = NativeTextArea::NavKey::Down;
            }
            else if (wParam == VK_ESCAPE)
            {
                nk = NativeTextArea::NavKey::Escape;
            }
            else if (wParam == VK_TAB)
            {
                nk = (GetKeyState(VK_SHIFT) & 0x8000) ? NativeTextArea::NavKey::ShiftTab
                                                      : NativeTextArea::NavKey::Tab;
            }
            else
            {
                is_nav = false;
            }
            auto nav = self->popup_nav_;
            if (is_nav && nav && nav(nk))
            {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN && wParam == VK_UP && self->on_edit_last_ &&
            BetterTextGetTextLength(self->hwnd_) == 0)
        {
            if (self->on_edit_last_())
            {
                return 0;
            }
        }
        // TranslateMessage queues the WM_CHAR for VK_TAB *before* the
        // WM_KEYDOWN above is dispatched, so consuming the keydown alone
        // doesn't stop BetterText from inserting a literal tab character —
        // which would mutate the compose text and dismiss the popup. While
        // the popup nav hook is live (popup open), swallow the tab WM_CHAR.
        if (msg == WM_CHAR && self->popup_nav_ && wParam == VK_TAB)
        {
            return 0;
        }
        // Every other WM_CHAR (ordinary typing, Enter/newline) mutates the
        // document via BetterText's own HandleChar, which calls
        // BetterTextInsertText — and that calls NotifyChanged synchronously,
        // reentrantly triggering on_notify's own refresh_image() BEFORE
        // DefSubclassProc returns here. That capture runs too early: it
        // happens before HandleChar's own later EnsureCaretVisibleVertically
        // call (further down, still inside this same DefSubclassProc call)
        // gets to correct state->scroll_y for the just-inserted character —
        // e.g. Shift+Enter on the last line, which moves the caret onto a
        // new trailing empty line one line further down. The result: the
        // canvas keeps showing the pre-correction frame (scrolled one line
        // too high) until some unrelated later capture happens to catch up
        // — visibly, "press Shift+Enter and the caret looks like it's still
        // on the previous line; type another character and it jumps to
        // where it should have been already." Recapture again here, now
        // that HandleChar has fully finished and scroll_y is settled.
        if (msg == WM_CHAR)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->refresh_image();
            return r;
        }
        // Ctrl+V / Shift+Ins with an image on the clipboard → intercept
        // BEFORE BetterText's own WM_KEYDOWN handling. BetterText handles
        // Ctrl+V internally (text-only) and never lets WM_PASTE reach this
        // subclass proc, so the WM_PASTE handler below can't catch it.
        if (msg == WM_KEYDOWN)
        {
            const bool is_ctrl_v = wParam == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) &&
                                   !(GetKeyState(VK_MENU) & 0x8000); // not AltGr
            const bool is_shift_ins = wParam == VK_INSERT && (GetKeyState(VK_SHIFT) & 0x8000);
            if ((is_ctrl_v || is_shift_ins) && self->on_image_paste_ && self->wic_ &&
                (IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB)))
            {
                std::vector<std::uint8_t> bytes;
                if (clipboard_image_to_png(self->wic_, hwnd, bytes))
                {
                    self->on_image_paste_(std::move(bytes), "image/png");
                    return 0;
                }
            }
            // Files copied in Explorer ("Copy", not a drag) land on the
            // clipboard as CF_HDROP, or as file descriptors for virtual
            // folders. Checked after the image case above (an image format
            // takes priority when a payload somehow offers both).
            if ((is_ctrl_v || is_shift_ins) && self->on_file_paste_ &&
                !IsClipboardFormatAvailable(CF_DIBV5) && !IsClipboardFormatAvailable(CF_DIB) &&
                wd::clipboard_has_files())
            {
                self->paste_files_from_clipboard_();
                return 0;
            }
        }
        // Intercept Ctrl+V / Shift+Insert / right-click "Paste" before
        // BetterText inserts text. If clipboard holds a DIB and we have an
        // image-paste handler, route to it and skip the default.
        if (msg == WM_PASTE && self->on_image_paste_ && self->wic_)
        {
            if (IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB))
            {
                std::vector<std::uint8_t> bytes;
                if (clipboard_image_to_png(self->wic_, hwnd, bytes))
                {
                    self->on_image_paste_(std::move(bytes), "image/png");
                    return 0;
                }
            }
        }
        if (msg == WM_PASTE && self->on_file_paste_ && !IsClipboardFormatAvailable(CF_DIBV5) &&
            !IsClipboardFormatAvailable(CF_DIB) && wd::clipboard_has_files())
        {
            self->paste_files_from_clipboard_();
            return 0;
        }
        // Custom-emoji images resolve asynchronously (the shell kicks off a
        // fetch as a side effect of set_image_resolver's callback and has no
        // completion hook — same fire-and-forget contract every other
        // ensure_media_image_ caller relies on) — retry any still-pending
        // uris each repaint until the shell's cache has them.
        if (msg == WM_PAINT && !self->pending_image_uris_.empty())
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->retry_pending_images_();
            return r;
        }
        // See BetterTextField's identical handler for the rationale: caret
        // movement/selection from arrow/Home/End/Ctrl+A happens synchronously
        // inside BetterText's own WndProc but is invisible to everything
        // outside it (canvas-owned caret, bitmap-baked selection highlight),
        // so recapture right away instead of waiting for the next blink tick.
        if (msg == WM_KEYDOWN && (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP ||
                                  wParam == VK_DOWN || wParam == VK_HOME || wParam == VK_END ||
                                  (wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000))))
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            // Force the caret solid and restart the blink phase — without
            // this, a move that lands mid-"off" blink phase leaves the
            // caret invisible until the next tick, and rapid arrowing would
            // otherwise look like it's blinking while moving.
            self->caret_blink_visible_ = true;
            SetTimer(hwnd, kBlinkTimerId, 530, nullptr);
            self->refresh_image();
            return r;
        }
        // WM_MOUSEWHEEL reaches hwnd_ directly via focus routing (it targets
        // the focused window, not hit-testing, so the ctor's empty
        // SetWindowRgn — which only blocks hit-tested input — doesn't stop
        // it). BetterText's own WndProc adjusts its internal scroll_y and
        // calls InvalidateBetterText, but that only dirties the offscreen
        // D2D target; nothing recaptures it into cached_image_ (only
        // BetterTextEvent_Changed/Submit do, via on_notify), so the canvas
        // kept showing the pre-scroll bitmap and scrolling the composer
        // looked like it did nothing.
        if (msg == WM_MOUSEWHEEL)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->refresh_image();
            return r;
        }
        if (msg == WM_GETDLGCODE)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            return r | DLGC_WANTALLKEYS;
        }
        if (msg == WM_SETFOCUS)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->has_focus_ = true;
            self->caret_blink_visible_ = true;
            // See BetterTextField's identical WM_SETFOCUS handler — caret is
            // canvas-owned, so only a scoped repaint of its own rect is
            // needed, no BetterTextSetCaretVisible/refresh_image() capture.
            self->notify_caret_repaint();
            SetTimer(hwnd, kBlinkTimerId, 530, nullptr);
            if (self->on_focus_changed_)
            {
                self->on_focus_changed_(true);
            }
            return r;
        }
        if (msg == WM_KILLFOCUS)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            self->has_focus_ = false;
            KillTimer(hwnd, kBlinkTimerId);
            self->notify_caret_repaint();
            if (self->on_focus_changed_)
            {
                self->on_focus_changed_(false);
            }
            return r;
        }
        if (msg == WM_TIMER && wParam == kBlinkTimerId)
        {
            self->caret_blink_visible_ = !self->caret_blink_visible_;
            self->notify_caret_repaint();
            return 0;
        }
        if (msg == WM_TIMER && wParam == kDragCoalesceTimerId)
        {
            KillTimer(hwnd, kDragCoalesceTimerId);
            self->drag_refresh_pending_ = false;
            self->refresh_image();
            return 0;
        }
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN)
        {
            LRESULT r = DefSubclassProc(hwnd, msg, wParam, lParam);
            if (self->on_pointer_down_)
            {
                self->on_pointer_down_();
            }
            return r;
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    float dip_scale() const
    {
        const float dpi = static_cast<float>(GetDpiForWindow(parent_));
        return dpi > 0.f ? dpi / 96.f : 1.f;
    }

    static constexpr UINT_PTR kBlinkTimerId = 0xBE77;
    // See BetterTextField's identical constant for the rationale.
    static constexpr UINT_PTR kDragCoalesceTimerId = 0xBE79;
    // Current blink phase, flipped on each kBlinkTimerId tick and reset to
    // visible on every WM_SETFOCUS — see BetterTextField's identical
    // WM_TIMER/WM_SETFOCUS handlers for the rationale.
    bool caret_blink_visible_ = true;
    // Guards kDragCoalesceTimerId — see forward_pointer_drag()'s doc comment.
    bool drag_refresh_pending_ = false;
    // Tracks WM_SETFOCUS/WM_KILLFOCUS — see caret_blink_visible() above.
    bool has_focus_ = false;

    // Captures synchronously — see BetterTextField::refresh_image for the
    // full rationale (reads pixels straight off BetterText's offscreen
    // render target, independent of on-screen visibility; Request submits
    // the GPU copy, Read blocks until it completes and reads it — this
    // control's render target is a single text field's worth of pixels, a
    // sub-millisecond copy on any hardware).
    void refresh_image()
    {
        if (!hwnd_)
        {
            return;
        }
        int w = 0, h = 0;
        if (!BetterTextRequestCaptureBGRA(hwnd_, &w, &h) || w <= 0 || h <= 0)
        {
            return;
        }
        pending_pixels_.resize(static_cast<std::size_t>(w) * h * 4);
        if (!BetterTextReadCaptureBGRA(hwnd_, pending_pixels_.data(),
                                       static_cast<int>(pending_pixels_.size()), &w, &h))
        {
            return;
        }
        // opaque=false: BetterTextReadCaptureBGRA's alpha byte is real
        // (premultiplied) coverage data whenever BetterText's D2D target
        // landed on D2D1_ALPHA_MODE_PREMULTIPLIED (see CreateTargetBitmap
        // in third_party/bettertext), which is what lets the field's own
        // transparent background (see the ctor's BetterTextSetTheme call)
        // show the canvas content behind it through instead of painting an
        // opaque backdrop. Falls back to forced-opaque bytes automatically
        // if the driver rejected PREMULTIPLIED — safe either way, since
        // alpha=255 straight and alpha=255 premultiplied are numerically
        // identical (RGB unchanged at full opacity).
        cached_image_ = d2d::make_image_from_bgra(backend_singleton(), pending_pixels_.data(), w, h,
                                                  /*opaque=*/false);
        if (on_repaint_needed_)
        {
            on_repaint_needed_(applied_rect_);
        }
    }

    // See BetterTextField::forward_pointer_down/to_local_px — same
    // SetWindowRgn(empty)-requires-synthetic-clicks rationale.
    POINT to_local_px(Point world) const
    {
        const float s = dip_scale();
        return POINT{static_cast<LONG>((world.x - last_rect_.x) * s),
                     static_cast<LONG>((world.y - last_rect_.y) * s)};
    }
    void forward_pointer_down(Point world) override
    {
        if (!hwnd_)
        {
            return;
        }
        SetFocus(hwnd_);
        POINT p = to_local_px(world);
        // See BetterTextField::forward_pointer_down — same "SendMessageW is
        // synchronous, so refresh_image() right after picks up the caret/
        // selection state it just updated" rationale.
        SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
        // BetterText's own WndProc just stole Win32 mouse capture onto hwnd_
        // via its internal SetCapture (see WM_LBUTTONDOWN in
        // BetterTextControl.cpp), overriding the Surface's own SetCapture
        // from on_pointer_down. Hand it back to the Surface so the real
        // WM_LBUTTONUP is delivered there and reaches Host::dispatch_pointer_up
        // — otherwise dispatch_pointer_up never clears pressed_widget_, and
        // dispatch_pointer_move's drag early-return never ends, permanently
        // suspending hover/cursor updates after the first click.
        if (GetCapture() == hwnd_)
        {
            SetCapture(parent_);
        }
        refresh_image();
    }
    void forward_pointer_drag(Point world) override
    {
        if (!hwnd_)
        {
            return;
        }
        POINT p = to_local_px(world);
        // See BetterTextField::forward_pointer_drag — same "forward eagerly,
        // coalesce the resulting capture" rationale.
        SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(p.x, p.y));
        if (!drag_refresh_pending_)
        {
            drag_refresh_pending_ = true;
            SetTimer(hwnd_, kDragCoalesceTimerId, 1, nullptr);
        }
    }
    void forward_pointer_up(Point world) override
    {
        if (!hwnd_)
        {
            return;
        }
        POINT p = to_local_px(world);
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
        if (drag_refresh_pending_)
        {
            KillTimer(hwnd_, kDragCoalesceTimerId);
            drag_refresh_pending_ = false;
        }
        refresh_image();
    }
    // See NativeTextArea::forward_wheel's doc comment in host.h — covers
    // the delivery path forward_pointer_down/drag/up don't: a hit-test-
    // routed WM_MOUSEWHEEL (precision touchpads) never reaches hwnd_ at
    // all, since it's dispatched by cursor position and hwnd_'s window
    // region is empty (see the ctor comment). No pixel conversion needed —
    // `dy` and BetterTextScrollBy's delta are both already the same true
    // (96-baseline) DIP unit BetterText itself uses internally, unlike
    // to_local_px's client-pixel conversion for point-based messages.
    void forward_wheel(Point /*world*/, float dy) override
    {
        if (!hwnd_)
        {
            return;
        }
        BetterTextScrollBy(hwnd_, dy);
        refresh_image();
    }

    // Adapts BetterText's C-style IBetterTextImageProvider to the shell's
    // set_image_resolver callback. Nested so it can reach the outer
    // instance's private resolve_image_uri without a forward declaration.
    class ImageProviderAdapter final : public IBetterTextImageProvider
    {
    public:
        explicit ImageProviderAdapter(BetterTextArea* owner) : owner_(owner)
        {
        }
        void ResolveImageUri(HWND control, uint64_t /*request_id*/, const wchar_t* uri,
                             float /*display_width*/, float /*display_height*/) override
        {
            owner_->resolve_image_uri(control, uri);
        }

    private:
        BetterTextArea* owner_;
    };

    // Ask again for images that weren't downloaded yet, and redraw when one
    // has arrived.
    void retry_pending_images_()
    {
        if (pending_image_uris_.empty())
        {
            return;
        }
        const std::size_t before = pending_image_uris_.size();
        const std::vector<std::wstring> pending(pending_image_uris_.begin(),
                                                pending_image_uris_.end());
        for (const auto& uri : pending)
        {
            resolve_image_uri(hwnd_, uri.c_str());
        }
        if (pending_image_uris_.size() < before)
        {
            refresh_image();
        }
    }

    void resolve_image_uri(HWND control, const wchar_t* uri)
    {
        if (!uri)
        {
            return;
        }
        if (auto mit = mention_runs_.find(uri); mit != mention_runs_.end())
        {
            BetterTextNotifyImageResolved(control, 0, uri, mit->second.bitmap.Get(), S_OK);
            return;
        }
        if (image_resolver_)
        {
            if (const tk::Image* image = image_resolver_(wide_to_utf8(uri)))
            {
                if (IWICBitmap* bitmap = tk::d2d::to_native_image(*image))
                {
                    BetterTextNotifyImageResolved(control, 0, uri, bitmap, S_OK);
                    pending_image_uris_.erase(uri);
                    return;
                }
            }
        }
        pending_image_uris_.insert(uri);
    }

    HWND parent_ = nullptr;
    HWND hwnd_ = nullptr;
    // Expires with this area; paste workers check it before calling back.
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    // UIA identity for hwnd_ (BetterText has none of its own).
    std::unique_ptr<NativeEditAccessible> access_;
    std::string access_name_;
    int id_ = 0;
    IWICImagingFactory* wic_ = nullptr;
    const Theme* theme_ = nullptr;
    bool suppress_changed_ = false;
    bool visible_ = true;
    float last_height_ = 0.f;
    Rect last_rect_ = {-1.f, -1.f, -1.f, -1.f};
    // Rect actually applied to hwnd_ (in DIPs) by the last set_rect() call —
    // see rendered_image_rect().
    Rect applied_rect_{};
    std::unique_ptr<tk::Image> cached_image_;
    // Reused scratch buffer for refresh_image()'s synchronous capture.
    std::vector<std::uint8_t> pending_pixels_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<void(float)> on_height_changed_;
    ImagePasteHandler on_image_paste_;
    FilePasteHandler on_file_paste_;
    std::function<bool(NativeTextArea::NavKey)> popup_nav_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
    std::function<bool()> on_edit_last_;
    ShortcutHandler on_shortcut_;
    bool swallow_control_char_ = false;
    std::function<const tk::Image*(const std::string&)> image_resolver_;
    ImageProviderAdapter image_provider_{this};
    std::unordered_set<std::wstring> pending_image_uris_;
    tk::MentionColors mention_colors_{Color::rgb(0x0078D4), Color::rgba(255, 255, 255, 255),
                                      Color::rgb(0xCFE3FF), Color::rgb(0x004A9E)};
    int mention_counter_ = 0;
    // Whether the last reformat_emoji_runs() pass found any emoji — lets a
    // change with no emoji (the common case) skip the whole-range restyle
    // once there is nothing stale left to clear.
    bool had_emoji_runs_ = false;

    // Mention pills are real BetterText Image atoms (see insert_mention /
    // render_mention_pill above), keyed by their synthetic
    // "tesseract-mention:<n>" uri — resolve_image_uri() hands back the
    // pre-rendered bitmap when asked, and composer_draft() looks runs up in
    // this map (rather than real mxc:// emoticon uris) to recover the original
    // user_id/display_name/is_room for reconstructing the draft.
    struct MentionRun
    {
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        // Pins the entry in render_mention_pill's mention_pill_cache() alive
        // for as long as this run is present. mention_runs_.clear() (whole-
        // buffer set_text(), e.g. on room switch or after send) drops it
        // deterministically; a single mention deleted via backspace without
        // clearing the whole buffer leaves this pinned until the next
        // set_text() reset — a known, accepted simplification (each pinned
        // bitmap is a few KB, and composing normally ends in a send/clear
        // within a bounded time) rather than hooking BetterText's edit
        // notifications to prune per-run like Qt's contentsChange-driven
        // prune_stale_pill_pins() does.
        tk::ImageRef pill_ref;
        std::string user_id, display_name;
        bool is_room;
    };
    std::unordered_map<std::wstring, MentionRun> mention_runs_;
};

// Defined in audio_win32.cpp — wired here so Host::make_audio_player() can
// call it without a separate header (mirrors the qt6 / gtk / macos pattern).
std::unique_ptr<tk::AudioPlayer>
make_audio_player_win32(std::function<void(std::function<void()>)> post);

// Defined in audio_capture_win32.cpp.
std::unique_ptr<tk::AudioCapture> make_audio_capture_win32(tk::AudioCapturePostFn post);

// Defined in video_win32.cpp.
std::unique_ptr<tk::VideoPlayer>
make_video_player_win32(std::function<void(std::function<void()>)> post, tk::d2d::Backend* backend);

// ─────────────────────────────────────────────────────────────────────────
//  Win32PopupSurfaceHandle — topmost WS_POPUP-backed tk::PopupSurfaceHandle
// ─────────────────────────────────────────────────────────────────────────
//
// One per Host::make_popup_surface(). Mirrors the hand-rolled pattern
// previously duplicated per popup type in each shell's RoomWindow.cpp/
// MainWindow.cpp (mention/slash/shortcode/gif popups): a topmost,
// tool-window-styled WS_POPUP HWND (no taskbar/alt-tab entry) hosting its
// own tk::win32::Surface as a child HWND, positioned via the same
// ClientToScreen + MonitorFromPoint + above/below-fallback logic each shell
// used to hand-roll as place_anchored_popup_. Outside-click auto-dismiss
// (on_dismiss_requested) is implemented via a thread-scoped WH_MOUSE hook —
// see watch_clicks_()/mouse_hook_proc() below — installed only while a
// caller actually sets on_dismiss_requested and the popup is visible,
// mirroring the Qt backend's app-wide QEvent filter (host_qt.cpp's
// QtPopupSurfaceHandle) without needing a system-wide low-level hook:
// WH_MOUSE only observes messages destined for the calling thread's own
// windows.
static std::unordered_set<HWND>& live_popup_hwnds()
{
    static std::unordered_set<HWND> set; // UI thread only
    return set;
}

bool is_popup_surface_hwnd(HWND hwnd)
{
    return hwnd && live_popup_hwnds().contains(hwnd);
}

class Win32PopupSurfaceHandle : public tk::PopupSurfaceHandle
{
public:
    Win32PopupSurfaceHandle(HWND anchor_hwnd, HINSTANCE inst, const Theme& theme)
        : anchor_hwnd_(anchor_hwnd)
    {
        popup_hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP, 0,
                                      0, 10, 10, nullptr, nullptr, inst, nullptr);
        if (popup_hwnd_)
        {
            live_popup_hwnds().insert(popup_hwnd_);
        }
        surface_ = std::make_unique<Surface>(inst, popup_hwnd_, theme);
    }

    ~Win32PopupSurfaceHandle() override
    {
        unwatch_clicks_();
        surface_.reset(); // destroy the embedded Surface's child HWND first
        if (popup_hwnd_)
        {
            live_popup_hwnds().erase(popup_hwnd_);
            DestroyWindow(popup_hwnd_);
        }
    }

    void set_root(std::unique_ptr<Widget> root) override
    {
        surface_->set_root(std::move(root));
    }

    void set_rect(Rect anchor_world_rect, Size size, tk::PopupPlacement placement) override
    {
        if (!popup_hwnd_ || !anchor_hwnd_)
        {
            return;
        }
        // anchor_world_rect/size arrive in the caller's DIP coordinate space
        // (see host.h's PopupSurfaceHandle::set_rect contract) — convert to
        // physical pixels before touching any Win32 API. Scale comes from
        // anchor_hwnd_ (already on the real target monitor) rather than
        // popup_hwnd_, which may still be sitting at its (0,0) creation
        // point on the very first call.
        UINT dpi = GetDpiForWindow(anchor_hwnd_);
        const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
        const int w = std::max(1, static_cast<int>(std::round(size.w * scale)));
        const int h = std::max(1, static_cast<int>(std::round(size.h * scale)));
        const int anchor_h_px = static_cast<int>(std::round(anchor_world_rect.h * scale));
        const int gap_px = static_cast<int>(std::round(4.0f * scale));
        POINT pt{static_cast<LONG>(std::round(anchor_world_rect.x * scale)),
                 static_cast<LONG>(std::round(anchor_world_rect.y * scale))};
        ClientToScreen(anchor_hwnd_, &pt);
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfo(mon, &mi);
        int x = pt.x;
        const int y_above = pt.y - h - gap_px;
        const int y_below = pt.y + anchor_h_px + gap_px;
        int y;
        if (placement == tk::PopupPlacement::PreferAbove)
        {
            y = (y_above >= mi.rcWork.top) ? y_above : y_below;
        }
        else
        {
            y = (y_below + h <= mi.rcWork.bottom) ? y_below : y_above;
        }
        // Not std::clamp: a popup larger than the work area makes hi < lo.
        x = std::max<int>(mi.rcWork.left, std::min<int>(x, mi.rcWork.right - w));
        y = std::max<int>(mi.rcWork.top, std::min<int>(y, mi.rcWork.bottom - h));
        // No show/hide flags — visibility is set_visible()'s job alone, so
        // repositioning an already-open popup (e.g. row count changed) never
        // has a side effect on whether it's shown.
        SetWindowPos(popup_hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
        if (HWND s = surface_->hwnd())
        {
            SetWindowPos(s, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        apply_region_(w, h);
        surface_->relayout();
    }

    void set_corner_radius(float radius_dip) override
    {
        corner_radius_dip_ = radius_dip;
        apply_region_(last_w_, last_h_);
    }

    void set_visible(bool visible) override
    {
        if (visible == visible_ || !popup_hwnd_)
        {
            return;
        }
        visible_ = visible;
        ShowWindow(popup_hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (visible)
        {
            watch_clicks_();
        }
        else
        {
            unwatch_clicks_();
        }
    }

    bool visible() const override
    {
        return visible_;
    }

    tk::Host* popup_host() override
    {
        return &surface_->host();
    }

    void set_theme(const Theme& theme) override
    {
        surface_->set_theme(theme);
        if (surface_->root())
        {
            surface_->root()->apply_theme(theme);
        }
    }

    void request_repaint() override
    {
        surface_->host().request_repaint();
    }

    void request_relayout() override
    {
        surface_->relayout();
    }

    void set_anim_cache(const tk::AnimImageCache* cache) override
    {
        surface_->set_anim_cache(cache);
    }

    void update_anim_regions() override
    {
        surface_->update_anim_regions();
    }

private:
    void watch_clicks_()
    {
        if (!on_dismiss_requested || watching_)
        {
            return;
        }
        watching_ = true;
        instances_().push_back(this);
        if (!hook_())
        {
            hook_() = SetWindowsHookExW(WH_MOUSE, &Win32PopupSurfaceHandle::mouse_hook_proc,
                                        nullptr, GetCurrentThreadId());
        }
        if (!window_hook_())
        {
            window_hook_() =
                SetWindowsHookExW(WH_CALLWNDPROC, &Win32PopupSurfaceHandle::window_hook_proc,
                                  nullptr, GetCurrentThreadId());
        }
    }

    void unwatch_clicks_()
    {
        if (!watching_)
        {
            return;
        }
        watching_ = false;
        auto& v = instances_();
        v.erase(std::remove(v.begin(), v.end(), this), v.end());
        if (v.empty() && window_hook_())
        {
            UnhookWindowsHookEx(window_hook_());
            window_hook_() = nullptr;
        }
        if (v.empty() && hook_())
        {
            UnhookWindowsHookEx(hook_());
            hook_() = nullptr;
        }
    }

    // WH_MOUSE (not WH_MOUSE_LL) — only observes messages destined for the
    // calling thread's own windows, i.e. this app's own windows, matching
    // the Qt backend's app-scoped (not system-wide) click observation.
    // Never claims/blocks the message: always falls through to
    // CallNextHookEx so normal click handling (caret placement, etc.) on
    // whatever native control the click actually landed in is unaffected.
    static LRESULT CALLBACK mouse_hook_proc(int code, WPARAM wParam, LPARAM lParam)
    {
        if (code == HC_ACTION && (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN))
        {
            auto* info = reinterpret_cast<MOUSEHOOKSTRUCT*>(lParam);
            const POINT pt = info->pt;
            // Snapshot — on_dismiss_requested commonly hides the popup,
            // which reenters unwatch_clicks_() and mutates instances_()
            // mid-iteration otherwise.
            auto snapshot = instances_();
            for (auto* inst : snapshot)
            {
                if (!inst->visible_ || !inst->popup_hwnd_)
                {
                    continue;
                }
                RECT r;
                GetWindowRect(inst->popup_hwnd_, &r);
                if (!PtInRect(&r, pt) && inst->on_dismiss_requested)
                {
                    inst->on_dismiss_requested();
                }
            }
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    // The popup is a separate topmost window: it must go when the app is
    // switched away from, or when its window moves or is minimised.
    static LRESULT CALLBACK window_hook_proc(int code, WPARAM wParam, LPARAM lParam)
    {
        if (code == HC_ACTION)
        {
            const auto* info = reinterpret_cast<const CWPSTRUCT*>(lParam);
            const bool switched_away = info->message == WM_ACTIVATEAPP && !info->wParam;
            const bool moved = info->message == WM_MOVE ||
                               (info->message == WM_SIZE && info->wParam == SIZE_MINIMIZED);
            if (switched_away || moved)
            {
                auto snapshot = instances_();
                for (auto* inst : snapshot)
                {
                    if (inst->visible_ && inst->on_dismiss_requested &&
                        (switched_away || info->hwnd == GetAncestor(inst->anchor_hwnd_, GA_ROOT)))
                    {
                        inst->on_dismiss_requested();
                    }
                }
            }
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    static HHOOK& window_hook_()
    {
        static HHOOK h = nullptr;
        return h;
    }

    static std::vector<Win32PopupSurfaceHandle*>& instances_()
    {
        static std::vector<Win32PopupSurfaceHandle*> v;
        return v;
    }
    static HHOOK& hook_()
    {
        static HHOOK h = nullptr;
        return h;
    }

    // Re-applies popup_hwnd_'s window region from corner_radius_dip_ and the
    // window's current pixel size — called on every set_rect() (size may
    // have changed) and from set_corner_radius() itself. A radius of 0
    // clears the region (square window, the default/common case).
    void apply_region_(int w, int h)
    {
        last_w_ = w;
        last_h_ = h;
        if (!popup_hwnd_)
        {
            return;
        }
        if (corner_radius_dip_ <= 0.0f)
        {
            SetWindowRgn(popup_hwnd_, nullptr, TRUE);
            return;
        }
        // SetWindowRgn is a different mechanism from WS_EX_LAYERED/DXGI
        // alpha compositing — it's a hard, OS-level clip of what DWM shows
        // for this HWND (and its children), computed from the *already
        // rendered* content, with no swap-chain/presentation-model
        // implications. See BetterTextField's ctor comment for why the
        // WS_EX_LAYERED route was tried and rejected elsewhere in this file.
        UINT dpi = GetDpiForWindow(popup_hwnd_);
        const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
        const int d = std::max(1, static_cast<int>(std::round(corner_radius_dip_ * 2.0f * scale)));
        // CreateRoundRectRgn reports a region ~1px smaller than the rect
        // passed in (a long-documented GDI quirk) — pad right/bottom by 1
        // so the region doesn't clip the popup's own rightmost/bottommost
        // content column (e.g. the border stroke DropdownList paints along
        // its rounded edge).
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, d, d);
        SetWindowRgn(popup_hwnd_, rgn, TRUE); // popup_hwnd_ now owns rgn
    }

    HWND anchor_hwnd_ = nullptr;
    HWND popup_hwnd_ = nullptr;
    std::unique_ptr<Surface> surface_;
    bool visible_ = false;
    bool watching_ = false;
    float corner_radius_dip_ = 0.0f;
    int last_w_ = 0;
    int last_h_ = 0;
};

namespace
{

// Builds a solid-color copy of a legacy AND/XOR-masked cursor. IDC_IBEAM
// relies on that masking to invert correctly against light or dark
// backgrounds, but on this machine's GPU driver, once a window presents
// via a flip-model swap chain (see canvas_d2d.cpp's FLIP_DISCARD switch),
// the hardware cursor-plane path mis-renders that masking and the I-beam
// shows up solid white everywhere. A true-color cursor has nothing left
// for that to mis-render, at the cost of picking black/white ourselves
// instead of getting it for free from OS-level inversion.
//
// Returns nullptr if `source` is already a full-color cursor (e.g. an
// accessibility "custom pointer color" scheme — leave it alone, it isn't
// subject to this bug and overriding it would fight the user's own
// setting) or if bit extraction fails/produces nothing visible; callers
// must fall back to `source` unmodified in either case. On success the
// returned HCURSOR was created via CreateIconIndirect and must be
// released with DestroyCursor (unlike LoadCursorW's shared handles).
HCURSOR recolor_legacy_cursor(HCURSOR source, bool want_white)
{
    if (!source)
    {
        return nullptr;
    }

    ICONINFO ii{};
    if (!GetIconInfo(source, &ii))
    {
        return nullptr;
    }

    if (ii.hbmColor)
    {
        DeleteObject(ii.hbmMask);
        DeleteObject(ii.hbmColor);
        return nullptr;
    }

    BITMAP bm{};
    if (!GetObjectW(ii.hbmMask, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0)
    {
        DeleteObject(ii.hbmMask);
        return nullptr;
    }
    const int width = bm.bmWidth;
    const int height = bm.bmHeight / 2; // AND mask stacked above XOR mask
    if (height <= 0)
    {
        DeleteObject(ii.hbmMask);
        return nullptr;
    }

    // Read the raw 1bpp AND/XOR bits ourselves rather than compositing via
    // DrawIconEx onto a 32bpp target: GDI's mono-cursor raster ops (SRCAND
    // then SRCINVERT) touch the full pixel including whatever occupies the
    // alpha byte, so "solid ink" (AND=0,XOR=0) composited onto a zeroed
    // destination produces 0x00000000 — bitwise identical to "correctly
    // transparent background". That collapses exactly the two cases this
    // function needs to tell apart. DIB rows are always DWORD-aligned
    // regardless of bit depth (unlike the WORD-aligned rows CreateBitmap
    // expects when *creating* a monochrome DDB below), and GetDIBits needs
    // room for a 2-entry color table when asked for 1bpp output — a bare
    // BITMAPINFO's single-entry bmiColors is one short, so pad it
    // explicitly instead of overrunning the struct.
    struct
    {
        BITMAPINFOHEADER header;
        RGBQUAD colors[2];
    } mono_info{};
    mono_info.header.biSize = sizeof(BITMAPINFOHEADER);
    mono_info.header.biWidth = width;
    mono_info.header.biHeight = -bm.bmHeight; // top-down
    mono_info.header.biPlanes = 1;
    mono_info.header.biBitCount = 1;
    mono_info.header.biCompression = BI_RGB;

    const int stride = ((width + 31) / 32) * 4; // DIB rows: DWORD-aligned
    std::vector<BYTE> mask_bits(static_cast<size_t>(stride) * bm.bmHeight, 0);

    HDC dc = GetDC(nullptr);
    const int got = GetDIBits(dc, ii.hbmMask, 0, static_cast<UINT>(bm.bmHeight), mask_bits.data(),
                              reinterpret_cast<BITMAPINFO*>(&mono_info), DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(ii.hbmMask);
    if (got == 0)
    {
        return nullptr;
    }

    auto bit_at = [&](int row, int x) -> int
    {
        const BYTE b = mask_bits[static_cast<size_t>(row) * stride + (x >> 3)];
        return (b >> (7 - (x & 7))) & 1;
    };

    BITMAPV5HEADER color_bi{};
    color_bi.bV5Size = sizeof(color_bi);
    color_bi.bV5Width = width;
    color_bi.bV5Height = -height; // top-down
    color_bi.bV5Planes = 1;
    color_bi.bV5BitCount = 32;
    color_bi.bV5Compression = BI_BITFIELDS;
    color_bi.bV5RedMask = 0x00FF0000;
    color_bi.bV5GreenMask = 0x0000FF00;
    color_bi.bV5BlueMask = 0x000000FF;
    color_bi.bV5AlphaMask = 0xFF000000;

    HDC screen_dc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(screen_dc, reinterpret_cast<BITMAPINFO*>(&color_bi),
                                     DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen_dc);
    if (!color || !bits)
    {
        if (color)
        {
            DeleteObject(color);
        }
        return nullptr;
    }

    auto* px = static_cast<std::uint32_t*>(bits);
    const std::uint32_t opaque = want_white ? 0xFFFFFFFFu : 0xFF000000u;
    bool any_opaque = false;
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const int and_bit = bit_at(y, x);
            const int xor_bit = bit_at(y + height, x);
            // Transparent iff AND=1,XOR=0 ("leave screen untouched"); every
            // other combination — solid ink, or the invert-border trick
            // some cursors use to stay visible on any background — becomes
            // an opaque, flattened (non-inverting) pixel in our copy.
            const bool opaque_px = !(and_bit == 1 && xor_bit == 0);
            px[static_cast<size_t>(y) * width + x] = opaque_px ? opaque : 0u;
            any_opaque |= opaque_px;
        }
    }

    if (!any_opaque) // extraction produced nothing visible — don't ship it
    {
        DeleteObject(color);
        return nullptr;
    }

    const SIZE_T mask_stride =
        ((static_cast<SIZE_T>(width) + 15) / 16) * 2; // 1bpp DDB: WORD-aligned
    std::vector<BYTE> zero_mask(mask_stride * static_cast<size_t>(height), 0);
    HBITMAP dummy_mask = CreateBitmap(width, height, 1, 1, zero_mask.data());
    if (!dummy_mask)
    {
        DeleteObject(color);
        return nullptr;
    }

    ICONINFO out{};
    out.fIcon = FALSE; // building a cursor, not an icon
    out.xHotspot = ii.xHotspot;
    out.yHotspot = ii.yHotspot;
    out.hbmMask = dummy_mask;
    out.hbmColor = color;
    HCURSOR result = CreateIconIndirect(&out); // HCURSOR is typedef'd to HICON

    DeleteObject(dummy_mask);
    DeleteObject(color);
    return result;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  Host — owns the tree, paints into the d2d::Surface, dispatches input
// ─────────────────────────────────────────────────────────────────────────

class Host : public tk::Host, public tk::AnimDamageSink
{
public:
    Host(HWND hwnd, const Theme& theme, bool transparent = false)
        : hwnd_(hwnd), theme_(&theme), transparent_(transparent),
          d2d_surface_(std::make_unique<d2d::Surface>(backend_singleton(), hwnd, transparent)),
          factory_(d2d::make_factory(backend_singleton()))
    {
        watch_ctrl_release_();
    }

    std::vector<FontFamilyInfo> list_font_families() override
    {
        static const std::vector<FontFamilyInfo> cached = []
        {
            struct Collect
            {
                std::map<std::string, bool> fams;
            } c;
            HDC hdc = GetDC(nullptr);
            LOGFONTW lf{};
            lf.lfCharSet = DEFAULT_CHARSET;
            EnumFontFamiliesExW(
                hdc, &lf,
                [](const LOGFONTW* f, const TEXTMETRICW*, DWORD, LPARAM lp) -> int
                {
                    if (f->lfFaceName[0] == L'@') // vertical-writing duplicates
                    {
                        return 1;
                    }
                    auto& fams = reinterpret_cast<Collect*>(lp)->fams;
                    const int n = WideCharToMultiByte(CP_UTF8, 0, f->lfFaceName, -1, nullptr, 0,
                                                      nullptr, nullptr);
                    if (n <= 1)
                    {
                        return 1;
                    }
                    std::string name(static_cast<size_t>(n - 1), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, f->lfFaceName, -1, name.data(), n, nullptr,
                                        nullptr);
                    // The classic GDI quirk: FIXED_PITCH in the pitch bits means
                    // fixed width; the enum's TMPF_FIXED_PITCH flag means the
                    // opposite, so test the LOGFONT's pitch field instead.
                    const bool mono = (f->lfPitchAndFamily & 0x3) == FIXED_PITCH;
                    bool& slot = fams[name];
                    slot = slot || mono;
                    return 1;
                },
                reinterpret_cast<LPARAM>(&c), 0);
            ReleaseDC(nullptr, hdc);
            std::vector<FontFamilyInfo> out;
            out.reserve(c.fams.size());
            for (auto& [name, mono] : c.fams)
            {
                out.push_back({name, mono});
            }
            return out; // std::map keeps them sorted
        }();
        return cached;
    }

    // Unlike LoadCursorW's process-shared handles, ibeam_cache_built_'s
    // entries are created by us via CreateIconIndirect and must be
    // destroyed.
    ~Host() override
    {
        unwatch_ctrl_release_();
        for (const auto& [id, fn] : delayed_)
        {
            KillTimer(hwnd_, id);
        }
        for (HCURSOR c : ibeam_cache_built_)
        {
            if (c)
            {
                DestroyCursor(c);
            }
        }
    }

    // Cursor requested by the hovered tk widget (Widget::cursor()); goes
    // through the same sticky slot the shells' link hooks and the native
    // text-field hover use (re-applied on every WM_SETCURSOR). Win32 has no
    // stock grab cursors, so Grab/Grabbing show the hand.
    void apply_cursor_(tk::CursorShape shape) override
    {
        switch (shape)
        {
        case tk::CursorShape::Default:
            set_cursor(Cursor::Default);
            break;
        case tk::CursorShape::Pointer:
        case tk::CursorShape::Grab:
        case tk::CursorShape::Grabbing:
            set_cursor(Cursor::Pointer);
            break;
        case tk::CursorShape::Text:
            set_cursor(Cursor::IBeam);
            break;
        case tk::CursorShape::ResizeH:
            set_cursor(Cursor::SizeWE);
            break;
        }
    }

    void request_repaint() override
    {
        if (hwnd_)
        {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    // Scoped repaint for canvas-drawn native text controls (see
    // NativeTextField::set_on_repaint_needed's doc comment in host.h) —
    // same rect-scoped InvalidateRect(hwnd,&rect,...) primitive
    // invalidate_anim_damage() already uses for animated-image damage,
    // just driven by a caller-supplied rect instead of the anim-damage list.
    void request_repaint_rect(Rect world) override
    {
        if (!hwnd_)
        {
            return;
        }
        // world is in DIP (logical) units, like every other widget-tree
        // rect — InvalidateRect wants client (physical) pixels, so this
        // must go through dip_to_phys() like every other DIP->pixel
        // conversion in this file (see on_paint()'s req_dirty for the
        // inverse). Skipping that conversion left the invalidated rect
        // too small and mispositioned on any display scaled above 100%,
        // so the resulting WM_PAINT never covered the pixels that actually
        // changed — visible as typed text not appearing until an unrelated
        // full repaint (e.g. request_repaint()'s hover-fade-driven
        // unscoped InvalidateRect on mouse move) caught it up.
        RECT rc;
        rc.left = dip_to_phys(world.x) - 1;
        rc.top = dip_to_phys(world.y) - 1;
        rc.right = dip_to_phys(world.x + world.w) + 1;
        rc.bottom = dip_to_phys(world.y + world.h) + 1;
        InvalidateRect(hwnd_, &rc, FALSE);
    }

    void request_relayout() override
    {
        // relayout() (below) already ends with request_repaint(), so no
        // separate call is needed here.
        relayout();
    }

    void set_anim_cache(const tk::AnimImageCache* cache)
    {
        anim_cache_ = cache;
    }

    // AnimDamageSink: record animated-image rects drawn during this paint.
    void note_image(const tk::CacheKey& key, tk::Rect world) override
    {
        if (anim_cache_ && anim_cache_->has(key))
        {
            anim_damage_.push_back(world);
        }
    }

    // Invalidate just the rects that contain animated images from the last paint.
    void invalidate_anim_damage()
    {
        if (!hwnd_)
        {
            return;
        }
        if (anim_damage_.empty())
        {
            // No animated image was reported on the last paint (a pagination
            // spinner, or a view like the settings sticker grid that does not
            // report damage): repaint the whole surface, as the Qt and macOS
            // hosts do, or those animations would stop.
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        for (const auto& r : anim_damage_)
        {
            // See request_repaint_rect()'s comment — same DIP->physical-pixel
            // conversion needed here, for the same reason.
            RECT rc;
            rc.left = dip_to_phys(r.x) - 1;
            rc.top = dip_to_phys(r.y) - 1;
            rc.right = dip_to_phys(r.x + r.w) + 1;
            rc.bottom = dip_to_phys(r.y + r.h) + 1;
            InvalidateRect(hwnd_, &rc, FALSE);
        }
    }

    void post_to_ui(std::function<void()> task) override
    {
        if (!hwnd_)
        {
            return;
        }
        auto* heap = new std::function<void()>(std::move(task));
        if (!PostMessageW(hwnd_, post_to_ui_message(), 0, reinterpret_cast<LPARAM>(heap)))
        {
            // PostMessage failed; reclaim the heap copy so we don't leak.
            delete heap;
        }
    }

    void post_delayed(int ms, std::function<void()> fn) override
    {
        if (!hwnd_)
        {
            return;
        }
        // A timer belongs to the window's thread.
        if (GetWindowThreadProcessId(hwnd_, nullptr) != GetCurrentThreadId())
        {
            post_to_ui(
                [this, ms, fn = std::move(fn)]() mutable
                {
                    post_delayed(ms, std::move(fn));
                });
            return;
        }
        const UINT_PTR id = next_delayed_id_++;
        if (SetTimer(hwnd_, id, static_cast<UINT>(std::max(ms, 0)), nullptr))
        {
            delayed_.emplace(id, std::move(fn));
        }
    }

    // WM_TIMER for a post_delayed() call. False for any other timer.
    bool run_delayed(UINT_PTR id)
    {
        auto it = delayed_.find(id);
        if (it == delayed_.end())
        {
            return false;
        }
        KillTimer(hwnd_, id); // one-shot
        auto fn = std::move(it->second);
        delayed_.erase(it);
        if (fn)
        {
            fn();
        }
        return true;
    }

    bool is_network_available() const override
    {
        Microsoft::WRL::ComPtr<INetworkListManager> mgr;
        if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&mgr))) ||
            !mgr)
        {
            return true; // can't probe — don't block login on it
        }
        // IsConnected, not IsConnectedToInternet: the latter depends on NCSI's
        // probe of Microsoft's endpoint, which fails behind firewalls that
        // block it while the LAN or VPN still reaches the homeserver.
        VARIANT_BOOL connected = VARIANT_FALSE;
        if (FAILED(mgr->get_IsConnected(&connected)))
        {
            return true;
        }
        return connected != VARIANT_FALSE;
    }

    std::unique_ptr<NativeTextField> make_text_field() override
    {
        int id = next_ctrl_id_++;
        auto field = std::make_unique<BetterTextField>(hwnd_, id, theme_);
        areas_by_id_.emplace(id, field.get());
        // Erase the registry entry when this control is destroyed —
        // otherwise a repeatedly opened/closed transient field (search bar,
        // quick switcher, ...) leaves a dangling pointer that set_theme()'s
        // areas_by_id_ iteration would dereference on the next theme change.
        field->set_on_destroyed(
            [this, id]
            {
                areas_by_id_.erase(id);
            });
        field->set_on_hover_changed(
            [this](bool hovering)
            {
                set_cursor(hovering ? Cursor::IBeam : Cursor::Default);
            });
        return field;
    }

    std::unique_ptr<NativeTextArea> make_text_area() override
    {
        int id = next_ctrl_id_++;
        auto fac = d2d::factories(backend_singleton());
        auto area = std::make_unique<BetterTextArea>(hwnd_, id, fac.wic, theme_);
        areas_by_id_.emplace(id, area.get());
        area->set_on_destroyed(
            [this, id]
            {
                areas_by_id_.erase(id);
            });
        area->set_on_hover_changed(
            [this](bool hovering)
            {
                set_cursor(hovering ? Cursor::IBeam : Cursor::Default);
            });
        return area;
    }

    std::unique_ptr<tk::PopupSurfaceHandle> make_popup_surface() override
    {
        if (!hwnd_)
        {
            return nullptr;
        }
        HINSTANCE inst = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd_, GWLP_HINSTANCE));
        return std::make_unique<Win32PopupSurfaceHandle>(hwnd_, inst, *theme_);
    }

    std::unique_ptr<AudioPlayer> make_audio_player() override
    {
        return make_audio_player_win32(
            [this](std::function<void()> fn)
            {
                post_to_ui(std::move(fn));
            });
    }
    std::unique_ptr<AudioCapture> make_audio_capture() override
    {
        return make_audio_capture_win32(
            [this](std::function<void()> fn)
            {
                post_to_ui(std::move(fn));
            });
    }
    std::unique_ptr<VideoPlayer> make_video_player() override
    {
        return make_video_player_win32(
            [this](std::function<void()> fn)
            {
                post_to_ui(std::move(fn));
            },
            &backend_singleton());
    }
    std::unique_ptr<AudioPlayback> make_audio_playback() override
    {
        return make_audio_playback_win32();
    }

    std::vector<tk::DeviceListing> enumerate_audio_inputs() const override
    {
        return enumerate_wasapi_endpoints(eCapture);
    }

    std::vector<tk::DeviceListing> enumerate_audio_outputs() const override
    {
        return enumerate_wasapi_endpoints(eRender);
    }

    std::vector<tk::DeviceListing> enumerate_cameras() const override
    {
        std::vector<tk::DeviceListing> result;

        IMFAttributes* attrs = nullptr;
        if (FAILED(MFCreateAttributes(&attrs, 1)))
        {
            return result;
        }
        attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                       MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

        IMFActivate** devices = nullptr;
        UINT32 count = 0;
        if (SUCCEEDED(MFEnumDeviceSources(attrs, &devices, &count)))
        {
            for (UINT32 i = 0; i < count; ++i)
            {
                WCHAR* sym = nullptr;
                UINT32 sym_len = 0;
                devices[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &sym, &sym_len);

                WCHAR* name = nullptr;
                UINT32 name_len = 0;
                devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name,
                                               &name_len);

                if (sym)
                {
                    tk::DeviceListing entry;
                    entry.id = wide_to_utf8(sym);
                    entry.display_name = name ? wide_to_utf8(name) : entry.id;
                    result.push_back(std::move(entry));
                    CoTaskMemFree(sym);
                }
                if (name)
                {
                    CoTaskMemFree(name);
                }
                devices[i]->Release();
            }
            CoTaskMemFree(static_cast<void*>(devices));
        }
        attrs->Release();
        return result;
    }

    EncodedImage encode_for_send(const std::uint8_t* data, std::size_t len, bool compress) override
    {
        return encode_image_(data, len, compress);
    }

    ImageEncoder image_encoder() override
    {
        // WIC needs COM on the calling thread; the UI thread already has it.
        return [](const std::uint8_t* data, std::size_t len, bool compress)
        {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            EncodedImage out = encode_image_(data, len, compress);
            if (SUCCEEDED(com))
            {
                CoUninitialize();
            }
            return out;
        };
    }

    static EncodedImage encode_image_(const std::uint8_t* data, std::size_t len, bool compress)
    {
        EncodedImage out{};
        // Huge dimensions would allocate gigabytes on decode.
        if (!data || len == 0 || !tk::decode_size_allowed({data, len}, /*animated=*/false))
        {
            return out;
        }

        using Microsoft::WRL::ComPtr;
        IWICImagingFactory* wic = d2d::factories(backend_singleton()).wic;
        if (!wic)
        {
            return out;
        }

        // Decode to inspect dimensions + source format.
        ComPtr<IWICStream> stream;
        if (FAILED(wic->CreateStream(stream.GetAddressOf())))
        {
            return out;
        }
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(len))))
        {
            return out;
        }
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                decoder.GetAddressOf())))
        {
            return out;
        }
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())))
        {
            return out;
        }

        // WIC decodes raw pixels; bake in the EXIF orientation because the
        // JPEG re-encode below drops the tag.
        WICBitmapTransformOptions xform = WICBitmapTransformRotate0;
        {
            UINT orientation = 1;
            ComPtr<IWICMetadataQueryReader> reader;
            if (SUCCEEDED(frame->GetMetadataQueryReader(reader.GetAddressOf())))
            {
                for (const wchar_t* path : {L"/app1/ifd/{ushort=274}", L"System.Photo.Orientation"})
                {
                    PROPVARIANT pv;
                    PropVariantInit(&pv);
                    if (SUCCEEDED(reader->GetMetadataByName(path, &pv)) && pv.vt == VT_UI2)
                    {
                        orientation = pv.uiVal;
                        PropVariantClear(&pv);
                        break;
                    }
                    PropVariantClear(&pv);
                }
            }
            switch (orientation)
            {
            case 2:
                xform = WICBitmapTransformFlipHorizontal;
                break;
            case 3:
                xform = WICBitmapTransformRotate180;
                break;
            case 4:
                xform = WICBitmapTransformFlipVertical;
                break;
            case 5:
                xform = static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 |
                                                               WICBitmapTransformFlipHorizontal);
                break;
            case 6:
                xform = WICBitmapTransformRotate90;
                break;
            case 7:
                xform = static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 |
                                                               WICBitmapTransformFlipHorizontal);
                break;
            case 8:
                xform = WICBitmapTransformRotate270;
                break;
            default:
                break;
            }
        }

        UINT src_w = 0, src_h = 0;
        frame->GetSize(&src_w, &src_h);
        if (xform & (WICBitmapTransformRotate90 | WICBitmapTransformRotate270))
        {
            std::swap(src_w, src_h);
        }

        if (!compress)
        {
            out.bytes.assign(data, data + len);
            GUID container = {};
            decoder->GetContainerFormat(&container);
            if (container == GUID_ContainerFormatPng)
            {
                out.mime = "image/png";
            }
            else if (container == GUID_ContainerFormatJpeg)
            {
                out.mime = "image/jpeg";
            }
            else if (container == GUID_ContainerFormatGif)
            {
                out.mime = "image/gif";
            }
            else if (container == GUID_ContainerFormatBmp)
            {
                out.mime = "image/bmp";
            }
            else
            {
                out.mime = "image/png";
            }
            out.width = src_w;
            out.height = src_h;
            return out;
        }

        constexpr UINT kMaxW = 1600;
        constexpr UINT kMaxH = 1200;
        UINT dst_w = src_w, dst_h = src_h;
        if (src_w > kMaxW || src_h > kMaxH)
        {
            double s = std::min(
                {1.0, static_cast<double>(kMaxW) / src_w, static_cast<double>(kMaxH) / src_h});
            dst_w = std::max<UINT>(1, static_cast<UINT>(std::round(src_w * s)));
            dst_h = std::max<UINT>(1, static_cast<UINT>(std::round(src_h * s)));
        }

        // Rotate a decoded in-memory copy, not the lazy frame:
        // IWICBitmapFlipRotator pulls pixels column-wise while codecs produce
        // them scanline-wise, so rotating a JPEG frame directly fails on
        // large photos.
        ComPtr<IWICBitmapSource> upright = frame;
        if (xform != WICBitmapTransformRotate0)
        {
            ComPtr<IWICBitmap> decoded;
            ComPtr<IWICBitmapFlipRotator> rotator;
            ComPtr<IWICBitmap> rotated;
            if (FAILED(wic->CreateBitmapFromSource(frame.Get(), WICBitmapCacheOnLoad,
                                                   decoded.GetAddressOf())) ||
                FAILED(wic->CreateBitmapFlipRotator(rotator.GetAddressOf())) ||
                FAILED(rotator->Initialize(decoded.Get(), xform)) ||
                FAILED(wic->CreateBitmapFromSource(rotator.Get(), WICBitmapCacheOnLoad,
                                                   rotated.GetAddressOf())))
            {
                return EncodedImage{};
            }
            upright = rotated;
        }

        ComPtr<IWICBitmapSource> source;
        if (dst_w != src_w || dst_h != src_h)
        {
            ComPtr<IWICBitmapScaler> scaler;
            if (FAILED(wic->CreateBitmapScaler(scaler.GetAddressOf())))
            {
                return EncodedImage{};
            }
            if (FAILED(scaler->Initialize(upright.Get(), dst_w, dst_h,
                                          WICBitmapInterpolationModeFant)))
            {
                return EncodedImage{};
            }
            source = scaler;
        }
        else
        {
            source = upright;
        }

        // Encode JPEG into an in-memory IStream.
        ComPtr<IStream> mem;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, mem.GetAddressOf())))
        {
            return EncodedImage{};
        }
        ComPtr<IWICBitmapEncoder> encoder;
        if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.GetAddressOf())))
        {
            return EncodedImage{};
        }
        if (FAILED(encoder->Initialize(mem.Get(), WICBitmapEncoderNoCache)))
        {
            return EncodedImage{};
        }
        ComPtr<IWICBitmapFrameEncode> out_frame;
        ComPtr<IPropertyBag2> props;
        if (FAILED(encoder->CreateNewFrame(out_frame.GetAddressOf(), props.GetAddressOf())))
        {
            return EncodedImage{};
        }
        // Quality 0.75.
        PROPBAG2 opt = {};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = 0.75f;
        props->Write(1, &opt, &v);
        VariantClear(&v);
        if (FAILED(out_frame->Initialize(props.Get())))
        {
            return EncodedImage{};
        }
        if (FAILED(out_frame->SetSize(dst_w, dst_h)))
        {
            return EncodedImage{};
        }
        if (FAILED(out_frame->WriteSource(source.Get(), nullptr)))
        {
            return EncodedImage{};
        }
        if (FAILED(out_frame->Commit()))
        {
            return EncodedImage{};
        }
        if (FAILED(encoder->Commit()))
        {
            return EncodedImage{};
        }

        HGLOBAL h_out = nullptr;
        if (FAILED(GetHGlobalFromStream(mem.Get(), &h_out)) || !h_out)
        {
            return EncodedImage{};
        }
        SIZE_T n = GlobalSize(h_out);
        void* p = GlobalLock(h_out);
        if (!p || n == 0)
        {
            if (p)
            {
                GlobalUnlock(h_out);
            }
            return EncodedImage{};
        }
        out.bytes.assign(static_cast<const std::uint8_t*>(p),
                         static_cast<const std::uint8_t*>(p) + n);
        GlobalUnlock(h_out);
        out.mime = "image/jpeg";
        out.width = dst_w;
        out.height = dst_h;
        return out;
    }

    void set_clipboard_text(std::string_view text) override
    {
        put_clipboard_text_(text, false);
    }

    void set_clipboard_secret(std::string_view text) override
    {
        put_clipboard_text_(text, true);
    }

    void put_clipboard_text_(std::string_view text, bool secret)
    {
        std::wstring wide = utf8_to_wide(std::string(text));
        if (!OpenClipboard(hwnd_))
        {
            return;
        }
        EmptyClipboard();
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
        if (hMem)
        {
            auto* dst = static_cast<wchar_t*>(GlobalLock(hMem));
            if (dst)
            {
                std::copy(wide.begin(), wide.end(), dst);
                dst[wide.size()] = L'\0';
                GlobalUnlock(hMem);
            }
            SetClipboardData(CF_UNICODETEXT, hMem);
        }
        if (secret)
        {
            exclude_from_clipboard_history_();
        }
        // Listeners see the text and its exclusions together.
        CloseClipboard();
    }

    // Keeps what is on the open clipboard out of clipboard history, cloud sync
    // and monitoring tools.
    static void exclude_from_clipboard_history_()
    {
        for (const wchar_t* name : {L"ExcludeClipboardContentFromMonitorProcessing",
                                    L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard"})
        {
            const UINT format = RegisterClipboardFormatW(name);
            HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
            if (format == 0 || !mem || !SetClipboardData(format, mem))
            {
                GlobalFree(mem);
            }
        }
    }

    bool set_clipboard_image(std::span<const std::uint8_t> encoded_bytes) override
    {
        if (encoded_bytes.empty())
        {
            return false;
        }

        using Microsoft::WRL::ComPtr;
        IWICImagingFactory* wic = d2d::factories(backend_singleton()).wic;
        if (!wic)
        {
            return false;
        }

        // Decode the encoded blob and normalise to 32bpp BGRA.
        ComPtr<IWICStream> stream;
        if (FAILED(wic->CreateStream(stream.GetAddressOf())))
        {
            return false;
        }
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(encoded_bytes.data()),
                                                static_cast<DWORD>(encoded_bytes.size()))))
        {
            return false;
        }
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                decoder.GetAddressOf())))
        {
            return false;
        }
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())))
        {
            return false;
        }
        ComPtr<IWICBitmapSource> bgra;
        if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(),
                                          bgra.GetAddressOf())))
        {
            return false;
        }

        UINT w = 0, h = 0;
        bgra->GetSize(&w, &h);
        if (w == 0 || h == 0)
        {
            return false;
        }

        const SIZE_T stride = static_cast<SIZE_T>(w) * 4;
        const SIZE_T pixel_bytes = stride * h;

        // Top-down BGRA pixels, flipped per format below (apps disagree on
        // negative-height DIBs, so every DIB we publish is bottom-up).
        // Dimensions come from remote media: cap the size and never let an
        // allocation failure escape into the UI thread.
        constexpr SIZE_T kMaxClipboardPixelBytes = 512u * 1024u * 1024u;
        if (pixel_bytes > kMaxClipboardPixelBytes)
        {
            return false;
        }
        std::vector<std::uint8_t> top_down;
        try
        {
            top_down.resize(pixel_bytes);
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
        if (FAILED(bgra->CopyPixels(nullptr, static_cast<UINT>(stride),
                                    static_cast<UINT>(pixel_bytes), top_down.data())))
        {
            return false;
        }

        // One movable global holding `header_bytes` of header then the
        // bottom-up pixels; `fill_header` writes the header in place.
        auto make_dib = [&](SIZE_T header_bytes, auto&& fill_header) -> HGLOBAL
        {
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, header_bytes + pixel_bytes);
            if (!g)
            {
                return nullptr;
            }
            auto* base = static_cast<std::uint8_t*>(GlobalLock(g));
            if (!base)
            {
                GlobalFree(g);
                return nullptr;
            }
            fill_header(base);
            std::uint8_t* dst = base + header_bytes;
            for (UINT row = 0; row < h; ++row)
            {
                std::memcpy(dst + static_cast<SIZE_T>(row) * stride,
                            top_down.data() + static_cast<SIZE_T>(h - 1 - row) * stride, stride);
            }
            GlobalUnlock(g);
            return g;
        };

        HGLOBAL hg_v5 = make_dib(sizeof(BITMAPV5HEADER),
                                 [&](std::uint8_t* base)
                                 {
                                     auto* hdr = reinterpret_cast<BITMAPV5HEADER*>(base);
                                     hdr->bV5Size = sizeof(BITMAPV5HEADER);
                                     hdr->bV5Width = static_cast<LONG>(w);
                                     hdr->bV5Height = static_cast<LONG>(h); // bottom-up
                                     hdr->bV5Planes = 1;
                                     hdr->bV5BitCount = 32;
                                     hdr->bV5Compression = BI_BITFIELDS;
                                     hdr->bV5SizeImage = static_cast<DWORD>(pixel_bytes);
                                     hdr->bV5RedMask = 0x00FF0000;
                                     hdr->bV5GreenMask = 0x0000FF00;
                                     hdr->bV5BlueMask = 0x000000FF;
                                     hdr->bV5AlphaMask = 0xFF000000;
                                     hdr->bV5CSType = LCS_WINDOWS_COLOR_SPACE;
                                     hdr->bV5Intent = LCS_GM_IMAGES;
                                 });
        HGLOBAL hg_dib = make_dib(sizeof(BITMAPINFOHEADER),
                                  [&](std::uint8_t* base)
                                  {
                                      auto* hdr = reinterpret_cast<BITMAPINFOHEADER*>(base);
                                      hdr->biSize = sizeof(BITMAPINFOHEADER);
                                      hdr->biWidth = static_cast<LONG>(w);
                                      hdr->biHeight = static_cast<LONG>(h); // bottom-up
                                      hdr->biPlanes = 1;
                                      hdr->biBitCount = 32;
                                      hdr->biCompression = BI_RGB;
                                      hdr->biSizeImage = static_cast<DWORD>(pixel_bytes);
                                  });

        // Registered "PNG" format (alpha-preserving; browsers, Discord,
        // Office, Element read it). Re-encode the decoded pixels via WIC.
        HGLOBAL hg_png = nullptr;
        {
            ComPtr<IStream> mem;
            ComPtr<IWICBitmapEncoder> encoder;
            ComPtr<IWICBitmapFrameEncode> out_frame;
            ComPtr<IPropertyBag2> props;
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
            if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, FALSE, mem.GetAddressOf())) &&
                SUCCEEDED(
                    wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())) &&
                SUCCEEDED(encoder->Initialize(mem.Get(), WICBitmapEncoderNoCache)) &&
                SUCCEEDED(
                    encoder->CreateNewFrame(out_frame.GetAddressOf(), props.GetAddressOf())) &&
                SUCCEEDED(out_frame->Initialize(props.Get())) &&
                SUCCEEDED(out_frame->SetSize(w, h)) && SUCCEEDED(out_frame->SetPixelFormat(&fmt)) &&
                SUCCEEDED(out_frame->WritePixels(h, static_cast<UINT>(stride),
                                                 static_cast<UINT>(pixel_bytes),
                                                 top_down.data())) &&
                SUCCEEDED(out_frame->Commit()) && SUCCEEDED(encoder->Commit()))
            {
                GetHGlobalFromStream(mem.Get(), &hg_png);
            }
            else
            {
                // Stream owns no HGLOBAL we kept (DeleteOnRelease=FALSE):
                // release it if it was created.
                HGLOBAL leaked = nullptr;
                if (mem && SUCCEEDED(GetHGlobalFromStream(mem.Get(), &leaked)) && leaked)
                {
                    GlobalFree(leaked);
                }
            }
        }

        // An animated GIF also goes out as its original bytes under the
        // registered "GIF" format (browsers, Office and chat apps read it) so
        // the animation survives; the DIB/PNG stills stay the fallback.
        HGLOBAL hg_gif = nullptr;
        if (tk::bytes_may_be_animated(encoded_bytes) &&
            tk::sniff_image_mime(encoded_bytes) == "image/gif")
        {
            hg_gif = GlobalAlloc(GMEM_MOVEABLE, encoded_bytes.size());
            if (hg_gif)
            {
                if (void* dst = GlobalLock(hg_gif))
                {
                    std::memcpy(dst, encoded_bytes.data(), encoded_bytes.size());
                    GlobalUnlock(hg_gif);
                }
                else
                {
                    GlobalFree(hg_gif);
                    hg_gif = nullptr;
                }
            }
        }

        if (!hg_v5 && !hg_dib)
        {
            if (hg_gif)
            {
                GlobalFree(hg_gif);
            }
            if (hg_png)
            {
                GlobalFree(hg_png);
            }
            return false;
        }

        if (!OpenClipboard(hwnd_))
        {
            for (HGLOBAL g : {hg_v5, hg_dib, hg_png, hg_gif})
            {
                if (g)
                {
                    GlobalFree(g);
                }
            }
            return false;
        }
        EmptyClipboard();
        // Each successful SetClipboardData transfers ownership; free only
        // the handles the clipboard refused.
        bool any = false;
        auto publish = [&](UINT format, HGLOBAL g)
        {
            if (!g)
            {
                return;
            }
            if (SetClipboardData(format, g))
            {
                any = true;
            }
            else
            {
                GlobalFree(g);
            }
        };
        static const UINT png_format = RegisterClipboardFormatW(L"PNG");
        static const UINT gif_format = RegisterClipboardFormatW(L"GIF");
        publish(gif_format, hg_gif);
        publish(png_format, hg_png);
        publish(CF_DIBV5, hg_v5);
        publish(CF_DIB, hg_dib);
        CloseClipboard();
        return any;
    }

    Win32TextAreaBase* area_by_id(int id)
    {
        auto it = areas_by_id_.find(id);
        return it == areas_by_id_.end() ? nullptr : it->second;
    }

    // ── Internal ──────────────────────────────────────────────────────
    void set_root(std::unique_ptr<Widget> root)
    {
        auto wrapper = create_root_widget<RootWidget>(this);
        wrapper->add_child(std::move(root));
        root_ = std::move(wrapper);
        relayout();
    }
    Widget* root() const
    {
        return root_.get();
    }
    const Theme& theme() const override
    {
        return *theme_;
    }
    void set_theme(const Theme& t)
    {
        theme_ = &t;
        for (auto& [id, area] : areas_by_id_)
        {
            area->on_theme_changed(t);
        }
        // Invalidate the host HWND and all native-control child HWNDs so
        // WM_PAINT fires with the new palette.
        if (hwnd_)
        {
            RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        // Reapply immediately so an already-hovered text field's I-beam
        // picks up the new theme's color without waiting for the next
        // hover-enter (see ibeam_cursor_for_current_theme_()).
        if (current_cursor_kind_ == Cursor::IBeam)
        {
            set_cursor(Cursor::IBeam);
        }
    }
    CanvasFactory& factory()
    {
        return *factory_;
    }
    HWND hwnd() const
    {
        return hwnd_;
    }
    // Expires with the Host; drop workers check it before touching it.
    std::weak_ptr<bool> alive_token() const
    {
        return alive_;
    }

    void relayout()
    {
        if (!root_ || !hwnd_)
        {
            return;
        }
        RECT rc;
        GetClientRect(hwnd_, &rc);
        LayoutCtx ctx{*factory_, *theme_};
        Rect bounds{0, 0, phys_to_dip(static_cast<float>(rc.right - rc.left)),
                    phys_to_dip(static_cast<float>(rc.bottom - rc.top))};
        begin_relayout_pass_();
        root_->measure(ctx, {bounds.w, bounds.h});
        root_->arrange(ctx, bounds);
        end_relayout_pass_();
        for (auto& cb : layout_listeners_)
        {
            cb();
        }
        request_repaint();
    }

    void add_layout_listener(std::function<void()> cb)
    {
        layout_listeners_.push_back(std::move(cb));
    }

    void on_resize()
    {
        if (!hwnd_)
        {
            return;
        }
        RECT rc;
        GetClientRect(hwnd_, &rc);
        d2d_surface_->resize(rc.right - rc.left, rc.bottom - rc.top);
        relayout();
        // relayout() ends in request_repaint(), which only queues an
        // InvalidateRect — during a live resize drag, DWM stretches the
        // last-presented frame to fill the new bounds until a fresh one
        // arrives, so leaving the repaint queued for the next WM_PAINT
        // dispatch leaves that stretched frame visibly on screen for a
        // tick. Flush it synchronously so the correctly-sized frame is
        // ready before this handler returns.
        UpdateWindow(hwnd_);
    }

    void on_paint()
    {
        if (!hwnd_)
        {
            return;
        }
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);

        // Scope the paint to the actual invalidated rect (e.g. the small
        // region InvalidateRect'd by invalidate_anim_damage() for an
        // animated-image tick, or by a focused field's caret-blink timer —
        // see NativeTextField::caret_owned_by_canvas()) instead of always
        // repainting the whole window. ListView::paint reads this back via
        // canvas.clip_rect() to skip rows outside it entirely.
        const bool req_has_dirty = !IsRectEmpty(&ps.rcPaint);
        Rect req_dirty{};
        if (req_has_dirty)
        {
            req_dirty = {phys_to_dip(static_cast<float>(ps.rcPaint.left)),
                         phys_to_dip(static_cast<float>(ps.rcPaint.top)),
                         phys_to_dip(static_cast<float>(ps.rcPaint.right - ps.rcPaint.left)),
                         phys_to_dip(static_cast<float>(ps.rcPaint.bottom - ps.rcPaint.top))};
        }
        // begin_paint() may return a larger region than requested — a
        // flip-model surface's per-buffer backlog (see canvas_d2d.h's
        // Surface doc comment) can widen it to catch a physical buffer up
        // on regions it missed — so always clip/fill/repaint to the
        // returned values, not req_dirty.
        //
        // Every surface is now flip-model, and that backlog scheme is only
        // *eventually* consistent on its own: a scoped repaint credits the
        // *other* physical buffer with catching up whenever its own next,
        // unrelated repaint happens to occur. That's invisible for a slow
        // caret blink, but not for something composited from a native
        // control that scoped-invalidates on every keystroke (ComposeBar's
        // text area) — Present() alternates which physical buffer is on
        // screen, so a buffer left behind can visibly flash stale content.
        // Run up to two passes with identical (req_has_dirty, req_dirty)
        // arguments: begin_paint() recomputes the current back-buffer index
        // fresh each call, and Present() (inside end_paint()) unconditionally
        // flips it, so pass 2 automatically lands on the *other* buffer and
        // — via that same buffer's now-updated backlog credit from pass 1 —
        // repaints exactly the same effective region, bringing both buffers
        // to identical, current content before this WM_PAINT handler
        // returns and before the message loop can dispatch anything else.
        // Device loss (a null canvas, or end_paint() reporting `lost`) skips
        // the remaining pass: drop_target() already tore down the whole
        // surface, so there's nothing left for a second pass to target, and
        // the existing InvalidateRect-to-retry contract below already
        // covers recovery on the next natural repaint.
        bool invalidate_after = false;
        for (int pass = 0; pass < 2; ++pass)
        {
            auto [canvas_ptr, has_dirty, dirty_rect] =
                d2d_surface_->begin_paint(req_has_dirty, req_dirty);
            if (!canvas_ptr)
            {
                // No usable D2D device this frame (GPU/driver still down —
                // see Surface::ensure_target()). Skip painting and retry on
                // the next repaint rather than dereferencing a null canvas.
                invalidate_after = true;
                break;
            }
            Canvas& canvas = *canvas_ptr;
            if (has_dirty)
            {
                canvas.push_clip_rect(dirty_rect);
            }
            // Transparent surfaces (overlays) clear to fully transparent so
            // DWM composites the per-pixel alpha against the content behind
            // the window — Canvas::clear() (ID2D1RenderTarget::Clear) always
            // wipes the *entire* render target regardless of any active
            // clip, so it can't be scoped to dirty_rect; fine, since
            // overlays don't hit the caret-blink/anim-damage scoped-repaint
            // path often enough for the extra full-surface cost to matter.
            // Opaque windows (the common case) use fill_rect instead when
            // scoped, since — unlike clear() — it respects the pushed clip:
            // clearing the *whole* buffer ahead of a scoped repaint would
            // blank the rest of the window for this frame, and with a
            // flip-model swap chain that blank frame becomes visible on
            // Present, alternating with the real content on the other back
            // buffer — i.e. a flicker, synced to whatever's driving the
            // scoped repaint (every ~530ms for a blinking caret).
            if (transparent_)
            {
                canvas.clear(Color{0, 0, 0, 0});
            }
            else if (has_dirty)
            {
                canvas.fill_rect(dirty_rect, theme_->palette.bg);
            }
            else
            {
                canvas.clear(theme_->palette.bg);
            }
            if (root_)
            {
                pending_popup_.reset();
                pending_popup_trigger_.reset();
                anim_damage_.clear();
                run_pre_paint_hook_();
                PaintCtx ctx{canvas, *factory_, *theme_, this, this};
                root_->paint(ctx);
                popup_ = pending_popup_;
                popup_trigger_ = pending_popup_trigger_;
                root_->paint_overlay(ctx);
                RECT client_rc;
                GetClientRect(hwnd_, &client_rc);
                Rect surface_bounds{0, 0, phys_to_dip(static_cast<float>(client_rc.right)),
                                    phys_to_dip(static_cast<float>(client_rc.bottom))};
                paint_tooltip_overlay(ctx, surface_bounds);
                paint_focus_overlay(ctx);
                paint_toast_overlay(ctx, surface_bounds);
                paint_drag_overlay(ctx, surface_bounds);
            }
            if (has_dirty)
            {
                canvas.pop_clip();
            }
            if (d2d_surface_->end_paint())
            {
                invalidate_after = true;
                break;
            }
        }
        EndPaint(hwnd_, &ps);
        if (invalidate_after)
        {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void on_pointer_down(int x, int y)
    {
        // Native capture step: route subsequent moves/up to this window even
        // when the pointer leaves it during a drag. Kept here (not in the
        // shared dispatch) because it is Win32-specific. Gated on root_ to
        // match the original ordering (no capture when there is no tree).
        if (root_)
        {
            SetCapture(hwnd_);
        }
        dispatch_pointer_down(
            {phys_to_dip(static_cast<float>(x)), phys_to_dip(static_cast<float>(y))});
    }

    bool releasing_capture_ = false;

    // Something else took the mouse (a system menu, another window): the
    // release will never arrive here.
    void on_capture_lost()
    {
        if (!releasing_capture_)
        {
            on_pointer_leave();
        }
    }

    void on_pointer_up(int x, int y)
    {
        // Release the Win32 capture grabbed in on_pointer_down before running
        // the shared release logic.
        if (!lock_active_ && GetCapture() == hwnd_) // a pointer lock keeps the capture
        {
            releasing_capture_ = true;
            ReleaseCapture();
            releasing_capture_ = false;
        }
        dispatch_pointer_up(
            {phys_to_dip(static_cast<float>(x)), phys_to_dip(static_cast<float>(y))});
    }

    // Mouse capture: the cursor is hidden, confined to the client area and put back on its centre
    // after every move; how far it got from the centre is the relative motion.
    bool apply_pointer_lock_(bool locked) override
    {
        if (!locked)
        {
            if (lock_active_)
            {
                lock_active_ = false;
                ClipCursor(nullptr);
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                ShowCursor(TRUE);
            }
            return false;
        }
        if (!hwnd_ || lock_active_)
        {
            return lock_active_;
        }
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        POINT top_left{rc.left, rc.top};
        POINT bottom_right{rc.right, rc.bottom};
        ClientToScreen(hwnd_, &top_left);
        ClientToScreen(hwnd_, &bottom_right);
        const RECT clip{top_left.x, top_left.y, bottom_right.x, bottom_right.y};
        lock_center_ = {(rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2};
        SetCapture(hwnd_);
        ClipCursor(&clip);
        recenter_cursor_();
        ShowCursor(FALSE);
        lock_active_ = true;
        return true;
    }

    // WM_MOUSEMOVE while locked: true when handled.
    bool on_locked_pointer_move(int x, int y)
    {
        if (!lock_active_)
        {
            return false;
        }
        const int dx = x - lock_center_.x;
        const int dy = y - lock_center_.y;
        if (dx != 0 || dy != 0) // the move our own recentring causes is zero
        {
            recenter_cursor_();
            dispatch_pointer_motion(phys_to_dip(static_cast<float>(dx)),
                                    phys_to_dip(static_cast<float>(dy)));
        }
        return true;
    }

    void recenter_cursor_()
    {
        POINT c = lock_center_;
        ClientToScreen(hwnd_, &c);
        SetCursorPos(c.x, c.y);
    }

    void on_pointer_move(int x, int y)
    {
        dispatch_pointer_move(
            {phys_to_dip(static_cast<float>(x)), phys_to_dip(static_cast<float>(y))});
    }

    void on_pointer_leave()
    {
        dispatch_pointer_leave();
    }

    void on_wheel(int screen_x, int screen_y, int delta_steps, bool is_touchpad = false)
    {
        fire_user_activity_();
        if (!root_ || !hwnd_)
        {
            return;
        }
        POINT pt{screen_x, screen_y};
        ScreenToClient(hwnd_, &pt);
        // WM_MOUSEWHEEL: positive WHEEL_DELTA = forward away from user.
        // The toolkit convention is positive dy = scroll content down,
        // so invert. One notch (120) maps to ~3 toolkit pixels per step.
        float dy = static_cast<float>(-delta_steps) * (3.0f / 120.0f) * 30.0f;
        if (dispatch_wheel(
                {phys_to_dip(static_cast<float>(pt.x)), phys_to_dip(static_cast<float>(pt.y))}, 0,
                dy, is_touchpad))
        {
            request_repaint();
            on_pointer_move(pt.x, pt.y);
        }
    }

    bool on_key_down(const KeyEvent& event)
    {
        return dispatch_key_down(event);
    }

    bool on_key_up(const KeyEvent& event)
    {
        return dispatch_key_up(event);
    }

    void on_keys_released()
    {
        dispatch_keys_released();
    }

    void detach()
    {
        hwnd_ = nullptr;
    }

    // Cursor management. LoadCursor() returns a process-shared handle that
    // doesn't require DestroyCursor, so caching by raw value is safe.
    HCURSOR current_cursor() const
    {
        return current_cursor_;
    }
    void set_cursor(Cursor c)
    {
        current_cursor_kind_ = c;
        HCURSOR newc;
        if (c == Cursor::IBeam)
        {
            newc = ibeam_cursor_for_current_theme_();
        }
        else
        {
            LPCWSTR name = (c == Cursor::Pointer)  ? IDC_HAND
                           : (c == Cursor::SizeWE) ? IDC_SIZEWE
                                                   : IDC_ARROW;
            newc = LoadCursorW(nullptr, name);
        }
        if (newc == current_cursor_)
        {
            return;
        }
        current_cursor_ = newc;
        // Apply immediately so the change is visible before the next
        // WM_SETCURSOR. SetCursor only affects the visible cursor when the
        // pointer is over the calling thread's window, so this is a no-op
        // when the user has moved off the window entirely.
        SetCursor(newc);
    }

protected:
    Widget* input_root_() const override
    {
        return root_.get();
    }

    // Raises UIA_AutomationFocusChangedEventId for ordinary tk-level
    // Tab-focus moves — see win32_accessible.h's notify_focus_changed doc
    // comment for why Windows needs this where Qt6/GTK4 don't.
    void on_focus_changed_(Widget* old, Widget* now) override
    {
        notify_focus_changed(hwnd_, old, now);
    }

    void on_announce_(const std::string& text, Politeness p) override
    {
        tk::win32::announce(hwnd_, text, p == Politeness::Assertive);
    }

private:
    HWND hwnd_;
    bool lock_active_ = false; // see apply_pointer_lock_
    POINT lock_center_{};      // client pixels
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    const Theme* theme_;
    bool transparent_ = false;
    std::unique_ptr<d2d::Surface> d2d_surface_;
    std::unique_ptr<CanvasFactory> factory_;

    // Declared before root_ so it is destroyed *after* root_ (member
    // destruction runs in reverse declaration order). root_'s teardown
    // recursively destroys every BetterTextField/BetterTextArea still in
    // the tree, and each one erases its own entry here via the
    // set_on_destroyed() callback wired in make_text_field()/
    // make_text_area() — that erase would touch an already-destroyed map
    // if areas_by_id_ were declared (and thus destroyed) before root_.
    int next_ctrl_id_ = 0x4000;
    std::unordered_map<int, Win32TextAreaBase*> areas_by_id_;

    std::unique_ptr<Widget> root_;
    std::vector<std::function<void()>> layout_listeners_;
    HCURSOR current_cursor_ = LoadCursorW(nullptr, IDC_ARROW);
    Cursor current_cursor_kind_ = Cursor::Default;
    // Recolored IBeam cursors, cached per theme mode (0 = Light, 1 = Dark)
    // and keyed by the system source handle they were derived from, so a
    // live OS cursor-scheme change invalidates and rebuilds rather than
    // serving a stale recolor. A cached nullptr with a non-null source
    // means "use the system cursor unmodified" (see
    // ibeam_cursor_for_current_theme_() / recolor_legacy_cursor()).
    HCURSOR ibeam_cache_built_[2] = {nullptr, nullptr};
    HCURSOR ibeam_cache_source_[2] = {nullptr, nullptr};
    const tk::AnimImageCache* anim_cache_ = nullptr;

    // Ctrl-release detection for the MRU room switcher (Ctrl+Tab), via a
    // thread-scoped WH_KEYBOARD hook — same pattern as
    // Win32PopupSurfaceHandle::watch_clicks_()'s WH_MOUSE hook above (see
    // its doc comment for why a thread-scoped, non-LL hook is the right
    // tool here): a plain WM_KEYUP handler in surface_wnd_proc only sees
    // the key while *this* HWND holds focus, but Ctrl+Tab must keep
    // tracking the key even while a native BetterTextField/BetterTextArea
    // child HWND owns real OS focus — exactly the same "native controls eat
    // the key" problem the Ctrl+K accelerator table works around for
    // key-down. WH_KEYBOARD observes every keyboard message destined for
    // any window on the calling thread's queue, so one hook, installed once
    // per Host instance and shared across all live instances via
    // instances_()/hook_(), covers every native control on this thread.
    // fire_ctrl_key_up_() is a safe no-op on any instance whose
    // on_ctrl_key_up_ hasn't been set (see host.h), so firing on every live
    // instance for one physical Ctrl-up is harmless.
    void watch_ctrl_release_()
    {
        instances_().push_back(this);
        if (!hook_())
        {
            hook_() = SetWindowsHookExW(WH_KEYBOARD, &Host::ctrl_release_hook_proc, nullptr,
                                        GetCurrentThreadId());
        }
    }

    void unwatch_ctrl_release_()
    {
        auto& v = instances_();
        v.erase(std::remove(v.begin(), v.end(), this), v.end());
        if (v.empty() && hook_())
        {
            UnhookWindowsHookEx(hook_());
            hook_() = nullptr;
        }
    }

    static std::vector<Host*>& instances_()
    {
        static std::vector<Host*> v;
        return v;
    }

    static HHOOK& hook_()
    {
        static HHOOK h = nullptr;
        return h;
    }

    // Never claims/blocks the message — always falls through to
    // CallNextHookEx so normal Ctrl handling elsewhere is unaffected.
    static LRESULT CALLBACK ctrl_release_hook_proc(int code, WPARAM wParam, LPARAM lParam)
    {
        if (code == HC_ACTION && wParam == VK_CONTROL)
        {
            // Bit 31 of the lKeyData word is the transition state: 1 means
            // the key is being released, matching WM_KEYUP/WM_SYSKEYUP's own
            // lParam layout.
            const bool is_up = (lParam & 0x80000000) != 0;
            if (is_up)
            {
                // Snapshot — fire_ctrl_key_up_() commonly closes the MRU
                // switcher, which could reenter unwatch_ctrl_release_() and
                // mutate instances_() if any instance were torn down as a
                // direct side effect (it isn't today, but mirrors the
                // popup-hook's own defensive snapshot for the same reason).
                auto snapshot = instances_();
                for (Host* inst : snapshot)
                {
                    inst->fire_ctrl_key_up_();
                }
            }
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    std::vector<tk::Rect> anim_damage_;
    // Pending post_delayed() callbacks, by timer id. The range is clear of the
    // ids any other timer on a surface window uses.
    std::unordered_map<UINT_PTR, std::function<void()>> delayed_;
    UINT_PTR next_delayed_id_ = 0x100000;

    HCURSOR ibeam_cursor_for_current_theme_()
    {
        HCURSOR sys = LoadCursorW(nullptr, IDC_IBEAM);
        if (!sys)
        {
            return LoadCursorW(nullptr, IDC_ARROW); // should be unreachable
        }
        const int idx = (theme_->mode == ThemeMode::Dark) ? 1 : 0;
        if (ibeam_cache_source_[idx] != sys)
        {
            if (ibeam_cache_built_[idx])
            {
                DestroyCursor(ibeam_cache_built_[idx]);
            }
            ibeam_cache_built_[idx] = recolor_legacy_cursor(sys, /*want_white=*/idx == 1);
            ibeam_cache_source_[idx] = sys;
        }
        return ibeam_cache_built_[idx] ? ibeam_cache_built_[idx] : sys;
    }

    float dpi_scale() const
    {
        const float dpi = static_cast<float>(GetDpiForWindow(hwnd_));
        return dpi > 0.f ? dpi / 96.f : 1.f;
    }
    float phys_to_dip(float px) const
    {
        return px / dpi_scale();
    }
    int dip_to_phys(float dip) const
    {
        return static_cast<int>(std::round(dip * dpi_scale()));
    }

public:
    void set_on_file_drop_error(FileDropErrorHandler cb)
    {
        on_file_drop_error_ = std::move(cb);
    }
    // Forwards the payload into the widget tree via the shared
    // Host::dispatch_file_drop. Returns true if some widget claimed it. A
    // window that isn't currently shown (e.g. the Settings window while a
    // different top-level has focus) shouldn't process a drop even if its
    // HWND is still a registered drop target.
    bool fire_file_drop(std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                        tk::Point pos)
    {
        if (!hwnd_ || !IsWindowVisible(hwnd_))
        {
            return false;
        }
        tk::FileDropPayload payload{std::move(bytes), std::move(mime), std::move(filename)};
        return dispatch_file_drop(pos, payload) != nullptr;
    }
    // Converts a drop's screen-space POINTL to the same client-area,
    // DPI-independent tk::Point space fire_right_click already builds —
    // mirrors the ScreenToClient + phys_to_dip pipeline the WM_MOUSEWHEEL
    // path uses (that message, unlike WM_LBUTTONDOWN/WM_MOUSEMOVE, also
    // delivers screen coordinates).
    tk::Point screen_to_tk_point(POINT screen_pt) const
    {
        POINT pt = screen_pt;
        ScreenToClient(hwnd_, &pt);
        return {phys_to_dip(static_cast<float>(pt.x)), phys_to_dip(static_cast<float>(pt.y))};
    }
    void fire_file_drop_error(std::string reason)
    {
        if (on_file_drop_error_)
        {
            on_file_drop_error_(std::move(reason));
        }
    }
    void set_on_right_click(std::function<void(tk::Point)> cb)
    {
        on_right_click_ = std::move(cb);
    }
    void fire_right_click(int x, int y)
    {
        tk::Point pt{phys_to_dip(static_cast<float>(x)), phys_to_dip(static_cast<float>(y))};
        const bool in_popup = popup_contains(pt);
        dispatch_right_click(pt);
        if (!in_popup && on_right_click_)
        {
            on_right_click_(pt);
        }
    }
    // Drag-hover entry points for DropTarget::DragOver/DragLeave (a plain
    // COM object holding a Host*, not a Host member — need a public wrapper
    // around the protected shared dispatch, mirroring fire_file_drop above).
    // The per-widget highlight these drive replaces the old whole-surface
    // "Drop to attach" overlay.
    Widget* hover_file_drop(tk::Point pos)
    {
        if (!hwnd_ || !IsWindowVisible(hwnd_))
        {
            return nullptr;
        }
        return dispatch_native_drag_hover(pos);
    }
    void leave_file_drop()
    {
        dispatch_native_drag_leave();
    }

private:
    FileDropErrorHandler on_file_drop_error_;
    std::function<void(tk::Point)> on_right_click_;
};

// ─────────────────────────────────────────────────────────────────────────
//  Surface — child HWND + window-class registration
// ─────────────────────────────────────────────────────────────────────────

namespace
{

constexpr const wchar_t* kSurfaceClass = L"tk_win32_Surface";

// Windows tags every touch/pen-injected input event (including a Precision
// Touchpad's translated scroll gesture) with this signature in
// GetMessageExtraInfo(), the same technique Chromium and Firefox use to
// distinguish a genuine physical mouse wheel notch from a touchpad's
// synthesized WM_MOUSEWHEEL — there's no other native signal for it, since
// both arrive as the same message.
constexpr LPARAM kTouchInjectedSignatureMask = 0xFFFFFF00;
constexpr LPARAM kTouchInjectedSignature = 0xFF515700; // MI_WP_SIGNATURE

bool wheel_event_is_touchpad()
{
    return (GetMessageExtraInfo() & kTouchInjectedSignatureMask) == kTouchInjectedSignature;
}

Key key_from_win32(WPARAM vk, bool shift)
{
    switch (vk)
    {
    case VK_ESCAPE:
        return Key::Escape;
    case VK_RETURN:
        return Key::Enter;
    case VK_SPACE:
        return Key::Space;
    case VK_TAB:
        return shift ? Key::Backtab : Key::Tab;
    case VK_UP:
        return Key::Up;
    case VK_DOWN:
        return Key::Down;
    case VK_LEFT:
        return Key::Left;
    case VK_RIGHT:
        return Key::Right;
    case VK_HOME:
        return Key::Home;
    case VK_END:
        return Key::End;
    case VK_PRIOR:
        return Key::PageUp;
    case VK_NEXT:
        return Key::PageDown;
    case VK_BACK:
        return Key::Backspace;
    case VK_DELETE:
        return Key::Delete;
    case VK_APPS:
        return Key::Menu;
    case VK_F10:
        return Key::F10;
    case VK_F1:
        return Key::F1;
    default:
        return Key::Unknown;
    }
}

std::string character_text_from_win32(WPARAM vk, bool shift)
{
    if (vk >= 'A' && vk <= 'Z')
    {
        const char base = shift ? 'A' : 'a';
        return std::string(1, static_cast<char>(base + vk - 'A'));
    }
    if (vk >= '0' && vk <= '9')
    {
        return std::string(1, static_cast<char>('0' + vk - '0'));
    }
    // For Ctrl+Shift+. (quote).
    if (vk == VK_OEM_PERIOD && (GetKeyState(VK_CONTROL) & 0x8000))
    {
        return ".";
    }
    return {};
}

KeyEvent translate_key_event(WPARAM vk, LPARAM lParam)
{
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    KeyEvent out{};
    out.key = key_from_win32(vk, shift);
    out.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    out.shift = shift;
    out.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    out.meta = (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0;
    out.repeat = (lParam & (1L << 30)) != 0;
    // Hardware scancode plus the extended bit: layout-independent positions.
    const unsigned scan = static_cast<unsigned>((lParam >> 16) & 0xFF);
    const bool extended = (lParam & (1L << 24)) != 0;
    if (extended)
    {
        switch (scan)
        {
        case 0x48:
            out.physical = PhysicalKey::Up;
            break;
        case 0x50:
            out.physical = PhysicalKey::Down;
            break;
        case 0x4B:
            out.physical = PhysicalKey::Left;
            break;
        case 0x4D:
            out.physical = PhysicalKey::Right;
            break;
        default:
            break;
        }
    }
    else
    {
        switch (scan)
        {
        case 0x11:
            out.physical = PhysicalKey::W;
            break;
        case 0x39:
            out.physical = PhysicalKey::Space;
            break;
        case 0x1E:
            out.physical = PhysicalKey::A;
            break;
        case 0x1F:
            out.physical = PhysicalKey::S;
            break;
        case 0x20:
            out.physical = PhysicalKey::D;
            break;
        case 0x2A:
            out.physical = PhysicalKey::ShiftLeft;
            break;
        case 0x36:
            out.physical = PhysicalKey::ShiftRight;
            break;
        case 0x1D: // the extended 0x1D is the right Ctrl
            out.physical = PhysicalKey::ControlLeft;
            break;
        default:
            break;
        }
    }
    if (out.key == Key::Unknown)
    {
        out.text = character_text_from_win32(vk, shift);
        if (!out.text.empty())
        {
            out.key = Key::Character;
        }
    }
    return out;
}

LRESULT CALLBACK surface_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    Host* host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    // The runtime-registered post_to_ui message — handled before any
    // standard switch so it isn't confused with normal Win32 messages.
    if (host && msg == post_to_ui_message())
    {
        auto* fn = reinterpret_cast<std::function<void()>*>(lParam);
        if (fn)
        {
            if (*fn)
            {
                (*fn)();
            }
            delete fn;
        }
        return 0;
    }

    if (host && msg == WM_TIMER && host->run_delayed(static_cast<UINT_PTR>(wParam)))
    {
        return 0;
    }

    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_MOUSEACTIVATE:
        // Bring the top-level window to the foreground when clicked while
        // the app is inactive, but don't let the Surface steal keyboard
        // focus from native overlays (NativeTextArea, NativeTextField).
        // Without the SetForegroundWindow call the MA_NOACTIVATE return
        // suppresses the normal parent-activation that DefWindowProc would
        // perform, so the window never comes to front.
        if (HWND root = GetAncestor(hwnd, GA_ROOT))
        {
            SetForegroundWindow(root);
        }
        return MA_NOACTIVATE;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS | DLGC_WANTTAB;
    case WM_ERASEBKGND:
        return 1; // we paint the full client area in WM_PAINT
    case WM_PAINT:
        if (host)
        {
            host->on_paint();
        }
        else
        {
            ValidateRect(hwnd, nullptr);
        }
        return 0;
    case WM_SIZE:
        if (host)
        {
            host->on_resize();
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (host)
        {
            SetFocus(hwnd);
            host->on_pointer_down(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (host && reinterpret_cast<HWND>(lParam) != hwnd)
        {
            host->on_capture_lost();
        }
        return 0;
    case WM_LBUTTONUP:
        if (host)
        {
            host->on_pointer_up(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;
    case WM_RBUTTONUP:
        if (host)
        {
            host->fire_right_click(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;
    case WM_SETCURSOR:
        // Override the window-class arrow only for the surface's own canvas
        // pixels (wParam == this HWND, hit-test == HTCLIENT). When the
        // cursor is over a child HWND — e.g. a NativeTextField / NativeTextArea
        // EDIT control — wParam is the child's HWND; we must NOT return TRUE
        // there or the child's default WndProc never runs and the I-beam is
        // suppressed. Falling through to DefWindowProc lets the message
        // bubble back to the child.
        if (host && reinterpret_cast<HWND>(wParam) == hwnd && LOWORD(lParam) == HTCLIENT)
        {
            SetCursor(host->current_cursor());
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
    {
        if (host && host->on_locked_pointer_move(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)))
        {
            return 0;
        }
        if (host)
        {
            host->on_pointer_move(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        // Subscribe to WM_MOUSELEAVE for hover-out tracking.
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
    {
        // Guard against spurious WM_MOUSELEAVE that Windows delivers when a
        // WS_EX_TOPMOST popup (e.g. a tracking tooltip) appears over this
        // HWND. If the cursor is still physically inside our client rect, the
        // leave is false and we must ignore it — otherwise the tooltip hides
        // the instant it appears.
        POINT cursor{};
        if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor))
        {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            if (PtInRect(&rc, cursor))
            {
                return 0;
            }
        }
        if (host)
        {
            host->on_pointer_leave();
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
    {
        if (host)
        {
            short delta = static_cast<short>(HIWORD(wParam));
            // WM_MOUSEWHEEL coordinates are in screen pixels; the
            // host converts via ScreenToClient.
            host->on_wheel(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), delta,
                           wheel_event_is_touchpad());
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    {
        if (host)
        {
            KeyEvent event = translate_key_event(wParam, lParam);
            // A modifier has a physical key but no logical one; the pointer-lock owner needs it.
            const bool physical_only =
                event.physical != PhysicalKey::Unknown && host->pointer_locked();
            if ((event.key != Key::Unknown || physical_only) && host->on_key_down(event))
            {
                return 0;
            }
        }
        break;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
    {
        if (host)
        {
            KeyEvent event = translate_key_event(wParam, lParam);
            if ((event.key != Key::Unknown || event.physical != PhysicalKey::Unknown) &&
                host->on_key_up(event))
            {
                return 0;
            }
        }
        break;
    }
    case WM_KILLFOCUS:
        if (host)
        {
            host->on_keys_released();
        }
        break;
    case WM_DESTROY:
        return 0;
    case WM_GETOBJECT:
        // Answers Narrator/NVDA's UI Automation discovery request directly;
        // falls back to DefWindowProcW itself for anything that isn't a
        // UiaRootObjectId request (e.g. a legacy MSAA OBJID_CLIENT probe, or
        // no bridge attached yet), so no extra check is needed here.
        return handle_get_object(hwnd, wParam, lParam);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ── DropTarget — OLE IDropTarget that funnels image drops to a Host ──
//
// One instance per Surface. The Host is borrowed; the Surface calls
// RegisterDragDrop in its ctor and RevokeDragDrop + Release in its dtor,
// so the lifetime of the COM ref overlaps the Host's lifetime safely.

class DropTarget final : public IDropTarget
{
public:
    explicit DropTarget(Host* host) : host_(host)
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv)
        {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDropTarget))
        {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG n = --refs_;
        if (n == 0)
        {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD /*grfKeyState*/, POINTL pt,
                                        DWORD* pdwEffect) override
    {
        if (!pdwEffect)
        {
            return E_POINTER;
        }
        accept_ = host_ && acceptable(data);
        *pdwEffect = accept_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (accept_ && host_)
        {
            host_->hover_file_drop(host_->screen_to_tk_point(POINT{pt.x, pt.y}));
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD /*grfKeyState*/, POINTL pt, DWORD* pdwEffect) override
    {
        if (!pdwEffect)
        {
            return E_POINTER;
        }
        *pdwEffect = accept_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (accept_ && host_)
        {
            host_->hover_file_drop(host_->screen_to_tk_point(POINT{pt.x, pt.y}));
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override
    {
        accept_ = false;
        if (host_)
        {
            host_->leave_file_drop();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD /*grfKeyState*/, POINTL pt,
                                   DWORD* pdwEffect) override
    {
        if (pdwEffect)
        {
            *pdwEffect = DROPEFFECT_NONE;
        }
        if (host_)
        {
            host_->leave_file_drop();
        }
        if (!accept_ || !host_)
        {
            return S_OK;
        }

        // IDropTarget::Drop's POINTL is screen-space per the OLE contract
        // (unlike WM_LBUTTONDOWN/WM_MOUSEMOVE, which are already client-
        // relative) — convert once, same pipeline WM_MOUSEWHEEL uses.
        const tk::Point drop_pos = host_->screen_to_tk_point(POINT{pt.x, pt.y});

        // Files can sit on a network share, a cloud placeholder or a phone,
        // so reading happens on a worker (not the UI thread). The data
        // object is marshalled to it; results come back via post_to_ui.
        if (!start_read_worker(data, drop_pos))
        {
            host_->fire_file_drop_error(tk::tr("Could not read file"));
            return S_OK;
        }
        if (pdwEffect)
        {
            *pdwEffect = DROPEFFECT_COPY;
        }
        return S_OK;
    }

    void detach_host()
    {
        host_ = nullptr;
    }

private:
    // Returns true when the drop carries files (CF_HDROP or descriptors).
    static bool acceptable(IDataObject* data)
    {
        return wd::has_files(data);
    }

    // Marshals `data` (and its async capability, if the source has one) to a
    // detached worker that reads every file and posts the result back.
    // Worker apartment: MTA. It only makes cross-process calls on proxies
    // (no window, no message pump needed), and an MTA thread can't deadlock
    // against our UI thread unless the source is in-process, in which case
    // the UI thread is pumping again once Drop returns.
    bool start_read_worker(IDataObject* data, tk::Point pos)
    {
        IStream* data_stream = nullptr;
        if (FAILED(CoMarshalInterThreadInterfaceInStream(IID_IDataObject, data, &data_stream)))
        {
            return false;
        }
        // Async-capable sources (Explorer's shell data objects) expect the
        // target to bracket the copy with StartOperation/EndOperation, so
        // the source keeps the data alive past Drop's return.
        IStream* async_stream = nullptr;
        {
            Microsoft::WRL::ComPtr<IDataObjectAsyncCapability> async;
            BOOL is_async = FALSE;
            if (SUCCEEDED(data->QueryInterface(IID_PPV_ARGS(&async))) &&
                SUCCEEDED(async->GetAsyncMode(&is_async)) && is_async &&
                SUCCEEDED(async->StartOperation(nullptr)))
            {
                if (FAILED(CoMarshalInterThreadInterfaceInStream(IID_IDataObjectAsyncCapability,
                                                                 async.Get(), &async_stream)))
                {
                    async->EndOperation(E_FAIL, nullptr, DROPEFFECT_NONE);
                    async_stream = nullptr;
                }
            }
        }

        HWND hwnd = host_->hwnd();
        std::weak_ptr<bool> alive = host_->alive_token();
        Host* host = host_;
        std::thread(
            [hwnd, alive, host, pos, data_stream, async_stream]()
            {
                auto result = std::make_shared<wd::ReadResult>();
                if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
                {
                    IDataObject* obj = nullptr;
                    if (SUCCEEDED(CoGetInterfaceAndReleaseStream(data_stream, IID_IDataObject,
                                                                 reinterpret_cast<void**>(&obj))) &&
                        obj)
                    {
                        *result = wd::read_all(obj);
                        obj->Release();
                    }
                    if (async_stream)
                    {
                        IDataObjectAsyncCapability* async = nullptr;
                        if (SUCCEEDED(CoGetInterfaceAndReleaseStream(
                                async_stream, IID_IDataObjectAsyncCapability,
                                reinterpret_cast<void**>(&async))) &&
                            async)
                        {
                            async->EndOperation(result->files.empty() ? E_FAIL : S_OK, nullptr,
                                                DROPEFFECT_COPY);
                            async->Release();
                        }
                    }
                    CoUninitialize();
                }
                else
                {
                    // Release the marshalled refs even though we can't use them.
                    data_stream->Release();
                    if (async_stream)
                    {
                        async_stream->Release();
                    }
                }
                post_to_hwnd(hwnd,
                             [alive, host, pos, result]()
                             {
                                 if (alive.expired())
                                 {
                                     return;
                                 }
                                 if (result->files.empty())
                                 {
                                     // Only real read errors; skipped items stay silent.
                                     if (result->any_failed)
                                     {
                                         host->fire_file_drop_error(tk::tr("Could not read file"));
                                     }
                                     return;
                                 }
                                 for (auto& f : result->files)
                                 {
                                     host->fire_file_drop(std::move(f.bytes), std::move(f.mime),
                                                          std::move(f.filename), pos);
                                 }
                             });
            })
            .detach();
        return true;
    }

    Host* host_;
    std::atomic<ULONG> refs_{1};
    bool accept_ = false;
};

bool ensure_class_registered(HINSTANCE inst)
{
    static bool registered = false;
    if (registered)
    {
        return true;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &surface_wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr; // we paint everything
    wc.lpszClassName = kSurfaceClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    registered = true;
    return true;
}

} // namespace

// One IDropTarget per Surface, indexed by hwnd so the dtor can find it
// at teardown. Keeping it out of Host avoids forward-declaration churn
// (DropTarget is defined later in this TU than Host).
namespace
{
std::unordered_map<HWND, DropTarget*>& drop_targets_by_hwnd()
{
    static std::unordered_map<HWND, DropTarget*> instance;
    return instance;
}
} // namespace

Surface::Surface(HINSTANCE inst, HWND parent, const Theme& theme, bool transparent)
{
    if (!ensure_class_registered(inst))
    {
        return;
    }

    // WS_EX_NOREDIRECTIONBITMAP tells DWM not to create a classic GDI
    // redirection surface for this HWND — required unconditionally now
    // that every Surface presents via a DirectComposition visual (see
    // canvas_d2d.cpp's create_swap_chain_and_target()) rather than
    // directly into the HWND, so there's no redirection bitmap for DWM to
    // maintain (or, for a transparent surface, for the swap chain's
    // premultiplied alpha to have to fight with).
    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, kSurfaceClass, L"",
                                WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0,
                                100, 100, parent, nullptr, inst,
                                /*lpCreateParams=*/nullptr);
    if (!hwnd)
    {
        return;
    }

    host_ = std::make_unique<Host>(hwnd, theme, transparent);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host_.get()));

    // Register an OLE drop target. Routing is tree-dispatched automatically
    // (DropTarget::Drop -> Host::fire_file_drop -> Host::dispatch_file_drop);
    // nothing needs to be wired here. RegisterDragDrop fails silently when
    // the caller hasn't OleInitialize'd their thread; the shell is
    // responsible for that (main.cpp).
    auto* dt = new DropTarget(host_.get());
    if (SUCCEEDED(RegisterDragDrop(hwnd, dt)))
    {
        drop_targets_by_hwnd().emplace(hwnd, dt);
    }
    else
    {
        dt->Release();
    }

    attach_accessible_bridge(*this);
}

Surface::~Surface()
{
    if (host_ && host_->hwnd())
    {
        HWND hwnd = host_->hwnd();
        auto& map = drop_targets_by_hwnd();
        auto it = map.find(hwnd);
        if (it != map.end())
        {
            RevokeDragDrop(hwnd);
            it->second->detach_host();
            it->second->Release();
            map.erase(it);
        }
        // Before DestroyWindow: disconnects every still-live cached UIA
        // provider so a screen reader holding a reference across this
        // window's teardown degrades gracefully instead of touching freed
        // state — see win32_accessible.h's doc comment.
        detach_accessible_bridge(hwnd);
        host_->detach();
        DestroyWindow(hwnd);
    }
}

HWND Surface::hwnd() const
{
    return host_ ? host_->hwnd() : nullptr;
}

float Surface::dpi_scale() const
{
    HWND h = hwnd();
    if (!h)
    {
        return 1.f;
    }
    const float dpi = static_cast<float>(GetDpiForWindow(h));
    return dpi > 0.f ? dpi / 96.f : 1.f;
}

tk::Host& Surface::host()
{
    return *host_;
}
const Theme& Surface::theme() const
{
    return host_->theme();
}

void Surface::set_root(std::unique_ptr<Widget> root)
{
    host_->set_root(std::move(root));
}

Widget* Surface::root() const
{
    return host_->root();
}

void Surface::relayout()
{
    host_->relayout();
}

void Surface::set_theme(const Theme& t)
{
    host_->set_theme(t);
    relayout();
}

void Surface::apply_scale_change(float scale)
{
    if (Widget* r = root())
    {
        r->apply_scale_change(scale);
    }
    if (on_scale_changed_)
    {
        on_scale_changed_(scale);
    }
}

void Surface::set_on_scale_changed(std::function<void(float)> cb)
{
    on_scale_changed_ = std::move(cb);
}

void Surface::set_anim_cache(const tk::AnimImageCache* cache)
{
    host_->set_anim_cache(cache);
}

void Surface::update_anim_regions()
{
    host_->invalidate_anim_damage();
}

void Surface::add_layout_listener(std::function<void()> cb)
{
    host_->add_layout_listener(std::move(cb));
}

CanvasFactory& Surface::factory()
{
    return host_->factory();
}

void Surface::set_on_file_drop_error(FileDropErrorHandler cb)
{
    host_->set_on_file_drop_error(std::move(cb));
}

void Surface::set_on_right_click(std::function<void(tk::Point)> cb)
{
    host_->set_on_right_click(std::move(cb));
}

void Surface::set_cursor(Cursor c)
{
    host_->set_cursor(c);
}

} // namespace tk::win32
