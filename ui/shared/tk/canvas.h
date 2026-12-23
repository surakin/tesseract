#pragma once

// Backend-agnostic 2D drawing surface. Each platform implements this on top
// of its native 2D + text stack (Direct2D + DirectWrite, CoreGraphics +
// CoreText, QPainter, Cairo + Pango). The shared widget tree paints into
// this interface and never sees a platform handle.

#include "emoji_segmentation.h"
#include "font_config.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tk
{

struct Point
{
    float x = 0;
    float y = 0;
};

struct Size
{
    float w = 0;
    float h = 0;
};

struct Rect
{
    float x = 0;
    float y = 0;
    float w = 0;
    float h = 0;

    constexpr float right() const
    {
        return x + w;
    }
    constexpr float bottom() const
    {
        return y + h;
    }
    constexpr bool empty() const
    {
        return w <= 0 || h <= 0;
    }
};

// `r` shrunk where it is larger than `limits` and moved to lie inside it: the
// placement rule for popups and pickers in a pane that may be too small.
inline Rect fit_within(Rect r, const Rect& limits)
{
    r.w = std::min(r.w, limits.w);
    r.h = std::min(r.h, limits.h);
    // max/min rather than std::clamp, which is undefined (and aborts hardened
    // builds) when rounding leaves hi below lo.
    r.x = std::max(limits.x, std::min(r.x, limits.right() - r.w));
    r.y = std::max(limits.y, std::min(r.y, limits.bottom() - r.h));
    return r;
}

struct Color
{
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;

    static constexpr Color rgb(std::uint32_t hex)
    {
        return {static_cast<std::uint8_t>((hex >> 16) & 0xff),
                static_cast<std::uint8_t>((hex >> 8) & 0xff), static_cast<std::uint8_t>(hex & 0xff),
                255};
    }
    static constexpr Color rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a)
    {
        return {r, g, b, a};
    }
    constexpr Color with_alpha(std::uint8_t alpha) const
    {
        return {r, g, b, alpha};
    }

    friend constexpr bool operator==(const Color&, const Color&) = default;

    // Per-channel linear interpolation, `t` clamped to [0,1]. Used to fade
    // between discrete state colours (e.g. base <-> hovered fill) over a
    // tk::FloatTween (animator.h) instead of snapping between them.
    static constexpr Color lerp(Color a, Color b, float t)
    {
        const float ct = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        auto mix = [ct](std::uint8_t x, std::uint8_t y)
        {
            return static_cast<std::uint8_t>(static_cast<float>(x) +
                                             (static_cast<float>(y) - static_cast<float>(x)) * ct);
        };
        return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)};
    }

    // h in [0,360), s and l in [0,1]. Standard HSL->sRGB conversion, no
    // gamma correction (matches how every hand-picked hex literal in
    // theme.cpp was chosen, i.e. directly as sRGB byte values). Avoids
    // std::fmodf/std::fabsf so it stays constexpr-evaluable across all
    // four toolchains (pre-C++23 constexpr math support varies).
    static constexpr Color from_hsl(float h, float s, float l)
    {
        auto fabs_ = [](float x)
        {
            return x < 0.0f ? -x : x;
        };
        const float c = (1.0f - fabs_(2.0f * l - 1.0f)) * s;
        const float hp = h / 60.0f; // 0..6
        const int seg = static_cast<int>(hp);
        const float hp_frac = hp - static_cast<float>(seg);
        const float x = (seg % 2 == 0) ? c * hp_frac : c * (1.0f - hp_frac);
        float r1 = 0, g1 = 0, b1 = 0;
        switch (seg)
        {
        case 0:
            r1 = c;
            g1 = x;
            b1 = 0;
            break;
        case 1:
            r1 = x;
            g1 = c;
            b1 = 0;
            break;
        case 2:
            r1 = 0;
            g1 = c;
            b1 = x;
            break;
        case 3:
            r1 = 0;
            g1 = x;
            b1 = c;
            break;
        case 4:
            r1 = x;
            g1 = 0;
            b1 = c;
            break;
        default:
            r1 = c;
            g1 = 0;
            b1 = x;
            break;
        }
        const float m = l - c / 2.0f;
        auto to_byte = [m](float v)
        {
            return static_cast<std::uint8_t>((v + m) * 255.0f + 0.5f);
        };
        return {to_byte(r1), to_byte(g1), to_byte(b1), 255};
    }
};

// Sizes come from font_role_pt() (base + per-role offset + the user's font
// config, font_config.h). Backends pick the platform-native font face (Segoe
// UI Variable on Win32, the system font on macOS, the GTK theme font on GTK4,
// QApplication::font() on Qt6) unless the user chose a family, and apply the
// role's weight + size.
enum class FontRole
{
    Small,             // base−3 regular  — hint text
    Caption,           // base−1 regular  — section labels, secondary metadata
    Body,              // base+1 regular  — message body
    SenderName,        // base   semibold — message sender row
    Timestamp,         // base−2 regular  — HH:MM right-side footer
    SidebarName,       // base+1 semibold — room name in the room list
    SidebarPreview,    // base−1 regular  — last-message preview
    UnreadBadge,       // base−1 semibold — number inside the accent pill
    Title,             // base+3 semibold — room header
    UiSemibold,        // base−1 semibold — button label
    BigEmoji,          // base×2 regular   — emoji-only message body
    InlineEmoji,       // (base+1)×5/4 regular — emoji within mixed-text body
    InlineCustomEmoji, // (base+1)×5/4 regular — custom-emoticon image boxes
                       // (TextSpan::is_image, MSC2545) within mixed-text
                       // bodies. Deliberately independent of InlineEmoji:
                       // that role governs native Unicode emoji runs and is
                       // currently a same-as-body no-op "pending tuning"
                       // (see font_role_pt below), while custom emoji are
                       // meant to render larger starting now.
    EmojiPickerCell,   // base+9 regular  — emoji picker grid cells
    ReactionEmoji,     // base+3 regular  — emoji glyph inside reaction chips
    ReactionText, // ReactionEmoji×4/5 regular — text run beside/instead of emoji in a reaction chip
};

// ── Shared FontRole + avatar policy (canvas_common.cpp) ────────────────────
//
// The FontRole→weight rule ("semibold for emphasis roles") and the avatar
// initials word-split are identical app policy across every backend. They
// live here so the four backends share one source of truth and keep only the
// genuinely-native bits (font face construction, locale-aware uppercasing,
// glyph drawing). See docs/UI-PARITY.md.

// True for the roles drawn semibold (DemiBold / SEMI_BOLD / emphasized UI
// font), false for the regular-weight roles. Per-role point sizes are
// computed via font_role_pt() from the platform system font base (Qt6:
// QApplication::font; GTK4: GtkSettings gtk-font-name; D2D/CG: Settings).
// Family may also differ per backend (e.g. D2D uses Segoe UI Variable).
bool font_role_is_semibold(FontRole role);

// Returns the pt size for `role` given the system body font size `base_pt`.
// The base is replaced by the user's base size when one is set, and each role
// is an additive offset from it plus its category's user delta (font_config.h);
// BigEmoji is 2x. Minimum returned size is 6pt. Defined in canvas_common.cpp.
int font_role_pt(FontRole role, int base_pt);

// Global emoji-size tweak for the Linux backends. Both the Qt6 and GTK4
// text stacks multiply their emoji-run point size by this on top of their
// own per-stack stock-rendering compensation (Qt scales Noto Color Emoji's
// CBDT bitmap smaller than Cairo/Pango does — see each backend). Kept
// shared so bumping this one number resizes emoji on both backends together
// and they stay visually matched. macOS / Windows do not use it.
inline constexpr double kEmojiSizeAdjust = 1.0;

// Avatar initials disc: the glyph point size as a fraction of the circle
// diameter. Shared so the four backends can't drift (Qt previously used
// 0.36 while the others used 0.42).
inline constexpr float kAvatarInitialsFontRatio = 0.42f;

// Avatar initials policy: split `name` on whitespace and return the first
// usable grapheme of the first two words that have one, as UTF-8. Punctuation,
// brackets and symbols ("(Bob) Smith" → "BS", "@neo" → "n") are skipped, and a
// word made only of them ("Alice - Work" → "AW") contributes nothing. Letters of
// any script, digits and emoji are usable; an emoji initial keeps its whole
// cluster (flags, ZWJ sequences, skin tones, VS16). Returns "?" when nothing
// usable is found. UTF-8-correct: never splits a multibyte code point.
//
// This is the shared *word-split* policy only. The result is left in the
// source case; each backend applies its own locale-aware uppercasing before
// drawing (so e.g. Turkish casing stays correct). For the common ASCII case
// the result is already what gets drawn.
std::string initials_of(std::string_view name);

// What Canvas::draw_initials_circle does with its text: derive initials from
// a display name (initials_of), or draw a short literal glyph as-is ("@" for
// an @room pill, "+3" for a call banner's overflow count), which initials_of
// would otherwise strip as punctuation.
enum class AvatarText
{
    Initials,
    Literal
};

enum class TextHAlign
{
    Leading,
    Center,
    Trailing
};
enum class TextVAlign
{
    Top,
    Center,
    Bottom
};
enum class TextTrim
{
    None,
    Ellipsis
};

struct TextStyle
{
    FontRole role = FontRole::Body;
    TextHAlign halign = TextHAlign::Leading;
    TextVAlign valign = TextVAlign::Top;
    TextTrim trim = TextTrim::None;
    bool wrap = false;
    // Render the whole layout in the platform monospace face (the same face
    // backends use for `TextSpan::code`), keeping the role's point size and
    // weight. Used by the IRC message layout.
    bool monospace = false;
    float max_width = -1.0f; // -1 = unbounded
    float max_height = -1.0f;
};

// Replace every Unicode mandatory line/paragraph break in a UTF-8 string with
// a space. A wrap=false layout must occupy exactly one line, but the native
// text stacks (DirectWrite, CoreText, QPainter, Pango) all honour hard breaks
// regardless of the no-wrap flag — so a "single line" style would otherwise
// spill across several lines and overflow its fixed-height container. Each
// backend folds its single-line input through this so measure and draw agree.
// Covers LF, CR, VT, FF, NEL (U+0085), LINE SEPARATOR (U+2028) and PARAGRAPH
// SEPARATOR (U+2029).
inline std::string fold_hard_breaks_utf8(std::string_view in)
{
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();)
    {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == 0x0A || c == 0x0D || c == 0x0B || c == 0x0C)
        {
            out += ' ';
            i += 1;
        }
        else if (c == 0xC2 && i + 1 < in.size() && static_cast<unsigned char>(in[i + 1]) == 0x85)
        {
            out += ' '; // U+0085 NEL
            i += 2;
        }
        else if (c == 0xE2 && i + 2 < in.size() && static_cast<unsigned char>(in[i + 1]) == 0x80 &&
                 (static_cast<unsigned char>(in[i + 2]) == 0xA8 ||
                  static_cast<unsigned char>(in[i + 2]) == 0xA9))
        {
            out += ' '; // U+2028 LS / U+2029 PS
            i += 3;
        }
        else
        {
            out += in[i];
            i += 1;
        }
    }
    return out;
}

// Opaque platform-decoded image. Outlives the Canvas that drew it.
class Image
{
public:
    virtual ~Image() = default;
    // Distinct for every image made, unlike its address: for cache keys.
    std::uint64_t serial() const
    {
        return serial_;
    }
    virtual int width() const = 0;
    virtual int height() const = 0;
    // Approximate resident size of the decoded pixels (and any cached
    // backend-scaled/GPU copies), in bytes. Each backend reports its true
    // allocation via its native API so the image cache's byte budget tracks
    // real memory rather than a w*h*4 guess.
    virtual std::size_t memory_bytes() const = 0;
    // Drop memoised derived copies (pre-scaled / per-size caches) that can be
    // rebuilt on the next paint, keeping the base pixels. Called by the image
    // GC on images nothing has painted recently. UI thread only, never during
    // paint. Backends without such caches keep the default no-op.
    virtual void trim_derived() const
    {
    }

private:
    static std::uint64_t next_serial_()
    {
        static std::atomic<std::uint64_t> n{0};
        return ++n;
    }
    std::uint64_t serial_ = next_serial_();
};

// Shared handle to a decoded image. The image cache hands these out so many
// widgets can pin the same image; eviction only reclaims an image once the
// cache holds the sole reference (use_count() == 1).
using ImageRef = std::shared_ptr<Image>;

// Animated image: holds pre-decoded, pre-scaled frames with per-frame delays.
// current_frame() advances internally using steady_clock — call it every
// paint and schedule a repaint via ms_until_next_frame() to animate.
class AnimatedImage
{
public:
    AnimatedImage(std::vector<std::unique_ptr<Image>> frames, std::vector<int> delays_ms)
        : frames_(std::move(frames)), delays_ms_(std::move(delays_ms)),
          next_tp_(std::chrono::steady_clock::now() + std::chrono::milliseconds(delays_ms_[0]))
    {
        assert(!frames_.empty());
        assert(frames_.size() == delays_ms_.size());
    }

    const Image& current_frame() const
    {
        const auto now = std::chrono::steady_clock::now();
        while (now >= next_tp_)
        {
            cur_idx_ = (cur_idx_ + 1) % frames_.size();
            next_tp_ += std::chrono::milliseconds(delays_ms_[cur_idx_]);
        }
        return *frames_[cur_idx_];
    }

    int ms_until_next_frame() const
    {
        using ms = std::chrono::milliseconds;
        const auto rem =
            std::chrono::duration_cast<ms>(next_tp_ - std::chrono::steady_clock::now()).count();
        return static_cast<int>(std::max(ms::rep{1}, rem));
    }

    int width() const
    {
        return frames_[0]->width();
    }
    int height() const
    {
        return frames_[0]->height();
    }
    int frame_count() const
    {
        return static_cast<int>(frames_.size());
    }

    std::size_t memory_bytes() const
    {
        std::size_t total = 0;
        for (const auto& f : frames_)
        {
            total += f->memory_bytes();
        }
        return total;
    }

    void trim_derived() const
    {
        for (const auto& f : frames_)
        {
            f->trim_derived();
        }
    }

private:
    std::vector<std::unique_ptr<Image>> frames_;
    std::vector<int> delays_ms_;
    mutable std::size_t cur_idx_ = 0;
    mutable std::chrono::steady_clock::time_point next_tp_;
};

// Opaque platform-laid-out text run. Owns the shaped glyphs; cheap to
// redraw across paints, expensive to construct.
class TextLayout
{
public:
    virtual ~TextLayout() = default;
    virtual Size measure() const = 0;
    virtual int line_count() const = 0;
    // Distance from the top of the layout box to the baseline (typographic
    // ascent). Use this instead of measure().h for vertically centering
    // single-line glyphs that leave an empty descender below the baseline.
    virtual float ascent() const = 0;
    // Returns the URL of the hyperlink whose glyph bounds contain `local`
    // (layout-local coordinates: origin = the Point passed to draw_text).
    // Returns "" when not over a hyperlink. Backends override when
    // build_rich_text is fully implemented; plain-text layouts always return "".
    virtual std::string link_at(Point /*local*/) const
    {
        return {};
    }

    // UTF-8 byte offset of the character nearest to `local` (layout-local
    // coords). Returns -1 when not over any character or when the backend
    // does not support hit-testing (plain-text-only layouts).
    virtual int char_index_at(Point /*local*/) const
    {
        return -1;
    }

    // Highlight rects for the UTF-8 byte range [start_byte, end_byte).
    // May return multiple rects for multi-line selections. Returns empty
    // when the backend does not implement this or the range is empty.
    virtual std::vector<Rect> selection_rects(int /*start_byte*/, int /*end_byte*/) const
    {
        return {};
    }

    // Plain UTF-8 text for the range [start_byte, end_byte) as rendered.
    // Used to put the selected substring onto the clipboard.
    virtual std::string text_range(int /*start_byte*/, int /*end_byte*/) const
    {
        return {};
    }
};

// What a mention pill represents, purely for paint styling (icon-glyph
// fallback choice when no avatar image is available) — NOT for click
// dispatch, which stays keyed off TextSpan::url via Client::parse_matrix_link
// (see ShellBase::open_matrix_link). Generic is any non-pill run.
enum class PillKind : std::uint8_t
{
    Generic,
    User,
    Room,
    Event,
};

// One formatting run for rich text. Bold, italic, code, and strikethrough
// may be combined; `text` is plain UTF-8 (no markup, newlines as '\n').
// `url` is non-empty iff this run is a hyperlink — backends render it with
// underline + link colour.
// `spoiler` is true for MSC2010 spoiler spans; `spoiler_reason` is the
// optional reason string from data-mx-spoiler="reason".
struct TextSpan
{
    std::string text;
    std::string url;
    std::string spoiler_reason;
    bool bold = false;
    bool semibold = false;
    bool italic = false;
    bool code = false;       // render in monospace (inline `code` or fenced block)
    bool code_block = false; // part of a fenced ```block``` (vs inline code)
    bool strikethrough = false;
    bool spoiler = false;
    // Explicit foreground colour for this run (syntax-highlighted code, or a
    // mention's accent text). When has_color is false, backends paint with the
    // draw_text() colour.
    bool has_color = false;
    Color color{};
    // Mention pill: an intentional mention (matrix.to user link or @room). The
    // run keeps its `url` for hit-testing but is drawn without the link
    // underline; `background` is filled as a rounded pill behind the text.
    bool is_mention = false;
    bool has_background = false;
    Color background{};
    // Which kind of pill this mention renders as (Generic when is_mention is
    // false). See tk::pill.h for the shared measure/paint helpers that use
    // this only to pick a fallback glyph — click routing stays url-based.
    PillKind pill_kind = PillKind::Generic;
    // True for emoji grapheme clusters within mixed text/emoji spans.
    // Backends render these runs at FontRole::InlineEmoji size (~125% body).
    bool is_emoji_run = false;
    // An MSC2545 inline custom emoticon (<img data-mx-emoticon>) parsed by
    // html_spans.cpp — a leaf run with no text content of its own (`text`
    // left empty; `image_mxc`/`image_alt` carry the source and fallback
    // instead). MessageListView is what actually renders these: it
    // substitutes a fixed placeholder glyph into `text` (sized via
    // is_emoji_run, so it reserves a proper emoji-sized square box during
    // wrap/layout) before building the TextLayout, then at paint time draws
    // `image_mxc`'s decoded bitmap over that box once resolved — the same
    // "placeholder now, real content once decoded" degradation already used
    // for other async-loading inline images (e.g. reaction chips), rather
    // than trying to fit arbitrarily-wide alt text into a small image box.
    // `image_alt` (":shortcode:") is used for plain-text/clipboard
    // extraction in place of the placeholder glyph, never for painting.
    bool is_image = false;
    std::string image_mxc;
    std::string image_alt;
};

// True for a run that carries no formatting at all — a `build_rich_text`
// span list of exactly one such span is layout-equivalent to a plain string,
// so the backends take their cheap single-line path for it.
inline bool is_plain(const TextSpan& s)
{
    return s.url.empty() && !s.has_color && !s.has_background && !s.bold && !s.semibold &&
           !s.italic && !s.code && !s.code_block && !s.strikethrough && !s.spoiler &&
           !s.is_mention && !s.is_emoji_run && !s.is_image;
}

class Canvas; // defined below; CanvasFactory::OffscreenSurface refers to it

// Per-platform factory for backend-owned resources. The platform host
// owns one of these and hands it to the shared widget tree, which uses it
// to decode avatars and build text layouts as widgets mount.
class CanvasFactory
{
public:
    virtual ~CanvasFactory() = default;

    virtual std::unique_ptr<Image> decode_image(std::span<const std::uint8_t> bytes) = 0;

    // Create an Image from a raw RGBA8888 pixel buffer (stride = w * 4).
    // Returns nullptr on backends that don't implement this (default).
    virtual std::unique_ptr<Image> create_image_rgba(const std::uint8_t* /*pixels*/, int /*w*/,
                                                     int /*h*/)
    {
        return nullptr;
    }

    // Downscale `src` to fit within max_w × max_h, preserving aspect ratio,
    // using a high-quality multi-pass filter (box/bicubic). Returns nullptr
    // when the image already fits or the backend doesn't override this
    // (caller should keep the original in that case).
    virtual std::unique_ptr<Image> scale_image(const Image& /*src*/, int /*max_w*/, int /*max_h*/)
    {
        return nullptr;
    }

    // Decode all frames of an animated GIF or WebP from `bytes`, pre-scaling
    // each frame to fit within max_px × max_px (aspect-ratio-preserving).
    // Returns nullptr for static (single-frame) images, on decode failure,
    // or when the backend does not override this method.
    virtual std::unique_ptr<AnimatedImage>
    decode_animated_image(std::span<const std::uint8_t> /*bytes*/, int /*max_px*/)
    {
        return nullptr;
    }

    // Lay out a rich-text run list. All spans share the base `TextStyle`
    // (role, wrap, trim, max_width, ...); per-span fields (bold, url, colour,
    // is_emoji_run, is_image, ...) select the formatting. Every backend fully
    // implements this; a one-element span list where `is_plain(spans[0])` is
    // taken through the same cheap single-line path `build_text` used to have.
    virtual std::unique_ptr<TextLayout> build_rich_text(std::span<const TextSpan> spans,
                                                        const TextStyle&) = 0;

    // Lay out a plain string. Non-virtual shim over `build_rich_text`: folds
    // hard breaks for a single-line style, and routes an emoji-bearing string
    // through emoji-run segmentation so inline emoji size at
    // `FontRole::InlineEmoji`. All ~250 call sites are unchanged; the ~28
    // genuinely-rich callers use `build_rich_text` directly.
    std::unique_ptr<TextLayout> build_text(std::string_view utf8, const TextStyle& s)
    {
        TextSpan whole;
        whole.text = s.wrap ? std::string(utf8) : tk::fold_hard_breaks_utf8(utf8);
        if (!s.monospace && tk::text_has_emoji(whole.text))
        {
            return build_rich_text(tk::segment_emoji_runs(whole), s);
        }
        const TextSpan one[]{std::move(whole)};
        return build_rich_text({one, 1}, s);
    }

    // Lay out a single glyph at exactly `s.role`'s configured size, even
    // when the glyph is an emoji. Unlike `build_text`, this never routes
    // through emoji-run segmentation — every backend's `build_rich_text`
    // silently substitutes `FontRole::InlineEmoji`/`BigEmoji` for an
    // `is_emoji_run` span regardless of the caller's role, which is right
    // for emoji inside a body of surrounding text but wrong for a call site
    // whose entire content *is* one glyph (an emoji-picker cell, a chosen
    // status emoji): the glyph should render at the role it was asked for,
    // and `measure()`/`ascent()` should describe exactly what gets drawn so
    // hand-centering (`bounds + (size - measure()) / 2`) stays correct on
    // every backend.
    std::unique_ptr<TextLayout> build_glyph(std::string_view utf8, const TextStyle& s)
    {
        TextSpan whole;
        whole.text = tk::fold_hard_breaks_utf8(utf8);
        const TextSpan one[]{std::move(whole)};
        return build_rich_text({one, 1}, s);
    }

    // True when `glyph` (one emoji, possibly a multi-codepoint sequence)
    // lays out at FontRole::EmojiPickerCell, with this backend's normal font
    // fallback, as one real glyph: no missing-glyph box, and not broken up
    // into several visible pieces (e.g. a base plus a separate tone swatch).
    // Used by tk::detect_emoji_version(). Default: true (Win32 bundles an
    // emoji font that covers the whole table).
    virtual bool can_render_emoji(std::string_view /*glyph*/)
    {
        return true;
    }

    // An offscreen render target: draw into canvas() with the exact same
    // Canvas API used for on-screen painting, then call finish() once to get
    // the rasterized result as a portable tk::Image. Used by tk::pill.h's
    // render_pill_bitmap() so the composer can insert a pill as a single
    // atomic bitmap (native rich-text controls have no generic "paint a
    // shared widget tree here" hook the way on-screen surfaces do).
    class OffscreenSurface
    {
    public:
        virtual ~OffscreenSurface() = default;
        virtual Canvas& canvas() = 0;
        // Invalidates canvas() — call at most once, after all drawing.
        virtual std::unique_ptr<Image> finish() = 0;
        // Alternative to finish(): ends drawing and hands back the pixels instead of an
        // Image, as premultiplied BGRA (the byte order every backend's bitmap already has and
        // draw_bgra_premult_pixels() takes), `w * 4` bytes per row with no padding, top row
        // first. Returns false (and leaves the outputs alone) when the backend cannot. Call at
        // most once, after all drawing, instead of finish().
        virtual bool finish_bgra(std::vector<std::uint8_t>& /*out*/, std::uint32_t& /*w*/,
                                 std::uint32_t& /*h*/)
        {
            return false;
        }
    };

    // `logical_size` is in the same logical-pixel units as every other Canvas
    // API; `scale_factor` matches Canvas::scale_factor() for crisp output at
    // the surface's actual DPI. Returns nullptr on backends that don't
    // override this (default) — callers must degrade gracefully (e.g.
    // render_pill_bitmap() returns nullptr, and insert_mention() falls back
    // to plain text exactly as it already does when insert_mention() itself
    // is unimplemented).
    virtual std::unique_ptr<OffscreenSurface> create_offscreen(Size /*logical_size*/,
                                                               float /*scale_factor*/)
    {
        return nullptr;
    }
};

// The drawing API the widget tree paints into. State is the current clip
// stack; everything else is per-call. Coordinates are logical pixels;
// scale_factor() reports the DPI scale of the surface for any widget that
// needs to snap to physical pixel boundaries.
class Canvas
{
public:
    virtual ~Canvas() = default;

    virtual void clear(Color) = 0;

    virtual void fill_rect(Rect, Color) = 0;
    virtual void fill_rounded_rect(Rect, float radius, Color) = 0;
    virtual void stroke_rect(Rect, Color, float width = 1.0f) = 0;
    virtual void stroke_rounded_rect(Rect, float radius, Color, float width = 1.0f) = 0;
    virtual void draw_line(Point from, Point to, Color, float width = 1.0f) = 0;

    virtual void draw_image(const Image&, Rect dst) = 0;
    virtual void draw_image_subregion(const Image&, Rect src, Rect dst) = 0;

    // Draw RGBA8888 pixels into dst, bilinearly scaling to fit.
    // Returns true if the backend drew the frame; false if the caller should
    // fall back to CanvasFactory::create_image_rgba() + draw_image().
    // The Qt6 override wraps the caller's buffer in a non-owning QImage and
    // calls QPainter::drawImage() directly — zero extra allocation, no
    // scaled_for() pre-filter, avoiding cache thrash on video frame updates.
    virtual bool draw_rgba_pixels(const std::uint8_t* /*pixels*/, std::uint32_t /*w*/,
                                  std::uint32_t /*h*/, Rect /*dst*/)
    {
        return false;
    }

    // Draw premultiplied BGRA pixels (Cairo ARGB32 / D3D BGRA layout) into dst,
    // scaling to fit.  Layout: pixels[i*4+0]=B, [1]=G, [2]=R, [3]=A,
    // all channels premultiplied by A/255.  Allows all backends to skip the
    // per-pixel premult loop at paint time when frames are pre-converted on a
    // worker thread.
    // `high_quality` selects cubic-family resampling instead of the default
    // bilinear — worth the extra cost for screen-share content (text/UI edges)
    // but not for ~30fps camera video. Backends without a cheaper bilinear
    // fallback (macOS already draws everything at cubic quality) ignore it.
    // Every current backend implements this; the default returns false as a safety
    // net for future backends that may not yet override it.
    virtual bool draw_bgra_premult_pixels(const std::uint8_t* /*pixels*/, std::uint32_t /*w*/,
                                          std::uint32_t /*h*/, Rect /*dst*/,
                                          bool /*flip_h*/ = false, bool /*high_quality*/ = false)
    {
        return false;
    }

    // Circular clip, for avatars. The image is drawn into the diameter square
    // (stretched, not cropped), so callers must pass a square image or go
    // through draw_avatar (views/media_utils.h), which crops. Diameter is
    // logical pixels.
    virtual void draw_circle_image(const Image&, Point centre, float diameter) = 0;

    // Initials-fallback avatar — backend renders initials_of(`name`) (or
    // `name` itself with AvatarText::Literal), uppercased, centred in a
    // filled circle. Lives on the canvas because each backend already owns
    // the font path the initials need.
    void draw_initials_circle(std::string_view name, Point centre, float diameter, Color bg,
                              Color fg, AvatarText text = AvatarText::Initials)
    {
        draw_initials_circle_(name, centre, diameter, bg, fg, text);
    }

    virtual void draw_text(const TextLayout&, Point origin, Color) = 0;

    virtual void push_clip_rect(Rect) = 0;
    virtual void push_clip_rounded_rect(Rect, float radius) = 0;
    virtual void pop_clip() = 0;

    // Multiplies the alpha of everything drawn between this call and the
    // matching pop_opacity() by `alpha` (clamped to [0,1]) — used to fade a
    // whole widget's paint output in/out as one unit (see tk::FloatTween),
    // rather than approximating a fade by clipping geometry. Nests
    // correctly (an inner push_opacity(0.5) inside an outer
    // push_opacity(0.5) composites to an effective 0.25) and must be
    // balanced like push_clip_rect/pop_clip — including relative to those
    // calls, since some backends share one underlying layer stack with
    // clipping.
    virtual void push_opacity(float alpha) = 0;
    virtual void pop_opacity() = 0;

    // Bounding rect of the current accumulated clip in surface coordinates.
    // ListView uses this to skip paint_row() for rows that lie entirely
    // outside the repainted region (e.g. a small partial-update from an
    // animated-image tick). Default returns a full-coverage sentinel so
    // backends that do not track clip state never cull rows incorrectly.
    virtual Rect clip_rect() const
    {
        return {0.f, 0.f, 1e9f, 1e9f};
    }

    virtual float scale_factor() const = 0;

protected:
    // Backend hook behind draw_initials_circle (kept non-virtual so its
    // default argument can't diverge between overrides).
    virtual void draw_initials_circle_(std::string_view name, Point centre, float diameter,
                                       Color bg, Color fg, AvatarText text) = 0;
};

// RAII for Canvas clip pushes: pushes in the constructor and calls pop_clip()
// in the destructor, so a clip can't outlive its scope or leak past an early
// return.
class [[nodiscard]] ClipScope
{
public:
    ClipScope(Canvas& canvas, Rect rect) : canvas_(canvas)
    {
        canvas_.push_clip_rect(rect);
    }
    ClipScope(Canvas& canvas, Rect rect, float radius) : canvas_(canvas)
    {
        canvas_.push_clip_rounded_rect(rect, radius);
    }
    ~ClipScope()
    {
        canvas_.pop_clip();
    }
    ClipScope(const ClipScope&) = delete;
    ClipScope& operator=(const ClipScope&) = delete;

private:
    Canvas& canvas_;
};

// Same for push_opacity() / pop_opacity().
class [[nodiscard]] OpacityScope
{
public:
    OpacityScope(Canvas& canvas, float alpha) : canvas_(canvas)
    {
        canvas_.push_opacity(alpha);
    }
    ~OpacityScope()
    {
        canvas_.pop_opacity();
    }
    OpacityScope(const OpacityScope&) = delete;
    OpacityScope& operator=(const OpacityScope&) = delete;

private:
    Canvas& canvas_;
};

// draw_circle_image stretches, so a picture that is not square is centre-cropped.
inline void draw_circle_cropped(Canvas& canvas, const Image& img, Point centre, float diameter)
{
    const int w = img.width();
    const int h = img.height();
    if (w == h || w <= 0 || h <= 0)
    {
        canvas.draw_circle_image(img, centre, diameter);
        return;
    }
    const float side = static_cast<float>(w < h ? w : h);
    const Rect src{(static_cast<float>(w) - side) / 2.0f, (static_cast<float>(h) - side) / 2.0f,
                   side, side};
    const Rect dst{centre.x - diameter * 0.5f, centre.y - diameter * 0.5f, diameter, diameter};
    ClipScope clip(canvas, dst, diameter * 0.5f);
    canvas.draw_image_subregion(img, src, dst);
}

} // namespace tk
