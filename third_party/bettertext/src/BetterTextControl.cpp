#include "BetterTextInternal.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <imm.h>
#include <strsafe.h>
#include <vector>
#include <windowsx.h>

namespace bettertext {
namespace {

D2D1_COLOR_F Color(uint32_t rgba) {
    return D2D1::ColorF(
        static_cast<float>((rgba >> 24) & 0xff) / 255.0f,
        static_cast<float>((rgba >> 16) & 0xff) / 255.0f,
        static_cast<float>((rgba >> 8) & 0xff) / 255.0f,
        static_cast<float>(rgba & 0xff) / 255.0f);
}

int64_t SelectionStart(const ControlState& state) {
    return std::min(state.selection.anchor, state.selection.caret);
}

int64_t SelectionEnd(const ControlState& state) {
    return std::max(state.selection.anchor, state.selection.caret);
}

bool HasSelection(const ControlState& state) {
    return state.selection.anchor != state.selection.caret;
}

RECT ClientRect(HWND hwnd) {
    RECT rect{};
    GetClientRect(hwnd, &rect);
    return rect;
}

// GetClientRect always returns physical pixels regardless of DPI awareness.
// This control's D2D device context is configured via SetDpi() to work in
// DIPs (see CreateTargetBitmap), so DIP-space math (DirectWrite layout
// width/height, padding, scroll offsets) needs this scale factor to convert
// to/from GetClientRect's physical pixels.
float DipScale(HWND hwnd) {
    const float dpi = static_cast<float>(GetDpiForWindow(hwnd));
    return dpi > 0.0f ? dpi / 96.0f : 1.0f;
}

// Client rect converted into the same DIP space as the D2D device context —
// see DipScale() above. Any client-rect-derived quantity feeding DirectWrite
// layout width/height, padding math, or scroll math must go through this
// instead of the raw physical-pixel ClientRect() above.
RECT ClientRectDip(HWND hwnd) {
    RECT rect = ClientRect(hwnd);
    const float scale = DipScale(hwnd);
    if (scale != 1.0f) {
        rect.right = rect.left + static_cast<LONG>(std::lround((rect.right - rect.left) / scale));
        rect.bottom = rect.top + static_cast<LONG>(std::lround((rect.bottom - rect.top) / scale));
    }
    return rect;
}

TextStyle SystemDefaultTextStyle(HWND hwnd) {
    TextStyle style;

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0)) {
        return style;
    }

    const LOGFONTW& font = metrics.lfMessageFont;
    if (font.lfFaceName[0]) {
        style.font_family = font.lfFaceName;
    }
    if (font.lfWeight > 0) {
        style.font_weight = font.lfWeight;
    }
    style.italic = font.lfItalic != FALSE;

    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : USER_DEFAULT_SCREEN_DPI;
    const LONG height = font.lfHeight < 0 ? -font.lfHeight : font.lfHeight;
    if (height > 0 && dpi > 0) {
        style.font_size = static_cast<float>(height) * 96.0f / static_cast<float>(dpi);
    }

    return style;
}

HRESULT EnsureFactories(ControlState* state) {
    if (!state->d2d_factory) {
        D2D1_FACTORY_OPTIONS options{};
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1),
            &options,
            reinterpret_cast<void**>(state->d2d_factory.GetAddressOf()));
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (!state->dwrite_factory) {
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(state->dwrite_factory.GetAddressOf()));
        if (FAILED(hr)) {
            return hr;
        }
        state->dwrite_factory.As(&state->dwrite_factory4);
    }
    if (!state->d3d_device) {
        const D3D_FEATURE_LEVEL levels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
        };
        D3D_FEATURE_LEVEL actual_level{};
        HRESULT hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels,
            ARRAYSIZE(levels),
            D3D11_SDK_VERSION,
            state->d3d_device.GetAddressOf(),
            &actual_level,
            nullptr);
        if (FAILED(hr)) {
            hr = D3D11CreateDevice(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                levels,
                ARRAYSIZE(levels),
                D3D11_SDK_VERSION,
                state->d3d_device.GetAddressOf(),
                &actual_level,
                nullptr);
        }
        if (FAILED(hr)) {
            return hr;
        }
        hr = state->d3d_device.As(&state->dxgi_device);
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (!state->d2d_device) {
        HRESULT hr = state->d2d_factory->CreateDevice(state->dxgi_device.Get(), state->d2d_device.GetAddressOf());
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (!state->device_context) {
        HRESULT hr = state->d2d_device->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
            state->device_context.GetAddressOf());
        if (FAILED(hr)) {
            return hr;
        }
        state->device_context.As(&state->device_context4);
    }
    return S_OK;
}

HRESULT CreateSwapChain(ControlState* state) {
    RECT rect = ClientRect(state->hwnd);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rect.right - rect.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rect.bottom - rect.top));

    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    HRESULT hr = state->dxgi_device->GetAdapter(adapter.GetAddressOf());
    if (FAILED(hr)) {
        return hr;
    }

    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    hr = adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(hr)) {
        return hr;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = factory->CreateSwapChainForHwnd(
        state->d3d_device.Get(),
        state->hwnd,
        &desc,
        nullptr,
        nullptr,
        state->swap_chain.GetAddressOf());
    if (SUCCEEDED(hr)) {
        factory->MakeWindowAssociation(state->hwnd, DXGI_MWA_NO_ALT_ENTER);
    }
    return hr;
}

// Offscreen counterpart to CreateSwapChain, used when present_enabled is
// false — a plain render-target texture with no HWND/swap-chain
// association and nothing ever presented, sized identically to how
// CreateSwapChain would size a swap-chain buffer. D3D11 2D textures
// support IDXGISurface directly (see CreateTargetBitmap's use of
// offscreen_target.As(...)), so this needs no separate "get the surface"
// step the way a swap chain's GetBuffer() call does.
HRESULT CreateOffscreenTarget(ControlState* state) {
    RECT rect = ClientRect(state->hwnd);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rect.right - rect.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rect.bottom - rect.top));

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;

    return state->d3d_device->CreateTexture2D(&desc, nullptr, state->offscreen_target.GetAddressOf());
}

HRESULT CreateTargetBitmap(ControlState* state) {
    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    // Exactly one of swap_chain/offscreen_target exists at a time, chosen
    // by present_enabled — see EnsureRenderTarget and ControlState's doc
    // comments on both members.
    HRESULT hr = state->present_enabled
        ? state->swap_chain->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void**>(surface.GetAddressOf()))
        : state->offscreen_target.As(&surface);
    if (FAILED(hr)) {
        return hr;
    }

    const float dpi = static_cast<float>(GetDpiForWindow(state->hwnd));
    state->device_context->SetDpi(dpi, dpi);

    // Try PREMULTIPLIED first — lets Paint()'s Clear(theme.background_rgba)
    // produce a genuinely transparent backdrop (real alpha=0, not merely a
    // color D2D is told to disregard) for hosts that want to composite this
    // control's rendering into their own scene instead of relying on normal
    // window presentation (see CaptureBGRA). This is independent of the
    // swap chain's own DXGI_ALPHA_MODE, fixed to IGNORE below in
    // CreateSwapChain — Direct2D's per-bitmap alpha mode governs how D2D's
    // *own* draw calls read/write this bitmap's alpha channel, which is a
    // separate question from how DXGI/DWM would composite the swap chain
    // to the screen (only relevant if this control is ever actually shown
    // on screen — a host that hides it, as Tesseract's Win32 shell does via
    // SetWindowRgn, never exercises that path at all).
    //
    // Falls back to the original IGNORE mode if the driver rejects the
    // combination (untested on real hardware as of this writing — this is
    // the fallback that keeps every existing on-screen-displaying caller,
    // including this library's own demo app, working exactly as before if
    // PREMULTIPLIED turns out not to be viable in practice).
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi,
        dpi);
    hr = state->device_context->CreateBitmapFromDxgiSurface(
        surface.Get(),
        &properties,
        state->target_bitmap.GetAddressOf());
    if (SUCCEEDED(hr)) {
        state->target_alpha_premultiplied = true;
    } else {
        properties.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);
        hr = state->device_context->CreateBitmapFromDxgiSurface(
            surface.Get(),
            &properties,
            state->target_bitmap.GetAddressOf());
        state->target_alpha_premultiplied = false;
    }
    if (FAILED(hr)) {
        return hr;
    }
    state->device_context->SetTarget(state->target_bitmap.Get());
    return S_OK;
}

HRESULT ResizeRenderTarget(ControlState* state, UINT width, UINT height) {
    if (!state || (!state->swap_chain && !state->offscreen_target)) {
        return S_OK;
    }

    state->device_context->SetTarget(nullptr);
    state->target_bitmap.Reset();

    width = std::max<UINT>(1, width);
    height = std::max<UINT>(1, height);
    // ResizeBuffers (swap-chain path) leaves the back buffer's contents
    // undefined regardless of outcome; the offscreen path recreates the
    // texture outright, which is equally undefined — either way, force the
    // next CaptureBGRA to actually repaint rather than trusting its
    // dirty-flag skip (see ControlState::content_dirty) and reading stale/
    // garbage pixels off the resized target.
    state->content_dirty = true;
    HRESULT hr;
    if (state->present_enabled) {
        hr = state->swap_chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    } else {
        state->offscreen_target.Reset();
        hr = CreateOffscreenTarget(state);
    }
    if (FAILED(hr)) {
        ResetRenderResources(state);
        return hr;
    }
    return CreateTargetBitmap(state);
}

HRESULT EnsureRenderTarget(ControlState* state) {
    HRESULT hr = EnsureFactories(state);
    if (FAILED(hr)) {
        return hr;
    }
    if (!state->swap_chain && !state->offscreen_target) {
        hr = state->present_enabled ? CreateSwapChain(state) : CreateOffscreenTarget(state);
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (!state->target_bitmap) {
        hr = CreateTargetBitmap(state);
        if (FAILED(hr)) {
            return hr;
        }
    }

    if (!state->foreground_brush) {
        state->device_context->CreateSolidColorBrush(Color(state->theme.foreground_rgba), state->foreground_brush.GetAddressOf());
    }
    if (!state->selection_brush) {
        state->device_context->CreateSolidColorBrush(Color(state->theme.selection_rgba), state->selection_brush.GetAddressOf());
    }
    if (!state->caret_brush) {
        state->device_context->CreateSolidColorBrush(Color(state->theme.caret_rgba), state->caret_brush.GetAddressOf());
    }
    if (!state->placeholder_brush) {
        state->device_context->CreateSolidColorBrush(Color(state->theme.placeholder_rgba), state->placeholder_brush.GetAddressOf());
    }
    if (!state->scrollbar_brush) {
        // Same muted color as placeholder text — both are secondary/
        // low-emphasis content, and it saves a new theme field.
        state->device_context->CreateSolidColorBrush(Color(state->theme.placeholder_rgba), state->scrollbar_brush.GetAddressOf());
    }
    return S_OK;
}

HRESULT EnsureTextFormat(ControlState* state) {
    HRESULT hr = EnsureFactories(state);
    if (FAILED(hr)) {
        return hr;
    }
    if (state->text_format) {
        return S_OK;
    }

    hr = state->dwrite_factory->CreateTextFormat(
        state->default_style.font_family.c_str(),
        nullptr,
        static_cast<DWRITE_FONT_WEIGHT>(state->default_style.font_weight),
        state->default_style.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        state->default_style.font_size,
        L"",
        state->text_format.GetAddressOf());
    if (SUCCEEDED(hr)) {
        state->text_format->SetWordWrapping(
            state->single_line ? DWRITE_WORD_WRAPPING_NO_WRAP : DWRITE_WORD_WRAPPING_WRAP);
        state->text_format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    return hr;
}

bool IsHighSurrogate(wchar_t ch) {
    return ch >= 0xd800 && ch <= 0xdbff;
}

bool IsLowSurrogate(wchar_t ch) {
    return ch >= 0xdc00 && ch <= 0xdfff;
}

uint32_t DecodeCodePoint(const std::wstring& text, size_t index, size_t* length) {
    *length = 1;
    const wchar_t lead = text[index];
    if (IsHighSurrogate(lead) && index + 1 < text.size() && IsLowSurrogate(text[index + 1])) {
        *length = 2;
        return 0x10000u +
            ((static_cast<uint32_t>(lead) - 0xd800u) << 10) +
            (static_cast<uint32_t>(text[index + 1]) - 0xdc00u);
    }
    return static_cast<uint32_t>(lead);
}

bool IsEmojiBase(uint32_t codepoint) {
    return codepoint == 0x00a9 ||
        codepoint == 0x00ae ||
        codepoint == 0x203c ||
        codepoint == 0x2049 ||
        codepoint == 0x2122 ||
        codepoint == 0x2139 ||
        (codepoint >= 0x2194 && codepoint <= 0x21aa) ||
        (codepoint >= 0x231a && codepoint <= 0x231b) ||
        codepoint == 0x2328 ||
        codepoint == 0x23cf ||
        (codepoint >= 0x23e9 && codepoint <= 0x23f3) ||
        (codepoint >= 0x23f8 && codepoint <= 0x23fa) ||
        codepoint == 0x24c2 ||
        (codepoint >= 0x25aa && codepoint <= 0x25ab) ||
        codepoint == 0x25b6 ||
        codepoint == 0x25c0 ||
        (codepoint >= 0x25fb && codepoint <= 0x25fe) ||
        (codepoint >= 0x2600 && codepoint <= 0x27bf) ||
        (codepoint >= 0x2934 && codepoint <= 0x2935) ||
        (codepoint >= 0x2b05 && codepoint <= 0x2b55) ||
        codepoint == 0x3030 ||
        codepoint == 0x303d ||
        codepoint == 0x3297 ||
        codepoint == 0x3299 ||
        (codepoint >= 0x1f000 && codepoint <= 0x1faff);
}

bool IsRegionalIndicator(uint32_t codepoint) {
    return codepoint >= 0x1f1e6 && codepoint <= 0x1f1ff;
}

bool IsEmojiModifier(uint32_t codepoint) {
    return codepoint == 0xfe0f ||
        (codepoint >= 0x1f3fb && codepoint <= 0x1f3ff);
}

bool IsKeycapStarter(uint32_t codepoint) {
    return codepoint == L'#' || codepoint == L'*' || (codepoint >= L'0' && codepoint <= L'9');
}

size_t ConsumeEmojiTail(const std::wstring& text, size_t index) {
    size_t current = index;
    while (current < text.size()) {
        size_t length = 0;
        const uint32_t codepoint = DecodeCodePoint(text, current, &length);
        if (!IsEmojiModifier(codepoint) && codepoint != 0x20e3) {
            break;
        }
        current += length;
    }
    return current;
}

size_t EmojiRangeLength(const std::wstring& text, size_t index) {
    size_t length = 0;
    const uint32_t codepoint = DecodeCodePoint(text, index, &length);

    if (IsKeycapStarter(codepoint)) {
        size_t current = index + length;
        if (current < text.size()) {
            size_t next_length = 0;
            const uint32_t next = DecodeCodePoint(text, current, &next_length);
            if (next == 0xfe0f) {
                current += next_length;
            }
        }
        if (current < text.size()) {
            size_t next_length = 0;
            if (DecodeCodePoint(text, current, &next_length) == 0x20e3) {
                return current + next_length - index;
            }
        }
        return 0;
    }

    if (!IsEmojiBase(codepoint)) {
        return 0;
    }

    size_t current = ConsumeEmojiTail(text, index + length);
    if (IsRegionalIndicator(codepoint) && current < text.size()) {
        size_t next_length = 0;
        const uint32_t next = DecodeCodePoint(text, current, &next_length);
        if (IsRegionalIndicator(next)) {
            current = ConsumeEmojiTail(text, current + next_length);
        }
    }

    while (current < text.size()) {
        size_t joiner_length = 0;
        if (DecodeCodePoint(text, current, &joiner_length) != 0x200d) {
            break;
        }
        const size_t joined = current + joiner_length;
        if (joined >= text.size()) {
            break;
        }
        size_t joined_length = 0;
        const uint32_t joined_codepoint = DecodeCodePoint(text, joined, &joined_length);
        if (!IsEmojiBase(joined_codepoint) && !IsKeycapStarter(joined_codepoint)) {
            break;
        }
        current = ConsumeEmojiTail(text, joined + joined_length);
    }

    return current - index;
}

HRESULT EnsureEmojiFontCollection(ControlState* state) {
    if (!state->font_provider || state->emoji_font_collection) {
        return S_OK;
    }

    IDWriteFontCollection* collection = nullptr;
    HRESULT hr = state->font_provider->CreateFontCollection(state->dwrite_factory.Get(), &collection);
    if (SUCCEEDED(hr) && collection) {
        state->emoji_font_collection.Attach(collection);
    }
    return hr;
}

void ApplyEmojiFallback(ControlState* state, IDWriteTextLayout* layout, const std::wstring& text) {
    if (!layout || text.empty()) {
        return;
    }

    Microsoft::WRL::ComPtr<IDWriteFontCollection> emoji_collection;
    std::wstring emoji_family = L"Segoe UI Emoji";
    if (state->font_provider && SUCCEEDED(EnsureEmojiFontCollection(state)) && state->emoji_font_collection) {
        emoji_collection = state->emoji_font_collection;
        const wchar_t* provider_family = state->font_provider->EmojiFallbackFamily();
        if (provider_family && provider_family[0]) {
            emoji_family = provider_family;
        }
    }

    for (size_t i = 0; i < text.size();) {
        const size_t range_length = EmojiRangeLength(text, i);
        if (range_length == 0) {
            size_t codepoint_length = 0;
            DecodeCodePoint(text, i, &codepoint_length);
            i += codepoint_length;
            continue;
        }

        const DWRITE_TEXT_RANGE range{
            static_cast<UINT32>(i),
            static_cast<UINT32>(range_length),
        };
        if (emoji_collection) {
            layout->SetFontCollection(emoji_collection.Get(), range);
        }
        layout->SetFontFamilyName(emoji_family.c_str(), range);
        i += range_length;
    }
}

class TextColorEffect final : public IUnknown {
public:
    explicit TextColorEffect(uint32_t rgba) : rgba_(rgba) {}

    uint32_t Rgba() const { return rgba_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (IsEqualGUID(iid, __uuidof(IUnknown))) {
            *object = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_count_));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&ref_count_));
        if (count == 0) delete this;
        return count;
    }

private:
    LONG ref_count_ = 1;
    uint32_t rgba_ = 0;
};

void ApplyStyleRange(IDWriteTextLayout* layout, const TextStyle& style, uint32_t default_foreground,
                     size_t start, size_t length) {
    if (!layout || length == 0) return;
    const DWRITE_TEXT_RANGE range{
        static_cast<UINT32>(start), static_cast<UINT32>(length)
    };
    layout->SetFontFamilyName(style.font_family.c_str(), range);
    layout->SetFontSize(style.font_size, range);
    layout->SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(style.font_weight), range);
    layout->SetFontStyle(style.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, range);
    layout->SetUnderline(style.underline ? TRUE : FALSE, range);
    // The theme remains the source of the default foreground color. A run
    // gets a drawing effect only when it explicitly differs from that
    // default, so changing weight/size alone does not unexpectedly reset a
    // host-supplied theme color.
    if (style.foreground_rgba != default_foreground) {
        auto* effect = new TextColorEffect(style.foreground_rgba);
        layout->SetDrawingEffect(effect, range);
        effect->Release();
    }
}

void ApplyDocumentStyles(ControlState* state, IDWriteTextLayout* layout,
                         size_t composition_start, size_t composition_length) {
    for (const TextStyleRange& range : state->document.StyleRanges()) {
        if (range.style == state->default_style) {
            continue;
        }

        const size_t end = range.start + range.length;
        if (composition_length == 0 || end <= composition_start) {
            ApplyStyleRange(layout, range.style, state->default_style.foreground_rgba,
                            range.start, range.length);
        } else if (range.start >= composition_start) {
            ApplyStyleRange(layout, range.style, state->default_style.foreground_rgba,
                            range.start + composition_length, range.length);
        } else {
            // Keep an uncommitted IME composition in the default style. A run
            // crossing the caret is therefore split around the inserted text.
            ApplyStyleRange(layout, range.style, state->default_style.foreground_rgba,
                            range.start, composition_start - range.start);
            ApplyStyleRange(layout, range.style, state->default_style.foreground_rgba,
                            composition_start + composition_length, end - composition_start);
        }
    }
}

// Text actually laid out on screen: the real document text with password
// masking applied and the live IME composition string (if any) spliced in at
// the caret. `document`/PlainText() itself is never touched by either —
// masking is display-only and the composition only lands in the document
// once GCS_RESULTSTR commits it (see HandleImeComposition).
std::wstring ComposedDisplayText(const ControlState* state, size_t* out_composition_start = nullptr,
                                  size_t* out_composition_len = nullptr) {
    if (out_composition_start) *out_composition_start = 0;
    if (out_composition_len) *out_composition_len = 0;

    std::wstring text = state->document.PlainText();
    if (state->password_mode) {
        for (wchar_t& ch : text) {
            if (ch != L'\n') ch = L'\u2022';
        }
    }

    if (state->ime_composing && !state->ime_composition.empty()) {
        const size_t caret = static_cast<size_t>(
            std::clamp<int64_t>(state->selection.caret, 0, static_cast<int64_t>(text.size())));
        std::wstring piece = state->ime_composition;
        if (state->password_mode) {
            for (wchar_t& ch : piece) ch = L'\u2022';
        }
        text.insert(caret, piece);
        if (out_composition_start) *out_composition_start = caret;
        if (out_composition_len) *out_composition_len = piece.size();
    }

    return text;
}

// Draws a resolved image bitmap inline at the position DirectWrite assigns
// its host atom's U+FFFC placeholder. One instance per image-run-per-layout
// build (layouts are rebuilt often; construction is a cheap heap alloc for
// what's typically a handful of custom-emoji atoms). Mirrors the real
// COM refcounting SingleFileFontEnumerator already uses elsewhere in this
// library — DirectWrite AddRefs on SetInlineObject and Releases when the
// layout is done with it, so this must actually free itself at refcount 0.
class BetterTextInlineImage final : public IDWriteInlineObject {
public:
    // `layout`/`atom_index` are non-owning: Draw() is only ever invoked by
    // `layout` itself as part of its own rendering pass, so `layout` is
    // guaranteed alive whenever Draw() runs, and storing an AddRef'd pointer
    // back to it would create context_/layout_ <-> inline-object ref cycle
    // (the layout already keeps this object alive via SetInlineObject).
    BetterTextInlineImage(ID2D1DeviceContext* context, ID2D1Bitmap* bitmap, float width, float height,
                          float baseline, IDWriteTextLayout* layout, UINT32 atom_index)
        : context_(context), bitmap_(bitmap), width_(width), height_(height), baseline_(baseline),
          layout_(layout), atom_index_(atom_index) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        if (IsEqualGUID(iid, __uuidof(IUnknown)) || IsEqualGUID(iid, __uuidof(IDWriteInlineObject))) {
            *object = static_cast<IDWriteInlineObject*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_count_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&ref_count_));
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT origin_x, FLOAT origin_y, BOOL, BOOL,
                                    IUnknown*) override {
        // Shift down by this pill's own real descent (height_ minus the
        // ascent baseline_ was constructed with — see
        // tk::d2d::real_line_metrics(), the caller's actual source for
        // both) — the same reserved-below-baseline space the timeline's box
        // already accounts for via layout.selection_rects(), applied here as
        // an explicit offset instead. GetMetrics() below deliberately keeps
        // reporting baseline_ == height_ to DirectWrite (not baseline_
        // itself) — confirmed empirically that varying what GetMetrics()
        // reports ALSO shifts DirectWrite's own placement of `origin_y`, so
        // doing both at once double-applies the correction and overshoots.
        // This offset is the one and only correction; GetMetrics() must
        // stay neutral.
        const FLOAT descent = height_ - baseline_;
        const FLOAT draw_y = origin_y + descent;
        // Match the color-emoji glyph path (DrawBitmapColorGlyphRun below) so
        // custom-emoji images and Unicode color emoji scale identically.
        context_->DrawBitmap(
            bitmap_.Get(), D2D1::RectF(origin_x, draw_y, origin_x + width_, draw_y + height_), 1.0f,
            D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* metrics) override {
        if (!metrics) {
            return E_POINTER;
        }
        metrics->width = width_;
        metrics->height = height_;
        // Deliberately height_, not baseline_: DirectWrite's own placement
        // from this value stacks with Draw()'s explicit `height_ - baseline_`
        // offset below (confirmed empirically — using the real ascent here
        // moved the pill twice as far as intended), so this reports "no
        // descent" to DirectWrite and Draw() alone supplies the real,
        // measured correction.
        metrics->baseline = height_;
        metrics->supportsSideways = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* overhangs) override {
        if (!overhangs) {
            return E_POINTER;
        }
        *overhangs = DWRITE_OVERHANG_METRICS{ 0.0f, 0.0f, 0.0f, 0.0f };
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before,
                                                  DWRITE_BREAK_CONDITION* after) override {
        if (!before || !after) {
            return E_POINTER;
        }
        *before = DWRITE_BREAK_CONDITION_NEUTRAL;
        *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    LONG ref_count_ = 1;
    ID2D1DeviceContext* context_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap_;
    float width_ = 0.0f;
    float height_ = 0.0f;
    float baseline_ = 0.0f;
    IDWriteTextLayout* layout_ = nullptr; // non-owning, see constructor comment
    UINT32 atom_index_ = 0;
};

// Draws one emoji tag sequence (England/Scotland/Wales flags: U+1F3F4 + tag
// characters U+E0020-E007E + cancel tag U+E007F) as a single pre-shaped
// glyph run. IDWriteTextLayout can't: its script analysis puts the tag
// characters in their own NO_VISUAL run, so the font's ligature never sees
// the whole sequence and only a bare black flag is drawn. Shaping the
// sequence with IDWriteTextAnalyzer as one run yields the flag glyph;
// Draw() hands it to the layout's renderer (TextRenderer's colour-glyph
// path). Being one inline object also makes the sequence one hit-test
// cluster, so caret movement and Backspace step over the whole flag.
class BetterTextTagSequence final : public IDWriteInlineObject {
public:
    BetterTextTagSequence(IDWriteFontFace* face, float em_size, std::vector<UINT16> glyphs,
                          std::vector<FLOAT> advances, std::vector<DWRITE_GLYPH_OFFSET> offsets)
        : face_(face), em_size_(em_size), glyphs_(std::move(glyphs)), advances_(std::move(advances)),
          offsets_(std::move(offsets)) {
        DWRITE_FONT_METRICS font_metrics{};
        face_->GetMetrics(&font_metrics);
        const float scale = em_size_ / static_cast<float>(font_metrics.designUnitsPerEm);
        ascent_ = font_metrics.ascent * scale;
        descent_ = font_metrics.descent * scale;
        for (const FLOAT advance : advances_) {
            width_ += advance;
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        if (IsEqualGUID(iid, __uuidof(IUnknown)) || IsEqualGUID(iid, __uuidof(IDWriteInlineObject))) {
            *object = static_cast<IDWriteInlineObject*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_count_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&ref_count_));
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE Draw(void* context, IDWriteTextRenderer* renderer, FLOAT origin_x, FLOAT origin_y,
                                    BOOL, BOOL, IUnknown* effect) override {
        if (!renderer) {
            return S_OK;
        }
        DWRITE_GLYPH_RUN run{};
        run.fontFace = face_.Get();
        run.fontEmSize = em_size_;
        run.glyphCount = static_cast<UINT32>(glyphs_.size());
        run.glyphIndices = glyphs_.data();
        run.glyphAdvances = advances_.data();
        run.glyphOffsets = offsets_.data();
        // Inline objects are positioned by their top-left corner; glyph runs
        // by their baseline origin.
        return renderer->DrawGlyphRun(context, origin_x, origin_y + ascent_, DWRITE_MEASURING_MODE_NATURAL, &run,
                                      nullptr, effect);
    }

    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* metrics) override {
        if (!metrics) {
            return E_POINTER;
        }
        metrics->width = width_;
        metrics->height = ascent_ + descent_;
        metrics->baseline = ascent_;
        metrics->supportsSideways = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* overhangs) override {
        if (!overhangs) {
            return E_POINTER;
        }
        *overhangs = DWRITE_OVERHANG_METRICS{ 0.0f, 0.0f, 0.0f, 0.0f };
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before,
                                                  DWRITE_BREAK_CONDITION* after) override {
        if (!before || !after) {
            return E_POINTER;
        }
        *before = DWRITE_BREAK_CONDITION_NEUTRAL;
        *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    LONG ref_count_ = 1;
    Microsoft::WRL::ComPtr<IDWriteFontFace> face_;
    float em_size_ = 0.0f;
    std::vector<UINT16> glyphs_;
    std::vector<FLOAT> advances_;
    std::vector<DWRITE_GLYPH_OFFSET> offsets_;
    float width_ = 0.0f;
    float ascent_ = 0.0f;
    float descent_ = 0.0f;
};

// The font face `layout` resolved for `position` from its own font
// collection/family/weight/style — i.e. whatever ApplyEmojiFallback put
// there. Null on failure.
Microsoft::WRL::ComPtr<IDWriteFontFace> LayoutFontFaceAt(ControlState* state, IDWriteTextLayout* layout,
                                                         UINT32 position) {
    Microsoft::WRL::ComPtr<IDWriteFontCollection> collection;
    layout->GetFontCollection(position, collection.GetAddressOf());
    if (!collection) {
        state->dwrite_factory->GetSystemFontCollection(collection.GetAddressOf());
    }
    UINT32 name_length = 0;
    if (!collection || FAILED(layout->GetFontFamilyNameLength(position, &name_length))) {
        return nullptr;
    }
    std::wstring family_name(name_length + 1, L'\0');
    if (FAILED(layout->GetFontFamilyName(position, family_name.data(), name_length + 1))) {
        return nullptr;
    }
    UINT32 family_index = 0;
    BOOL exists = FALSE;
    if (FAILED(collection->FindFamilyName(family_name.c_str(), &family_index, &exists)) || !exists) {
        return nullptr;
    }
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
    DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL;
    layout->GetFontWeight(position, &weight);
    layout->GetFontStyle(position, &style);
    layout->GetFontStretch(position, &stretch);
    Microsoft::WRL::ComPtr<IDWriteFontFamily> family;
    Microsoft::WRL::ComPtr<IDWriteFont> font;
    Microsoft::WRL::ComPtr<IDWriteFontFace> face;
    if (FAILED(collection->GetFontFamily(family_index, family.GetAddressOf())) ||
        FAILED(family->GetFirstMatchingFont(weight, stretch, style, font.GetAddressOf())) ||
        FAILED(font->CreateFontFace(face.GetAddressOf()))) {
        return nullptr;
    }
    return face;
}

// Covers every emoji tag sequence in `text` with a BetterTextTagSequence
// (see above). Runs after ApplyEmojiFallback so the sequence is shaped with
// the emoji font it assigned. Sequences the font doesn't ligate to a single
// glyph are left to the layout as before.
void ApplyTagSequences(ControlState* state, IDWriteTextLayout* layout, const std::wstring& text) {
    // Tag characters are all U+E00xx: high surrogate 0xDB40, low 0xDC00 + xx.
    auto tag_at = [&](size_t i) -> int {
        if (i + 1 < text.size() && text[i] == 0xDB40 && text[i + 1] >= 0xDC20 && text[i + 1] <= 0xDC7F) {
            return text[i + 1] - 0xDC00;
        }
        return -1;
    };
    Microsoft::WRL::ComPtr<IDWriteTextAnalyzer> analyzer;
    size_t i = 0;
    while (i < text.size()) {
        if (i == 0 || tag_at(i) < 0 || tag_at(i) == 0x7F) {
            ++i;
            continue;
        }
        // Base code point just before the first tag (plus an optional U+FE0F
        // presentation selector ahead of the tags).
        size_t start = i;
        if (text[start - 1] == 0xFE0F && start >= 2) {
            --start;
        }
        if (start >= 2 && IS_SURROGATE_PAIR(text[start - 2], text[start - 1])) {
            start -= 2;
        } else {
            start -= 1;
        }
        size_t end = i;
        while (tag_at(end) >= 0 && tag_at(end) != 0x7F) {
            end += 2;
        }
        if (tag_at(end) != 0x7F) {
            i = end;  // unterminated — not a valid tag sequence
            continue;
        }
        end += 2;
        i = end;

        const UINT32 position = static_cast<UINT32>(start);
        const UINT32 length = static_cast<UINT32>(end - start);
        if (!analyzer && FAILED(state->dwrite_factory->CreateTextAnalyzer(analyzer.GetAddressOf()))) {
            return;
        }
        const Microsoft::WRL::ComPtr<IDWriteFontFace> face = LayoutFontFaceAt(state, layout, position);
        FLOAT em_size = 0.0f;
        if (!face || FAILED(layout->GetFontSize(position, &em_size)) || em_size <= 0.0f) {
            continue;
        }
        std::vector<UINT16> cluster_map(length);
        std::vector<DWRITE_SHAPING_TEXT_PROPERTIES> text_props(length);
        std::vector<UINT16> glyphs(length);
        std::vector<DWRITE_SHAPING_GLYPH_PROPERTIES> glyph_props(length);
        UINT32 glyph_count = 0;
        DWRITE_SCRIPT_ANALYSIS script{};
        if (FAILED(analyzer->GetGlyphs(text.c_str() + start, length, face.Get(), FALSE, FALSE, &script, L"",
                                       nullptr, nullptr, nullptr, 0, length, cluster_map.data(),
                                       text_props.data(), glyphs.data(), glyph_props.data(), &glyph_count)) ||
            glyph_count != 1) {
            continue;
        }
        glyphs.resize(glyph_count);
        std::vector<FLOAT> advances(glyph_count);
        std::vector<DWRITE_GLYPH_OFFSET> offsets(glyph_count);
        if (FAILED(analyzer->GetGlyphPlacements(text.c_str() + start, cluster_map.data(), text_props.data(),
                                                length, glyphs.data(), glyph_props.data(), glyph_count,
                                                face.Get(), em_size, FALSE, FALSE, &script, L"", nullptr,
                                                nullptr, 0, advances.data(), offsets.data()))) {
            continue;
        }
        auto* inline_object = new BetterTextTagSequence(face.Get(), em_size, std::move(glyphs),
                                                        std::move(advances), std::move(offsets));
        layout->SetInlineObject(inline_object, DWRITE_TEXT_RANGE{ position, length });
        inline_object->Release();  // SetInlineObject took its own reference
    }
}

HRESULT CreateLayout(ControlState* state, IDWriteTextLayout** layout) {
    *layout = nullptr;
    HRESULT hr = EnsureTextFormat(state);
    if (FAILED(hr)) {
        return hr;
    }

    RECT rect = ClientRectDip(state->hwnd);
    const float width = std::max(1.0f, static_cast<float>(rect.right - rect.left) - (state->padding_x_dip * 2.0f));
    size_t composition_start = 0;
    size_t composition_len = 0;
    const std::wstring text = ComposedDisplayText(state, &composition_start, &composition_len);
    hr = state->dwrite_factory->CreateTextLayout(
        text.c_str(),
        static_cast<UINT32>(text.size()),
        state->text_format.Get(),
        width,
        100000.0f,
        layout);
    if (SUCCEEDED(hr) && state->default_style.underline && !text.empty()) {
        (*layout)->SetUnderline(TRUE, DWRITE_TEXT_RANGE{ 0, static_cast<UINT32>(text.size()) });
    }
    if (SUCCEEDED(hr)) {
        ApplyDocumentStyles(state, *layout, composition_start, composition_len);
    }
    if (SUCCEEDED(hr) && composition_len > 0) {
        (*layout)->SetUnderline(
            TRUE, DWRITE_TEXT_RANGE{ static_cast<UINT32>(composition_start), static_cast<UINT32>(composition_len) });
    }
    if (SUCCEEDED(hr)) {
        ApplyEmojiFallback(state, *layout, text);
        ApplyTagSequences(state, *layout, text);
    }
    // resolved_sources alone is enough: after a render reset the bitmaps are
    // gone and are rebuilt here.
    if (SUCCEEDED(hr) && (!state->resolved_images.empty() || !state->resolved_sources.empty())) {
        for (const auto& info : state->document.ImageAtoms()) {
            auto found = state->resolved_images.find(info.uri);
            if (found == state->resolved_images.end()) {
                if (const auto src = state->resolved_sources.find(info.uri);
                    src != state->resolved_sources.end()) {
                    const std::wstring uri = info.uri;
                    const Microsoft::WRL::ComPtr<IWICBitmapSource> pixels = src->second;
                    StoreResolvedImage(state, uri.c_str(), pixels.Get());
                    found = state->resolved_images.find(info.uri);
                }
            }
            if (found == state->resolved_images.end() || !found->second) {
                continue;  // not resolved yet — keeps rendering as U+FFFC tofu
            }
            // An in-progress IME composition splices text in ahead of this
            // atom's index — shift accordingly so the image object lands on
            // the right character of the *displayed* layout, not the
            // document's own (unspliced) index space.
            size_t index = info.atom_index;
            if (composition_len > 0 && index >= composition_start) {
                index += composition_len;
            }
            const float baseline =
                info.display_baseline >= 0.0f ? info.display_baseline : info.display_height;
            auto* inline_object = new BetterTextInlineImage(
                state->device_context.Get(), found->second.Get(), info.display_width, info.display_height,
                baseline, *layout, static_cast<UINT32>(index));
            (*layout)->SetInlineObject(inline_object, DWRITE_TEXT_RANGE{ static_cast<UINT32>(index), 1 });
            inline_object->Release();  // SetInlineObject took its own reference
        }
    }
    if (SUCCEEDED(hr) && state->static_mode) {
        // single_line mode's normal overflow behavior is horizontal
        // auto-scroll to keep the caret visible (see BetterTextScrollBy's
        // doc comment) — meaningless for a control with no caret. Ellipsis
        // trimming instead.
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(state->dwrite_factory->CreateEllipsisTrimmingSign(
                state->text_format.Get(), ellipsis.GetAddressOf()))) {
            DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            (*layout)->SetTrimming(&trimming, ellipsis.Get());
        }
    }
    return hr;
}

// Builds the same word-wrapped (width x 100000 cap) layout Paint() draws
// the placeholder with, so LayoutHeight() can measure a wrapped multi-line
// placeholder instead of reporting an empty document's zero/one-line height.
HRESULT CreatePlaceholderLayout(ControlState* state, IDWriteTextLayout** layout) {
    *layout = nullptr;
    HRESULT hr = EnsureTextFormat(state);
    if (FAILED(hr)) {
        return hr;
    }
    RECT rect = ClientRectDip(state->hwnd);
    const float width = std::max(1.0f, static_cast<float>(rect.right - rect.left) - (state->padding_x_dip * 2.0f));
    return state->dwrite_factory->CreateTextLayout(
        state->placeholder.c_str(), static_cast<UINT32>(state->placeholder.size()),
        state->text_format.Get(), width, 100000.0f, layout);
}

float LayoutHeight(ControlState* state) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    const bool use_placeholder =
        state->document.Empty() && !state->ime_composing && !state->placeholder.empty();
    const HRESULT hr = use_placeholder ? CreatePlaceholderLayout(state, layout.GetAddressOf())
                                        : CreateLayout(state, layout.GetAddressOf());
    if (FAILED(hr) || !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) {
        return 0.0f;
    }
    return metrics.height + state->padding_y_dip * 2.0f;
}

void UpdateScrollInfo(ControlState* state) {
    RECT rect = ClientRectDip(state->hwnd);
    const float content_height = LayoutHeight(state);
    const int page = std::max<LONG>(1, rect.bottom - rect.top);
    const int max_pos = std::max(0, static_cast<int>(content_height) - page);
    state->scroll_y = std::clamp(state->scroll_y, 0.0f, static_cast<float>(max_pos));

    // SetScrollInfo auto-installs a vertical scrollbar (reserving its gutter
    // width) even though the window was never created with WS_VSCROLL — it
    // isn't gated on whether scrolling is actually wanted. Mouse-wheel
    // scrolling (WM_MOUSEWHEEL) works independently of this, so skipping the
    // call entirely when the caller hasn't opted in costs nothing.
    if (!state->show_scrollbar) {
        return;
    }

    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_PAGE | SIF_POS | SIF_RANGE;
    info.nMin = 0;
    info.nMax = std::max(page, static_cast<int>(content_height));
    info.nPage = static_cast<UINT>(page);
    info.nPos = static_cast<int>(state->scroll_y);
    SetScrollInfo(state->hwnd, SB_VERT, &info, TRUE);
}

// Overlay-style scroll thumb, drawn straight into the D2D content instead of
// via the OS's own SB_VERT scrollbar (show_scrollbar/SetScrollInfo above).
// Hosts that never present hwnd_ to the screen — e.g. Tesseract's Win32
// shell, which keeps hwnd_'s window region empty and reads frames back via
// BetterTextRequestCaptureBGRA/ReadCaptureBGRA instead — never see anything
// SB_VERT paints, since that's OS-drawn non-client chrome outside the D2D
// render target the capture reads from. Drawing the thumb as ordinary D2D
// content makes it survive that capture the same way the caret and
// selection highlight already do. Shown whenever the document overflows the
// visible area (mirrors Qt::ScrollBarAsNeeded) — no separate opt-in, since
// this is unrelated to the show_scrollbar flag above.
void DrawScrollbarThumb(ControlState* state) {
    // A static label can never scroll no matter what the numbers below say
    // — e.g. an emoji-fallback font's natural line height can exceed a
    // fixed-height single-line control's own rect, which reads as
    // "overflow" here but isn't something the user could ever act on
    // (static_mode has no scroll input path), so it must never draw this.
    if (state->static_mode) {
        return;
    }
    const float content_height = LayoutHeight(state);
    RECT rect = ClientRectDip(state->hwnd);
    const float page = std::max(1.0f, static_cast<float>(rect.bottom - rect.top));
    const float max_scroll = content_height - page;
    if (max_scroll <= 1.0f || !state->scrollbar_brush) {
        return;
    }
    constexpr float kThumbWidth = 4.0f;
    constexpr float kThumbInset = 2.0f;
    constexpr float kThumbMinHeight = 24.0f;
    const float thumb_height =
        std::min(page, std::max(kThumbMinHeight, page * (page / content_height)));
    const float scroll_y = std::clamp(state->scroll_y, 0.0f, max_scroll);
    const float thumb_y = (page - thumb_height) * (scroll_y / max_scroll);
    const float right = static_cast<float>(rect.right) - kThumbInset;
    const D2D1_ROUNDED_RECT thumb{
        D2D1::RectF(right - kThumbWidth, thumb_y, right, thumb_y + thumb_height),
        kThumbWidth * 0.5f, kThumbWidth * 0.5f};
    state->scrollbar_brush->SetOpacity(0.4f);
    state->device_context->FillRoundedRectangle(thumb, state->scrollbar_brush.Get());
}

void PaintGdiFallback(ControlState* state) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(state->hwnd, &ps);
    RECT rect = ClientRect(state->hwnd);
    HBRUSH background = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(dc, &rect, background);
    DeleteObject(background);
    // rect (and dc, via BeginPaint on this DPI-aware HWND) is in physical
    // pixels, but padding_*_dip/scroll_y are DIPs — scale them up before
    // offsetting, or this drifts from the D2D-rendered text position as soon
    // as display scaling isn't 100%.
    const float scale = DipScale(state->hwnd);
    rect.left += static_cast<LONG>(state->padding_x_dip * scale);
    rect.top += static_cast<LONG>((state->padding_y_dip - state->scroll_y) * scale);
    DrawTextW(dc, state->document.PlainText().c_str(), -1, &rect, DT_LEFT | DT_TOP | DT_WORDBREAK);
    EndPaint(state->hwnd, &ps);
}

class TextRenderer final : public IDWriteTextRenderer {
public:
    explicit TextRenderer(ControlState* state)
        : state_(state) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) {
            return E_POINTER;
        }
        if (IsEqualGUID(iid, __uuidof(IUnknown)) ||
            IsEqualGUID(iid, __uuidof(IDWritePixelSnapping)) ||
            IsEqualGUID(iid, __uuidof(IDWriteTextRenderer))) {
            *object = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return 1;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* is_disabled) override {
        if (!is_disabled) {
            return E_POINTER;
        }
        *is_disabled = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
        if (!transform) {
            return E_POINTER;
        }
        D2D1_MATRIX_3X2_F d2d_transform{};
        state_->device_context->GetTransform(&d2d_transform);
        transform->m11 = d2d_transform._11;
        transform->m12 = d2d_transform._12;
        transform->m21 = d2d_transform._21;
        transform->m22 = d2d_transform._22;
        transform->dx = d2d_transform._31;
        transform->dy = d2d_transform._32;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixels_per_dip) override {
        if (!pixels_per_dip) {
            return E_POINTER;
        }
        FLOAT dpi_x = 96.0f;
        FLOAT dpi_y = 96.0f;
        state_->device_context->GetDpi(&dpi_x, &dpi_y);
        *pixels_per_dip = dpi_x / 96.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void*,
        FLOAT baseline_origin_x,
        FLOAT baseline_origin_y,
        DWRITE_MEASURING_MODE measuring_mode,
        const DWRITE_GLYPH_RUN* glyph_run,
        const DWRITE_GLYPH_RUN_DESCRIPTION* glyph_run_description,
        IUnknown* client_drawing_effect) override {
        Microsoft::WRL::ComPtr<ID2D1Brush> brush = BrushForEffect(client_drawing_effect);
        if (DrawColorGlyphRun(
                baseline_origin_x, baseline_origin_y, measuring_mode, glyph_run,
                glyph_run_description, brush.Get())) {
            return S_OK;
        }
        state_->device_context->DrawGlyphRun(
            D2D1::Point2F(baseline_origin_x, baseline_origin_y),
            glyph_run,
            brush.Get(),
            measuring_mode);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(
        void*,
        FLOAT baseline_origin_x,
        FLOAT baseline_origin_y,
        const DWRITE_UNDERLINE* underline,
        IUnknown* client_drawing_effect) override {
        if (!underline) {
            return E_INVALIDARG;
        }
        const float top = baseline_origin_y + underline->offset;
        state_->device_context->FillRectangle(
            D2D1::RectF(
                baseline_origin_x,
                top,
                baseline_origin_x + underline->width,
                top + underline->thickness),
            BrushForEffect(client_drawing_effect).Get());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawStrikethrough(
        void*,
        FLOAT baseline_origin_x,
        FLOAT baseline_origin_y,
        const DWRITE_STRIKETHROUGH* strikethrough,
        IUnknown* client_drawing_effect) override {
        if (!strikethrough) {
            return E_INVALIDARG;
        }
        const float top = baseline_origin_y + strikethrough->offset;
        state_->device_context->FillRectangle(
            D2D1::RectF(
                baseline_origin_x,
                top,
                baseline_origin_x + strikethrough->width,
                top + strikethrough->thickness),
            BrushForEffect(client_drawing_effect).Get());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawInlineObject(
        void* client_drawing_context,
        FLOAT origin_x,
        FLOAT origin_y,
        IDWriteInlineObject* inline_object,
        BOOL is_sideways,
        BOOL is_right_to_left,
        IUnknown* client_drawing_effect) override {
        if (!inline_object) {
            return E_INVALIDARG;
        }
        return inline_object->Draw(
            client_drawing_context,
            this,
            origin_x,
            origin_y,
            is_sideways,
            is_right_to_left,
            client_drawing_effect);
    }

private:
    bool DrawColorGlyphRun(
        FLOAT baseline_origin_x,
        FLOAT baseline_origin_y,
        DWRITE_MEASURING_MODE measuring_mode,
        const DWRITE_GLYPH_RUN* glyph_run,
        const DWRITE_GLYPH_RUN_DESCRIPTION* glyph_run_description,
        ID2D1Brush* foreground_brush) {
        if (!state_->dwrite_factory4 || !state_->device_context4 || !glyph_run) {
            return false;
        }

        constexpr DWRITE_GLYPH_IMAGE_FORMATS kBitmapFormats =
            DWRITE_GLYPH_IMAGE_FORMATS_PNG |
            DWRITE_GLYPH_IMAGE_FORMATS_JPEG |
            DWRITE_GLYPH_IMAGE_FORMATS_TIFF |
            DWRITE_GLYPH_IMAGE_FORMATS_PREMULTIPLIED_B8G8R8A8;
        constexpr DWRITE_GLYPH_IMAGE_FORMATS kDesiredFormats =
            DWRITE_GLYPH_IMAGE_FORMATS_TRUETYPE |
            DWRITE_GLYPH_IMAGE_FORMATS_CFF |
            DWRITE_GLYPH_IMAGE_FORMATS_COLR |
            DWRITE_GLYPH_IMAGE_FORMATS_SVG |
            kBitmapFormats;

        DWRITE_MATRIX transform{};
        GetCurrentTransform(nullptr, &transform);

        Microsoft::WRL::ComPtr<IDWriteColorGlyphRunEnumerator1> color_layers;
        const HRESULT hr = state_->dwrite_factory4->TranslateColorGlyphRun(
            D2D1::Point2F(baseline_origin_x, baseline_origin_y),
            glyph_run,
            glyph_run_description,
            kDesiredFormats,
            measuring_mode,
            &transform,
            0,
            color_layers.GetAddressOf());
        if (hr == DWRITE_E_NOCOLOR || !color_layers) {
            return false;
        }
        if (FAILED(hr)) {
            return false;
        }

        BOOL has_run = FALSE;
        while (SUCCEEDED(color_layers->MoveNext(&has_run)) && has_run) {
            const DWRITE_COLOR_GLYPH_RUN1* color_run = nullptr;
            if (FAILED(color_layers->GetCurrentRun(&color_run)) || !color_run) {
                continue;
            }

            if ((color_run->glyphImageFormat & kBitmapFormats) != 0 &&
                DrawBitmapColorGlyphRun(color_run, measuring_mode)) {
                continue;
            }

            if (color_run->glyphImageFormat == DWRITE_GLYPH_IMAGE_FORMATS_SVG) {
                state_->device_context4->DrawSvgGlyphRun(
                    D2D1::Point2F(color_run->baselineOriginX, color_run->baselineOriginY),
                    &color_run->glyphRun,
                    foreground_brush,
                    nullptr,
                    0,
                    measuring_mode);
                continue;
            }

            Microsoft::WRL::ComPtr<ID2D1Brush> brush = BrushForColorRun(color_run, foreground_brush);
            state_->device_context->DrawGlyphRun(
                D2D1::Point2F(color_run->baselineOriginX, color_run->baselineOriginY),
                &color_run->glyphRun,
                brush.Get(),
                measuring_mode);
        }
        return true;
    }

    bool DrawBitmapColorGlyphRun(const DWRITE_COLOR_GLYPH_RUN1* color_run, DWRITE_MEASURING_MODE measuring_mode) {
        const DWRITE_GLYPH_RUN& glyph_run = color_run->glyphRun;
        if (!glyph_run.fontFace || glyph_run.glyphCount == 0 || !glyph_run.glyphIndices) {
            return false;
        }

        std::vector<D2D1_POINT_2F> origins(glyph_run.glyphCount);
        DWRITE_MATRIX dwrite_transform{};
        GetCurrentTransform(nullptr, &dwrite_transform);
        HRESULT hr = state_->dwrite_factory4->ComputeGlyphOrigins(
            &glyph_run,
            measuring_mode,
            D2D1::Point2F(color_run->baselineOriginX, color_run->baselineOriginY),
            &dwrite_transform,
            origins.data());
        if (FAILED(hr)) {
            return false;
        }

        D2D1_MATRIX_3X2_F original_transform{};
        state_->device_context->GetTransform(&original_transform);
        FLOAT dpi_x = 96.0f;
        FLOAT dpi_y = 96.0f;
        state_->device_context->GetDpi(&dpi_x, &dpi_y);

        bool drew_any = false;
        for (UINT32 i = 0; i < glyph_run.glyphCount; ++i) {
            D2D1_MATRIX_3X2_F glyph_transform{};
            Microsoft::WRL::ComPtr<ID2D1Image> glyph_image;
            hr = state_->device_context4->GetColorBitmapGlyphImage(
                color_run->glyphImageFormat,
                origins[i],
                glyph_run.fontFace,
                glyph_run.fontEmSize,
                glyph_run.glyphIndices[i],
                glyph_run.isSideways,
                &original_transform,
                dpi_x,
                dpi_y,
                &glyph_transform,
                glyph_image.GetAddressOf());
            if (FAILED(hr) || !glyph_image) {
                continue;
            }

            state_->device_context->SetTransform(glyph_transform);
            state_->device_context->DrawImage(
                glyph_image.Get(),
                nullptr,
                nullptr,
                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                D2D1_COMPOSITE_MODE_SOURCE_OVER);
            drew_any = true;
        }
        state_->device_context->SetTransform(original_transform);
        return drew_any;
    }

    Microsoft::WRL::ComPtr<ID2D1Brush> BrushForEffect(IUnknown* effect) {
        if (effect) {
            const auto* color_effect = static_cast<const TextColorEffect*>(effect);
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
            if (SUCCEEDED(state_->device_context->CreateSolidColorBrush(
                    Color(color_effect->Rgba()), brush.GetAddressOf()))) {
                Microsoft::WRL::ComPtr<ID2D1Brush> result;
                brush.As(&result);
                return result;
            }
        }
        Microsoft::WRL::ComPtr<ID2D1Brush> fallback;
        state_->foreground_brush.As(&fallback);
        return fallback;
    }

    Microsoft::WRL::ComPtr<ID2D1Brush> BrushForColorRun(
        const DWRITE_COLOR_GLYPH_RUN* color_run, ID2D1Brush* foreground_brush) {
        if (color_run->paletteIndex == DWRITE_NO_PALETTE_INDEX) {
            Microsoft::WRL::ComPtr<ID2D1Brush> brush;
            brush = foreground_brush;
            return brush;
        }

        D2D1_COLOR_F color{};
        color.r = color_run->runColor.r;
        color.g = color_run->runColor.g;
        color.b = color_run->runColor.b;
        color.a = color_run->runColor.a;

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(state_->device_context->CreateSolidColorBrush(color, brush.GetAddressOf()))) {
            Microsoft::WRL::ComPtr<ID2D1Brush> fallback;
            fallback = foreground_brush;
            return fallback;
        }
        Microsoft::WRL::ComPtr<ID2D1Brush> result;
        brush.As(&result);
        return result;
    }

    ControlState* state_ = nullptr;
};

void Paint(ControlState* state) {
    if (FAILED(EnsureRenderTarget(state))) {
        PaintGdiFallback(state);
        return;
    }

    PAINTSTRUCT ps{};
    BeginPaint(state->hwnd, &ps);

    state->device_context->BeginDraw();
    state->device_context->Clear(Color(state->theme.background_rgba));

    if (state->document.Empty() && !state->ime_composing && !state->placeholder.empty()) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> placeholder_layout;
        if (SUCCEEDED(CreatePlaceholderLayout(state, placeholder_layout.GetAddressOf()))) {
            state->device_context->DrawTextLayout(
                D2D1::Point2F(state->padding_x_dip, state->padding_y_dip), placeholder_layout.Get(),
                state->placeholder_brush.Get());
        }
    }

    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (SUCCEEDED(CreateLayout(state, layout.GetAddressOf())) && layout) {
        const D2D1_POINT_2F origin =
            D2D1::Point2F(state->padding_x_dip - state->scroll_x, state->padding_y_dip - state->scroll_y);

        if (HasSelection(*state)) {
            const UINT32 start = static_cast<UINT32>(SelectionStart(*state));
            const UINT32 length = static_cast<UINT32>(SelectionEnd(*state) - SelectionStart(*state));
            UINT32 actual = 0;
            HRESULT hr = layout->HitTestTextRange(start, length, origin.x, origin.y, nullptr, 0, &actual);
            if (hr == E_NOT_SUFFICIENT_BUFFER && actual > 0) {
                std::vector<DWRITE_HIT_TEST_METRICS> metrics(actual);
                if (SUCCEEDED(layout->HitTestTextRange(start, length, origin.x, origin.y, metrics.data(), actual, &actual))) {
                    for (UINT32 i = 0; i < actual; ++i) {
                        const auto& m = metrics[i];
                        state->device_context->FillRectangle(
                            D2D1::RectF(m.left, m.top, m.left + m.width, m.top + m.height),
                            state->selection_brush.Get());
                    }
                }
            }
        }

        TextRenderer renderer(state);
        layout->Draw(nullptr, &renderer, origin.x, origin.y);

        if (GetFocus() == state->hwnd && state->caret_visible) {
            UINT32 caret = 0;
            if (state->ime_composing) {
                size_t composition_start = 0;
                size_t composition_len = 0;
                ComposedDisplayText(state, &composition_start, &composition_len);
                caret = static_cast<UINT32>(
                    composition_start +
                    static_cast<size_t>(std::clamp<int32_t>(state->ime_composition_cursor, 0,
                                                             static_cast<int32_t>(composition_len))));
            } else {
                caret = static_cast<UINT32>(std::clamp<int64_t>(
                    state->selection.caret,
                    0,
                    static_cast<int64_t>(state->document.Length())));
            }
            FLOAT x = 0.0f;
            FLOAT y = 0.0f;
            DWRITE_HIT_TEST_METRICS metrics{};
            if (SUCCEEDED(layout->HitTestTextPosition(caret, FALSE, &x, &y, &metrics))) {
                const float left = origin.x + x;
                const float top = origin.y + y;
                state->device_context->DrawLine(
                    D2D1::Point2F(left, top),
                    D2D1::Point2F(left, top + metrics.height),
                    state->caret_brush.Get(),
                    1.0f);
            }
        }
    }

    DrawScrollbarThumb(state);

    HRESULT hr = state->device_context->EndDraw();
    if (SUCCEEDED(hr) && state->swap_chain && state->present_enabled) {
        hr = state->swap_chain->Present(1, 0);
    }
    if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
        hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) {
        // DEVICE_HUNG (driver TDR watchdog killing a stuck/slow GPU — the
        // common real-world case on hybrid-graphics laptops switching
        // between integrated/discrete adapters) must trigger the same
        // recovery as REMOVED/RESET: without it, device_context/swap_chain
        // keep looking "valid" forever, so no reset ever fires and every
        // future EndDraw/Present silently draws into a dead device — this
        // control just stops updating with no crash and no error visible
        // anywhere. See canvas_d2d.cpp's is_device_lost_hr() for the same
        // fix on the main surface backend.
        wchar_t msg[128];
        StringCbPrintfW(msg, sizeof(msg),
                         L"Tesseract: BetterText D2D device lost during "
                         L"EndDraw/Present (hr=0x%08lX); recreating\n", hr);
        OutputDebugStringW(msg);
        ResetRenderResources(state);
    }
    EndPaint(state->hwnd, &ps);
}

// Many emoji are not one UTF-16 code unit: a codepoint outside the BMP (e.g.
// U+1F600) is a surrogate pair, and complex emoji (ZWJ family/profession
// sequences, flags, skin-tone modifiers) are multiple codepoints shaped by
// the font into a single glyph. Document indexes by code unit (one atom per
// wchar_t), which is fine as a storage/selection representation, but caret
// movement must snap to the glyph *cluster* boundaries DirectWrite already
// computes during shaping — otherwise the caret can land mid-emoji, and
// moving past one requires several key presses instead of one.

// Caret position one glyph cluster to the right of `pos` (skips a whole
// multi-unit emoji in one step instead of stopping mid-cluster).
int64_t NextClusterBoundary(ControlState* state, int64_t pos) {
    const int64_t length = static_cast<int64_t>(state->document.Length());
    if (pos >= length) {
        return pos;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return pos + 1;
    }
    FLOAT x = 0.0f;
    FLOAT y = 0.0f;
    DWRITE_HIT_TEST_METRICS m{};
    if (FAILED(layout->HitTestTextPosition(static_cast<UINT32>(pos), FALSE, &x, &y, &m))) {
        return pos + 1;
    }
    const int64_t next = static_cast<int64_t>(m.textPosition) + static_cast<int64_t>(m.length);
    return next > pos ? next : pos + 1;  // defensive: never stall
}

// Caret position one glyph cluster to the left of `pos`.
int64_t PrevClusterBoundary(ControlState* state, int64_t pos) {
    if (pos <= 0) {
        return pos;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return pos - 1;
    }
    FLOAT x = 0.0f;
    FLOAT y = 0.0f;
    DWRITE_HIT_TEST_METRICS m{};
    if (FAILED(layout->HitTestTextPosition(static_cast<UINT32>(pos - 1), FALSE, &x, &y, &m))) {
        return pos - 1;
    }
    const int64_t prev_start = static_cast<int64_t>(m.textPosition);
    return prev_start < pos ? prev_start : pos - 1;  // defensive
}

// Start offset of every glyph cluster, plus a final entry equal to the text
// length, so word scanning steps over whole clusters (emoji, combining
// marks) exactly like the single-cluster helpers above. One layout build per
// call rather than one per step — a word jump can cross many clusters.
std::vector<int64_t> ClusterStarts(ControlState* state) {
    const int64_t length = static_cast<int64_t>(state->document.Length());
    std::vector<int64_t> starts;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    UINT32 count = 0;
    if (SUCCEEDED(CreateLayout(state, layout.GetAddressOf())) && layout) {
        layout->GetClusterMetrics(nullptr, 0, &count);
    }
    std::vector<DWRITE_CLUSTER_METRICS> metrics(count);
    if (count > 0 && SUCCEEDED(layout->GetClusterMetrics(metrics.data(), count, &count))) {
        starts.reserve(count + 1);
        int64_t pos = 0;
        for (const DWRITE_CLUSTER_METRICS& m : metrics) {
            starts.push_back(pos);
            pos += m.length;
        }
        if (pos == length) {
            starts.push_back(length);
            return starts;
        }
        starts.clear();  // layout text out of sync with the document (IME)
    }
    // Fallback: step by code point so surrogate pairs are never split.
    const std::wstring text = state->document.PlainText();
    for (size_t i = 0; i < text.size();) {
        starts.push_back(static_cast<int64_t>(i));
        i += (IsHighSurrogate(text[i]) && i + 1 < text.size() && IsLowSurrogate(text[i + 1])) ? 2 : 1;
    }
    starts.push_back(length);
    return starts;
}

enum class WordClass { Space, Newline, Word, Other };

WordClass ClassifyCluster(wchar_t first) {
    if (first == L'\n') {
        return WordClass::Newline;
    }
    if (std::iswspace(first)) {
        return WordClass::Space;
    }
    if (first == L'_' || std::iswalnum(first)) {
        return WordClass::Word;
    }
    return WordClass::Other;
}

// Ctrl+Left / Ctrl+Backspace target: skip spaces, then one run of the same
// class (word characters vs. punctuation/emoji). A newline is its own stop
// so deleting a word never also swallows the line break before it.
int64_t PrevWordBoundary(ControlState* state, int64_t pos) {
    if (pos <= 0) {
        return 0;
    }
    if (state->password_mode) {
        return 0;  // don't reveal word structure of a masked secret
    }
    const std::wstring text = state->document.PlainText();
    const std::vector<int64_t> starts = ClusterStarts(state);
    size_t i = static_cast<size_t>(std::lower_bound(starts.begin(), starts.end(), pos) - starts.begin());
    auto cls = [&](size_t k) { return ClassifyCluster(text[static_cast<size_t>(starts[k])]); };

    const size_t before_spaces = i;
    while (i > 0 && cls(i - 1) == WordClass::Space) {
        --i;
    }
    if (i == 0) {
        return 0;
    }
    if (cls(i - 1) == WordClass::Newline) {
        return i != before_spaces ? starts[i] : starts[i - 1];
    }
    const WordClass run = cls(i - 1);
    while (i > 0 && cls(i - 1) == run) {
        --i;
    }
    return starts[i];
}

// Ctrl+Right / Ctrl+Delete target: the start of the next word (skip the
// current run, then trailing spaces), matching Qt's NextWord.
int64_t NextWordBoundary(ControlState* state, int64_t pos) {
    const int64_t length = static_cast<int64_t>(state->document.Length());
    if (pos >= length) {
        return length;
    }
    if (state->password_mode) {
        return length;
    }
    const std::wstring text = state->document.PlainText();
    const std::vector<int64_t> starts = ClusterStarts(state);
    const size_t n = starts.size() - 1;  // number of clusters
    size_t i = static_cast<size_t>(std::lower_bound(starts.begin(), starts.end(), pos) - starts.begin());
    auto cls = [&](size_t k) { return ClassifyCluster(text[static_cast<size_t>(starts[k])]); };

    if (i >= n) {
        return length;
    }
    if (cls(i) == WordClass::Newline) {
        return starts[i + 1];
    }
    if (cls(i) != WordClass::Space) {
        const WordClass run = cls(i);
        while (i < n && cls(i) == run) {
            ++i;
        }
    }
    while (i < n && cls(i) == WordClass::Space) {
        ++i;
    }
    return starts[i];
}

// Home/End target on the caret's visual (wrapped) line.
int64_t LineBoundary(ControlState* state, bool end) {
    const int64_t length = static_cast<int64_t>(state->document.Length());
    const int64_t caret = std::clamp<int64_t>(state->selection.caret, 0, length);

    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    UINT32 count = 0;
    if (SUCCEEDED(CreateLayout(state, layout.GetAddressOf())) && layout) {
        layout->GetLineMetrics(nullptr, 0, &count);
    }
    std::vector<DWRITE_LINE_METRICS> lines(count);
    if (count > 0 && SUCCEEDED(layout->GetLineMetrics(lines.data(), count, &count))) {
        int64_t line_start = 0;
        for (UINT32 i = 0; i < count; ++i) {
            const DWRITE_LINE_METRICS& line = lines[i];
            const int64_t line_end = line_start + line.length;
            const bool last = i + 1 == count;
            if (caret < line_end || last) {
                if (!end) {
                    return line_start;
                }
                if (last) {
                    return length;
                }
                if (line.newlineLength > 0) {
                    return line_end - line.newlineLength;
                }
                // Soft wrap: line_end is also the next line's start and
                // would draw the caret there, so stop before the wrap point.
                if (line.trailingWhitespaceLength > 0) {
                    return line_end - line.trailingWhitespaceLength;
                }
                return std::max(line_start, PrevClusterBoundary(state, line_end));
            }
            line_start = line_end;
        }
    }

    // Fallback: logical line bounded by '\n'.
    const std::wstring text = state->document.PlainText();
    if (end) {
        const size_t newline = text.find(L'\n', static_cast<size_t>(caret));
        return newline == std::wstring::npos ? length : static_cast<int64_t>(newline);
    }
    if (caret == 0) {
        return 0;
    }
    const size_t newline = text.rfind(L'\n', static_cast<size_t>(caret - 1));
    return newline == std::wstring::npos ? 0 : static_cast<int64_t>(newline + 1);
}

int64_t HitTest(ControlState* state, float x, float y) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return state->selection.caret;
    }
    BOOL trailing = FALSE;
    BOOL inside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    const HRESULT hr = layout->HitTestPoint(
        x - state->padding_x_dip + state->scroll_x,
        y - state->padding_y_dip + state->scroll_y,
        &trailing,
        &inside,
        &metrics);
    if (FAILED(hr)) {
        return state->selection.caret;
    }
    // metrics.length is the whole cluster's code-unit length (>1 for a
    // multi-unit emoji) — a trailing hit must land past the whole cluster,
    // not one code unit into it.
    int64_t position = static_cast<int64_t>(metrics.textPosition) +
                       (trailing ? static_cast<int64_t>(metrics.length) : 0);
    return std::clamp<int64_t>(position, 0, static_cast<int64_t>(state->document.Length()));
}

// HitTest() for a mouse message, whose position is in physical pixels.
int64_t HitTestMouse(ControlState* state, LPARAM lparam) {
    const float scale = DipScale(state->hwnd);
    return HitTest(state, static_cast<float>(GET_X_LPARAM(lparam)) / scale,
                   static_cast<float>(GET_Y_LPARAM(lparam)) / scale);
}

// Single-line fields don't wrap — instead they scroll horizontally, mirroring
// EDIT's ES_AUTOHSCROLL. Called after every caret-affecting edit/navigation
// while single_line is set.
void EnsureCaretVisibleHorizontally(ControlState* state) {
    if (!state->single_line) {
        return;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return;
    }
    RECT rect = ClientRectDip(state->hwnd);
    const float visible_width =
        std::max(1.0f, static_cast<float>(rect.right - rect.left) - state->padding_x_dip * 2.0f);
    const UINT32 caret = static_cast<UINT32>(
        std::clamp<int64_t>(state->selection.caret, 0, static_cast<int64_t>(state->document.Length())));
    FLOAT x = 0.0f;
    FLOAT y = 0.0f;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (FAILED(layout->HitTestTextPosition(caret, FALSE, &x, &y, &metrics))) {
        return;
    }
    // Compare at physical-pixel granularity, not raw DIP floats: visible_width
    // comes from ClientRectDip's physical-to-DIP round-trip, which can land a
    // hair below the control's true (unrounded) content width even when the
    // caret is deliberately sitting right at the edge of a perfectly-fitting
    // box. A raw float compare treats that sub-pixel gap as a real overflow
    // and nudges scroll_x, which the branch above then immediately undoes on
    // the next call — see EnsureCaretVisibleVertically's identical fix for
    // the symptom this caused (visible flutter on every edit).
    const float scale = DipScale(state->hwnd);
    if (std::round((x - state->scroll_x) * scale) < 0.0f) {
        state->scroll_x = x;
    } else if (std::round((x - state->scroll_x) * scale) > std::round(visible_width * scale)) {
        state->scroll_x = x - visible_width;
    }
    state->scroll_x = std::max(0.0f, state->scroll_x);
}

// Multi-line counterpart to EnsureCaretVisibleHorizontally above — same
// "scroll just enough to bring the caret back into the visible area"
// approach, axis-swapped, and gated the opposite way (single-line fields
// scroll horizontally instead; this is a no-op for them). Called from the
// same caret-affecting sites as the horizontal version, since there was
// previously no mechanism at all keeping the caret in view vertically:
// state->scroll_y only ever moved via WM_MOUSEWHEEL/WM_VSCROLL/
// UpdateScrollInfo's clamp, none of which fire from typing or navigation.
void EnsureCaretVisibleVertically(ControlState* state) {
    if (state->single_line) {
        return;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return;
    }
    RECT rect = ClientRectDip(state->hwnd);
    const float visible_height =
        std::max(1.0f, static_cast<float>(rect.bottom - rect.top) - state->padding_y_dip * 2.0f);
    const int64_t doc_length = static_cast<int64_t>(state->document.Length());
    const UINT32 caret = static_cast<UINT32>(std::clamp<int64_t>(state->selection.caret, 0, doc_length));
    FLOAT x = 0.0f;
    FLOAT y = 0.0f;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (FAILED(layout->HitTestTextPosition(caret, FALSE, &x, &y, &metrics))) {
        return;
    }
    // Compare at physical-pixel granularity, not raw DIP floats: visible_height
    // comes from ClientRectDip's physical-to-DIP round-trip, which can land a
    // hair below metrics.height's true (unrounded) content height even when
    // the control was deliberately sized (see host_win32.cpp's
    // BetterTextArea::set_rect) to fit that exact content with no overflow.
    // A raw float compare treated that sub-pixel gap as real overflow and
    // nudged scroll_y up by a hair — which the branch above then immediately
    // snapped back to 0 on the very next call (y is 0 for a single visible
    // line), ping-ponging scroll_y between 0 and that hair on every edit and
    // visibly flickering the text 1 physical pixel up and down on every
    // keystroke (most noticeably on backspace, which runs this every call).
    const float scale = DipScale(state->hwnd);
    if (std::round((y - state->scroll_y) * scale) < 0.0f) {
        state->scroll_y = y;
    } else if (std::round((y + metrics.height - state->scroll_y) * scale) >
               std::round(visible_height * scale)) {
        state->scroll_y = y + metrics.height - visible_height;
    }
    // No upper clamp against LayoutHeight() here — mirrors
    // EnsureCaretVisibleHorizontally's identical scroll_x floor-only ending,
    // trusting the caret's own (now-corrected) position as the true scroll
    // target rather than re-deriving a ceiling from whole-document metrics.
    state->scroll_y = std::max(0.0f, state->scroll_y);
}

std::wstring SelectedText(ControlState* state) {
    const std::wstring text = state->document.PlainText();
    const int64_t start = SelectionStart(*state);
    const int64_t end = SelectionEnd(*state);
    if (start < 0 || end < start || static_cast<size_t>(end) > text.size()) {
        return {};
    }
    return text.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
}

void CopySelectionToClipboard(ControlState* state) {
    // A masked secret never leaves the field, as in a standard password edit.
    if (state->password_mode) {
        return;
    }
    const std::wstring selected = SelectedText(state);
    if (selected.empty() || !OpenClipboard(state->hwnd)) {
        return;
    }
    EmptyClipboard();
    const SIZE_T bytes = (selected.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory) {
        void* data = GlobalLock(memory);
        if (data) {
            memcpy(data, selected.c_str(), bytes);
            GlobalUnlock(memory);
            SetClipboardData(CF_UNICODETEXT, memory);
            memory = nullptr;
        }
    }
    if (memory) {
        GlobalFree(memory);
    }
    CloseClipboard();
}

void PasteClipboardText(ControlState* state) {
    if (state->read_only || !OpenClipboard(state->hwnd)) {
        return;
    }
    HGLOBAL memory = GetClipboardData(CF_UNICODETEXT);
    if (memory) {
        const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(memory));
        if (text) {
            BetterTextInsertText(state->hwnd, text);
            GlobalUnlock(memory);
        }
    }
    CloseClipboard();
}

void DeleteSelectionOrRange(ControlState* state, bool backward, bool word = false);

// Nothing selected, or a masked secret: nothing to cut.
void CutSelection(ControlState* state) {
    if (state->password_mode || SelectionStart(*state) == SelectionEnd(*state)) {
        return;
    }
    CopySelectionToClipboard(state);
    DeleteSelectionOrRange(state, false);
}

void DeleteSelectionOrRange(ControlState* state, bool backward, bool word) {
    if (state->read_only) {
        return;
    }
    int64_t start = SelectionStart(*state);
    int64_t end = SelectionEnd(*state);
    if (start == end) {
        if (backward) {
            if (start == 0) {
                return;
            }
            start = word ? PrevWordBoundary(state, start) : PrevClusterBoundary(state, start);
        } else {
            if (end >= static_cast<int64_t>(state->document.Length())) {
                return;
            }
            end = word ? NextWordBoundary(state, end) : NextClusterBoundary(state, end);
        }
    }
    state->PushUndo();
    state->ClearRedo();
    state->document.DeleteRange(static_cast<size_t>(start), static_cast<size_t>(end - start));
    state->selection = { start, start };
    state->ResetVerticalCaretX();
    EnsureCaretVisibleHorizontally(state);
    EnsureCaretVisibleVertically(state);
    // InvalidateBetterText (which sets content_dirty — see ControlState's
    // doc comment) must run before NotifyChanged: the latter synchronously
    // fires the host's notify_callback, which (see host_win32.cpp's
    // refresh_image()) captures immediately and skips Paint() entirely
    // unless content_dirty is already true. Every other mutation entry
    // point (BetterText.cpp's SetText/InsertText/etc.) already orders these
    // correctly; this was the one place that didn't, invisible before the
    // capture path existed since Windows' own WM_PAINT dispatch doesn't
    // care about call order — with it, the deletion above only became
    // visible on the *next* edit, once content_dirty had finally been set.
    InvalidateBetterText(state);
    NotifyChanged(state);
}

void MoveCaret(ControlState* state, int64_t caret, bool extend, bool keep_vertical_x = false) {
    caret = std::clamp<int64_t>(caret, 0, static_cast<int64_t>(state->document.Length()));
    if (extend) {
        state->selection.caret = caret;
    } else {
        state->selection = { caret, caret };
    }
    if (!keep_vertical_x) {
        state->ResetVerticalCaretX();
    }
    EnsureCaretVisibleHorizontally(state);
    EnsureCaretVisibleVertically(state);
    InvalidateBetterText(state);
}

int64_t PlainTextLineMove(ControlState* state, int direction) {
    const std::wstring text = state->document.PlainText();
    const int64_t length = static_cast<int64_t>(text.size());
    const int64_t caret = std::clamp<int64_t>(state->selection.caret, 0, length);

    auto line_start = [&](int64_t position) {
        if (position <= 0) {
            return int64_t{ 0 };
        }
        const size_t search_from = static_cast<size_t>(position - 1);
        const size_t newline = text.rfind(L'\n', search_from);
        return newline == std::wstring::npos ? int64_t{ 0 } : static_cast<int64_t>(newline + 1);
    };

    auto line_end = [&](int64_t start) {
        const size_t newline = text.find(L'\n', static_cast<size_t>(start));
        return newline == std::wstring::npos ? length : static_cast<int64_t>(newline);
    };

    const int64_t current_start = line_start(caret);
    const int64_t current_end = line_end(current_start);
    const int64_t column = caret - current_start;

    if (direction < 0) {
        if (current_start == 0) {
            return 0;
        }
        const int64_t target_start = line_start(current_start - 1);
        const int64_t target_end = line_end(target_start);
        return std::min(target_start + column, target_end);
    }

    if (current_end >= length) {
        return length;
    }
    const int64_t target_start = current_end + 1;
    const int64_t target_end = line_end(target_start);
    return std::min(target_start + column, target_end);
}

void MoveCaretVertically(ControlState* state, int direction, bool extend) {
    const int64_t length = static_cast<int64_t>(state->document.Length());
    if (length == 0) {
        MoveCaret(state, 0, extend, true);
        return;
    }

    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        MoveCaret(state, PlainTextLineMove(state, direction), extend);
        return;
    }

    const UINT32 caret = static_cast<UINT32>(std::clamp<int64_t>(state->selection.caret, 0, length));
    FLOAT caret_x = 0.0f;
    FLOAT caret_y = 0.0f;
    DWRITE_HIT_TEST_METRICS caret_metrics{};
    if (FAILED(layout->HitTestTextPosition(caret, FALSE, &caret_x, &caret_y, &caret_metrics)) ||
        caret_metrics.height <= 0.0f) {
        MoveCaret(state, PlainTextLineMove(state, direction), extend);
        return;
    }

    if (!state->vertical_caret_x_valid) {
        state->vertical_caret_x = caret_x;
        state->vertical_caret_x_valid = true;
    }

    const float target_y = direction < 0
        ? caret_metrics.top - 0.5f
        : caret_metrics.top + caret_metrics.height + 0.5f;

    DWRITE_TEXT_METRICS layout_metrics{};
    if (SUCCEEDED(layout->GetMetrics(&layout_metrics))) {
        if (target_y < 0.0f) {
            MoveCaret(state, 0, extend, true);
            return;
        }
        if (target_y >= layout_metrics.height) {
            MoveCaret(state, length, extend, true);
            return;
        }
    }

    BOOL trailing = FALSE;
    BOOL inside = FALSE;
    DWRITE_HIT_TEST_METRICS target_metrics{};
    if (FAILED(layout->HitTestPoint(state->vertical_caret_x, target_y, &trailing, &inside, &target_metrics))) {
        MoveCaret(state, PlainTextLineMove(state, direction), extend);
        return;
    }

    // See HitTest()'s identical fix — use the whole cluster length, not 1.
    const int64_t target = static_cast<int64_t>(target_metrics.textPosition) +
                           (trailing ? static_cast<int64_t>(target_metrics.length) : 0);
    MoveCaret(state, target, extend, true);
}

// Double-click: the word under `pos`, without the spaces after it.
void SelectWordAt(ControlState* state, int64_t pos) {
    const int64_t length = static_cast<int64_t>(state->document.Length());
    const int64_t start = PrevWordBoundary(state, std::min(pos + 1, length));
    int64_t end = NextWordBoundary(state, start);
    const std::wstring text = state->document.PlainText();
    while (end > start && end <= static_cast<int64_t>(text.size()) &&
           std::iswspace(text[static_cast<size_t>(end - 1)])) {
        --end;
    }
    state->selection = { start, end };
}

bool CtrlDown() {
    return (GetKeyState(VK_CONTROL) & 0x8000) != 0;
}

bool ShiftDown() {
    return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
}

LRESULT HandleKeyDown(ControlState* state, WPARAM key) {
    // AltGr arrives as Ctrl+Alt and types a character; it is not a shortcut.
    const bool ctrl = CtrlDown() && (GetKeyState(VK_MENU) & 0x8000) == 0;
    const bool shift = ShiftDown();
    if (ctrl) {
        switch (key) {
        case L'A':
            state->selection = { 0, static_cast<int64_t>(state->document.Length()) };
            state->ResetVerticalCaretX();
            InvalidateBetterText(state);
            return 0;
        case L'C':
            CopySelectionToClipboard(state);
            return 0;
        case L'V':
            PasteClipboardText(state);
            return 0;
        case L'X':
            CutSelection(state);
            return 0;
        case L'Z':
            BetterTextUndo(state->hwnd);
            return 0;
        case L'Y':
            BetterTextRedo(state->hwnd);
            return 0;
        default:
            break;
        }
    }

    switch (key) {
    case VK_INSERT:
        if (shift) {
            PasteClipboardText(state);
        } else if (ctrl) {
            CopySelectionToClipboard(state);
        }
        return 0;
    case VK_LEFT:
        MoveCaret(state, ctrl ? PrevWordBoundary(state, state->selection.caret)
                              : PrevClusterBoundary(state, state->selection.caret), shift);
        return 0;
    case VK_RIGHT:
        MoveCaret(state, ctrl ? NextWordBoundary(state, state->selection.caret)
                              : NextClusterBoundary(state, state->selection.caret), shift);
        return 0;
    case VK_UP:
        MoveCaretVertically(state, -1, shift);
        return 0;
    case VK_DOWN:
        MoveCaretVertically(state, 1, shift);
        return 0;
    case VK_HOME:
        MoveCaret(state, ctrl ? 0 : LineBoundary(state, false), shift);
        return 0;
    case VK_END:
        MoveCaret(state, ctrl ? static_cast<int64_t>(state->document.Length()) : LineBoundary(state, true), shift);
        return 0;
    case VK_BACK:
        DeleteSelectionOrRange(state, true, ctrl);
        return 0;
    case VK_DELETE:
        if (shift && !ctrl) {
            CutSelection(state);
            return 0;
        }
        DeleteSelectionOrRange(state, false, ctrl);
        return 0;
    default:
        return DefWindowProcW(state->hwnd, WM_KEYDOWN, key, 0);
    }
}

LRESULT HandleChar(ControlState* state, WPARAM ch) {
    if (state->read_only) {
        return 0;
    }
    // 0x7f is the WM_CHAR TranslateMessage emits for Ctrl+Backspace, which
    // HandleKeyDown already handled as a word delete.
    if (ch == L'\b' || ch == 0x1b || ch == 0x7f) {
        return 0;
    }

    if (ch == L'\r' && (state->single_line || (state->submit_on_enter && !ShiftDown()))) {
        NotifySubmit(state);
        return 0;
    }

    wchar_t buffer[3] = {};
    if (ch == L'\r') {
        buffer[0] = L'\n';
    } else if (ch == L'\t' || ch >= 0x20) {
        buffer[0] = static_cast<wchar_t>(ch);
    } else {
        return 0;
    }
    // Insert a surrogate pair at once, so one undo removes the character.
    if (IsHighSurrogate(buffer[0])) {
        state->pending_high_surrogate = buffer[0];
        return 0;
    }
    if (IsLowSurrogate(buffer[0]) && state->pending_high_surrogate) {
        buffer[1] = buffer[0];
        buffer[0] = state->pending_high_surrogate;
    }
    state->pending_high_surrogate = 0;
    BetterTextInsertText(state->hwnd, buffer);
    UpdateScrollInfo(state);
    EnsureCaretVisibleHorizontally(state);
    EnsureCaretVisibleVertically(state);
    // BetterTextInsertText's own NotifyChanged call (above) fires
    // synchronously and reentrantly triggers the host's refresh_image(),
    // which captures — and clears content_dirty — using scroll_x/scroll_y
    // as they stood *before* the Ensure*Visible calls just above got to
    // correct them for the character this keystroke just inserted. Mirrors
    // MoveCaret's identical trailing InvalidateBetterText: without it here,
    // the host's own post-DefSubclassProc recapture (see host_win32.cpp's
    // WM_CHAR handler) finds content_dirty already false and skips
    // repainting entirely, silently keeping the pre-correction frame on
    // screen until some unrelated later capture happens to catch up.
    InvalidateBetterText(state);
    return 0;
}

// Positions the (legacy, non-TSF) IME composition/candidate window at the
// caret so it doesn't default to the top-left of the window. Modern TSF IMEs
// mostly ignore this in favor of drawing their candidate UI near the caret
// they infer from our inline rendering, but this is still the documented
// mechanism and is respected by IMEs that fall back to the classic API.
void UpdateImeCompositionWindowPos(ControlState* state) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return;
    }
    size_t composition_start = 0;
    size_t composition_len = 0;
    ComposedDisplayText(state, &composition_start, &composition_len);
    const UINT32 caret = static_cast<UINT32>(
        composition_start +
        static_cast<size_t>(std::clamp<int32_t>(state->ime_composition_cursor, 0,
                                                 static_cast<int32_t>(composition_len))));
    FLOAT x = 0.0f;
    FLOAT y = 0.0f;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (FAILED(layout->HitTestTextPosition(caret, FALSE, &x, &y, &metrics))) {
        return;
    }

    HIMC context = ImmGetContext(state->hwnd);
    if (!context) {
        return;
    }
    COMPOSITIONFORM form{};
    form.dwStyle = CFS_POINT;
    // Client pixels; the layout works in DIPs.
    const float scale = DipScale(state->hwnd);
    form.ptCurrentPos.x = static_cast<LONG>((state->padding_x_dip - state->scroll_x + x) * scale);
    form.ptCurrentPos.y = static_cast<LONG>((state->padding_y_dip - state->scroll_y + y) * scale);
    ImmSetCompositionWindow(context, &form);
    ImmReleaseContext(state->hwnd, context);
}

LRESULT HandleImeComposition(ControlState* state, LPARAM lparam) {
    HIMC context = ImmGetContext(state->hwnd);
    if (!context) {
        return 0;
    }

    if (lparam & GCS_COMPSTR) {
        const LONG bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
        std::wstring composition(static_cast<size_t>(std::max<LONG>(0, bytes)) / sizeof(wchar_t), L'\0');
        if (bytes > 0) {
            ImmGetCompositionStringW(context, GCS_COMPSTR, composition.data(), bytes);
        }
        state->ime_composing = true;
        state->ime_composition = std::move(composition);
        // Per ImmGetCompositionString docs, GCS_CURSORPOS returns the cursor
        // index directly (in WCHARs) rather than writing through a buffer.
        state->ime_composition_cursor = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
        InvalidateBetterText(state);
    }

    if (!state->read_only && (lparam & GCS_RESULTSTR)) {
        const LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
        if (bytes > 0) {
            std::wstring text(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
            ImmGetCompositionStringW(context, GCS_RESULTSTR, text.data(), bytes);
            BetterTextInsertText(state->hwnd, text.c_str());
        }
        state->ime_composition.clear();
        state->ime_composition_cursor = 0;
    }

    ImmReleaseContext(state->hwnd, context);
    if (lparam & GCS_COMPSTR) {
        UpdateImeCompositionWindowPos(state);
    }
    return 0;
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    ControlState* state = GetState(hwnd);

    switch (message) {
    case WM_NCCREATE: {
        auto* created = new ControlState();
        created->hwnd = hwnd;
        created->default_style = SystemDefaultTextStyle(hwnd);
        created->document.SetDefaultStyle(created->default_style);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
        return TRUE;
    }
    case WM_NCDESTROY:
        delete state;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateBetterText(state);
        return 0;
    case WM_SIZE:
        if (state && (state->swap_chain || state->offscreen_target)) {
            const UINT width = LOWORD(lparam);
            const UINT height = HIWORD(lparam);
            ResizeRenderTarget(state, width, height);
        }
        if (state) {
            state->ResetVerticalCaretX();
            UpdateScrollInfo(state);
        }
        return 0;
    case WM_PAINT:
        if (state) {
            Paint(state);
            UpdateScrollInfo(state);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_KEYDOWN:
        return state ? HandleKeyDown(state, wparam) : 0;
    case WM_CHAR:
        return state ? HandleChar(state, wparam) : 0;
    case WM_PASTE:
        if (state) {
            PasteClipboardText(state);
        }
        return 0;
    case WM_COPY:
        if (state) {
            CopySelectionToClipboard(state);
        }
        return 0;
    case WM_CUT:
        if (state && !state->read_only) {
            CutSelection(state);
        }
        return 0;
    case WM_SYSCHAR:
        if (state && CtrlDown()) {
            return HandleChar(state, wparam);
        }
        return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_IME_STARTCOMPOSITION:
        if (state) {
            state->ime_composing = true;
            state->ime_composition.clear();
            state->ime_composition_cursor = 0;
            UpdateImeCompositionWindowPos(state);
            InvalidateBetterText(state);
        }
        // Handled entirely ourselves (composition string is rendered inline
        // via D2D in Paint()) — do not let Windows draw its own default
        // composition overlay on top.
        return 0;
    case WM_IME_ENDCOMPOSITION:
        if (state) {
            state->ime_composing = false;
            state->ime_composition.clear();
            state->ime_composition_cursor = 0;
            InvalidateBetterText(state);
        }
        return 0;
    case WM_IME_COMPOSITION:
        return state ? HandleImeComposition(state, lparam) : 0;
    case WM_LBUTTONDOWN:
        if (state) {
            SetFocus(hwnd);
            SetCapture(hwnd);
            state->dragging = true;
            const int64_t pos = HitTestMouse(state, lparam);
            const LONG now = GetMessageTime();
            const bool twice = pos == state->last_click_pos &&
                               static_cast<UINT>(now - state->last_click_time) <= GetDoubleClickTime();
            state->last_click_time = now;
            state->last_click_pos = twice ? -1 : pos;
            if (ShiftDown()) {
                state->selection.caret = pos;
            } else if (twice) {
                SelectWordAt(state, pos);
                state->dragging = false;
            } else {
                state->selection = { pos, pos };
            }
            state->ResetVerticalCaretX();
            EnsureCaretVisibleHorizontally(state);
            EnsureCaretVisibleVertically(state);
            InvalidateBetterText(state);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (state && state->dragging && (wparam & MK_LBUTTON)) {
            const int64_t pos = HitTestMouse(state, lparam);
            state->selection.caret = pos;
            state->ResetVerticalCaretX();
            EnsureCaretVisibleHorizontally(state);
            EnsureCaretVisibleVertically(state);
            InvalidateBetterText(state);
        }
        return 0;
    case WM_LBUTTONUP:
        if (state) {
            state->dragging = false;
            ReleaseCapture();
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (state) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            state->scroll_y -= static_cast<float>(delta) / WHEEL_DELTA * 48.0f;
            UpdateScrollInfo(state);
            InvalidateBetterText(state);
        }
        return 0;
    case WM_VSCROLL:
        if (state) {
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &info);
            int pos = info.nPos;
            switch (LOWORD(wparam)) {
            case SB_LINEUP: pos -= 24; break;
            case SB_LINEDOWN: pos += 24; break;
            case SB_PAGEUP: pos -= static_cast<int>(info.nPage); break;
            case SB_PAGEDOWN: pos += static_cast<int>(info.nPage); break;
            case SB_THUMBTRACK: pos = info.nTrackPos; break;
            default: break;
            }
            state->scroll_y = static_cast<float>(std::clamp(pos, info.nMin, info.nMax));
            UpdateScrollInfo(state);
            InvalidateBetterText(state);
        }
        return 0;
    case WM_GETTEXT: {
        if (!state) {
            return 0;
        }
        int copied = 0;
        CopyStringToBuffer(state->document.PlainText(), reinterpret_cast<wchar_t*>(lparam), static_cast<int>(wparam), &copied);
        return copied;
    }
    case WM_GETTEXTLENGTH:
        return state ? state->document.PlainText().size() : 0;
    case WM_SETTEXT:
        return BetterTextSetText(hwnd, reinterpret_cast<const wchar_t*>(lparam));
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

} // namespace

ControlState* GetState(HWND hwnd) {
    return hwnd ? reinterpret_cast<ControlState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)) : nullptr;
}

BOOL RegisterBetterTextControl(HINSTANCE instance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowProc;
    wc.cbWndExtra = 0;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.lpszClassName = BETTERTEXT_CLASS_NAME;

    ATOM atom = RegisterClassExW(&wc);
    if (atom) {
        return TRUE;
    }
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS ? TRUE : FALSE;
}

void ResetRenderResources(ControlState* state) {
    if (!state) {
        return;
    }
    // Everything that follows gets torn down and lazily recreated by the
    // next EnsureRenderTarget() call — force a real repaint next capture
    // rather than trusting content_dirty's skip path against resources
    // that no longer exist.
    state->content_dirty = true;
    if (state->device_context) {
        state->device_context->SetTarget(nullptr);
    }
    state->target_bitmap.Reset();
    state->resolved_images.clear(); // bound to the old device
    state->caret_brush.Reset();
    state->selection_brush.Reset();
    state->foreground_brush.Reset();
    state->placeholder_brush.Reset();
    state->scrollbar_brush.Reset();
    state->device_context4.Reset();
    state->device_context.Reset();
    state->d2d_device.Reset();
    state->swap_chain.Reset();
    state->offscreen_target.Reset();
    state->dxgi_device.Reset();
    state->d3d_device.Reset();
    // The readback pipeline's staging texture and device are torn down
    // together with the rest of the D3D device above — leaving
    // readback_pending set would let ReadCaptureBGRA's guard (which only
    // checks readback_staging/readback_pending) fall through to a null
    // d3d_device on the next call.
    state->readback_staging.Reset();
    state->readback_staging_width = 0;
    state->readback_staging_height = 0;
    state->readback_pending = false;
}

void NotifyChanged(ControlState* state) {
    if (state && state->notify_callback) {
        state->notify_callback(state->hwnd, BetterTextEvent_Changed, state->notify_user_data);
    }
}

void NotifySubmit(ControlState* state) {
    if (state && state->notify_callback) {
        state->notify_callback(state->hwnd, BetterTextEvent_Submit, state->notify_user_data);
    }
}

float ComputeContentHeight(ControlState* state) {
    return state ? LayoutHeight(state) : 0.0f;
}

// See BetterTextScrollBy's doc comment in BetterText.h for why this exists
// (a host forwarding a wheel gesture the control never received as a real
// WM_MOUSEWHEEL). Mirrors the WM_MOUSEWHEEL case's own scroll_y update +
// clamp + repaint (BetterTextControl.cpp's WndProc, "case WM_MOUSEWHEEL"),
// just parametrized by an externally-supplied delta instead of one derived
// from WHEEL_DELTA, and with the opposite sign (see the public doc comment).
void ScrollBy(ControlState* state, float delta_dip) {
    if (!state || state->single_line) {
        return;
    }
    state->scroll_y += delta_dip;
    UpdateScrollInfo(state);
    InvalidateBetterText(state);
}

bool GetCaretRect(ControlState* state, RECT* out) {
    if (!state || !out) {
        return false;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(CreateLayout(state, layout.GetAddressOf())) || !layout) {
        return false;
    }
    const UINT32 caret = static_cast<UINT32>(
        std::clamp<int64_t>(state->selection.caret, 0, static_cast<int64_t>(state->document.Length())));
    FLOAT x = 0.0f;
    FLOAT y = 0.0f;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (FAILED(layout->HitTestTextPosition(caret, FALSE, &x, &y, &metrics))) {
        return false;
    }
    const float left = state->padding_x_dip - state->scroll_x + x;
    const float top = state->padding_y_dip - state->scroll_y + y;
    out->left = static_cast<LONG>(left);
    out->top = static_cast<LONG>(top);
    out->right = static_cast<LONG>(left + 1.0f);
    out->bottom = static_cast<LONG>(top + metrics.height);
    return true;
}

// Reads the control's current rendering straight off its DXGI swap chain's
// back buffer — added for hosts that want to draw the control's content
// themselves (e.g. compositing it into their own canvas instead of relying
// on this control's own on-screen presentation) without needing any
// visibility trick on the control's HWND, since this bypasses window
// compositing entirely and reads GPU pixels directly.
//
// Split into Request (submit) + Read (fetch) rather than one call that does
// both — see BetterText.h's BetterTextRequestCaptureBGRA/
// BetterTextReadCaptureBGRA doc comments for the full rationale (letting a
// caller learn the buffer size from Request before allocating it, not
// avoiding a stall — Read blocks, deliberately, see its own doc comment).
//
// RequestCaptureBGRA calls Paint(state) directly (when state->content_dirty
// — see ControlState's doc comment) rather than InvalidateRect+
// UpdateWindow: a host hiding this control's HWND from on-screen
// compositing (e.g. via SetWindowRgn with an empty region, so the OS has
// nothing left to composite) can leave the normal WM_PAINT/invalid-region
// dispatch unreliable — observed in practice as stale and/or wrong-size
// captures. Paint() itself calls EnsureRenderTarget(), including on the
// very first call before any render target exists, so calling it directly
// here sidesteps that dependency entirely. BeginPaint/EndPaint outside a
// real WM_PAINT is not the textbook pattern, but harmless here: Paint()
// ignores the PAINTSTRUCT's rcPaint, and if a real WM_PAINT was also about
// to fire for this control, it simply repeats the same redraw a second
// time (a no-op once content_dirty is already false from this call).
bool RequestCaptureBGRA(ControlState* state, int* out_width, int* out_height) {
    if (!state || !state->hwnd) {
        return false;
    }
    if (state->content_dirty || (!state->swap_chain && !state->offscreen_target)) {
        Paint(state);
        state->content_dirty = false;
    }
    if (!state->d3d_device || (!state->swap_chain && !state->offscreen_target)) {
        return false;
    }

    // Exactly one of swap_chain/offscreen_target exists at a time, chosen
    // by present_enabled — see ControlState's doc comments on both. The
    // swap-chain path needs GetBuffer() to name the specific back-buffer
    // texture; offscreen_target already *is* that texture, no equivalent
    // step needed.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
    if (state->present_enabled) {
        if (FAILED(state->swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                                reinterpret_cast<void**>(source.GetAddressOf())))) {
            return false;
        }
    } else {
        source = state->offscreen_target;
    }
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    if (out_width) *out_width = static_cast<int>(desc.Width);
    if (out_height) *out_height = static_cast<int>(desc.Height);

    // (Re)create the persistent staging texture only when the source
    // texture's size actually changed, instead of allocating fresh on
    // every capture.
    if (!state->readback_staging || state->readback_staging_width != desc.Width ||
        state->readback_staging_height != desc.Height) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        state->readback_staging.Reset();
        if (FAILED(state->d3d_device->CreateTexture2D(&staging_desc, nullptr,
                                                        state->readback_staging.GetAddressOf()))) {
            return false;
        }
        state->readback_staging_width = desc.Width;
        state->readback_staging_height = desc.Height;
    }

    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    state->d3d_device->GetImmediateContext(ctx.GetAddressOf());
    ctx->CopyResource(state->readback_staging.Get(), source.Get());
    // Kick the GPU to actually start on the copy now rather than leaving it
    // queued — ReadCaptureBGRA's Map() below blocks until this specific
    // copy completes, so there's no reason to defer submission the way an
    // async, non-blocking reader would want to.
    ctx->Flush();
    state->readback_pending = true;
    return true;
}

// Blocks the calling thread until the CopyResource submitted by
// RequestCaptureBGRA completes — deliberately, not an oversight. This
// control's render target is a single text field's worth of pixels; on any
// hardware that's a sub-millisecond copy, so paying for a blocking Map()
// once, right after drawing, is simpler and strictly more correct than the
// non-blocking-Map-plus-retry-loop this used to be: that design avoided a
// stall that isn't actually a problem at this size, at the cost of the
// caller (see host_win32.cpp's refresh_image()) needing a bounded retry
// budget that could run out with nothing left to retry it — observed as
// text staying visibly stale for multiple keystrokes, or indefinitely
// during a rapid key-repeat flood (WM_TIMER, which drove those retries, is
// only delivered once the message queue goes idle).
bool ReadCaptureBGRA(ControlState* state, uint8_t* buffer, int buffer_size, int* out_width, int* out_height) {
    if (!state || !state->readback_staging || !state->readback_pending || !state->d3d_device) {
        return false;
    }
    if (out_width) *out_width = static_cast<int>(state->readback_staging_width);
    if (out_height) *out_height = static_cast<int>(state->readback_staging_height);
    if (!buffer) {
        return false; // caller error — width/height come from RequestCaptureBGRA, not here
    }
    const int needed = static_cast<int>(state->readback_staging_width) *
                        static_cast<int>(state->readback_staging_height) * 4;
    if (buffer_size < needed) {
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    state->d3d_device->GetImmediateContext(ctx.GetAddressOf());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = ctx->Map(state->readback_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
        state->readback_pending = false;
        return false;
    }

    // Real per-pixel alpha only when target_bitmap ended up PREMULTIPLIED
    // (see CreateTargetBitmap) — with the IGNORE fallback, D2D gives no
    // guarantee about what ends up in the alpha byte, so force opaque
    // exactly as before rather than exposing meaningless bits as if they
    // were real coverage data. Output is BGRA with the alpha channel
    // already premultiplied into RGB when real, matching
    // GUID_WICPixelFormat32bppPBGRA's expected input — see
    // d2d::make_image_from_bgra's opaque=false path on the Tesseract side.
    const bool real_alpha = state->target_alpha_premultiplied;
    const uint8_t* src_base = static_cast<const uint8_t*>(mapped.pData);
    for (UINT y = 0; y < state->readback_staging_height; ++y) {
        const uint8_t* srow = src_base + static_cast<size_t>(y) * mapped.RowPitch;
        uint8_t* drow = buffer + static_cast<size_t>(y) * state->readback_staging_width * 4;
        for (UINT x = 0; x < state->readback_staging_width; ++x) {
            drow[x * 4 + 0] = srow[x * 4 + 0]; // B
            drow[x * 4 + 1] = srow[x * 4 + 1]; // G
            drow[x * 4 + 2] = srow[x * 4 + 2]; // R
            drow[x * 4 + 3] = real_alpha ? srow[x * 4 + 3] : 0xFF; // A
        }
    }
    ctx->Unmap(state->readback_staging.Get(), 0);
    state->readback_pending = false;
    return true;
}

void StoreResolvedImage(ControlState* state, const wchar_t* uri, IWICBitmapSource* bitmap) {
    if (!state || !uri || !bitmap || FAILED(EnsureFactories(state))) {
        return;
    }
    state->resolved_sources[uri] = bitmap;
    if (!state->device_context) {
        return; // built from the source at the next paint
    }
    if (!state->wic_factory) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(state->wic_factory.GetAddressOf()));
    }
    if (!state->wic_factory) {
        return;
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(state->wic_factory->CreateFormatConverter(converter.GetAddressOf()))) {
        return;
    }
    if (FAILED(converter->Initialize(bitmap, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                      nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return;
    }

    Microsoft::WRL::ComPtr<ID2D1Bitmap> d2d_bitmap;
    if (FAILED(state->device_context->CreateBitmapFromWicBitmap(converter.Get(), nullptr,
                                                                  d2d_bitmap.GetAddressOf()))) {
        return;
    }
    state->resolved_images[uri] = std::move(d2d_bitmap);
}

} // namespace bettertext
