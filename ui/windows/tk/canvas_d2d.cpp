#include "canvas_d2d.h"
#include "host_win32.h"
#include "pill.h"
#include "app/jxl_decode.h"
#include "tk/image_sniff.h"

#include "tesseract/win32/windows_enable.h"
#include <BetterText/BetterText.h> // includes <windows.h> itself
#include "tesseract/win32/windows_disable.h"
#include "tesseract/win32/windows_enable.h"
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <dxgi1_4.h>
#include <dwrite_2.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "tesseract/win32/windows_disable.h"

// Matches IDR_EMOJI_FONT in ui/windows/src/resource.h
static constexpr int kEmojiFontResourceId = 201;

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace tk::d2d
{

// Points added on top of the Windows system UI font size. The Win32 system
// font (lfMessageFont) is Segoe UI 9pt — the classic desktop default used by
// Explorer, dialogs and menus. That reads small next to modern chat clients,
// whose body text sits around 11pt (WinUI body is ~10.5pt; Electron apps such
// as Slack/Discord/VS Code default to ~14-15px ≈ 10.5-11pt). This offset nudges
// Tesseract into that range. Because every font role is an additive offset from
// the body base (see font_role_pt), bumping the base scales the whole UI.
// Set to 0 to track the system font exactly.
static constexpr int kBodyFontPtOffset = 2;

// Returns the body font size in pt: the Windows system font from
// SPI_GETNONCLIENTMETRICS (which reflects Accessibility → Text size) plus
// kBodyFontPtOffset. Cached on first call.
static std::optional<Color> g_link_color;

void set_link_color(std::optional<Color> c)
{
    g_link_color = c;
}

int win32_system_base_pt()
{
    static int base = []() -> int
    {
        NONCLIENTMETRICSW ncm{};
        ncm.cbSize = sizeof(ncm);
        if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        {
            return 9;
        }
        int h = ncm.lfMessageFont.lfHeight;
        if (h == 0)
        {
            return 9;
        }
        // lfHeight is in device pixels at the system DPI. Dividing by 96
        // instead of the real DPI double-counts the scale on HiDPI displays.
        HDC screen = GetDC(nullptr);
        const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
        if (screen)
        {
            ReleaseDC(nullptr, screen);
        }
        int pt = MulDiv(std::abs(h), 72, dpi);
        return pt > 0 ? pt : 9;
    }();
    return base + kBodyFontPtOffset;
}

namespace
{

// ── Small helpers ─────────────────────────────────────────────────────────

inline D2D1_COLOR_F to_d2d(Color c)
{
    return D2D1::ColorF(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
}

inline D2D1_RECT_F to_d2d(Rect r)
{
    return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
}

inline D2D1_POINT_2F to_d2d(Point p)
{
    return D2D1::Point2F(p.x, p.y);
}

// Bounding-box union of two rects — used to grow a repaint region rather
// than track exact per-rect regions (see Surface::Impl::Backlog).
Rect union_rect(const Rect& a, const Rect& b)
{
    if (a.empty())
    {
        return b;
    }
    if (b.empty())
    {
        return a;
    }
    const float x0 = std::min(a.x, b.x);
    const float y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.right(), b.right());
    const float y1 = std::max(a.bottom(), b.bottom());
    return {x0, y0, x1 - x0, y1 - y0};
}

// Carries the failing HRESULT alongside the message so callers that need to
// distinguish device-removed from any other D2D/DXGI failure (see
// is_device_lost_hr() and Surface::Impl::ensure_target()) don't have to
// re-derive it from the exception text.
struct HrError : std::runtime_error
{
    HRESULT hr;
    HrError(HRESULT h, const char* what)
        : std::runtime_error(std::string("d2d: ") + what + " failed"), hr(h)
    {
    }
};

void check(HRESULT hr, const char* what)
{
    if (FAILED(hr))
    {
        throw HrError(hr, what);
    }
}

// True for the HRESULTs that mean "the GPU/driver is gone", as opposed to a
// genuine programming or resource error — the only case ensure_target()
// retries by recreating the D3D device rather than propagating.
bool is_device_lost_hr(HRESULT hr)
{
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
           hr == DXGI_ERROR_DEVICE_HUNG;
}

std::wstring utf8_to_wide(std::string_view s)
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

// Extract the first 1–2 grapheme starts for an initials disc. UTF-8 aware
// at the byte level: a new character begins on any byte that is not a
// continuation byte (0b10xxxxxx). Two-letter initials are picked from
// the first word + the first letter of the next word; otherwise one
// letter from the first word.
// The word-split policy is shared (tk::initials_of); apply Win32's
// locale-aware uppercasing (towupper) to the result before drawing.
std::wstring initials_upper(std::string_view name, AvatarText text)
{
    std::wstring out =
        utf8_to_wide(text == AvatarText::Literal ? std::string(name) : initials_of(name));
    for (wchar_t& ch : out)
    {
        ch = static_cast<wchar_t>(towupper(ch));
    }
    return out;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  Font roles → DWrite text format
// ─────────────────────────────────────────────────────────────────────────
//
// Sizes follow client/include/tesseract/visual.h. Weight follows the
// "semibold for emphasis" rule in docs/UI-PARITY.md. The family is the
// modern Segoe UI Variable face on Win11; older systems fall back to
// "Segoe UI" via the system font fallback chain that DWrite already
// applies when the requested family is unavailable.

// The fixed-pitch family: the user's, else Cascadia Code.
static std::wstring mono_family_name()
{
    const std::string_view user = font_mono_family();
    return user.empty() ? std::wstring(L"Cascadia Code") : utf8_to_wide(user);
}

struct FontDesc
{
    std::wstring family;
    float size_pt;
    DWRITE_FONT_WEIGHT weight;
};

static FontDesc desc_for(FontRole r)
{
    const float pt = static_cast<float>(font_role_pt(r, win32_system_base_pt()));
    const DWRITE_FONT_WEIGHT weight =
        font_role_is_semibold(r) ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
    // A user family (font_config.h) replaces the Segoe optical-size pair;
    // otherwise Title uses the Display optical face and all other roles Text.
    const std::string_view user = font_role_family(r);
    std::wstring family = !user.empty()            ? utf8_to_wide(user)
                          : (r == FontRole::Title) ? L"Segoe UI Variable Display"
                                                   : L"Segoe UI Variable Text";
    return {std::move(family), pt, weight};
}

// ─────────────────────────────────────────────────────────────────────────
//  Backend::Impl — D2D + DWrite + WIC singletons
// ─────────────────────────────────────────────────────────────────────────

struct Backend::Impl
{
    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IDWriteFactory2> dwrite;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteFontFallback> font_fallback;
    ComPtr<IDWriteFontFileLoader> mem_font_loader;       // keeps Twemoji alive
    ComPtr<IDWriteFontFace> noto_emoji_face;             // Noto Color Emoji IDWriteFontFace
    ComPtr<IDWriteFontCollection> noto_emoji_collection; // same font, as a collection
    bool com_initialised_here = false;

    ComPtr<ID3D11Device> d3d;
    ComPtr<IDXGIDevice1> dxgi_dev;
    ComPtr<ID2D1Device> d2d_dev;
    // Composition device backing every Surface's DirectComposition visual
    // (see Surface::Impl::create_swap_chain_and_target()) — lets DWM
    // composite each swap chain's actual current buffer directly instead of
    // stretching a cached redirection bitmap during an interactive resize.
    // Recreated alongside d3d/dxgi_dev/d2d_dev on device loss.
    ComPtr<IDCompositionDevice> dcomp_device;
    // Bumped every time create_d3d_device() runs (fresh startup, or a
    // device-loss recovery). Each Surface remembers the generation its own
    // dcomp_target/dcomp_visual were built against (Surface::Impl::
    // dcomp_generation) and rebuilds both — not just the swap chain — when
    // it no longer matches, since a target/visual created against a since-
    // destroyed IDCompositionDevice is itself orphaned.
    int device_generation = 0;
    bool device_lost_ = false;

    std::unordered_map<int, ComPtr<IDWriteTextFormat>> text_formats;
    std::uint64_t text_format_generation = 0;
    // Same roles, forced onto the fixed-pitch family for TextStyle::monospace
    // (the IRC message layout) — mirrors the per-span `code` face swap.
    std::unordered_map<int, ComPtr<IDWriteTextFormat>> mono_text_formats;

    void create_d3d_device()
    {
        d2d_dev.Reset();
        dxgi_dev.Reset();
        d3d.Reset();
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, d3d.GetAddressOf(), nullptr, nullptr);
        if (FAILED(hr))
        {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                   d3d.GetAddressOf(), nullptr, nullptr);
            check(hr, "D3D11CreateDevice");
        }
        check(d3d->QueryInterface(IID_PPV_ARGS(dxgi_dev.GetAddressOf())), "QI IDXGIDevice1");
        check(d2d->CreateDevice(dxgi_dev.Get(), d2d_dev.GetAddressOf()),
              "ID2D1Factory1::CreateDevice");
        dcomp_device.Reset();
        check(DCompositionCreateDevice2(dxgi_dev.Get(), IID_PPV_ARGS(dcomp_device.GetAddressOf())),
              "DCompositionCreateDevice2");
        ++device_generation;
        device_lost_ = false;
    }

    IDWriteTextFormat* text_format_for(FontRole role, bool monospace = false)
    {
        // Cached formats are keyed by role only, so drop them all when the
        // user's font config moves.
        if (text_format_generation != font_config_generation())
        {
            text_formats.clear();
            mono_text_formats.clear();
            text_format_generation = font_config_generation();
        }
        auto& cache = monospace ? mono_text_formats : text_formats;
        auto it = cache.find(static_cast<int>(role));
        if (it != cache.end())
        {
            return it->second.Get();
        }

        FontDesc fd = desc_for(role);
        ComPtr<IDWriteTextFormat> tf;
        // 1 pt = 1/72 inch; DWrite measures size in DIPs (1 DIP = 1/96 inch),
        // so multiply by 96/72 = 4/3 to convert.
        float size_dip = fd.size_pt * (96.0f / 72.0f);
        HRESULT hr = dwrite->CreateTextFormat(
            monospace ? mono_family_name().c_str() : fd.family.c_str(), nullptr, fd.weight,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size_dip, L"", tf.GetAddressOf());
        check(hr, "CreateTextFormat");
        cache.emplace(static_cast<int>(role), tf);
        return tf.Get();
    }
};

// Loads the Noto Color Emoji TTF from the embedded RCDATA resource and builds
// an IDWriteFontFallback that maps all major Unicode emoji blocks to Noto Color
// Emoji, then chains the system fallback for everything else.
// Returns nullptr (and leaves mem_loader_out untouched) on any failure — the
// caller then keeps using the system-only fallback.
static ComPtr<IDWriteFontFallback>
build_emoji_fallback(ComPtr<IDWriteFactory2>& dwrite, ComPtr<IDWriteFontFallback> system_fallback,
                     ComPtr<IDWriteFontFileLoader>& mem_loader_out,
                     ComPtr<IDWriteFontFace>& face_out,
                     ComPtr<IDWriteFontCollection>& collection_out)
{
    // 1. Read font bytes from the embedded RCDATA resource.
    HMODULE hmod = GetModuleHandleW(nullptr);
    HRSRC hrsrc = FindResourceW(hmod, MAKEINTRESOURCEW(kEmojiFontResourceId), RT_RCDATA);
    if (!hrsrc)
    {
        return nullptr;
    }
    HGLOBAL hglob = LoadResource(hmod, hrsrc);
    if (!hglob)
    {
        return nullptr;
    }
    const void* data = LockResource(hglob);
    DWORD size = SizeofResource(hmod, hrsrc);
    if (!data || !size)
    {
        return nullptr;
    }

    // 2. QI to IDWriteFactory5 (Win10 1709+) for CreateInMemoryFontFileLoader.
    //    Falls back to system-only fallback on older builds.
    ComPtr<IDWriteFactory5> dwrite5;
    if (FAILED(dwrite.As(&dwrite5)))
    {
        return nullptr;
    }

    // 3. Register an in-memory font file loader and create a file reference.
    ComPtr<IDWriteInMemoryFontFileLoader> mem_loader;
    if (FAILED(dwrite5->CreateInMemoryFontFileLoader(&mem_loader)))
    {
        return nullptr;
    }
    if (FAILED(dwrite5->RegisterFontFileLoader(mem_loader.Get())))
    {
        return nullptr;
    }

    ComPtr<IDWriteFontFile> font_file;
    if (FAILED(mem_loader->CreateInMemoryFontFileReference(dwrite5.Get(), data, size, nullptr,
                                                           &font_file)))
    {
        return nullptr;
    }

    // 4. Build a font set containing just Twemoji, then a font collection.
    //    IDWriteFactory5 inherits IDWriteFactory3, so we use it directly.
    ComPtr<IDWriteFontFaceReference> face_ref;
    if (FAILED(dwrite5->CreateFontFaceReference(font_file.Get(), 0, DWRITE_FONT_SIMULATIONS_NONE,
                                                &face_ref)))
    {
        return nullptr;
    }

    ComPtr<IDWriteFontSetBuilder> set_builder;
    if (FAILED(dwrite5->CreateFontSetBuilder(&set_builder)))
    {
        return nullptr;
    }
    if (FAILED(set_builder->AddFontFaceReference(face_ref.Get())))
    {
        return nullptr;
    }

    ComPtr<IDWriteFontSet> font_set;
    if (FAILED(set_builder->CreateFontSet(&font_set)))
    {
        return nullptr;
    }

    ComPtr<IDWriteFontCollection1> emoji_coll;
    if (FAILED(dwrite5->CreateFontCollectionFromFontSet(font_set.Get(), &emoji_coll)))
    {
        return nullptr;
    }
    // Expose the collection itself for callers that need one directly (e.g.
    // BetterText's IBetterTextFontProvider) rather than a single face/the
    // merged fallback built below — set as early as possible, same
    // non-fatal-from-here-on reasoning as face_out just below.
    collection_out = emoji_coll.Get();

    // Extract an IDWriteFontFace so the windowless RichEdit host can supply it
    // via IProvideFontInfo::GetFontFace to route emoji text runs to Noto Color
    // Emoji instead of the system Segoe UI Emoji.  Non-fatal: if this fails,
    // face_out is left null and the fallback still works for canvas rendering.
    {
        ComPtr<IDWriteFontFamily1> emoji_family;
        if (SUCCEEDED(emoji_coll->GetFontFamily(0, &emoji_family)))
        {
            ComPtr<IDWriteFont> emoji_font;
            if (SUCCEEDED(emoji_family->GetFirstMatchingFont(
                    DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STRETCH_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, &emoji_font)))
            {
                emoji_font->CreateFontFace(&face_out);
            }
        }
    }

    // 5. Build a fallback: all emoji blocks → Noto Color Emoji, everything else → system.
    // DWrite falls through to the next mapping for any codepoint Noto lacks.
    static const DWRITE_UNICODE_RANGE kEmojiRanges[] = {
        // Scattered BMP emoji (©, ®, ™, arrows, clocks, symbols, dingbats …)
        {0x00A9, 0x00A9}, // ©
        {0x00AE, 0x00AE}, // ®
        {0x203C, 0x203C}, // ‼
        {0x2049, 0x2049}, // ⁉
        {0x20E3, 0x20E3}, // ⃣ combining enclosing keycap
        {0x2122, 0x2122}, // ™
        {0x2139, 0x2139}, // ℹ
        {0x2194, 0x21AA}, // various arrows
        {0x231A, 0x231B}, // watch, hourglass
        {0x23CF, 0x23CF}, // eject
        {0x23E9, 0x23F3}, // rewind / fast-forward / clocks
        {0x23F8, 0x23FA}, // pause / stop / record
        {0x24C2, 0x24C2}, // Ⓜ
        {0x25AA, 0x25AB}, // small black/white squares
        {0x25B6, 0x25B6}, // ▶ play
        {0x25C0, 0x25C0}, // ◀ reverse
        {0x25FB, 0x25FE}, // medium squares
        {0x2600, 0x2604}, // sun, cloud, etc.
        {0x260E, 0x260E}, // ☎
        {0x2611, 0x2611}, // ☑
        {0x2614, 0x2615}, // umbrella, hot beverage
        {0x2618, 0x2618}, // shamrock
        {0x261D, 0x261D}, // index pointing up
        {0x2620, 0x2620}, // skull and crossbones
        {0x2622, 0x2623}, // radioactive, biohazard
        {0x2626, 0x2626}, // orthodox cross
        {0x262A, 0x262A}, // star and crescent
        {0x262E, 0x262F}, // peace, yin yang
        {0x2638, 0x263A}, // wheel of dharma, smiley
        {0x2640, 0x2640}, // female sign
        {0x2642, 0x2642}, // male sign
        {0x2648, 0x2653}, // zodiac signs
        {0x265F, 0x2660}, // chess pawn, spade
        {0x2663, 0x2663}, // club
        {0x2665, 0x2666}, // heart, diamond
        {0x2668, 0x2668}, // hot springs
        {0x267B, 0x267B}, // recycling
        {0x267E, 0x267F}, // infinity, wheelchair
        {0x2692, 0x2697}, // tools
        {0x2699, 0x2699}, // gear
        {0x269B, 0x269C}, // atom, fleur-de-lis
        {0x26A0, 0x26A1}, // warning, lightning
        {0x26A7, 0x26A7}, // male-female sign
        {0x26AA, 0x26AB}, // circles
        {0x26B0, 0x26B1}, // coffin, funeral urn
        {0x26BD, 0x26BE}, // soccer, baseball
        {0x26C4, 0x26C5}, // snowman, sun behind cloud
        {0x26CE, 0x26CF}, // ophiuchus, pick
        {0x26D1, 0x26D1}, // rescue worker helmet
        {0x26D3, 0x26D4}, // chains, no entry
        {0x26E9, 0x26EA}, // shinto shrine, church
        {0x26F0, 0x26F5}, // mountain, camping, etc.
        {0x26F7, 0x26FA}, // skier, etc.
        {0x26FD, 0x26FD}, // fuel pump
        {0x2702, 0x2702}, // scissors
        {0x2705, 0x2705}, // check mark (green)
        {0x2708, 0x270D}, // plane, umbrella, pencil, hand
        {0x270F, 0x270F}, // pencil
        {0x2712, 0x2712}, // black nib
        {0x2714, 0x2714}, // heavy check mark
        {0x2716, 0x2716}, // heavy ✖
        {0x271D, 0x271D}, // latin cross
        {0x2721, 0x2721}, // star of david
        {0x2728, 0x2728}, // sparkles
        {0x2733, 0x2734}, // asterisks
        {0x2744, 0x2744}, // snowflake
        {0x2747, 0x2747}, // sparkle
        {0x274C, 0x274C}, // cross mark
        {0x274E, 0x274E}, // cross mark
        {0x2753, 0x2755}, // question / exclamation ornaments
        {0x2757, 0x2757}, // exclamation mark
        {0x2763, 0x2764}, // hearts
        {0x2795, 0x2797}, // plus, minus, divide
        {0x27A1, 0x27A1}, // right arrow
        {0x27B0, 0x27B0}, // curly loop
        {0x27BF, 0x27BF}, // double curly loop
        {0x2934, 0x2935}, // curved arrows
        {0x2B05, 0x2B07}, // directional arrows
        {0x2B1B, 0x2B1C}, // black/white squares
        {0x2B50, 0x2B50}, // star
        {0x2B55, 0x2B55}, // hollow red circle
        {0x3030, 0x3030}, // wavy dash
        {0x303D, 0x303D}, // part alternation mark
        {0x3297, 0x3297}, // circled ideograph congratulation
        {0x3299, 0x3299}, // circled ideograph secret
        // Supplementary Multilingual Plane — all major emoji blocks
        {0x1F004, 0x1F004}, // mahjong red dragon
        {0x1F0CF, 0x1F0CF}, // playing card black joker
        {0x1F170, 0x1F171}, // A/B button (blood type)
        {0x1F17E, 0x1F17F}, // O/P button
        {0x1F18E, 0x1F18E}, // AB button
        {0x1F191, 0x1F19A}, // squared letters
        {0x1F1E0, 0x1F1FF}, // regional indicators (country flags)
        {0x1F201, 0x1F202}, // Japanese buttons
        {0x1F21A, 0x1F21A}, // free button
        {0x1F22F, 0x1F22F}, // reserved button
        {0x1F232, 0x1F23A}, // Japanese buttons
        {0x1F250, 0x1F251}, // Japanese buttons
        {0x1F300, 0x1F6FF}, // Misc Symbols & Pictographs, Emoticons, Transport…
        {0x1F7E0, 0x1F7FF}, // Geometric Shapes Extended (colored circles/squares)
        {0x1F900, 0x1F9FF}, // Supplemental Symbols and Pictographs
        {0x1FA00, 0x1FA6F}, // Chess Symbols
        {0x1FA70, 0x1FAFF}, // Symbols and Pictographs Extended-A
    };
    const wchar_t* family[] = {L"Noto Color Emoji"};

    ComPtr<IDWriteFontFallbackBuilder> fb_builder;
    if (FAILED(dwrite->CreateFontFallbackBuilder(&fb_builder)))
    {
        return nullptr;
    }
    if (FAILED(fb_builder->AddMapping(kEmojiRanges, ARRAYSIZE(kEmojiRanges), family, 1,
                                      emoji_coll.Get(), nullptr, nullptr, 1.0f)))
    {
        return nullptr;
    }
    // Chain the system fallback (Segoe UI Emoji etc.) for all other characters.
    if (FAILED(fb_builder->AddMappings(system_fallback.Get())))
    {
        return nullptr;
    }

    ComPtr<IDWriteFontFallback> result;
    if (FAILED(fb_builder->CreateFontFallback(&result)))
    {
        return nullptr;
    }

    mem_loader_out = std::move(mem_loader);
    return result;
}

Backend::Backend() : impl_(std::make_unique<Impl>())
{
    HRESULT hr_co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr_co))
    {
        impl_->com_initialised_here = true;
    }
    else if (hr_co != RPC_E_CHANGED_MODE && hr_co != S_FALSE)
    {
        check(hr_co, "CoInitializeEx");
    }

    D2D1_FACTORY_OPTIONS opts{};
#ifdef _DEBUG
    opts.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
#endif
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                   &opts, reinterpret_cast<void**>(impl_->d2d.GetAddressOf()));
    check(hr, "D2D1CreateFactory");

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
                             reinterpret_cast<IUnknown**>(impl_->dwrite.GetAddressOf()));
    check(hr, "DWriteCreateFactory");
    impl_->dwrite->GetSystemFontFallback(impl_->font_fallback.GetAddressOf());
    if (auto emoji =
            build_emoji_fallback(impl_->dwrite, impl_->font_fallback, impl_->mem_font_loader,
                                 impl_->noto_emoji_face, impl_->noto_emoji_collection))
    {
        impl_->font_fallback = std::move(emoji);
    }

    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(impl_->wic.GetAddressOf()));
    check(hr, "WICImagingFactory");

    impl_->create_d3d_device();
}

Backend::~Backend()
{
    impl_->text_formats.clear();
    impl_->mono_text_formats.clear();
    impl_->wic.Reset();
    // Release the Noto font face before unregistering the loader that backs it.
    impl_->noto_emoji_face.Reset();
    if (impl_->mem_font_loader)
    {
        impl_->dwrite->UnregisterFontFileLoader(impl_->mem_font_loader.Get());
    }
    impl_->mem_font_loader.Reset();
    impl_->dwrite.Reset();
    impl_->d2d_dev.Reset();
    impl_->dxgi_dev.Reset();
    impl_->d3d.Reset();
    impl_->d2d.Reset();
    if (impl_->com_initialised_here)
    {
        CoUninitialize();
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  D2DImage — tk::Image
// ─────────────────────────────────────────────────────────────────────────

class D2DImage : public Image
{
public:
    D2DImage(ComPtr<IWICBitmap> source, int w, int h, bool opaque = false)
        : source_(std::move(source)), width_(w), height_(h), opaque_(opaque)
    {
    }

    int width() const override
    {
        return width_;
    }
    int height() const override
    {
        return height_;
    }

    // The decoded-pixel "source of truth" bitmap (see class comment) — used
    // by to_native_image() to hand the raw pixels to Win32-native code that
    // needs them outside the D2D render pipeline (e.g. building a static OLE
    // picture object for an inline composer emoticon). Borrowed.
    IWICBitmap* wic_bitmap() const
    {
        return source_.Get();
    }

    std::size_t memory_bytes() const override
    {
        std::size_t bytes = 0;
        bool counted = false;
        if (source_)
        {
            WICRect rc{0, 0, width_, height_};
            ComPtr<IWICBitmapLock> lock;
            if (SUCCEEDED(source_->Lock(&rc, WICBitmapLockRead, lock.GetAddressOf())))
            {
                UINT stride = 0;
                if (SUCCEEDED(lock->GetStride(&stride)))
                {
                    bytes += static_cast<std::size_t>(stride) * static_cast<std::size_t>(height_);
                    counted = true;
                }
            }
        }
        if (!counted)
        {
            bytes += static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 4u;
        }
        // Count the per-render-target GPU copy too, when one is materialized.
        if (bitmap_)
        {
            const D2D1_SIZE_U px = bitmap_->GetPixelSize();
            bytes += static_cast<std::size_t>(px.width) * static_cast<std::size_t>(px.height) * 4u;
        }
        return bytes;
    }

    // ID2D1Bitmap is bound to a particular ID2D1RenderTarget. We keep the
    // decoded pixels as the source of truth (in an in-memory IWICBitmap)
    // and lazily construct the D2D bitmap for the render target that
    // draws us. The cache is invalidated when a different render target
    // draws us (another window, or a recreated target after device loss).
    ID2D1Bitmap* bitmap_for(ID2D1RenderTarget* rt)
    {
        if (bitmap_ && rt_cached_.Get() == rt)
        {
            return bitmap_.Get();
        }
        bitmap_.Reset();
        rt_cached_.Reset();
        HRESULT hr;
        if (opaque_)
        {
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            hr = rt->CreateBitmapFromWicBitmap(source_.Get(), &props, bitmap_.GetAddressOf());
        }
        else
        {
            hr = rt->CreateBitmapFromWicBitmap(source_.Get(), nullptr, bitmap_.GetAddressOf());
        }
        if (FAILED(hr))
        {
            return nullptr;
        }
        rt_cached_ = rt;
        return bitmap_.Get();
    }

    void release_device_resources()
    {
        bitmap_.Reset();
        rt_cached_.Reset();
    }

private:
    // IWICBitmap owns its pixel buffer, so the image survives the input
    // byte span used at decode time. IWICStream::InitializeFromMemory
    // does NOT copy its input — keeping a format-converter / frame-decode
    // chain as the source would leave WIC dereferencing freed memory at
    // paint time, which is what crashed the Win32 build previously.
    ComPtr<IWICBitmap> source_;
    int width_;
    int height_;
    bool opaque_ = false;
    ComPtr<ID2D1Bitmap> bitmap_;
    // Owning, so a destroyed render target's address can't be reused by a
    // new one (e.g. after device loss) while bitmap_ still points into the
    // old target's resource domain: a pointer match would then hand out a
    // foreign bitmap, which puts the new target into an error state and
    // drops everything drawn after it in the frame.
    ComPtr<ID2D1RenderTarget> rt_cached_;
};

// ─────────────────────────────────────────────────────────────────────────
//  DWriteLayout — tk::TextLayout
// ─────────────────────────────────────────────────────────────────────────

class DWriteLayout : public TextLayout
{
public:
    struct UrlRange
    {
        UINT32 start, end;
        std::string url;
    };

    struct ColorRange
    {
        UINT32 start, end;
        Color color;
    };

    DWriteLayout(ComPtr<IDWriteTextLayout> layout, std::wstring wtext, std::string utf8,
                 std::vector<UrlRange> url_ranges = {}, std::vector<ColorRange> color_ranges = {})
        : layout_(std::move(layout)), wtext_(std::move(wtext)), utf8_(std::move(utf8)),
          url_ranges_(std::move(url_ranges)), color_ranges_(std::move(color_ranges))
    {
        DWRITE_TEXT_METRICS m{};
        layout_->GetMetrics(&m);
        // width* is the formatted-text width (widest line), NOT m.layoutWidth
        // (the SetMaxWidth constraint). So measure().w is the natural content
        // width — message-bubble hugging relies on this.
        size_ = Size{m.widthIncludingTrailingWhitespace, m.height};
        line_count_ = static_cast<int>(m.lineCount);

        // Segoe UI Emoji fills the full DirectWrite line-box (ascent +
        // descent), matching Apple Color Emoji on macOS.  Return the full
        // measured height so centering formulas (reaction chips, icon
        // buttons) land correctly, identical to the CoreGraphics backend.
        ascent_ = size_.h;
    }

    Size measure() const override
    {
        return size_;
    }
    int line_count() const override
    {
        return line_count_;
    }
    float ascent() const override
    {
        return ascent_;
    }

    std::string link_at(Point local) const override
    {
        if (url_ranges_.empty())
        {
            return {};
        }
        BOOL trailing = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS m{};
        layout_->HitTestPoint(local.x, local.y, &trailing, &inside, &m);
        if (!inside)
        {
            return {};
        }
        for (const auto& r : url_ranges_)
        {
            if (m.textPosition >= r.start && m.textPosition < r.end)
            {
                return r.url;
            }
        }
        return {};
    }

    int char_index_at(Point local) const override
    {
        if (wtext_.empty())
        {
            return -1;
        }
        BOOL trailing = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS m{};
        layout_->HitTestPoint(local.x, local.y, &trailing, &inside, &m);
        UINT32 u16pos = m.textPosition + (trailing ? m.length : 0);
        u16pos = std::min(u16pos, static_cast<UINT32>(wtext_.size()));
        return utf16_to_utf8_byte(u16pos);
    }

    std::vector<Rect> selection_rects(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte || wtext_.empty())
        {
            return {};
        }
        UINT32 u16start = utf8_to_utf16_unit(start_byte);
        UINT32 u16end = utf8_to_utf16_unit(end_byte);
        if (u16start >= u16end)
        {
            return {};
        }
        UINT32 actual = 0;
        layout_->HitTestTextRange(u16start, u16end - u16start, 0.f, 0.f, nullptr, 0, &actual);
        if (actual == 0)
        {
            return {};
        }
        std::vector<DWRITE_HIT_TEST_METRICS> hits(actual);
        layout_->HitTestTextRange(u16start, u16end - u16start, 0.f, 0.f, hits.data(), actual,
                                  &actual);
        std::vector<Rect> out;
        out.reserve(actual);
        for (UINT32 i = 0; i < actual; ++i)
        {
            // Text hidden by ellipsis trimming still hit-tests at its
            // untrimmed position; reporting it would let callers paint inline
            // objects (mention pills) past the ellipsis.
            if (hits[i].isTrimmed)
            {
                continue;
            }
            out.push_back({hits[i].left, hits[i].top, hits[i].width, hits[i].height});
        }
        return out;
    }

    std::string text_range(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte || utf8_.empty())
        {
            return {};
        }
        int lo = std::max(0, start_byte);
        int hi = std::min(end_byte, static_cast<int>(utf8_.size()));
        if (lo >= hi)
        {
            return {};
        }
        return utf8_.substr(lo, hi - lo);
    }

    IDWriteTextLayout* raw() const
    {
        return layout_.Get();
    }

    const std::vector<ColorRange>& color_ranges() const
    {
        return color_ranges_;
    }

private:
    // Convert a UTF-8 byte offset into the number of UTF-16 code units that
    // precede it (i.e. the UTF-16 position DWrite expects).
    UINT32 utf8_to_utf16_unit(int byte_offset) const
    {
        if (byte_offset <= 0)
        {
            return 0;
        }
        int clamped = std::min(byte_offset, static_cast<int>(utf8_.size()));
        int n = MultiByteToWideChar(CP_UTF8, 0, utf8_.c_str(), clamped, nullptr, 0);
        return n > 0 ? static_cast<UINT32>(n) : 0;
    }

    // Convert a UTF-16 code-unit offset into the corresponding UTF-8 byte offset.
    int utf16_to_utf8_byte(UINT32 utf16_pos) const
    {
        if (utf16_pos == 0)
        {
            return 0;
        }
        UINT32 clamped = std::min(utf16_pos, static_cast<UINT32>(wtext_.size()));
        int n =
            WideCharToMultiByte(CP_UTF8, 0, wtext_.c_str(), clamped, nullptr, 0, nullptr, nullptr);
        return n > 0 ? n : 0;
    }

    ComPtr<IDWriteTextLayout> layout_;
    std::wstring wtext_;
    std::string utf8_;
    std::vector<UrlRange> url_ranges_;
    std::vector<ColorRange> color_ranges_;
    Size size_{};
    int line_count_ = 0;
    float ascent_ = 0;
};

// ─────────────────────────────────────────────────────────────────────────
//  CubicEmojiTextRenderer — IDWriteTextRenderer that rasterises color
//  bitmap (CBDT/PNG) glyphs via DrawBitmap with HIGH_QUALITY_CUBIC.
//
//  D2D's built-in DrawTextLayout (and DrawColorBitmapGlyphRun under the
//  hood) hard-code D2D1_BITMAP_INTERPOLATION_MODE_LINEAR for bitmap colour
//  glyphs, which makes Noto Color Emoji look blocky when its 136 px CBDT
//  source is scaled down to ~19 px message-body size. Outline / COLR / SVG
//  runs fall through to the default ID2D1RenderTarget::DrawGlyphRun path.
// ─────────────────────────────────────────────────────────────────────────

class CubicEmojiTextRenderer final : public IDWriteTextRenderer
{
public:
    using BitmapCache = std::unordered_map<std::uint64_t, ComPtr<ID2D1Bitmap>>;

    CubicEmojiTextRenderer(ID2D1RenderTarget* rt, ID2D1DeviceContext* dc, IDWriteFactory4* dw4,
                           IWICImagingFactory* wic, BitmapCache* cache, ID2D1Brush* fg)
        : rt_(rt), dc_(dc), dw4_(dw4), wic_(wic), cache_(cache), fg_(fg)
    {
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv)
        {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWritePixelSnapping) ||
            riid == __uuidof(IDWriteTextRenderer))
        {
            *ppv = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++ref_;
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG r = --ref_;
        if (r == 0)
        {
            delete this;
        }
        return r;
    }

    // IDWritePixelSnapping
    STDMETHODIMP IsPixelSnappingDisabled(void*, BOOL* disabled) override
    {
        *disabled = FALSE;
        return S_OK;
    }
    STDMETHODIMP GetCurrentTransform(void*, DWRITE_MATRIX* m) override
    {
        D2D1_MATRIX_3X2_F t;
        rt_->GetTransform(&t);
        m->m11 = t._11;
        m->m12 = t._12;
        m->m21 = t._21;
        m->m22 = t._22;
        m->dx = t.dx;
        m->dy = t.dy;
        return S_OK;
    }
    STDMETHODIMP GetPixelsPerDip(void*, FLOAT* p) override
    {
        FLOAT dpix, dpiy;
        rt_->GetDpi(&dpix, &dpiy);
        *p = dpix / 96.0f;
        return S_OK;
    }

    // IDWriteTextRenderer
    STDMETHODIMP DrawGlyphRun(void*, FLOAT bx, FLOAT by, DWRITE_MEASURING_MODE mm,
                              const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION* desc,
                              IUnknown* effect) override
    {
        // A per-range drawing effect (set by draw_text for syntax-highlighted
        // code) overrides the default foreground brush for plain glyph runs.
        ID2D1Brush* fg = fg_;
        ComPtr<ID2D1SolidColorBrush> effect_brush;
        if (effect && SUCCEEDED(effect->QueryInterface(IID_PPV_ARGS(&effect_brush))) &&
            effect_brush)
        {
            fg = effect_brush.Get();
        }

        // Without IDWriteFactory4 we can't enumerate colour runs — keep the
        // default linear behaviour so the text still renders.
        if (!dw4_)
        {
            rt_->DrawGlyphRun({bx, by}, run, fg, mm);
            return S_OK;
        }

        const DWRITE_GLYPH_IMAGE_FORMATS desired =
            DWRITE_GLYPH_IMAGE_FORMATS_TRUETYPE | DWRITE_GLYPH_IMAGE_FORMATS_CFF |
            DWRITE_GLYPH_IMAGE_FORMATS_COLR | DWRITE_GLYPH_IMAGE_FORMATS_PNG |
            DWRITE_GLYPH_IMAGE_FORMATS_JPEG | DWRITE_GLYPH_IMAGE_FORMATS_TIFF |
            DWRITE_GLYPH_IMAGE_FORMATS_PREMULTIPLIED_B8G8R8A8 | DWRITE_GLYPH_IMAGE_FORMATS_SVG;

        ComPtr<IDWriteColorGlyphRunEnumerator1> en;
        HRESULT hr =
            dw4_->TranslateColorGlyphRun({bx, by}, run, desc, desired, mm, nullptr, 0, &en);
        if (hr == DWRITE_E_NOCOLOR || FAILED(hr) || !en)
        {
            rt_->DrawGlyphRun({bx, by}, run, fg, mm);
            return S_OK;
        }

        constexpr DWRITE_GLYPH_IMAGE_FORMATS bitmap_mask =
            DWRITE_GLYPH_IMAGE_FORMATS_PNG | DWRITE_GLYPH_IMAGE_FORMATS_JPEG |
            DWRITE_GLYPH_IMAGE_FORMATS_TIFF | DWRITE_GLYPH_IMAGE_FORMATS_PREMULTIPLIED_B8G8R8A8;

        for (;;)
        {
            BOOL have = FALSE;
            if (FAILED(en->MoveNext(&have)) || !have)
            {
                break;
            }
            const DWRITE_COLOR_GLYPH_RUN1* cr = nullptr;
            if (FAILED(en->GetCurrentRun(&cr)) || !cr)
            {
                break;
            }

            if (cr->glyphImageFormat & bitmap_mask)
            {
                draw_bitmap_color_run_(cr);
            }
            else
            {
                // Outline (TrueType / CFF) or COLR overlay layer.
                ID2D1Brush* brush = fg;
                ComPtr<ID2D1SolidColorBrush> palette_brush;
                if (cr->paletteIndex != 0xFFFFu)
                {
                    if (SUCCEEDED(rt_->CreateSolidColorBrush(cr->runColor, &palette_brush)) &&
                        palette_brush)
                    {
                        brush = palette_brush.Get();
                    }
                }
                rt_->DrawGlyphRun({cr->baselineOriginX, cr->baselineOriginY}, &cr->glyphRun, brush,
                                  mm);
            }
        }
        return S_OK;
    }

    STDMETHODIMP DrawUnderline(void*, FLOAT bx, FLOAT by, const DWRITE_UNDERLINE* u,
                               IUnknown*) override
    {
        D2D1_RECT_F r{bx, by + u->offset, bx + u->width, by + u->offset + u->thickness};
        rt_->FillRectangle(r, fg_);
        return S_OK;
    }
    STDMETHODIMP DrawStrikethrough(void*, FLOAT bx, FLOAT by, const DWRITE_STRIKETHROUGH* s,
                                   IUnknown*) override
    {
        D2D1_RECT_F r{bx, by + s->offset, bx + s->width, by + s->offset + s->thickness};
        rt_->FillRectangle(r, fg_);
        return S_OK;
    }
    STDMETHODIMP DrawInlineObject(void* ctx, FLOAT bx, FLOAT by, IDWriteInlineObject* o, BOOL is_sw,
                                  BOOL is_rtl, IUnknown* effect) override
    {
        return o ? o->Draw(ctx, this, bx, by, is_sw, is_rtl, effect) : S_OK;
    }

private:
    void draw_bitmap_color_run_(const DWRITE_COLOR_GLYPH_RUN1* cr)
    {
        if (!cr->glyphRun.fontFace)
        {
            return;
        }
        ComPtr<IDWriteFontFace4> face4;
        if (FAILED(cr->glyphRun.fontFace->QueryInterface(IID_PPV_ARGS(&face4))) || !face4)
        {
            return;
        }

        FLOAT x = cr->baselineOriginX;
        const FLOAT y = cr->baselineOriginY;
        const float emSize = cr->glyphRun.fontEmSize;
        const bool isRtl = (cr->glyphRun.bidiLevel & 1) != 0;

        for (UINT32 i = 0; i < cr->glyphRun.glyphCount; ++i)
        {
            const UINT16 g = cr->glyphRun.glyphIndices[i];
            const FLOAT adv = cr->glyphRun.glyphAdvances ? cr->glyphRun.glyphAdvances[i] : 0;
            const FLOAT offX =
                cr->glyphRun.glyphOffsets ? cr->glyphRun.glyphOffsets[i].advanceOffset : 0;
            const FLOAT offY =
                cr->glyphRun.glyphOffsets ? cr->glyphRun.glyphOffsets[i].ascenderOffset : 0;

            const UINT32 requested = static_cast<UINT32>(std::ceil(emSize));

            DWRITE_GLYPH_IMAGE_DATA data{};
            void* dataCtx = nullptr;
            if (FAILED(face4->GetGlyphImageData(g, requested, cr->glyphImageFormat, &data,
                                                &dataCtx)) ||
                !data.imageData || data.imageDataSize == 0 || data.pixelsPerEm == 0)
            {
                if (dataCtx)
                {
                    face4->ReleaseGlyphImageData(dataCtx);
                }
                x += isRtl ? -adv : adv;
                continue;
            }

            ID2D1Bitmap* bmp = get_or_make_bitmap_(data, cr->glyphImageFormat);
            if (bmp)
            {
                const float scale = emSize / static_cast<float>(data.pixelsPerEm);
                // horizontalLeftOrigin follows OpenType bearing convention:
                // X is positive going right (same as D2D); Y is positive going
                // up from baseline (opposite of D2D Y-down), so we subtract.
                const float dstX = x + offX + data.horizontalLeftOrigin.x * scale;
                const float dstY = y - offY - data.horizontalLeftOrigin.y * scale;
                const float dstW = data.pixelSize.width * scale;
                const float dstH = data.pixelSize.height * scale;
                const D2D1_RECT_F dstR{dstX, dstY, dstX + dstW, dstY + dstH};

                if (dc_)
                {
                    dc_->DrawBitmap(bmp, dstR, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                }
                else
                {
                    rt_->DrawBitmap(bmp, dstR, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            }

            if (dataCtx)
            {
                face4->ReleaseGlyphImageData(dataCtx);
            }
            x += isRtl ? -adv : adv;
        }
    }

    ID2D1Bitmap* get_or_make_bitmap_(const DWRITE_GLYPH_IMAGE_DATA& data,
                                     DWRITE_GLYPH_IMAGE_FORMATS format)
    {
        const std::uint64_t key = (static_cast<std::uint64_t>(data.uniqueDataId) << 32) |
                                  static_cast<std::uint64_t>(data.pixelsPerEm);

        auto it = cache_->find(key);
        if (it != cache_->end())
        {
            return it->second.Get();
        }

        ComPtr<ID2D1Bitmap> bitmap;
        if (format == DWRITE_GLYPH_IMAGE_FORMATS_PREMULTIPLIED_B8G8R8A8)
        {
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            rt_->CreateBitmap(D2D1_SIZE_U{data.pixelSize.width, data.pixelSize.height},
                              data.imageData, data.pixelSize.width * 4, &props, &bitmap);
        }
        else if (wic_)
        {
            ComPtr<IWICStream> stream;
            if (FAILED(wic_->CreateStream(&stream)) || !stream)
            {
                return nullptr;
            }
            if (FAILED(stream->InitializeFromMemory(
                    static_cast<BYTE*>(const_cast<void*>(data.imageData)), data.imageDataSize)))
            {
                return nullptr;
            }
            ComPtr<IWICBitmapDecoder> decoder;
            if (FAILED(wic_->CreateDecoderFromStream(stream.Get(), nullptr,
                                                     WICDecodeMetadataCacheOnLoad, &decoder)) ||
                !decoder)
            {
                return nullptr;
            }
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(0, &frame)) || !frame)
            {
                return nullptr;
            }
            ComPtr<IWICFormatConverter> converter;
            if (FAILED(wic_->CreateFormatConverter(&converter)) || !converter)
            {
                return nullptr;
            }
            if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                             WICBitmapDitherTypeNone, nullptr, 0.0,
                                             WICBitmapPaletteTypeMedianCut)))
            {
                return nullptr;
            }
            rt_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap);
        }

        if (!bitmap)
        {
            return nullptr;
        }
        auto* raw = bitmap.Get();
        // Bound the cache: unlike brush_cache_ (a handful of theme colors),
        // this is keyed by (glyph, pixel size), so a long session with heavy
        // or varied emoji use could otherwise accumulate one bitmap per
        // distinct combination forever — nothing else ever clears it during
        // the canvas's lifetime (device loss destroys the whole D2DCanvas
        // outright; see the comment on emoji_bitmap_cache_'s declaration).
        // A missing entry just costs one re-rasterization, never wrong
        // behavior, so a full clear-on-overflow (mirroring ShellBase's
        // voice_bytes_cache_/reply_details_requested_ caps) is simpler than
        // real LRU and sufficient here.
        constexpr std::size_t kMaxEmojiBitmaps = 256;
        if (cache_->size() >= kMaxEmojiBitmaps)
        {
            cache_->clear();
        }
        cache_->emplace(key, std::move(bitmap));
        return raw;
    }

    ULONG ref_ = 1;
    ID2D1RenderTarget* rt_;
    ID2D1DeviceContext* dc_; // may be null
    IDWriteFactory4* dw4_;   // may be null (Win10 1607+ only)
    IWICImagingFactory* wic_;
    BitmapCache* cache_;
    ID2D1Brush* fg_;
};

std::unique_ptr<Image> image_from_bgra_impl(Backend::Impl& impl, const std::uint8_t* pixels, int w,
                                            int h, bool opaque);

// ─────────────────────────────────────────────────────────────────────────
//  InitialsGlyphRenderer — avatar initials drawn through BetterText
// ─────────────────────────────────────────────────────────────────────────
//
// Same technique as the custom title bar: one hidden, non-presenting static
// BetterText control (BetterTextSetStatic) whose render target is captured to
// BGRA. That gets the bundled Noto Color Emoji font and COLR glyph support
// that a plain IDWriteTextFormat lacks. The captures are cached per
// (text, size, colour) since the capture blocks on the GPU; avatars repeat the
// same few initials. UI-thread only (paint).

namespace
{

class InitialsGlyphRenderer
{
public:
    struct Glyph
    {
        std::unique_ptr<Image> image;
        float w_dip = 0;
        float h_dip = 0;
        // Horizontal offset (DIPs) of the ink's centre from the image centre,
        // so the visible glyphs can be centred in the disc (BetterText has no
        // horizontal alignment).
        float ink_off_x_dip = 0;
    };

    // Null when BetterText is unavailable or the capture failed (the caller
    // falls back to plain DirectWrite). The pointer is valid until the next
    // call.
    const Glyph* get(Backend::Impl& impl, const std::wstring& text, float font_dip, Color fg)
    {
        std::wstring key = text;
        key += L'\x1';
        key += std::to_wstring(static_cast<int>(std::lround(font_dip * 10.0f)));
        key += L'\x1';
        key += std::to_wstring(
            (static_cast<std::uint32_t>(fg.r) << 24) | (static_cast<std::uint32_t>(fg.g) << 16) |
            (static_cast<std::uint32_t>(fg.b) << 8) | static_cast<std::uint32_t>(fg.a));
        if (auto it = cache_.find(key); it != cache_.end())
        {
            return &it->second;
        }
        if (!ensure_control())
        {
            return nullptr;
        }
        Glyph g;
        if (!render(impl, text, font_dip, fg, g))
        {
            return nullptr;
        }
        // Wholesale clear at a cap, like the emoji bitmap cache above.
        constexpr std::size_t kMaxGlyphs = 512;
        if (cache_.size() >= kMaxGlyphs)
        {
            cache_.clear();
        }
        return &cache_.emplace(std::move(key), std::move(g)).first->second;
    }

private:
    static std::uint32_t rgba(Color c)
    {
        return (static_cast<std::uint32_t>(c.r) << 24) | (static_cast<std::uint32_t>(c.g) << 16) |
               (static_cast<std::uint32_t>(c.b) << 8) | static_cast<std::uint32_t>(c.a);
    }

    bool ensure_control()
    {
        if (hwnd_)
        {
            return true;
        }
        if (failed_)
        {
            return false;
        }
        failed_ = true;
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        static const wchar_t kHostClass[] = L"TesseractInitialsGlyphHost";
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = inst;
        wc.lpszClassName = kHostClass;
        RegisterClassW(&wc); // already-registered is fine
        // A never-shown popup: BetterText needs a parent HWND, and this
        // canvas has no window of its own.
        HWND host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kHostClass, L"", WS_POPUP,
                                    0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
        if (!host)
        {
            return false;
        }
        BetterTextRegisterControl(inst);
        hwnd_ = CreateWindowExW(0, BETTERTEXT_CLASS_NAME, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10,
                                host, nullptr, inst, nullptr);
        if (!hwnd_)
        {
            DestroyWindow(host);
            return false;
        }
        // Non-visual, as in CustomTitleBar / BetterTextField: empty region
        // and no swap chain; pixels come from the capture API only.
        SetWindowRgn(hwnd_, CreateRectRgn(0, 0, 0, 0), TRUE);
        BetterTextSetPresentEnabled(hwnd_, FALSE);
        BetterTextSetStatic(hwnd_, TRUE);
        BetterTextSetPadding(hwnd_, 0.0f, 0.0f);
        BetterTextSetFontProvider(hwnd_, &win32::noto_emoji_font_provider());
        failed_ = false;
        return true;
    }

    bool render(Backend::Impl& impl, const std::wstring& text, float font_dip, Color fg, Glyph& out)
    {
        const UINT dpi = GetDpiForWindow(hwnd_);
        const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;

        // Style and theme before the text: BetterText bakes each run's
        // colour in when the text is inserted (see CustomTitleBar::paint).
        BetterTextTextStyle style{};
        style.font_family = L"Segoe UI Variable Text";
        style.font_size = font_dip;
        style.font_weight = FW_SEMIBOLD;
        BetterTextSetDefaultTextStyle(hwnd_, &style);

        BetterTextTheme theme{};
        theme.background_rgba = 0;
        theme.foreground_rgba = rgba(fg);
        theme.selection_rgba = theme.foreground_rgba;
        theme.caret_rgba = theme.foreground_rgba;
        theme.placeholder_rgba = theme.foreground_rgba;
        BetterTextSetTheme(hwnd_, &theme);
        BetterTextSetText(hwnd_, text.c_str());

        // Wide enough that a static control never ellipsizes 1-2 glyphs.
        const int w_px = static_cast<int>(std::ceil(font_dip * 6.0f * scale));
        const int h_px =
            std::max(1, static_cast<int>(std::ceil(BetterTextGetContentHeight(hwnd_) * scale)));
        // Each WM_SIZE rebuilds BetterText's render target; skip when unchanged.
        if (w_px != last_w_px_ || h_px != last_h_px_)
        {
            SetWindowPos(hwnd_, nullptr, 0, 0, w_px, h_px,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
            last_w_px_ = w_px;
            last_h_px_ = h_px;
        }

        int w = 0, h = 0;
        if (!BetterTextRequestCaptureBGRA(hwnd_, &w, &h) || w <= 0 || h <= 0)
        {
            return false;
        }
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
        if (!BetterTextReadCaptureBGRA(hwnd_, px.data(), static_cast<int>(px.size()), &w, &h))
        {
            return false;
        }

        int min_x = w, max_x = -1;
        for (int y = 0; y < h; ++y)
        {
            const std::uint8_t* row = px.data() + static_cast<std::size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x)
            {
                if (row[x * 4 + 3] != 0)
                {
                    min_x = std::min(min_x, x);
                    max_x = std::max(max_x, x);
                }
            }
        }
        if (max_x < min_x)
        {
            return false; // nothing rendered
        }

        out.image = image_from_bgra_impl(impl, px.data(), w, h,
                                         /*opaque=*/false);
        if (!out.image)
        {
            return false;
        }
        out.w_dip = static_cast<float>(w) / scale;
        out.h_dip = static_cast<float>(h) / scale;
        const float ink_cx = (static_cast<float>(min_x + max_x) + 1.0f) * 0.5f;
        out.ink_off_x_dip = (ink_cx - static_cast<float>(w) * 0.5f) / scale;
        return true;
    }

    HWND hwnd_ = nullptr;
    bool failed_ = false;
    int last_w_px_ = 0;
    int last_h_px_ = 0;
    std::unordered_map<std::wstring, Glyph> cache_;
};

InitialsGlyphRenderer& initials_glyph_renderer()
{
    // Deliberately never destroyed: avoids tearing BetterText windows down
    // during static destruction at process exit.
    static auto* instance = new InitialsGlyphRenderer();
    return *instance;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  D2DCanvas — tk::Canvas implementation
// ─────────────────────────────────────────────────────────────────────────

class D2DCanvas : public Canvas
{
public:
    D2DCanvas(Backend::Impl& backend, ID2D1RenderTarget* rt) : backend_(backend), rt_(rt)
    {
        backend_.dwrite.As(&dw4_); // may be null on pre-1607 Windows 10
        update_dc(rt);
    }

    void rebind(ID2D1RenderTarget* rt)
    {
        rt_ = rt;
        update_dc(rt);
    }

    void clear(Color c) override
    {
        rt_->Clear(to_d2d(c));
    }

    void fill_rect(Rect r, Color c) override
    {
        rt_->FillRectangle(to_d2d(r), brush(c));
    }

    void fill_rounded_rect(Rect r, float radius, Color c) override
    {
        D2D1_ROUNDED_RECT rr{to_d2d(r), radius, radius};
        rt_->FillRoundedRectangle(rr, brush(c));
    }

    void stroke_rect(Rect r, Color c, float width) override
    {
        // D2D strokes are centred on the path: inset by half the width so
        // a 1 px stroke at (0,0,w,h) lands inside the rect.
        D2D1_RECT_F dr = to_d2d(r);
        float half = width * 0.5f;
        dr.left += half;
        dr.top += half;
        dr.right -= half;
        dr.bottom -= half;
        rt_->DrawRectangle(dr, brush(c), width);
    }

    void draw_line(Point from, Point to, Color c, float width) override
    {
        rt_->DrawLine(to_d2d(from), to_d2d(to), brush(c), width);
    }

    void stroke_rounded_rect(Rect r, float radius, Color c, float width) override
    {
        D2D1_RECT_F dr = to_d2d(r);
        float half = width * 0.5f;
        dr.left += half;
        dr.top += half;
        dr.right -= half;
        dr.bottom -= half;
        D2D1_ROUNDED_RECT rr{dr, radius, radius};
        rt_->DrawRoundedRectangle(rr, brush(c), width);
    }

    void draw_image(const Image& image, Rect dst) override
    {
        ID2D1Bitmap* bmp =
            const_cast<D2DImage&>(static_cast<const D2DImage&>(image)).bitmap_for(rt_);
        if (!bmp)
        {
            return;
        }
        D2D1_RECT_F d = to_d2d(dst);
        if (dc_)
        {
            dc_->DrawBitmap(bmp, &d, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        else
        {
            rt_->DrawBitmap(bmp, &d, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

    void draw_image_subregion(const Image& image, Rect src, Rect dst) override
    {
        ID2D1Bitmap* bmp =
            const_cast<D2DImage&>(static_cast<const D2DImage&>(image)).bitmap_for(rt_);
        if (!bmp)
        {
            return;
        }
        D2D1_RECT_F srcr = to_d2d(src);
        D2D1_RECT_F dstr = to_d2d(dst);
        if (dc_)
        {
            dc_->DrawBitmap(bmp, &dstr, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &srcr);
        }
        else
        {
            rt_->DrawBitmap(bmp, &dstr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcr);
        }
    }

    bool draw_bgra_premult_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                                  Rect dst, bool flip_h = false, bool high_quality = false) override
    {
        if (!pixels || w == 0 || h == 0)
        {
            return false;
        }
        // pixels is already premultiplied BGRA. Create the D2D bitmap directly
        // — no per-pixel swizzle/premult loop needed.
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1Bitmap> bitmap;
        HRESULT hr;
        if (dc_)
        {
            hr = dc_->CreateBitmap({w, h}, pixels, w * 4, props, bitmap.GetAddressOf());
        }
        else
        {
            hr = rt_->CreateBitmap({w, h}, pixels, w * 4, props, bitmap.GetAddressOf());
        }
        if (FAILED(hr) || !bitmap)
        {
            return false;
        }
        const D2D1_RECT_F d = to_d2d(dst);
        // HIGH_QUALITY_CUBIC is only available via the device-context (dc_)
        // DrawBitmap overload; the legacy ID2D1RenderTarget (rt_) interpolation
        // enum only has NEAREST_NEIGHBOR/LINEAR, so rt_ stays LINEAR either way.
        const D2D1_INTERPOLATION_MODE dc_mode = high_quality
                                                    ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
                                                    : D2D1_INTERPOLATION_MODE_LINEAR;
        if (flip_h)
        {
            // Save the current RT transform, apply a horizontal-flip matrix
            // (scale X by -1 around the centre of the dest rect), draw, restore.
            D2D1_MATRIX_3X2_F old;
            if (dc_)
            {
                dc_->GetTransform(&old);
            }
            else
            {
                rt_->GetTransform(&old);
            }
            const float cx = (d.left + d.right) * 0.5f;
            const auto flip = D2D1::Matrix3x2F::Scale(-1.0f, 1.0f, D2D1::Point2F(cx, 0.0f)) * old;
            if (dc_)
            {
                dc_->SetTransform(flip);
            }
            else
            {
                rt_->SetTransform(flip);
            }
            if (dc_)
            {
                dc_->DrawBitmap(bitmap.Get(), &d, 1.0f, dc_mode);
            }
            else
            {
                rt_->DrawBitmap(bitmap.Get(), &d, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            if (dc_)
            {
                dc_->SetTransform(old);
            }
            else
            {
                rt_->SetTransform(old);
            }
        }
        else
        {
            if (dc_)
            {
                dc_->DrawBitmap(bitmap.Get(), &d, 1.0f, dc_mode);
            }
            else
            {
                rt_->DrawBitmap(bitmap.Get(), &d, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        return true;
    }

    bool draw_rgba_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                          Rect dst) override
    {
        if (!pixels || w == 0 || h == 0)
        {
            return false;
        }
        // D2D expects premultiplied BGRA. Swizzle + premultiply straight RGBA.
        const UINT n = w * h;
        std::vector<std::uint8_t> bgra(static_cast<std::size_t>(n) * 4);
        for (UINT i = 0; i < n; ++i)
        {
            const unsigned a = pixels[i * 4 + 3];
            bgra[i * 4 + 0] = static_cast<std::uint8_t>((pixels[i * 4 + 2] * a + 127) / 255); // B
            bgra[i * 4 + 1] = static_cast<std::uint8_t>((pixels[i * 4 + 1] * a + 127) / 255); // G
            bgra[i * 4 + 2] = static_cast<std::uint8_t>((pixels[i * 4 + 0] * a + 127) / 255); // R
            bgra[i * 4 + 3] = static_cast<std::uint8_t>(a);
        }
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1Bitmap> bitmap;
        HRESULT hr;
        if (dc_)
        {
            hr = dc_->CreateBitmap({w, h}, bgra.data(), w * 4, props, bitmap.GetAddressOf());
        }
        else
        {
            hr = rt_->CreateBitmap({w, h}, bgra.data(), w * 4, props, bitmap.GetAddressOf());
        }
        if (FAILED(hr) || !bitmap)
        {
            return false;
        }
        const D2D1_RECT_F d = to_d2d(dst);
        // LINEAR interpolation is sufficient for live video and faster than
        // HIGH_QUALITY_CUBIC used for static images.
        if (dc_)
        {
            dc_->DrawBitmap(bitmap.Get(), &d, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        }
        else
        {
            rt_->DrawBitmap(bitmap.Get(), &d, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        return true;
    }

    void draw_circle_image(const Image& image, Point centre, float diameter) override
    {
        ID2D1Bitmap* bmp =
            const_cast<D2DImage&>(static_cast<const D2DImage&>(image)).bitmap_for(rt_);
        if (!bmp)
        {
            return;
        }

        ComPtr<ID2D1EllipseGeometry> ellipse;
        D2D1_ELLIPSE e = D2D1::Ellipse(to_d2d(centre), diameter * 0.5f, diameter * 0.5f);
        backend_.d2d->CreateEllipseGeometry(e, ellipse.GetAddressOf());
        if (!ellipse)
        {
            return;
        }

        D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(D2D1::InfiniteRect(), ellipse.Get(),
                                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        rt_->PushLayer(lp, nullptr);
        Rect dst{centre.x - diameter * 0.5f, centre.y - diameter * 0.5f, diameter, diameter};
        D2D1_RECT_F d = to_d2d(dst);
        if (dc_)
        {
            dc_->DrawBitmap(bmp, &d, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        else
        {
            rt_->DrawBitmap(bmp, &d, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        rt_->PopLayer();
    }

    void draw_initials_circle_(std::string_view name, Point centre, float diameter, Color bg,
                               Color fg, AvatarText text) override
    {
        D2D1_ELLIPSE e = D2D1::Ellipse(to_d2d(centre), diameter * 0.5f, diameter * 0.5f);
        rt_->FillEllipse(e, brush(bg));

        std::wstring initials = initials_upper(name, text);
        // Pick a font size proportional to the diameter — matches the
        // GDI+ initials-disc code that used to live in MainWindow.cpp.
        float font_dip = diameter * kAvatarInitialsFontRatio;
        if (initials.empty())
        {
            return;
        }
        if (const auto* g = initials_glyph_renderer().get(backend_, initials, font_dip, fg))
        {
            draw_image(*g->image, Rect{centre.x - g->w_dip * 0.5f - g->ink_off_x_dip,
                                       centre.y - g->h_dip * 0.5f, g->w_dip, g->h_dip});
            return;
        }
        // BetterText unavailable: plain DirectWrite.
        ComPtr<IDWriteTextFormat> tf;
        HRESULT hr = backend_.dwrite->CreateTextFormat(
            L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, font_dip, L"", tf.GetAddressOf());
        if (FAILED(hr))
        {
            return;
        }
        tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        D2D1_RECT_F r = D2D1::RectF(centre.x - diameter * 0.5f, centre.y - diameter * 0.5f,
                                    centre.x + diameter * 0.5f, centre.y + diameter * 0.5f);
        rt_->DrawText(initials.c_str(), static_cast<UINT32>(initials.size()), tf.Get(), r,
                      brush(fg), D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    void draw_text(const TextLayout& layout, Point origin, Color c) override
    {
        auto& dl = static_cast<const DWriteLayout&>(layout);
        // Route through CubicEmojiTextRenderer so colour-bitmap (CBDT/PNG)
        // emoji glyphs render with HIGH_QUALITY_CUBIC. D2D's native
        // DrawTextLayout / DrawColorBitmapGlyphRun hard-code LINEAR, which
        // looks blocky when Noto Color Emoji's 136-px source is scaled to
        // ~19-px body size. Outline / COLR runs still use DrawGlyphRun.
        // Per-span syntax-highlight colours: attach a solid brush as the
        // drawing effect on each coloured range so DrawGlyphRun can pick it up.
        for (const auto& cr : dl.color_ranges())
        {
            dl.raw()->SetDrawingEffect(brush(cr.color),
                                       DWRITE_TEXT_RANGE{cr.start, cr.end - cr.start});
        }

        ComPtr<IDWriteTextRenderer> renderer;
        renderer.Attach(new CubicEmojiTextRenderer(rt_, dc_, dw4_.Get(), backend_.wic.Get(),
                                                   &emoji_bitmap_cache_, brush(c)));
        dl.raw()->Draw(nullptr, renderer.Get(), origin.x, origin.y);
    }

    void push_clip_rect(Rect r) override
    {
        rt_->PushAxisAlignedClip(to_d2d(r), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        clip_stack_.push_back(ClipKind::AxisAligned);
        push_clip_bounds(r);
    }

    void push_clip_rounded_rect(Rect r, float radius) override
    {
        ComPtr<ID2D1RoundedRectangleGeometry> geom;
        D2D1_ROUNDED_RECT rr{to_d2d(r), radius, radius};
        backend_.d2d->CreateRoundedRectangleGeometry(rr, geom.GetAddressOf());
        if (!geom)
        {
            // Degrade to axis-aligned clip so the stack stays balanced.
            rt_->PushAxisAlignedClip(to_d2d(r), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            clip_stack_.push_back(ClipKind::AxisAligned);
            push_clip_bounds(r);
            return;
        }
        D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(D2D1::InfiniteRect(), geom.Get(),
                                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->PushLayer(lp, nullptr);
        clip_stack_.push_back(ClipKind::Layer);
        // The rounded rect's bounding box is the same axis-aligned `r` passed
        // in — only the corners differ, not the extent — so the same
        // running-intersection bookkeeping applies here too.
        push_clip_bounds(r);
    }

    void pop_clip() override
    {
        if (clip_stack_.empty())
        {
            return;
        }
        ClipKind k = clip_stack_.back();
        clip_stack_.pop_back();
        if (!clip_bounds_stack_.empty())
        {
            clip_bounds_stack_.pop_back();
        }
        if (k == ClipKind::AxisAligned)
        {
            rt_->PopAxisAlignedClip();
        }
        else
        {
            rt_->PopLayer();
        }
    }

    // A maskless PushLayer with only its `opacity` parameter set — D2D
    // layers composite through real alpha blending on PopLayer, so nesting
    // (an inner push_opacity(0.5) inside an outer push_opacity(0.5))
    // composes to an effective 0.25 without any manual multiplication here.
    // Pushed onto the same clip_stack_ as push_clip_rounded_rect's layers
    // (ClipKind::Layer) since D2D requires clip/layer pushes on one render
    // target to be popped in exact LIFO order regardless of kind — pop_clip
    // already knows how to unwind a Layer entry, so pop_opacity reuses it.
    void push_opacity(float alpha) override
    {
        D2D1_LAYER_PARAMETERS lp =
            D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                  D2D1::IdentityMatrix(), std::clamp(alpha, 0.0f, 1.0f));
        rt_->PushLayer(lp, nullptr);
        clip_stack_.push_back(ClipKind::Layer);
        push_clip_bounds(clip_rect());
    }

    void pop_opacity() override
    {
        pop_clip();
    }

    // Bounding rect of the current accumulated clip, tracked manually since
    // D2D (unlike Cairo/CoreGraphics) has no "query current clip bounds"
    // call. An empty result here is a real, meaningful "nothing is visible"
    // — ListView::paint relies on that to skip repainting rows outside a
    // small animated-image damage rect.
    Rect clip_rect() const override
    {
        if (clip_bounds_stack_.empty())
        {
            return {0.f, 0.f, 1e9f, 1e9f};
        }
        return clip_bounds_stack_.back();
    }

    float scale_factor() const override
    {
        float dpi_x = 96.0f, dpi_y = 96.0f;
        rt_->GetDpi(&dpi_x, &dpi_y);
        return dpi_x / 96.0f;
    }

private:
    enum class ClipKind
    {
        AxisAligned,
        Layer
    };

    void update_dc(ID2D1RenderTarget* rt)
    {
        dc_ = nullptr;
        void* p = nullptr;
        if (SUCCEEDED(rt->QueryInterface(__uuidof(ID2D1DeviceContext), &p)))
        {
            dc_ = static_cast<ID2D1DeviceContext*>(p);
            dc_->Release(); // rt_ already holds the ref
        }
    }

    ID2D1SolidColorBrush* brush(Color c)
    {
        std::uint32_t key =
            (static_cast<std::uint32_t>(c.r) << 24) | (static_cast<std::uint32_t>(c.g) << 16) |
            (static_cast<std::uint32_t>(c.b) << 8) | static_cast<std::uint32_t>(c.a);
        auto it = brush_cache_.find(key);
        if (it != brush_cache_.end())
        {
            return it->second.Get();
        }
        ComPtr<ID2D1SolidColorBrush> b;
        rt_->CreateSolidColorBrush(to_d2d(c), b.GetAddressOf());
        ID2D1SolidColorBrush* raw = b.Get();
        brush_cache_.emplace(key, std::move(b));
        return raw;
    }

    Backend::Impl& backend_;
    ID2D1RenderTarget* rt_;
    ID2D1DeviceContext* dc_ = nullptr; // non-owning; valid iff rt_ IS a DeviceContext
    ComPtr<IDWriteFactory4> dw4_;      // null on pre-1607 Windows 10
    std::unordered_map<std::uint32_t, ComPtr<ID2D1SolidColorBrush>> brush_cache_;
    // Glyph-image bitmap cache for CubicEmojiTextRenderer, keyed by
    // (uniqueDataId, pixelsPerEm). Each entry is an ID2D1Bitmap created off
    // rt_'s device context; D2D bitmaps/brushes belong to the device's
    // resource domain, not to whichever bitmap is currently bound via
    // SetTarget(), so they stay valid across resize/DPI/back-buffer changes
    // within the same dc — see D2DImage::bitmap_for() for the same
    // invalidation rule (pointer-identity against rt) applied to image
    // bitmaps. Nothing here explicitly clears the cache during normal
    // painting; it only goes away when the whole D2DCanvas is destroyed and
    // recreated on genuine device loss (Surface::Impl::drop_target()/
    // ensure_target()). Otherwise it's self-bounded via a size cap in
    // get_or_make_bitmap_() (full clear once oversized) so heavy/varied
    // emoji use across a long session can't grow this unboundedly.
    CubicEmojiTextRenderer::BitmapCache emoji_bitmap_cache_;
    std::vector<ClipKind> clip_stack_;
    // Parallel to clip_stack_: the accumulated (intersected-with-parent)
    // bounds at each nesting level, so clip_rect() can report the true
    // current clip without D2D exposing a "get current clip bounds" query
    // (unlike Cairo's cairo_clip_extents / CoreGraphics'
    // CGContextGetClipBoundingBox).
    std::vector<Rect> clip_bounds_stack_;

    void push_clip_bounds(const Rect& r)
    {
        clip_bounds_stack_.push_back(
            clip_bounds_stack_.empty() ? r : intersect_rect(clip_bounds_stack_.back(), r));
    }

    static Rect intersect_rect(const Rect& a, const Rect& b)
    {
        float x0 = std::max(a.x, b.x);
        float y0 = std::max(a.y, b.y);
        float x1 = std::min(a.x + a.w, b.x + b.w);
        float y1 = std::min(a.y + a.h, b.y + b.h);
        x1 = std::max(x1, x0);
        y1 = std::max(y1, y0);
        return {x0, y0, x1 - x0, y1 - y0};
    }
};

// ─────────────────────────────────────────────────────────────────────────
//  Surface::Impl
// ─────────────────────────────────────────────────────────────────────────

struct Surface::Impl
{
    Backend::Impl& backend;
    HWND hwnd;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<IDXGISwapChain1> swap_chain;
    // Queried once the swap chain exists so begin_paint() can ask which
    // physical buffer is current each frame — see current_back_buffer_index().
    ComPtr<IDXGISwapChain3> swap_chain3;
    ComPtr<ID2D1Bitmap1> target_bmp;
    std::unique_ptr<D2DCanvas> canvas;
    bool painting = false;
    bool transparent = false;

    // DirectComposition target/visual hosting swap_chain — see
    // create_swap_chain_and_target(). Rebuilt whenever backend.dcomp_device
    // has moved on to a new device_generation (tracked here) since these
    // were last built — see create_swap_chain_and_target() for why.
    ComPtr<IDCompositionTarget> dcomp_target;
    ComPtr<IDCompositionVisual> dcomp_visual;
    int dcomp_generation = -1;

    // Per-physical-back-buffer "not yet caught up" tracking. Index is the
    // DXGI back-buffer index (0/1, matches BufferCount=2 below). The swap
    // chain is flip-model: target_bmp is rebuilt every begin_paint() (see
    // below) from whichever buffer GetCurrentBackBufferIndex() currently
    // reports, since that identity changes after every Present(). A
    // scoped/dirty-rect-only repaint therefore only ever lands on whichever physical buffer is
    // current that frame — the other buffer is left behind. `full = true`
    // means "this buffer needs a full-window repaint next time it's
    // drawn" (covers: never painted yet, just resized, or just recreated
    // after device loss). `rect` is a plain bounding-box union of
    // outstanding partial repaints owed to this buffer, meaningful only
    // when `has_rect` is set — not an exact region list, so it can
    // slightly over-invalidate when unrelated small dirty regions land
    // before this buffer's next turn. That's a perf-only trade-off, never
    // a correctness gap, and self-heals within one more frame (BufferCount
    // == 2).
    struct Backlog
    {
        bool full = true;
        bool has_rect = false;
        Rect rect{};
    };
    Backlog backlog[2];

    Impl(Backend::Impl& b, HWND h, bool t = false) : backend(b), hwnd(h), transparent(t)
    {
    }

    // Cached images keep the device context alive (they remember which one
    // drew them), so unbind the back buffers or they outlive the window.
    ~Impl()
    {
        drop_target();
    }

    // Fetches the current back buffer at `buffer_index` and binds it as
    // the D2D render target. Called every begin_paint() (not just at
    // surface creation/resize) since flip-model back-buffer identity
    // rotates every Present(). Releases any prior target first —
    // target_bmp.GetAddressOf() alone does not release an already-
    // populated ComPtr, and DXGI requires outstanding back-buffer
    // references be released for Present()/ResizeBuffers() to keep
    // working in true flip-model mode.
    void create_target_bitmap(UINT buffer_index)
    {
        dc->SetTarget(nullptr);
        target_bmp.Reset();

        ComPtr<IDXGISurface> surf;
        check(swap_chain->GetBuffer(buffer_index, IID_PPV_ARGS(surf.GetAddressOf())),
              "IDXGISwapChain1::GetBuffer");
        float dpi = static_cast<float>(GetDpiForWindow(hwnd));
        if (dpi == 0.0f)
        {
            dpi = 96.0f;
        }
        const D2D1_ALPHA_MODE bmp_alpha =
            transparent ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE;
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, bmp_alpha), dpi, dpi);
        check(dc->CreateBitmapFromDxgiSurface(surf.Get(), &bp, target_bmp.GetAddressOf()),
              "CreateBitmapFromDxgiSurface");
        dc->SetTarget(target_bmp.Get());
        dc->SetDpi(dpi, dpi);
    }

    // Current DXGI back-buffer index, or 0 if IDXGISwapChain3 (needed to
    // ask reliably) is unavailable — begin_paint() treats that as "can't
    // trust backlog indexing" and forces a full repaint instead of
    // guessing, so an unexpected driver quirk costs performance, never
    // correctness.
    UINT current_back_buffer_index() const
    {
        return swap_chain3 ? swap_chain3->GetCurrentBackBufferIndex() : 0;
    }

    void ensure_target()
    {
        if (dc)
        {
            return;
        }
        try
        {
            if (backend.device_lost_)
            {
                backend.create_d3d_device();
            }
            create_swap_chain_and_target();
            return;
        }
        catch (const HrError& e)
        {
            // The device can die between Backend::create_d3d_device() and
            // this, its very first use (driver TDR, GPU hot-unplug, laptop
            // hybrid-graphics switch) — no frame has Present()'d yet to hit
            // the mid-session device-removed recovery in
            // Surface::end_paint(), so an uncaught failure here would
            // otherwise crash on the very first paint.
            if (!is_device_lost_hr(e.hr))
            {
                throw;
            }
            dc.Reset();
            swap_chain.Reset();
        }

        // Retry once with a freshly recreated device before giving up.
        try
        {
            backend.create_d3d_device();
            create_swap_chain_and_target();
        }
        catch (const HrError&)
        {
            // Still no usable device (driver hasn't recovered yet, WARP
            // also failed, …). Leave dc/swap_chain cleared so begin_paint()
            // treats this as "nothing to paint this frame" instead of
            // letting the failure escape uncaught out of WM_PAINT — which
            // would either crash the process outright or, depending on how
            // that WM_PAINT was dispatched, get silently swallowed by
            // Windows, leaving the window stuck forever with no
            // diagnostic. The next repaint retries from scratch.
            dc.Reset();
            swap_chain.Reset();
            OutputDebugStringW(L"Tesseract: D2D device (re)creation failed; deferring "
                               L"paint until the next repaint\n");
        }
    }

    void create_swap_chain_and_target()
    {
        check(backend.d2d_dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                   dc.GetAddressOf()),
              "ID2D1Device::CreateDeviceContext");

        ComPtr<IDXGIAdapter> adapter;
        check(backend.dxgi_dev->GetAdapter(adapter.GetAddressOf()), "IDXGIDevice1::GetAdapter");
        ComPtr<IDXGIFactory2> factory2;
        check(adapter->GetParent(IID_PPV_ARGS(factory2.GetAddressOf())), "IDXGIAdapter::GetParent");

        RECT rc{};
        GetClientRect(hwnd, &rc);
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = static_cast<UINT>(std::max<LONG>(rc.right, 1));
        desc.Height = static_cast<UINT>(std::max<LONG>(rc.bottom, 1));
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc = {1, 0};
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        // Flip model unconditionally (BufferCount=2, FLIP_DISCARD) — every
        // surface used to pick BLT/SEQUENTIAL (BufferCount=1) here when
        // opaque, since a single persistent buffer made scoped repaints
        // trivially correct with no per-frame refetch. But windowed
        // BLT-model presentation has a known DWM reliability gap: Present()
        // can keep returning S_OK indefinitely while the compositor quietly
        // stops picking up new frames for that window (seen after extended
        // idle periods / GPU power-state transitions — no DXGI error, no
        // crash, the window just never visually updates again). Flip model
        // doesn't depend on DWM's redirection-bitmap handoff the same way,
        // which is why Microsoft has recommended it over BLT model for
        // years. This makes every surface use the same per-buffer backlog
        // tracking below (previously only the transparent path needed it) —
        // see Host::on_paint()'s two-pass loop (host_win32.cpp) for how the
        // resulting per-buffer catch-up is kept synchronous within a single
        // WM_PAINT rather than lazily deferred, which matters for anything
        // composited from a frequently-updated native control (e.g. the
        // compose bar's text area).
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = transparent ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;
        // CreateSwapChainForComposition (no target hwnd, no fullscreen-desc
        // param) rather than CreateSwapChainForHwnd: presenting straight
        // into a DWM-redirected HWND means DWM stretches its own cached
        // redirection bitmap to fill the window during an interactive
        // resize, since it has no same-size frame yet — independent of how
        // fast this app resizes/repaints. Handing DWM the swap chain via a
        // DirectComposition visual (below) instead lets it composite the
        // actual current buffer directly, with no redirection bitmap to
        // stretch.
        check(factory2->CreateSwapChainForComposition(backend.d3d.Get(), &desc, nullptr,
                                                      swap_chain.GetAddressOf()),
              "IDXGIFactory2::CreateSwapChainForComposition");

        canvas = std::make_unique<D2DCanvas>(backend, dc.Get());

        // GetCurrentBackBufferIndex() is flip-model-only, which every
        // surface now is.
        swap_chain.As(&swap_chain3);
        // New swap chain ⇒ both physical buffers have undefined content ⇒
        // both need a full repaint on their first use. create_target_bitmap()
        // is deliberately not called here — begin_paint() fetches the live
        // back buffer fresh on every call, including the very first one.
        backlog[0] = Backlog{};
        backlog[1] = Backlog{};

        // If the shared dcomp_device has moved on to a new generation since
        // our target/visual were built (fresh startup vs. a mid-session
        // device-loss recovery that rebuilt it), both are orphaned — a
        // target/visual created against a since-destroyed IDCompositionDevice
        // isn't valid against its replacement — and must be rebuilt too, not
        // just the swap chain.
        if (dcomp_generation != backend.device_generation)
        {
            dcomp_visual.Reset();
            dcomp_target.Reset();
            dcomp_generation = backend.device_generation;
        }
        // A target can only be created once per hwnd (a second call against
        // the same window fails) — the visual just gets new content each
        // time this function runs (first creation, or after a device-loss
        // swap-chain recreation).
        if (!dcomp_target)
        {
            check(
                backend.dcomp_device->CreateTargetForHwnd(hwnd, TRUE, dcomp_target.GetAddressOf()),
                "IDCompositionDevice::CreateTargetForHwnd");
        }
        if (!dcomp_visual)
        {
            check(backend.dcomp_device->CreateVisual(dcomp_visual.GetAddressOf()),
                  "IDCompositionDevice::CreateVisual");
            check(dcomp_target->SetRoot(dcomp_visual.Get()), "IDCompositionTarget::SetRoot");
        }
        check(dcomp_visual->SetContent(swap_chain.Get()), "IDCompositionVisual::SetContent");
        check(backend.dcomp_device->Commit(), "IDCompositionDevice::Commit");
    }

    void resize(int w, int h)
    {
        if (!dc || !swap_chain)
        {
            return;
        }
        dc->SetTarget(nullptr);
        target_bmp.Reset();
        const HRESULT resized =
            swap_chain->ResizeBuffers(0, static_cast<UINT>(std::max(w, 1)),
                                      static_cast<UINT>(std::max(h, 1)), DXGI_FORMAT_UNKNOWN, 0);
        if (is_device_lost_hr(resized))
        {
            // Nothing above the window procedure catches: rebuild on the
            // repaint that follows the resize instead of throwing.
            drop_target(true);
            return;
        }
        check(resized, "IDXGISwapChain1::ResizeBuffers");
        // ResizeBuffers discards existing buffer contents, and any
        // previously recorded backlog rects are in stale pre-resize
        // coordinates anyway — the caller (Host::on_resize) always triggers
        // a full repaint right after resizing. No create_target_bitmap()
        // call here either — the next begin_paint() fetches the live buffer
        // for whichever index is current post-resize.
        //
        // No dcomp_device->Commit() here: the visual's *content* is the
        // swap chain object itself, not a snapshot, so DWM should pick up
        // the resized buffers the next time it composites without any
        // DComp-side property change to commit. If a live resize still
        // shows a stale-size frame after this migration, adding a Commit()
        // here is the next thing to try.
        backlog[0] = Backlog{};
        backlog[1] = Backlog{};
    }

    // Backlog state doesn't need resetting here: the next ensure_target()
    // call (always triggered after a drop, via the InvalidateRect the
    // caller issues on a lost-device begin_paint()/end_paint() failure)
    // rebuilds the swap chain from scratch and resets both slots there.
    void drop_target(bool device_removed = false)
    {
        canvas.reset();
        if (dc)
        {
            dc->SetTarget(nullptr);
        }
        target_bmp.Reset();
        swap_chain3.Reset();
        swap_chain.Reset();
        dc.Reset();
        // dcomp_target/dcomp_visual are deliberately left alone here — the
        // next create_swap_chain_and_target() call rebuilds them itself if
        // (and only if) backend.dcomp_device has since moved on to a new
        // device_generation (see there for why); tearing them down
        // unconditionally on every drop would rebuild a same-generation
        // target/visual pair for no reason on the common D2DERR_RECREATE_
        // TARGET path, which doesn't touch the shared device at all.
        if (device_removed)
        {
            backend.device_lost_ = true;
        }
    }
};

Surface::Surface(Backend& b, HWND h, bool transparent)
    : impl_(std::make_unique<Impl>(b.impl(), h, transparent))
{
}

Surface::~Surface() = default;

void Surface::resize(int w, int h)
{
    impl_->resize(w, h);
}

Surface::BeginPaintResult Surface::begin_paint(bool has_dirty, Rect dirty_rect)
{
    impl_->ensure_target();

    if (!impl_->dc)
    {
        // ensure_target() could not (re)create a usable device this frame
        // (see its comment) — nothing to paint. The caller should
        // InvalidateRect to retry once the driver recovers.
        return {nullptr, false, {}};
    }

    // Every surface (opaque or transparent) is now flip-model — see
    // create_swap_chain_and_target()'s comment — so every begin_paint()
    // must track per-physical-buffer backlog the same way: the buffer
    // about to be drawn into rotates each Present(), and may be behind on
    // regions only ever painted onto the *other* buffer since this one's
    // last turn. Host::on_paint() (host_win32.cpp) calls begin_paint()/
    // end_paint() up to twice per WM_PAINT with identical arguments so
    // that catch-up happens synchronously within one paint cycle instead
    // of lazily whenever the other buffer's next unrelated repaint comes
    // — see its comment for why that matters for native-composited
    // controls that update far more often than a caret blink.
    const UINT idx = impl_->current_back_buffer_index();
    bool eff_has_dirty = has_dirty;
    Rect eff_rect = dirty_rect;

    if (!impl_->swap_chain3)
    {
        // No reliable buffer identity available — degrade to "always
        // full repaint" rather than risk mis-attributing backlog to the
        // wrong physical buffer.
        eff_has_dirty = false;
    }
    else
    {
        Impl::Backlog& bl = impl_->backlog[idx];
        if (!eff_has_dirty || bl.full)
        {
            eff_has_dirty = false;
        }
        else if (bl.has_rect)
        {
            eff_rect = union_rect(dirty_rect, bl.rect);
        }

        // This buffer is about to be brought fully up to date for
        // eff_rect (or the whole window, if !eff_has_dirty) — clear its
        // backlog.
        impl_->backlog[idx] = Impl::Backlog{false, false, {}};

        // Tell the *other* buffer it now owes whatever the *caller*
        // actually asked to change this event (has_dirty/dirty_rect —
        // not eff_has_dirty/eff_rect). idx may have redrawn the whole
        // window just to resolve its *own* backlog debt (bl.full above),
        // which says nothing about what other still needs — crediting
        // other with a full redraw in that case would falsely mark it
        // dirty forever: idx's next full redraw (forced by *its own*
        // inherited full=true) would re-poison other right back, and
        // vice versa, defeating scoped repaint permanently from the
        // first full redraw onward (every future caret blink would
        // force a full-window redraw on both buffers).
        Impl::Backlog& other = impl_->backlog[1 - idx];
        if (!has_dirty)
        {
            other.full = true;
            other.has_rect = false;
        }
        else if (!other.full)
        {
            other.rect = other.has_rect ? union_rect(other.rect, dirty_rect) : dirty_rect;
            other.has_rect = true;
        }
    }

    try
    {
        impl_->create_target_bitmap(idx);
    }
    catch (const HrError& e)
    {
        if (!is_device_lost_hr(e.hr))
        {
            throw;
        }
        impl_->drop_target(true);
        return {nullptr, false, {}};
    }
    impl_->dc->BeginDraw();
    impl_->painting = true;
    impl_->canvas->rebind(impl_->dc.Get());
    return {impl_->canvas.get(), eff_has_dirty, eff_rect};
}

bool Surface::end_paint()
{
    if (!impl_->painting)
    {
        return false;
    }
    impl_->painting = false;
    HRESULT hr = impl_->dc->EndDraw();
    if (SUCCEEDED(hr))
    {
        hr = impl_->swap_chain->Present(0, 0);
    }
    if (hr == D2DERR_RECREATE_TARGET)
    {
        impl_->drop_target();
        return true;
    }
    if (is_device_lost_hr(hr))
    {
        // Covers DEVICE_REMOVED/_RESET and — importantly — DEVICE_HUNG,
        // the common real-world TDR case (driver watchdog killing a
        // stuck/slow GPU). Missing DEVICE_HUNG here left dc/swap_chain
        // looking "valid" forever: no recovery would ever fire, and every
        // future frame would silently draw into a dead device (D2D's
        // drawing calls are void and don't surface per-call errors) with
        // no exception and no crash — just a window that never updates
        // again while the rest of the app stays responsive.
        OutputDebugStringW(L"Tesseract: D2D device lost during Present(); "
                           L"recreating\n");
        impl_->drop_target(true);
        return true;
    }
    return false;
}

// ─────────────────────────────────────────────────────────────────────────
//  Factory
// ─────────────────────────────────────────────────────────────────────────

// Offscreen render target backing D2DFactory::create_offscreen() — used by
// tk::pill.h's render_pill_bitmap() so the composer can rasterize a mention
// pill via the same Canvas API used on-screen. Mirrors what host_win32.cpp's
// own render_mention_pill() used to build by hand (a WIC bitmap +
// CreateWicBitmapRenderTarget), generalized behind the shared interface.
class D2DOffscreenSurface : public CanvasFactory::OffscreenSurface
{
public:
    D2DOffscreenSurface(Backend& owner, ComPtr<IWICBitmap> bmp, ComPtr<ID2D1RenderTarget> rt,
                        UINT pw, UINT ph)
        : bmp_(std::move(bmp)), rt_(std::move(rt)), pw_(pw), ph_(ph)
    {
        rt_->BeginDraw();
        canvas_ = tk::d2d::make_canvas(owner, rt_.Get());
    }

    Canvas& canvas() override
    {
        return *canvas_;
    }

    std::unique_ptr<Image> finish() override
    {
        if (FAILED(rt_->EndDraw()))
        {
            return nullptr;
        }
        return std::make_unique<D2DImage>(std::move(bmp_), static_cast<int>(pw_),
                                          static_cast<int>(ph_));
    }

    bool finish_bgra(std::vector<std::uint8_t>& out, std::uint32_t& w, std::uint32_t& h) override
    {
        if (FAILED(rt_->EndDraw()))
        {
            return false;
        }
        // The bitmap is GUID_WICPixelFormat32bppPBGRA: premultiplied B, G, R, A.
        const WICRect all{0, 0, static_cast<INT>(pw_), static_cast<INT>(ph_)};
        ComPtr<IWICBitmapLock> lock;
        if (FAILED(bmp_->Lock(&all, WICBitmapLockRead, lock.GetAddressOf())))
        {
            return false;
        }
        UINT stride = 0;
        UINT size = 0;
        BYTE* data = nullptr;
        if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data)) || !data)
        {
            return false;
        }
        const std::size_t row = static_cast<std::size_t>(pw_) * 4;
        if (stride < row || static_cast<std::size_t>(size) < stride * (ph_ - 1) + row)
        {
            return false;
        }
        out.resize(row * ph_);
        for (UINT y = 0; y < ph_; ++y)
        {
            std::memcpy(out.data() + static_cast<std::size_t>(y) * row,
                        data + static_cast<std::size_t>(y) * stride, row);
        }
        w = pw_;
        h = ph_;
        return true;
    }

private:
    ComPtr<IWICBitmap> bmp_;
    ComPtr<ID2D1RenderTarget> rt_;
    UINT pw_, ph_;
    std::unique_ptr<Canvas> canvas_;
};

class D2DFactory : public CanvasFactory
{
public:
    explicit D2DFactory(Backend& b) : owner_(b), backend_(b.impl())
    {
    }

    std::unique_ptr<Image> decode_image(std::span<const std::uint8_t> bytes) override
    {
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_still(*this, bytes);
        }
        return tk::d2d::decode_image(owner_, bytes);
    }

    std::unique_ptr<Image> create_image_rgba(const std::uint8_t* pixels, int w, int h) override
    {
        if (!pixels || w <= 0 || h <= 0)
        {
            return nullptr;
        }
        // Premultiply + swizzle straight RGBA → premultiplied BGRA for WIC.
        const int n = w * h * 4;
        std::vector<std::uint8_t> bgra(static_cast<size_t>(n));
        for (int i = 0; i < w * h; ++i)
        {
            const size_t o = static_cast<size_t>(i) * 4;
            const unsigned a = pixels[o + 3];
            bgra[o + 0] = static_cast<std::uint8_t>((pixels[o + 2] * a + 127) / 255); // B
            bgra[o + 1] = static_cast<std::uint8_t>((pixels[o + 1] * a + 127) / 255); // G
            bgra[o + 2] = static_cast<std::uint8_t>((pixels[o + 0] * a + 127) / 255); // R
            bgra[o + 3] = static_cast<std::uint8_t>(a);
        }
        ComPtr<IWICBitmap> bitmap;
        if (FAILED(backend_.wic->CreateBitmapFromMemory(
                static_cast<UINT>(w), static_cast<UINT>(h), GUID_WICPixelFormat32bppPBGRA,
                static_cast<UINT>(w * 4), static_cast<UINT>(n), bgra.data(),
                bitmap.GetAddressOf())))
        {
            return nullptr;
        }
        return std::make_unique<D2DImage>(std::move(bitmap), w, h);
    }

    std::unique_ptr<AnimatedImage> decode_animated_image(std::span<const std::uint8_t> bytes,
                                                         int max_px) override
    {
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_animated(*this, bytes, max_px);
        }
        if (!tk::decode_size_allowed(bytes, /*animated=*/true))
        {
            return nullptr;
        }
        // Each frame is already downscaled to max_px inside decode_animation
        // (per-frame, as it is produced) — no separate scaling pass needed.
        auto raw = tk::d2d::decode_animation(owner_, bytes, max_px, max_px);
        if (raw.empty())
        {
            return nullptr;
        }

        std::vector<std::unique_ptr<Image>> frames;
        std::vector<int> delays;
        frames.reserve(raw.size());
        delays.reserve(raw.size());

        for (auto& f : raw)
        {
            if (!f.image)
            {
                continue;
            }
            frames.push_back(std::move(f.image));
            delays.push_back(f.delay_ms);
        }

        if (frames.size() < 2)
        {
            return nullptr;
        }
        return std::make_unique<AnimatedImage>(std::move(frames), std::move(delays));
    }

    // Cheap plain-string path — CreateTextLayout with no per-range setters,
    // for a single is_plain() run. Only reached for !s.wrap (see
    // build_rich_text), so it stays one line; hard breaks folded first
    // (DirectWrite honours them even with NO_WRAP).
    std::unique_ptr<TextLayout> build_plain_(std::string_view text_u8, const TextStyle& s)
    {
        const std::string folded = fold_hard_breaks_utf8(text_u8);
        std::wstring wide = utf8_to_wide(folded);
        IDWriteTextFormat* tf = backend_.text_format_for(s.role, s.monospace);
        if (!tf)
        {
            return nullptr;
        }

        float max_w = s.max_width >= 0 ? s.max_width : 8192.0f;
        float max_h = s.max_height >= 0 ? s.max_height : 8192.0f;

        ComPtr<IDWriteTextLayout> layout;
        HRESULT hr =
            backend_.dwrite->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()), tf,
                                              max_w, max_h, layout.GetAddressOf());
        if (FAILED(hr) || !layout)
        {
            return nullptr;
        }

        if (backend_.font_fallback)
        {
            ComPtr<IDWriteTextLayout2> layout2;
            if (SUCCEEDED(layout.As(&layout2)))
            {
                layout2->SetFontFallback(backend_.font_fallback.Get());
            }
        }

        DWRITE_TEXT_ALIGNMENT a = DWRITE_TEXT_ALIGNMENT_LEADING;
        switch (s.halign)
        {
        case TextHAlign::Leading:
            a = DWRITE_TEXT_ALIGNMENT_LEADING;
            break;
        case TextHAlign::Center:
            a = DWRITE_TEXT_ALIGNMENT_CENTER;
            break;
        case TextHAlign::Trailing:
            a = DWRITE_TEXT_ALIGNMENT_TRAILING;
            break;
        }
        layout->SetTextAlignment(a);

        DWRITE_PARAGRAPH_ALIGNMENT pa = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
        switch (s.valign)
        {
        case TextVAlign::Top:
            pa = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
            break;
        case TextVAlign::Center:
            pa = DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
            break;
        case TextVAlign::Bottom:
            pa = DWRITE_PARAGRAPH_ALIGNMENT_FAR;
            break;
        }
        layout->SetParagraphAlignment(pa);

        layout->SetWordWrapping(s.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        apply_tag_sequences_(layout.Get(), wide);

        if (s.trim == TextTrim::Ellipsis)
        {
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ellipsis_sign;
            backend_.dwrite->CreateEllipsisTrimmingSign(tf, ellipsis_sign.GetAddressOf());
            layout->SetTrimming(&tr, ellipsis_sign.Get());
        }

        return std::make_unique<DWriteLayout>(std::move(layout), std::move(wide), folded);
    }

    // Reserves a fixed square box for an is_image span's carrier U+FFFC code
    // unit (see MessageListView::substitute_image_placeholders) without
    // DirectWrite ever considering a fallback glyph for it: SetInlineObject
    // routes drawing through DrawInlineObject (CubicEmojiTextRenderer just
    // forwards to Draw() below) instead of the normal glyph-run path
    // entirely, so no font's rendering of U+FFFC itself is ever consulted.
    // Draw() is intentionally a no-op — the resolved bitmap is painted
    // separately, once decoded, by MessageListView::paint_span_images.
    class BlankInlineObject final : public IDWriteInlineObject
    {
    public:
        // Square box (custom emoji): width == height == baseline, i.e. the
        // whole box sits above the baseline like a typical glyph's ink.
        explicit BlankInlineObject(float size_dip)
            : width_(size_dip), height_(size_dip), baseline_(size_dip)
        {
        }
        // Arbitrary box (mention pills): width varies with the label, and
        // baseline (DirectWrite's ascent-equivalent) is split from height
        // to match the *surrounding paragraph's real* ascent/descent — not
        // "the whole box is ascent" — so a pill never grows the line's
        // reported height beyond plain text next to it.
        BlankInlineObject(float width_dip, float height_dip, float baseline_dip)
            : width_(width_dip), height_(height_dip), baseline_(baseline_dip)
        {
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv)
            {
                return E_POINTER;
            }
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject))
            {
                *ppv = static_cast<IDWriteInlineObject*>(this);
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

        HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT, FLOAT, BOOL, BOOL,
                                       IUnknown*) override
        {
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override
        {
            if (!m)
            {
                return E_POINTER;
            }
            m->width = width_;
            m->height = height_;
            m->baseline = baseline_;
            m->supportsSideways = FALSE;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* m) override
        {
            if (!m)
            {
                return E_POINTER;
            }
            *m = {};
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before,
                                                     DWRITE_BREAK_CONDITION* after) override
        {
            if (before)
            {
                *before = DWRITE_BREAK_CONDITION_NEUTRAL;
            }
            if (after)
            {
                *after = DWRITE_BREAK_CONDITION_NEUTRAL;
            }
            return S_OK;
        }

    private:
        ULONG refs_ = 1;
        float width_, height_, baseline_;
    };

    // Draws one emoji tag sequence (England/Scotland/Wales flags: U+1F3F4 +
    // tag characters U+E0020-E007E + cancel tag U+E007F) as a single
    // pre-shaped glyph run. IDWriteTextLayout can't: its script analysis puts
    // the tag characters in their own NO_VISUAL run, so the font's GSUB
    // ligature never sees the whole sequence and only a bare black flag is
    // drawn. Shaping the sequence ourselves with IDWriteTextAnalyzer as one
    // run yields the flag glyph; Draw() hands it to the layout's renderer so
    // it takes CubicEmojiTextRenderer's colour-bitmap path like any emoji.
    class TagSequenceInlineObject final : public IDWriteInlineObject
    {
    public:
        TagSequenceInlineObject(ComPtr<IDWriteFontFace> face, float em_size,
                                std::vector<UINT16> glyphs, std::vector<FLOAT> advances,
                                std::vector<DWRITE_GLYPH_OFFSET> offsets)
            : face_(std::move(face)), em_size_(em_size), glyphs_(std::move(glyphs)),
              advances_(std::move(advances)), offsets_(std::move(offsets))
        {
            DWRITE_FONT_METRICS fm{};
            face_->GetMetrics(&fm);
            const float du = em_size_ / static_cast<float>(fm.designUnitsPerEm);
            ascent_ = fm.ascent * du;
            descent_ = fm.descent * du;
            for (FLOAT a : advances_)
            {
                width_ += a;
            }
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv)
            {
                return E_POINTER;
            }
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject))
            {
                *ppv = static_cast<IDWriteInlineObject*>(this);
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

        HRESULT STDMETHODCALLTYPE Draw(void* ctx, IDWriteTextRenderer* r, FLOAT x, FLOAT y, BOOL,
                                       BOOL, IUnknown* effect) override
        {
            if (!r)
            {
                return S_OK;
            }
            DWRITE_GLYPH_RUN run{};
            run.fontFace = face_.Get();
            run.fontEmSize = em_size_;
            run.glyphCount = static_cast<UINT32>(glyphs_.size());
            run.glyphIndices = glyphs_.data();
            run.glyphAdvances = advances_.data();
            run.glyphOffsets = offsets_.data();
            // Inline objects are positioned by their top-left corner; glyph
            // runs by their baseline origin.
            return r->DrawGlyphRun(ctx, x, y + ascent_, DWRITE_MEASURING_MODE_NATURAL, &run,
                                   nullptr, effect);
        }
        HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override
        {
            if (!m)
            {
                return E_POINTER;
            }
            m->width = width_;
            m->height = ascent_ + descent_;
            m->baseline = ascent_;
            m->supportsSideways = FALSE;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* m) override
        {
            if (!m)
            {
                return E_POINTER;
            }
            *m = {};
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before,
                                                     DWRITE_BREAK_CONDITION* after) override
        {
            if (before)
            {
                *before = DWRITE_BREAK_CONDITION_NEUTRAL;
            }
            if (after)
            {
                *after = DWRITE_BREAK_CONDITION_NEUTRAL;
            }
            return S_OK;
        }

    private:
        ULONG refs_ = 1;
        ComPtr<IDWriteFontFace> face_;
        float em_size_;
        std::vector<UINT16> glyphs_;
        std::vector<FLOAT> advances_;
        std::vector<DWRITE_GLYPH_OFFSET> offsets_;
        float width_ = 0, ascent_ = 0, descent_ = 0;
    };

    // Finds emoji tag sequences in `wide` and covers each with a
    // TagSequenceInlineObject (see above). Call after all per-range font
    // sizes are set: the object takes the layout's size at the sequence.
    // Sequences Noto doesn't ligate to one glyph are left alone.
    void apply_tag_sequences_(IDWriteTextLayout* layout, const std::wstring& wide) const
    {
        IDWriteFontFace* face = backend_.noto_emoji_face.Get();
        if (!face)
        {
            return;
        }
        // Tag characters are all U+E00xx: high surrogate 0xDB40, low
        // surrogate 0xDC00 + xx.
        auto tag_at = [&](size_t i) -> int
        {
            if (i + 1 < wide.size() && wide[i] == 0xDB40 && wide[i + 1] >= 0xDC20 &&
                wide[i + 1] <= 0xDC7F)
            {
                return wide[i + 1] - 0xDC00;
            }
            return -1;
        };
        ComPtr<IDWriteTextAnalyzer> analyzer;
        size_t i = 0;
        while (i < wide.size())
        {
            if (tag_at(i) < 0 || tag_at(i) == 0x7F || i == 0)
            {
                ++i;
                continue;
            }
            // Base code point just before the first tag (plus an optional
            // U+FE0F presentation selector ahead of the tags).
            size_t start = i;
            if (wide[start - 1] == 0xFE0F && start >= 2)
            {
                --start;
            }
            if (start >= 2 && IS_SURROGATE_PAIR(wide[start - 2], wide[start - 1]))
            {
                start -= 2;
            }
            else
            {
                start -= 1;
            }
            size_t end = i;
            while (tag_at(end) >= 0 && tag_at(end) != 0x7F)
            {
                end += 2;
            }
            if (tag_at(end) != 0x7F)
            {
                i = end; // unterminated — not a valid tag sequence
                continue;
            }
            end += 2;
            i = end;

            const UINT32 len = static_cast<UINT32>(end - start);
            if (!analyzer && FAILED(backend_.dwrite->CreateTextAnalyzer(&analyzer)))
            {
                return;
            }
            std::vector<UINT16> cluster_map(len);
            std::vector<DWRITE_SHAPING_TEXT_PROPERTIES> text_props(len);
            std::vector<UINT16> glyphs(len);
            std::vector<DWRITE_SHAPING_GLYPH_PROPERTIES> glyph_props(len);
            UINT32 glyph_count = 0;
            DWRITE_SCRIPT_ANALYSIS sa{};
            if (FAILED(analyzer->GetGlyphs(wide.c_str() + start, len, face, FALSE, FALSE, &sa, L"",
                                           nullptr, nullptr, nullptr, 0, len, cluster_map.data(),
                                           text_props.data(), glyphs.data(), glyph_props.data(),
                                           &glyph_count)) ||
                glyph_count != 1)
            {
                continue;
            }
            glyphs.resize(glyph_count);

            FLOAT em_size = 0;
            if (FAILED(layout->GetFontSize(static_cast<UINT32>(start), &em_size)) || em_size <= 0)
            {
                continue;
            }
            std::vector<FLOAT> advances(glyph_count);
            std::vector<DWRITE_GLYPH_OFFSET> offsets(glyph_count);
            if (FAILED(analyzer->GetGlyphPlacements(
                    wide.c_str() + start, cluster_map.data(), text_props.data(), len, glyphs.data(),
                    glyph_props.data(), glyph_count, face, em_size, FALSE, FALSE, &sa, L"", nullptr,
                    nullptr, 0, advances.data(), offsets.data())))
            {
                continue;
            }

            ComPtr<IDWriteInlineObject> obj;
            obj.Attach(new TagSequenceInlineObject(face, em_size, std::move(glyphs),
                                                   std::move(advances), std::move(offsets)));
            layout->SetInlineObject(obj.Get(), DWRITE_TEXT_RANGE{static_cast<UINT32>(start), len});
        }
    }

    std::unique_ptr<TextLayout> build_rich_text(std::span<const TextSpan> spans,
                                                const TextStyle& s) override
    {
        // A single unformatted, single-line run == a plain label: the cheap
        // no-per-range-setter path (this is what build_text's !wrap branch
        // did before the merge). Wrapped text keeps the per-range path
        // (parity with Qt6).
        if (spans.size() == 1 && is_plain(spans[0]) && !s.wrap)
        {
            return build_plain_(spans[0].text, s);
        }

        // Concatenate all span text to UTF-16 and plain UTF-8, tracking ranges.
        std::wstring wide;
        std::string plain_utf8;
        struct WideRange
        {
            UINT32 start, end;
            const TextSpan* sp;
        };
        std::vector<WideRange> ranges;
        ranges.reserve(spans.size());
        for (const auto& sp : spans)
        {
            UINT32 start = static_cast<UINT32>(wide.size());
            wide += utf8_to_wide(sp.text);
            plain_utf8 += sp.text;
            ranges.push_back({start, static_cast<UINT32>(wide.size()), &sp});
        }

        IDWriteTextFormat* tf = backend_.text_format_for(s.role, s.monospace);
        if (!tf)
        {
            return nullptr;
        }

        float max_w = s.max_width >= 0 ? s.max_width : 8192.0f;
        float max_h = s.max_height >= 0 ? s.max_height : 8192.0f;

        ComPtr<IDWriteTextLayout> layout;
        HRESULT hr =
            backend_.dwrite->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()), tf,
                                              max_w, max_h, layout.GetAddressOf());
        if (FAILED(hr) || !layout)
        {
            return nullptr;
        }

        if (backend_.font_fallback)
        {
            ComPtr<IDWriteTextLayout2> layout2;
            if (SUCCEEDED(layout.As(&layout2)))
            {
                layout2->SetFontFallback(backend_.font_fallback.Get());
            }
        }

        const FontRole emoji_role =
            (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineEmoji;
        const float emoji_size_dip =
            static_cast<float>(font_role_pt(emoji_role, win32_system_base_pt())) * (96.0f / 72.0f);

        // Custom-emoticon (MSC2545, TextSpan::is_image) box size: BigEmoji
        // for an emoji-only body, else InlineCustomEmoji — independent of
        // emoji_size_dip above, which only sizes native is_emoji_run glyph
        // runs (still InlineEmoji, a deliberate same-as-body no-op).
        const FontRole custom_emoji_role =
            (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineCustomEmoji;
        const float custom_emoji_size_dip =
            static_cast<float>(font_role_pt(custom_emoji_role, win32_system_base_pt())) *
            (96.0f / 72.0f);

        // Ascent/descent of this layout's own role — needed to size a
        // mention-pill span's reserved box to exactly what
        // tk::measure_pill() computes (so the placeholder here and the
        // bitmap paint_span_images later draws into it agree on width), and
        // to split BlankInlineObject's height/baseline to match the real
        // paragraph metrics rather than "the whole box is ascent" (see
        // BlankInlineObject's pill constructor comment). Computed lazily —
        // only spent on messages that actually contain a pill.
        //
        // tk::role_line_metrics()/TextLayout::ascent() can't be used here:
        // on this backend ascent() always reports the *full line height*
        // (DWriteLayout's constructor deliberately does this so Segoe UI
        // Emoji glyphs, which fill the whole line box, center correctly
        // elsewhere), so role_line_metrics() would derive a real descent of
        // 0 and hand BlankInlineObject the "whole box is ascent" shape it's
        // meant to avoid — inflating the line's reported height by however
        // much a bare space's line height exceeds the surrounding text's
        // real font ascent. real_line_metrics() queries
        // IDWriteTextLayout::GetLineMetrics() directly for the genuine
        // per-font split instead.
        float role_ascent = 0.0f, role_descent = 0.0f;
        bool have_role_metrics = false;
        auto ensure_role_metrics = [&]()
        {
            if (have_role_metrics)
            {
                return;
            }
            have_role_metrics = true;
            const RealLineMetrics lm = real_line_metrics(owner_, s.role, s.monospace);
            role_ascent = lm.ascent;
            role_descent = lm.descent;
        };

        // Apply per-span formatting.
        std::vector<DWriteLayout::UrlRange> url_ranges;
        std::vector<DWriteLayout::ColorRange> color_ranges;
        for (const auto& wr : ranges)
        {
            const TextSpan& sp = *wr.sp;
            DWRITE_TEXT_RANGE tr{wr.start, wr.end - wr.start};
            if (sp.is_image && sp.pill_kind != PillKind::Generic)
            {
                ensure_role_metrics();
                tk::PillSpec pspec;
                pspec.text = sp.image_alt;
                pspec.kind = sp.pill_kind;
                pspec.reserve_leading_visual = pill_reserves_leading_visual(sp.pill_kind);
                pspec.text_role = s.role;
                const tk::PillMetrics pm =
                    tk::measure_pill(*this, pspec, role_ascent, role_descent);
                ComPtr<IDWriteInlineObject> obj;
                obj.Attach(
                    new BlankInlineObject(pm.width, role_ascent + role_descent, role_ascent));
                layout->SetInlineObject(obj.Get(), tr);
            }
            else if (sp.is_image)
            {
                ComPtr<IDWriteInlineObject> obj;
                obj.Attach(new BlankInlineObject(custom_emoji_size_dip));
                layout->SetInlineObject(obj.Get(), tr);
            }
            else if (sp.is_emoji_run)
            {
                layout->SetFontSize(emoji_size_dip, tr);
            }
            if (sp.bold)
            {
                layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, tr);
            }
            if (sp.semibold)
            {
                layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, tr);
            }
            if (sp.italic)
            {
                layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, tr);
            }
            if (sp.code)
            {
                layout->SetFontFamilyName(mono_family_name().c_str(), tr);
            }
            if (sp.strikethrough)
            {
                layout->SetStrikethrough(TRUE, tr);
            }
            if (!sp.url.empty())
            {
                // Mention pills keep their hit-test range but render without the
                // link underline (accent colour via has_color, pill background
                // drawn by the view).
                if (!sp.is_mention)
                {
                    layout->SetUnderline(TRUE, tr);
                }
                url_ranges.push_back({wr.start, wr.end, sp.url});
            }
            if (sp.has_color)
            {
                // Foreground applied at draw time via SetDrawingEffect, so the
                // brush can be created from the live render target.
                color_ranges.push_back({wr.start, wr.end, sp.color});
            }
            else if (!sp.url.empty() && g_link_color)
            {
                color_ranges.push_back({wr.start, wr.end, *g_link_color});
            }
        }

        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout->SetWordWrapping(s.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        apply_tag_sequences_(layout.Get(), wide);

        if (s.trim == TextTrim::Ellipsis)
        {
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> sign;
            backend_.dwrite->CreateEllipsisTrimmingSign(tf, sign.GetAddressOf());
            layout->SetTrimming(&tr, sign.Get());
        }

        return std::make_unique<DWriteLayout>(std::move(layout), std::move(wide),
                                              std::move(plain_utf8), std::move(url_ranges),
                                              std::move(color_ranges));
    }

    std::unique_ptr<CanvasFactory::OffscreenSurface> create_offscreen(Size logical_size,
                                                                      float scale_factor) override
    {
        if (logical_size.w <= 0 || logical_size.h <= 0 || scale_factor <= 0)
        {
            return nullptr;
        }
        const UINT pw = static_cast<UINT>(std::max(1.f, std::round(logical_size.w * scale_factor)));
        const UINT ph = static_cast<UINT>(std::max(1.f, std::round(logical_size.h * scale_factor)));

        auto fac = tk::d2d::factories(owner_);
        if (!fac.wic || !fac.d2d)
        {
            return nullptr;
        }
        ComPtr<IWICBitmap> bmp;
        if (FAILED(fac.wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA,
                                         WICBitmapCacheOnDemand, bmp.GetAddressOf())))
        {
            return nullptr;
        }
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.f * scale_factor, 96.f * scale_factor);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(fac.d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, rt.GetAddressOf())))
        {
            return nullptr;
        }
        return std::make_unique<D2DOffscreenSurface>(owner_, std::move(bmp), std::move(rt), pw, ph);
    }

private:
    Backend& owner_;
    Backend::Impl& backend_;
};

std::unique_ptr<CanvasFactory> make_factory(Backend& b)
{
    return std::make_unique<D2DFactory>(b);
}

std::unique_ptr<Canvas> make_canvas(Backend& b, ID2D1RenderTarget* rt)
{
    return std::make_unique<D2DCanvas>(b.impl(), rt);
}

Factories factories(Backend& b)
{
    Backend::Impl& impl = b.impl();
    return Factories{impl.d2d.Get(),
                     impl.dwrite.Get(),
                     impl.wic.Get(),
                     impl.font_fallback.Get(),
                     impl.noto_emoji_face.Get(),
                     impl.noto_emoji_collection.Get(),
                     impl.d2d_dev.Get(),
                     impl.d3d.Get()};
}

RealLineMetrics real_line_metrics(Backend& b, FontRole role, bool monospace)
{
    RealLineMetrics out;
    Backend::Impl& impl = b.impl();
    IDWriteTextFormat* tf = impl.text_format_for(role, monospace);
    if (!tf)
    {
        return out;
    }
    // A throwaway single-space IDWriteTextLayout, queried directly via
    // GetLineMetrics() rather than through DWriteLayout — that wrapper's
    // ascent() intentionally always reports the full line height (see its
    // constructor comment), so it can't answer "how much of this line's
    // height is descent" the way this function needs to.
    ComPtr<IDWriteTextLayout> layout;
    HRESULT hr =
        impl.dwrite->CreateTextLayout(L" ", 1, tf, 8192.0f, 8192.0f, layout.GetAddressOf());
    if (FAILED(hr) || !layout)
    {
        return out;
    }
    DWRITE_LINE_METRICS lm{};
    UINT32 count = 0;
    if (SUCCEEDED(layout->GetLineMetrics(&lm, 1, &count)) && count > 0)
    {
        out.ascent = lm.baseline;
        out.descent = std::max(0.0f, lm.height - lm.baseline);
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────
//  make_image_from_bgra — create tk::Image from raw BGRA pixel buffer
// ─────────────────────────────────────────────────────────────────────────

std::unique_ptr<Image> make_image_from_bgra(Backend& b, const std::uint8_t* pixels, int w, int h,
                                            bool opaque)
{
    return image_from_bgra_impl(b.impl(), pixels, w, h, opaque);
}

std::unique_ptr<Image> image_from_bgra_impl(Backend::Impl& impl, const std::uint8_t* pixels, int w,
                                            int h, bool opaque)
{
    if (!pixels || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    if (!impl.wic)
    {
        return nullptr;
    }

    const UINT stride = static_cast<UINT>(w) * 4u;
    const UINT size = stride * static_cast<UINT>(h);

    // opaque=true (every pre-existing caller, e.g. MFVideoFormat_RGB32's
    // BGRX where the 4th byte is unused 0x00 from MF): declare the WIC
    // bitmap with the non-alpha BGRA format, and D2DImage's own opaque=true
    // path (see bitmap_for()) tells D2D to disregard the byte instead of
    // treating it as alpha=0. opaque=false: declare the *premultiplied*
    // BGRA format instead (`pixels` must already carry real alpha
    // premultiplied into RGB — see this function's doc comment in
    // canvas_d2d.h), and D2DImage's non-opaque path infers that same
    // pixel format straight from the WIC bitmap when binding it to a
    // render target, so it blends correctly instead of painting opaque.
    ComPtr<IWICBitmap> bmp;
    HRESULT hr = impl.wic->CreateBitmapFromMemory(
        static_cast<UINT>(w), static_cast<UINT>(h),
        opaque ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppPBGRA, stride, size,
        const_cast<BYTE*>(reinterpret_cast<const BYTE*>(pixels)), bmp.GetAddressOf());
    if (FAILED(hr) || !bmp)
    {
        return nullptr;
    }

    return std::make_unique<D2DImage>(std::move(bmp), w, h, opaque);
}

std::unique_ptr<Image> make_image_from_rgba(Backend& b, const std::uint8_t* rgba, int w, int h)
{
    if (!rgba || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    // Premultiply + swizzle straight RGBA -> premultiplied BGRA for WIC.
    std::vector<std::uint8_t> bgra(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i)
    {
        const unsigned a = rgba[i * 4 + 3];
        bgra[i * 4 + 0] = static_cast<std::uint8_t>((rgba[i * 4 + 2] * a + 127) / 255);
        bgra[i * 4 + 1] = static_cast<std::uint8_t>((rgba[i * 4 + 1] * a + 127) / 255);
        bgra[i * 4 + 2] = static_cast<std::uint8_t>((rgba[i * 4 + 0] * a + 127) / 255);
        bgra[i * 4 + 3] = static_cast<std::uint8_t>(a);
    }
    return make_image_from_bgra(b, bgra.data(), w, h, /*opaque=*/false);
}

IWICBitmap* to_native_image(const Image& img)
{
    return static_cast<const D2DImage&>(img).wic_bitmap();
}

// ─────────────────────────────────────────────────────────────────────────
//  decode_animation — multi-frame WIC decode (GIF/APNG/animated WebP)
// ─────────────────────────────────────────────────────────────────────────

namespace
{

// Pull a per-frame delay (in ms) from the WIC metadata query reader, then
// normalize it via tk::normalize_frame_delay_ms() (missing/zero delay falls
// back to 100ms; sub-20ms values are floored to 20ms).
int read_frame_delay_ms(IWICBitmapFrameDecode* frame)
{
    int delay_ms = 100;

    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(reader.GetAddressOf())) || !reader)
    {
        return delay_ms;
    }

    auto read_uint = [&](const wchar_t* path, UINT& out) -> bool
    {
        PROPVARIANT var;
        PropVariantInit(&var);
        bool ok = false;
        if (SUCCEEDED(reader->GetMetadataByName(path, &var)))
        {
            switch (var.vt)
            {
            case VT_UI2:
                out = var.uiVal;
                ok = true;
                break;
            case VT_UI4:
                out = var.uintVal;
                ok = true;
                break;
            case VT_I2:
                out = static_cast<UINT>(var.iVal);
                ok = true;
                break;
            case VT_I4:
                out = static_cast<UINT>(var.intVal);
                ok = true;
                break;
            default:
                break;
            }
        }
        PropVariantClear(&var);
        return ok;
    };

    // GIF: graphics-control extension's Delay is in 1/100 s.
    UINT gif_delay = 0;
    if (read_uint(L"/grctlext/Delay", gif_delay) && gif_delay > 0)
    {
        delay_ms = static_cast<int>(gif_delay) * 10;
    }
    else
    {
        // APNG: fcTL chunk carries DelayNumerator / DelayDenominator. WIC
        // exposes them on Windows 10 1809+. Denominator 0 means 1/100 s
        // per the PNG spec.
        UINT num = 0, denom = 100;
        if (read_uint(L"/fcTL/delay_num", num))
        {
            (void)read_uint(L"/fcTL/delay_den", denom);
            if (denom == 0)
            {
                denom = 100;
            }
            if (num > 0)
            {
                delay_ms = static_cast<int>(num * 1000u / denom);
            }
        }
        // WebP: ANMF chunk's Duration is in ms directly. The path varies
        // across codec versions; both are tried best-effort.
        UINT webp_ms = 0;
        if (delay_ms == 100 &&
            (read_uint(L"/ANMF/FrameDuration", webp_ms) || read_uint(L"/ANMF/Duration", webp_ms)) &&
            webp_ms > 0)
        {
            delay_ms = static_cast<int>(webp_ms);
        }
    }

    return tk::normalize_frame_delay_ms(delay_ms);
}

} // namespace

static void log_wic_failure(const wchar_t* step, HRESULT hr)
{
    wchar_t msg[96];
    std::swprintf(msg, std::size(msg), L"Tesseract: image %ls failed (hr=0x%08lX)\n", step,
                  static_cast<unsigned long>(hr));
    OutputDebugStringW(msg);
}

// Refuses a frame whose decoder-reported size is over the decode budget, before
// any pixel buffer is allocated. Covers formats tk::decode_size_allowed cannot
// probe (TIFF, BMP, ICO, HEIF...).
static bool wic_frame_within_budget(IWICBitmapFrameDecode* frame, bool animated)
{
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)))
    {
        return false;
    }
    if (!tk::decode_dims_allowed(w, h, animated))
    {
        OutputDebugStringW(L"Tesseract: image over decode budget, skipped\n");
        return false;
    }
    return true;
}

// Forward declaration — defined further down this file; decode_image needs
// it for its own optional max_w/max_h downscale.
static std::unique_ptr<Image> scale_wic_bitmap(IWICImagingFactory* wic, IWICBitmap* src, UINT w,
                                               UINT h, int max_w, int max_h);

std::unique_ptr<Image> decode_image(Backend& /*b*/, std::span<const std::uint8_t> bytes, int max_w,
                                    int max_h)
{
    if (bytes.empty())
    {
        return nullptr;
    }
    if (!tk::decode_size_allowed(bytes, /*animated=*/false))
    {
        return nullptr;
    }

    // Create a per-call WIC factory in the calling thread's own apartment.
    // CoInitializeEx is ref-counted per thread: S_OK means we initialised and
    // must call CoUninitialize; S_FALSE / RPC_E_CHANGED_MODE means the thread
    // already has COM and we must not uninitialise it on exit.
    // Using a thread-local factory avoids cross-apartment COM marshaling to the
    // STA — previously all factory calls marshaled through the UI thread, which
    // (a) serialised concurrent decodes and (b) required the UI thread to pump
    // its message queue during shutdown.
    const HRESULT coinit_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ComGuard
    {
        bool owned;
        ~ComGuard()
        {
            if (owned)
            {
                CoUninitialize();
            }
        }
    } com_guard{coinit_hr == S_OK};

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))))
    {
        return nullptr;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.GetAddressOf())))
    {
        return nullptr;
    }
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                            static_cast<DWORD>(bytes.size()))))
    {
        return nullptr;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                            decoder.GetAddressOf())))
    {
        return nullptr;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())))
    {
        return nullptr;
    }
    if (!wic_frame_within_budget(frame.Get(), /*animated=*/false))
    {
        return nullptr;
    }

    // Read EXIF orientation tag (274). Try the JPEG IFD path first, then the
    // TIFF/PNG path. Missing or unreadable metadata leaves the transform as the
    // identity (Rotate0) and the rotator is skipped entirely.
    WICBitmapTransformOptions exif_transform = WICBitmapTransformRotate0;
    {
        ComPtr<IWICMetadataQueryReader> meta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(meta.GetAddressOf())))
        {
            auto try_path = [&](const wchar_t* path) -> bool
            {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                bool found = false;
                if (SUCCEEDED(meta->GetMetadataByName(path, &pv)) && pv.vt == VT_UI2)
                {
                    found = true;
                    switch (pv.uiVal)
                    {
                    case 2:
                        exif_transform = WICBitmapTransformFlipHorizontal;
                        break;
                    case 3:
                        exif_transform = WICBitmapTransformRotate180;
                        break;
                    case 4:
                        exif_transform = WICBitmapTransformFlipVertical;
                        break;
                    case 5:
                        exif_transform = static_cast<WICBitmapTransformOptions>(
                            WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
                        break;
                    case 6:
                        exif_transform = WICBitmapTransformRotate90;
                        break;
                    case 7:
                        exif_transform = static_cast<WICBitmapTransformOptions>(
                            WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
                        break;
                    case 8:
                        exif_transform = WICBitmapTransformRotate270;
                        break;
                    default:
                        break; // 1 = normal; unknown values are ignored
                    }
                }
                PropVariantClear(&pv);
                return found;
            };
            if (!try_path(L"/app1/ifd/{ushort=274}"))
            {
                try_path(L"/ifd/{ushort=274}");
            }
        }
    }

    ComPtr<IWICFormatConverter> converter;
    HRESULT hr = wic->CreateFormatConverter(converter.GetAddressOf());
    if (SUCCEEDED(hr))
    {
        hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0f,
                                   WICBitmapPaletteTypeMedianCut);
    }

    // Force an eager decode into an in-memory IWICBitmap. The
    // decoder/converter chain otherwise reads pixels lazily from the
    // IWICStream, which was initialised from caller-owned memory that
    // does not outlive this call.
    ComPtr<IWICBitmap> cached;
    if (SUCCEEDED(hr))
    {
        hr = wic->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad,
                                         cached.GetAddressOf());
    }
    if (FAILED(hr))
    {
        log_wic_failure(L"decode", hr);
        return nullptr;
    }

    // Apply the EXIF orientation to the decoded bitmap, not the lazy frame:
    // IWICBitmapFlipRotator pulls pixels column-wise while codecs produce
    // them scanline-wise, so rotating a JPEG frame directly fails on large
    // photos. On failure keep the unrotated image rather than nothing.
    if (exif_transform != WICBitmapTransformRotate0)
    {
        ComPtr<IWICBitmapFlipRotator> rotator;
        ComPtr<IWICBitmap> rotated;
        hr = wic->CreateBitmapFlipRotator(rotator.GetAddressOf());
        if (SUCCEEDED(hr))
        {
            hr = rotator->Initialize(cached.Get(), exif_transform);
        }
        if (SUCCEEDED(hr))
        {
            hr = wic->CreateBitmapFromSource(rotator.Get(), WICBitmapCacheOnLoad,
                                             rotated.GetAddressOf());
        }
        if (SUCCEEDED(hr))
        {
            cached = std::move(rotated);
        }
        else
        {
            log_wic_failure(L"EXIF rotate", hr);
        }
    }

    UINT w = 0, h = 0;
    cached->GetSize(&w, &h);
    if (auto scaled = scale_wic_bitmap(wic.Get(), cached.Get(), w, h, max_w, max_h))
    {
        return scaled;
    }
    return std::make_unique<D2DImage>(std::move(cached), static_cast<int>(w), static_cast<int>(h));
}

// Downscale `src` to fit within max_w x max_h (aspect-ratio-preserving,
// independent axis limits) using WIC's own scaler, and wrap the result as a
// D2DImage. Returns nullptr (and leaves `src` alone) when `src` already fits
// or max_w/max_h <= 0 — callers should keep using `src` directly in that
// case. Takes a raw factory pointer (rather than Backend::Impl&) so it's
// usable both from the shared-backend animated-decode path and from
// decode_image's own per-call, per-thread WIC factory.
static std::unique_ptr<Image> scale_wic_bitmap(IWICImagingFactory* wic, IWICBitmap* src, UINT w,
                                               UINT h, int max_w, int max_h)
{
    if (max_w <= 0 || max_h <= 0 ||
        (std::cmp_less_equal(w, max_w) && std::cmp_less_equal(h, max_h)))
    {
        return nullptr;
    }
    const float scale = std::min(static_cast<float>(max_w) / static_cast<float>(w),
                                 static_cast<float>(max_h) / static_cast<float>(h));
    const UINT tw = std::max<UINT>(1, static_cast<UINT>(w * scale));
    const UINT th = std::max<UINT>(1, static_cast<UINT>(h * scale));

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(scaler.GetAddressOf())))
    {
        return nullptr;
    }
    if (FAILED(scaler->Initialize(src, tw, th, WICBitmapInterpolationModeFant)))
    {
        return nullptr;
    }
    ComPtr<IWICBitmap> scaled;
    if (FAILED(
            wic->CreateBitmapFromSource(scaler.Get(), WICBitmapCacheOnLoad, scaled.GetAddressOf())))
    {
        return nullptr;
    }
    return std::make_unique<D2DImage>(std::move(scaled), static_cast<int>(tw),
                                      static_cast<int>(th));
}

// One step of the GIF compositor described below: decode frame `i` from
// `decoder`, blit its delta region onto the persistent `canvas` (PBGRA,
// `canvas_w` x `canvas_h`, row stride `stride`), snapshot the composited
// result into a scaled/wrapped Image, then apply the frame's disposal
// method to `canvas` in preparation for the next call. `canvas` carries all
// compositing state between calls, so callers must invoke this for frames
// in strictly increasing order from a canvas that starts fully transparent
// (frame 0's) to reproduce correct output — this is what both the one-shot
// decode_gif_animation loop and GifCompositorSession's incremental
// decode_next_batch() rely on. Returns nullptr (canvas left unmodified) on
// a decode failure for this specific frame, matching the `continue` cases
// the two callers used to inline directly.
static std::unique_ptr<Image> composite_gif_frame(Backend::Impl& impl, IWICBitmapDecoder* decoder,
                                                  UINT i, UINT canvas_w, UINT canvas_h, UINT stride,
                                                  std::vector<std::uint8_t>& canvas, int max_w,
                                                  int max_h, int& out_delay_ms)
{
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(i, frame.GetAddressOf())))
    {
        return nullptr;
    }

    // Read per-frame rect and disposal method from GIF metadata.
    UINT left = 0, top = 0, disposal = 0;
    {
        ComPtr<IWICMetadataQueryReader> fmeta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(fmeta.GetAddressOf())))
        {
            auto read_ui = [&](const wchar_t* path) -> UINT
            {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                UINT val = 0;
                if (SUCCEEDED(fmeta->GetMetadataByName(path, &pv)))
                {
                    if (pv.vt == VT_UI1)
                    {
                        val = pv.bVal;
                    }
                    else if (pv.vt == VT_UI2)
                    {
                        val = pv.uiVal;
                    }
                    else if (pv.vt == VT_UI4)
                    {
                        val = pv.uintVal;
                    }
                }
                PropVariantClear(&pv);
                return val;
            };
            left = read_ui(L"/imgdesc/Left");
            top = read_ui(L"/imgdesc/Top");
            disposal = read_ui(L"/grctlext/Disposal");
        }
    }

    // Decode the frame's sub-region to PBGRA pixels.
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(impl.wic->CreateFormatConverter(converter.GetAddressOf())))
    {
        return nullptr;
    }
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0f,
                                     WICBitmapPaletteTypeMedianCut)))
    {
        return nullptr;
    }

    UINT fw = 0, fh = 0;
    frame->GetSize(&fw, &fh);
    if (fw == 0 || fh == 0)
    {
        return nullptr;
    }

    // Clamp frame rect to canvas bounds.
    if (left >= canvas_w || top >= canvas_h)
    {
        return nullptr;
    }
    fw = std::min(fw, canvas_w - left);
    fh = std::min(fh, canvas_h - top);

    const UINT fstride = fw * 4;
    std::vector<std::uint8_t> frame_px(fstride * fh);
    // Only the part on the canvas: the whole frame may be wider than the stride.
    const WICRect visible{0, 0, static_cast<INT>(fw), static_cast<INT>(fh)};
    if (FAILED(converter->CopyPixels(&visible, fstride, static_cast<UINT>(frame_px.size()),
                                     frame_px.data())))
    {
        return nullptr;
    }

    // For RESTORE_PREVIOUS (disposal==3): snapshot the region before we
    // write to it so we can put it back after this frame is stored.
    std::vector<std::uint8_t> saved;
    if (disposal == 3)
    {
        saved.resize(fstride * fh);
        for (UINT y = 0; y < fh; ++y)
        {
            std::memcpy(saved.data() + y * fstride, canvas.data() + (top + y) * stride + left * 4,
                        fstride);
        }
    }

    // Blit frame onto canvas.  PBGRA: alpha==0 means transparent; any
    // non-zero alpha replaces (GIF pixels are either opaque or absent).
    for (UINT y = 0; y < fh; ++y)
    {
        const auto* src = reinterpret_cast<const std::uint32_t*>(frame_px.data() + y * fstride);
        auto* dst = reinterpret_cast<std::uint32_t*>(canvas.data() + (top + y) * stride + left * 4);
        for (UINT x = 0; x < fw; ++x)
        {
            if (src[x] >> 24)
            {
                dst[x] = src[x];
            }
        }
    }

    // Snapshot the composited canvas into an independent IWICBitmap.
    // CreateBitmapFromMemory wraps (aliases) the buffer, so we
    // immediately copy it via CreateBitmapFromSource+CacheOnLoad.
    ComPtr<IWICBitmap> alias;
    if (FAILED(impl.wic->CreateBitmapFromMemory(canvas_w, canvas_h, GUID_WICPixelFormat32bppPBGRA,
                                                stride, static_cast<UINT>(canvas.size()),
                                                canvas.data(), alias.GetAddressOf())))
    {
        return nullptr;
    }
    ComPtr<IWICBitmap> snap;
    if (FAILED(impl.wic->CreateBitmapFromSource(alias.Get(), WICBitmapCacheOnLoad,
                                                snap.GetAddressOf())))
    {
        return nullptr;
    }

    std::unique_ptr<Image> frame_image;
    if (auto scaled =
            scale_wic_bitmap(impl.wic.Get(), snap.Get(), canvas_w, canvas_h, max_w, max_h))
    {
        frame_image = std::move(scaled);
    }
    else
    {
        frame_image = std::make_unique<D2DImage>(std::move(snap), static_cast<int>(canvas_w),
                                                 static_cast<int>(canvas_h));
    }
    out_delay_ms = read_frame_delay_ms(frame.Get());

    // Apply disposal method for the next frame.
    if (disposal == 2) // restore to background (transparent)
    {
        for (UINT y = 0; y < fh; ++y)
        {
            std::memset(canvas.data() + (top + y) * stride + left * 4, 0, fstride);
        }
    }
    else if (disposal == 3) // restore to previous state
    {
        for (UINT y = 0; y < fh; ++y)
        {
            std::memcpy(canvas.data() + (top + y) * stride + left * 4, saved.data() + y * fstride,
                        fstride);
        }
    }
    // disposal 0/1: leave canvas as-is

    return frame_image;
}

// GIF compositor: each WIC GIF frame is a delta region (sub-rect of the
// canvas).  We blit each frame onto a persistent PBGRA canvas buffer,
// snapshot the composited result, then apply the disposal method before
// moving to the next frame.  This produces full-canvas bitmaps that the
// animation cache can display directly without any additional compositing.
// `max_w`/`max_h` (0/0 = unbounded) downscale each composited frame
// immediately, via scale_wic_bitmap above, before it is wrapped and stored —
// so peak memory holds the one native-resolution scratch `canvas` (reused
// every frame) plus N already-scaled frames, not N native-resolution
// frames.
// Decode WIC frame `i` directly (no compositing — used for animated formats
// other than GIF, where every frame is already a full-canvas bitmap, e.g.
// WebP) into a scaled/wrapped Image. Returns nullptr on decode failure for
// this frame.
static std::unique_ptr<Image> decode_wic_frame_at(Backend::Impl& impl, IWICBitmapDecoder* decoder,
                                                  UINT i, int max_w, int max_h, int& out_delay_ms)
{
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(i, frame.GetAddressOf())))
    {
        return nullptr;
    }
    if (!wic_frame_within_budget(frame.Get(), /*animated=*/true))
    {
        return nullptr;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(impl.wic->CreateFormatConverter(converter.GetAddressOf())))
    {
        return nullptr;
    }
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0f,
                                     WICBitmapPaletteTypeMedianCut)))
    {
        return nullptr;
    }

    ComPtr<IWICBitmap> cached;
    if (FAILED(impl.wic->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad,
                                                cached.GetAddressOf())))
    {
        return nullptr;
    }

    UINT w = 0, h = 0;
    cached->GetSize(&w, &h);
    if (w == 0 || h == 0)
    {
        return nullptr;
    }

    out_delay_ms = read_frame_delay_ms(frame.Get());

    if (auto scaled = scale_wic_bitmap(impl.wic.Get(), cached.Get(), w, h, max_w, max_h))
    {
        return scaled;
    }
    return std::make_unique<D2DImage>(std::move(cached), static_cast<int>(w), static_cast<int>(h));
}

// Read the GIF logical screen descriptor's canvas size, falling back to
// frame 0's own bitmap size if the metadata is absent. Returns false if neither
// source yields a size, or if the size is over the decode budget: the screen
// descriptor is what gets allocated, whatever size the frames are.
static bool read_gif_canvas_size(IWICBitmapDecoder* decoder, UINT& out_w, UINT& out_h)
{
    out_w = out_h = 0;
    ComPtr<IWICMetadataQueryReader> dmeta;
    if (SUCCEEDED(decoder->GetMetadataQueryReader(dmeta.GetAddressOf())))
    {
        auto read_ui = [&](const wchar_t* path) -> UINT
        {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            UINT val = 0;
            if (SUCCEEDED(dmeta->GetMetadataByName(path, &pv)))
            {
                if (pv.vt == VT_UI2)
                {
                    val = pv.uiVal;
                }
                else if (pv.vt == VT_UI4)
                {
                    val = pv.uintVal;
                }
            }
            PropVariantClear(&pv);
            return val;
        };
        out_w = read_ui(L"/logscrdesc/Width");
        out_h = read_ui(L"/logscrdesc/Height");
    }

    if (out_w == 0 || out_h == 0)
    {
        ComPtr<IWICBitmapFrameDecode> f0;
        if (FAILED(decoder->GetFrame(0, f0.GetAddressOf())))
        {
            return false;
        }
        f0->GetSize(&out_w, &out_h);
    }
    return tk::decode_dims_allowed(out_w, out_h, /*animated=*/true);
}

static std::vector<AnimatedFrame>
decode_gif_animation(Backend::Impl& impl, IWICBitmapDecoder* decoder, UINT frame_count, int max_w,
                     int max_h,
                     const std::function<void(std::unique_ptr<Image>, int)>* on_first_frame,
                     const std::function<void(int, std::unique_ptr<Image>, int)>* on_extra_frame)
{
    std::vector<AnimatedFrame> result;

    UINT canvas_w = 0, canvas_h = 0;
    if (!read_gif_canvas_size(decoder, canvas_w, canvas_h))
    {
        return result;
    }

    // Compositing canvas: PBGRA, initially fully transparent.
    const UINT stride = canvas_w * 4;
    std::vector<std::uint8_t> canvas(stride * canvas_h, 0);

    result.reserve(frame_count);

    // Streaming mode (both callbacks supplied): whichever frame is the first
    // to actually decode successfully becomes "frame 0" via on_first_frame,
    // regardless of its original loop index — so a bad-but-recoverable
    // frame 0 (decode failure) doesn't leave a later frame silently paired
    // with on_extra_frame despite on_first_frame never having fired.
    const bool streaming = on_first_frame && on_extra_frame;
    bool first_emitted = false;
    int extra_index = 0;
    auto emit = [&](std::unique_ptr<Image> img, int delay_ms)
    {
        if (streaming)
        {
            if (!first_emitted)
            {
                first_emitted = true;
                (*on_first_frame)(std::move(img), delay_ms);
            }
            else
            {
                (*on_extra_frame)(extra_index++, std::move(img), delay_ms);
            }
            return;
        }
        AnimatedFrame af;
        af.image = std::move(img);
        af.delay_ms = delay_ms;
        result.push_back(std::move(af));
    };

    for (UINT i = 0; i < frame_count; ++i)
    {
        int delay_ms = 0;
        auto frame_image = composite_gif_frame(impl, decoder, i, canvas_w, canvas_h, stride, canvas,
                                               max_w, max_h, delay_ms);
        if (!frame_image)
        {
            continue;
        }
        emit(std::move(frame_image), delay_ms);
    }

    if (result.size() < 2)
    {
        result.clear();
    }

    return result;
}

std::vector<AnimatedFrame>
decode_animation(Backend& b, std::span<const std::uint8_t> bytes, int max_w, int max_h,
                 const std::function<void(std::unique_ptr<Image>, int)>* on_first_frame,
                 const std::function<void(int, std::unique_ptr<Image>, int)>* on_extra_frame)
{
    std::vector<AnimatedFrame> result;
    if (bytes.empty())
    {
        return result;
    }

    Backend::Impl& impl = b.impl();

    ComPtr<IWICStream> stream;
    if (FAILED(impl.wic->CreateStream(stream.GetAddressOf())))
    {
        return result;
    }
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                            static_cast<DWORD>(bytes.size()))))
    {
        return result;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(impl.wic->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf())))
    {
        return result;
    }

    GUID container = {};
    decoder->GetContainerFormat(&container);

    // PNG: WIC on Windows 11 exposes APNG as multi-frame but returns
    // un-composited delta frames.  Skip the animation path entirely;
    // decode_image() fetches frame 0 (the IDAT default) correctly.
    if (container == GUID_ContainerFormatPng)
    {
        return result;
    }

    UINT frame_count = 0;
    if (FAILED(decoder->GetFrameCount(&frame_count)) || frame_count <= 1)
    {
        return result;
    }

    // Hard cap on decoded frame count — shared with every other platform's
    // decoder (tk::kAnimDecodeMaxFrames). A pathological/malicious animated
    // image (huge frame count) would otherwise allocate one full-canvas
    // D2DImage per frame with no ceiling; clamping frame_count here bounds
    // both the GIF compositor below and the WebP/other-format loop further
    // down, since both read this same variable.
    frame_count = std::min<UINT>(frame_count, tk::kAnimDecodeMaxFrames);

    // Decode smaller when all the frames would not fit in memory.
    {
        UINT canvas_w = 0, canvas_h = 0;
        ComPtr<IWICBitmapFrameDecode> first;
        const bool sized = container == GUID_ContainerFormatGif
                               ? read_gif_canvas_size(decoder.Get(), canvas_w, canvas_h)
                               : SUCCEEDED(decoder->GetFrame(0, first.GetAddressOf())) &&
                                     SUCCEEDED(first->GetSize(&canvas_w, &canvas_h));
        if (sized)
        {
            const auto box = tk::anim_budget_box(
                static_cast<int>(canvas_w), static_cast<int>(canvas_h), frame_count, max_w, max_h);
            max_w = box.max_w;
            max_h = box.max_h;
        }
    }

    // GIF: delta frames require full compositing — delegate to the
    // dedicated compositor that handles offsets and disposal methods.
    if (container == GUID_ContainerFormatGif)
    {
        return decode_gif_animation(impl, decoder.Get(), frame_count, max_w, max_h, on_first_frame,
                                    on_extra_frame);
    }

    // Other animated formats (WebP, etc.): each WIC frame is already a
    // full-canvas bitmap; store them directly.
    result.reserve(frame_count);
    // See decode_gif_animation's identical `emit` for why streaming
    // dispatch is index-agnostic (frame-0-failure handling).
    const bool streaming = on_first_frame && on_extra_frame;
    bool first_emitted = false;
    int extra_index = 0;
    auto emit = [&](std::unique_ptr<Image> img, int delay_ms)
    {
        if (streaming)
        {
            if (!first_emitted)
            {
                first_emitted = true;
                (*on_first_frame)(std::move(img), delay_ms);
            }
            else
            {
                (*on_extra_frame)(extra_index++, std::move(img), delay_ms);
            }
            return;
        }
        AnimatedFrame af;
        af.image = std::move(img);
        af.delay_ms = delay_ms;
        result.push_back(std::move(af));
    };
    for (UINT i = 0; i < frame_count; ++i)
    {
        int delay_ms = 0;
        auto frame_image = decode_wic_frame_at(impl, decoder.Get(), i, max_w, max_h, delay_ms);
        if (!frame_image)
        {
            continue;
        }
        emit(std::move(frame_image), delay_ms);
    }

    if (result.size() < 2)
    {
        result.clear();
    }

    return result;
}

// ─────────────────────────────────────────────────────────────────────────
//  decode_animation_windowed — bounded-frame-window streaming decode
// ─────────────────────────────────────────────────────────────────────────

namespace
{

// Opens a fresh IWICBitmapDecoder over `bytes` (a session's own retained
// source-byte copy). Shared by both session classes below: neither holds a
// COM decoder object across decode_next_batch() calls — each call opens its
// own, uses it, and lets it go on return. This is a deliberate simplicity
// choice rather than a workaround for a confirmed WIC bug: each top-up is
// dispatched as its own independent pool task with no thread affinity (see
// ShellBase::tick_anim_'s collect_topups() dispatch), so a persistent
// decoder here would need its own cross-thread-safety story; a fresh
// decoder per call has no cross-call COM state to go stale or
// thread-mismatch, at the cost of a small amount of re-parsing (cheap
// relative to the frame decode/compositing work itself). Unlike Qt6/GTK4,
// whose underlying APIs (QImageReader / GdkPixbufLoader) are sequential-only
// and therefore require a session-lifetime-persistent decoder by
// necessity, WIC's per-frame random access (for non-GIF; GIF still needs
// in-order delta compositing, see GifCompositorSession below) makes the
// fresh-per-call approach viable here specifically. The corruption bug
// actually hit during this feature's development (frames splicing across
// animation loops) was a data race in how a session was handed to its
// caller's callback — an out-param assigned after the call returned, racing
// the callback's own already-posted UI-thread work — fixed by passing the
// session as a synchronous callback argument instead (see
// ShellBase::decode_image_streamed_windowed_'s doc comment); it was
// unrelated to decoder lifetime or thread affinity. Returns null on
// failure — callers should treat that as "no frames this call", not crash.
ComPtr<IWICBitmapDecoder> open_wic_decoder(Backend::Impl& impl,
                                           const std::vector<std::uint8_t>& bytes)
{
    ComPtr<IWICStream> stream;
    if (FAILED(impl.wic->CreateStream(stream.GetAddressOf())))
    {
        return nullptr;
    }
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                            static_cast<DWORD>(bytes.size()))))
    {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(impl.wic->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf())))
    {
        return nullptr;
    }
    return decoder;
}

// tk::AnimDecodeSession for GIF: owns the persistent compositing canvas
// (plain memory, safe to touch from any thread) plus its own copy of the
// source bytes, opening a fresh decoder from those bytes on every
// decode_next_batch() call — see open_wic_decoder's comment for why. GIF
// frames are delta-compositable only in order (see composite_gif_frame), so
// restart() must re-composite from frame 0 — it just clears the canvas and
// resets the cursor; the next decode_next_batch() call does the actual
// re-decoding.
class GifCompositorSession final : public tk::AnimDecodeSession
{
public:
    GifCompositorSession(Backend& backend,
                         std::shared_ptr<const std::vector<std::uint8_t>> owned_bytes,
                         UINT canvas_w, UINT canvas_h, UINT frame_count, int max_w, int max_h)
        : backend_(backend), owned_bytes_(std::move(owned_bytes)), canvas_w_(canvas_w),
          canvas_h_(canvas_h), stride_(canvas_w * 4), frame_count_(frame_count), max_w_(max_w),
          max_h_(max_h), canvas_(static_cast<std::size_t>(stride_) * canvas_h, 0)
    {
    }

    std::size_t memory_bytes() const override
    {
        return (owned_bytes_ ? owned_bytes_->size() : 0) + canvas_.size();
    }

    int decode_next_batch(
        int n, const std::function<void(int, std::unique_ptr<tk::Image>, int)>& on_frame) override
    {
        Backend::Impl& impl = backend_.impl();
        ComPtr<IWICBitmapDecoder> decoder = open_wic_decoder(impl, *owned_bytes_);
        if (!decoder)
        {
            return 0; // caller retries on the next top-up tick
        }
        int produced = 0;
        // Bounded by *attempts*, not by successes: a failing frame still
        // costs one attempt (cursor_ advances past it — matches
        // decode_gif_animation's "skip failed frames" behavior for a
        // genuinely corrupt frame), but capping attempts at `n` per call
        // means a run of failures can advance cursor_ by at most `n`, never
        // all the way to frame_count_ in one call. Without this cap, N
        // consecutive failures (e.g. every remaining frame failing for the
        // same underlying reason) would silently run cursor_ to
        // frame_count_, making exhausted() true despite producing nothing —
        // which AnimImageCache::advance() reads as "really reached the
        // end" and responds to by restarting the loop, i.e. it would look
        // like the animation playing its first few frames forever instead
        // of a stalled/stuck last frame.
        for (int attempted = 0; attempted < n && cursor_ < frame_count_; ++attempted)
        {
            const UINT idx = cursor_++;
            int delay_ms = 0;
            auto img = composite_gif_frame(impl, decoder.Get(), idx, canvas_w_, canvas_h_, stride_,
                                           canvas_, max_w_, max_h_, delay_ms);
            if (!img)
            {
                continue; // matches decode_gif_animation: skip failed frames
            }
            on_frame(static_cast<int>(idx), std::move(img), delay_ms);
            ++produced;
        }
        return produced;
    }

    bool exhausted() const override
    {
        return cursor_ >= frame_count_;
    }

    void restart() override
    {
        std::fill(canvas_.begin(), canvas_.end(), std::uint8_t{0});
        cursor_ = 0;
    }

private:
    Backend& backend_;
    std::shared_ptr<const std::vector<std::uint8_t>> owned_bytes_;
    UINT canvas_w_, canvas_h_, stride_, frame_count_;
    int max_w_, max_h_;
    std::vector<std::uint8_t> canvas_;
    UINT cursor_ = 0;
};

// tk::AnimDecodeSession for non-GIF animated formats (WebP, ...): each WIC
// frame is already an independent full-canvas bitmap, so this is genuinely
// random-access — restart() is just a cursor reset, no re-decode needed.
// Opens a fresh decoder per decode_next_batch() call, same rationale as
// GifCompositorSession (see open_wic_decoder's comment).
class RandomAccessFrameSession final : public tk::AnimDecodeSession
{
public:
    RandomAccessFrameSession(Backend& backend,
                             std::shared_ptr<const std::vector<std::uint8_t>> owned_bytes,
                             UINT frame_count, int max_w, int max_h)
        : backend_(backend), owned_bytes_(std::move(owned_bytes)), frame_count_(frame_count),
          max_w_(max_w), max_h_(max_h)
    {
    }

    std::size_t memory_bytes() const override
    {
        return owned_bytes_ ? owned_bytes_->size() : 0;
    }

    int decode_next_batch(
        int n, const std::function<void(int, std::unique_ptr<tk::Image>, int)>& on_frame) override
    {
        Backend::Impl& impl = backend_.impl();
        ComPtr<IWICBitmapDecoder> decoder = open_wic_decoder(impl, *owned_bytes_);
        if (!decoder)
        {
            return 0;
        }
        int produced = 0;
        // Bounded by attempts, not successes — see GifCompositorSession's
        // identical comment for why (a run of failures must not silently
        // advance cursor_ all the way to frame_count_ in one call).
        for (int attempted = 0; attempted < n && cursor_ < frame_count_; ++attempted)
        {
            const UINT idx = cursor_++;
            int delay_ms = 0;
            auto img = decode_wic_frame_at(impl, decoder.Get(), idx, max_w_, max_h_, delay_ms);
            if (!img)
            {
                continue;
            }
            on_frame(static_cast<int>(idx), std::move(img), delay_ms);
            ++produced;
        }
        return produced;
    }

    bool exhausted() const override
    {
        return cursor_ >= frame_count_;
    }

    void restart() override
    {
        cursor_ = 0;
    }

private:
    Backend& backend_;
    std::shared_ptr<const std::vector<std::uint8_t>> owned_bytes_;
    UINT frame_count_;
    int max_w_, max_h_;
    UINT cursor_ = 0;
};

} // namespace

bool decode_animation_windowed(
    Backend& b, std::span<const std::uint8_t> bytes, int max_w, int max_h,
    int window_threshold_frames,
    const std::function<void(std::unique_ptr<Image>, int, std::shared_ptr<tk::AnimDecodeSession>,
                             std::size_t)>& on_first_frame,
    const std::function<void(int, std::unique_ptr<Image>, int)>& on_extra_frame)
{
    if (bytes.empty())
    {
        return false;
    }

    Backend::Impl& impl = b.impl();

    // Owned copy: a windowed session's decoder (and, for GIF, its
    // compositing state) must keep working across many later
    // decode_next_batch() calls made well after `bytes` — caller-owned,
    // transient — has gone away.
    auto owned_bytes = std::make_shared<std::vector<std::uint8_t>>(bytes.begin(), bytes.end());

    // Used only for header sniffing (container/frame count/canvas size)
    // here — discarded once that's read. The session (constructed below)
    // opens its own fresh decoder per decode_next_batch() call instead of
    // holding this one; see open_wic_decoder's comment for why.
    ComPtr<IWICBitmapDecoder> decoder = open_wic_decoder(impl, *owned_bytes);
    if (!decoder)
    {
        return false;
    }

    GUID container = {};
    decoder->GetContainerFormat(&container);

    // APNG isn't treated as animated here either — see decode_animation.
    if (container == GUID_ContainerFormatPng)
    {
        return false;
    }

    UINT frame_count = 0;
    if (FAILED(decoder->GetFrameCount(&frame_count)) || frame_count <= 1)
    {
        return false;
    }

    frame_count = std::min<UINT>(frame_count, tk::kAnimDecodeMaxFrames);

    if (std::cmp_less_equal(frame_count, window_threshold_frames))
    {
        // Short enough that windowing isn't worth it — fall back to the
        // existing whole-batch streaming decode. `decoder`/`owned_bytes`
        // above are simply discarded; decode_animation builds its own.
        bool got_first = false;
        std::function<void(std::unique_ptr<Image>, int)> first_cb =
            [&](std::unique_ptr<Image> img, int delay_ms)
        {
            got_first = true;
            on_first_frame(std::move(img), delay_ms, nullptr, 0);
        };
        decode_animation(b, bytes, max_w, max_h, &first_cb, &on_extra_frame);
        return got_first;
    }

    std::shared_ptr<tk::AnimDecodeSession> session;
    if (container == GUID_ContainerFormatGif)
    {
        UINT canvas_w = 0, canvas_h = 0;
        if (!read_gif_canvas_size(decoder.Get(), canvas_w, canvas_h))
        {
            return false;
        }
        session = std::make_shared<GifCompositorSession>(b, owned_bytes, canvas_w, canvas_h,
                                                         frame_count, max_w, max_h);
    }
    else
    {
        session =
            std::make_shared<RandomAccessFrameSession>(b, owned_bytes, frame_count, max_w, max_h);
    }
    decoder.Reset(); // done with it — the session opens its own from here on

    // Produce just the initial resident window synchronously — NOT
    // window_threshold_frames worth (that constant only decides whether to
    // window at all; using it here would decode most of a long animation
    // up front, defeating the point). kInitialBatchFrames should be roomy
    // enough that a full tick cycle of playback has real frames to show
    // before the first collect_topups()-driven top-up lands; the resident
    // window then settles to AnimImageCache's own (smaller) steady-state
    // size once its first trim_window_locked_() call runs. Same delivery
    // shape ShellBase::make_streamed_decode_callbacks_windowed_ expects:
    // frame 0 via on_first_frame, the rest via on_extra_frame.
    bool got_first = false;
    session->decode_next_batch(tk::kAnimDecodeInitialBatchFrames,
                               [&](int idx, std::unique_ptr<Image> img, int delay_ms)
                               {
                                   if (!got_first)
                                   {
                                       got_first = true;
                                       // `session` is passed here, synchronously, as part of
                                       // on_first_frame's own call — not returned via an out-param
                                       // for the caller to assign after this whole function
                                       // returns. See this function's doc comment (canvas_d2d.h)
                                       // for the data race that distinction fixes.
                                       on_first_frame(std::move(img), delay_ms, session,
                                                      frame_count);
                                   }
                                   else
                                   {
                                       on_extra_frame(idx, std::move(img), delay_ms);
                                   }
                               });
    return got_first;
}

} // namespace tk::d2d
