#include "canvas_cg.h"
#include "canvas_cg_webp.h"
#include "pill.h"
#include "app/jxl_decode.h"
#include "tk/image_sniff.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tk::cg
{

namespace
{

// RAII helpers for the CF object families. CGImageRef, CGPathRef,
// CTFontRef, CTFramesetterRef, CTFrameRef, CTLineRef, CFAttributedString,
// CFData, CFString, CFDictionary, CFNumber — all CFTypeRef-compatible.
template <class T>
struct CFRetained
{
    T ref = nullptr;
    CFRetained() = default;
    explicit CFRetained(T r) : ref(r)
    {
    }
    ~CFRetained()
    {
        if (ref)
        {
            CFRelease(ref);
        }
    }
    CFRetained(const CFRetained&) = delete;
    CFRetained& operator=(const CFRetained&) = delete;
    CFRetained(CFRetained&& other) noexcept : ref(other.ref)
    {
        other.ref = nullptr;
    }
    CFRetained& operator=(CFRetained&& other) noexcept
    {
        if (this != &other)
        {
            if (ref)
            {
                CFRelease(ref);
            }
            ref = other.ref;
            other.ref = nullptr;
        }
        return *this;
    }
    T get() const
    {
        return ref;
    }
    operator T() const
    {
        return ref;
    }
    T release() noexcept
    {
        T r = ref;
        ref = nullptr;
        return r;
    }
};

// kCTStrikethroughStyleAttributeName is not in the 10.15 SDK and CoreText
// doesn't render strikethrough itself anyway. We tag spans with this private
// key and draw the line manually after CTFrameDraw.
// Theme link colour (see set_link_color); unset until the shell applies a
// theme, in which case links keep the surrounding text colour.
static std::optional<Color> g_link_color;

static CFStringRef tk_strikethrough_key()
{
    static auto* k = CFSTR("TKStrikethrough");
    return k;
}

CGRect to_cgrect(Rect r)
{
    return CGRectMake(r.x, r.y, r.w, r.h);
}

void set_fill(CGContextRef ctx, Color c)
{
    CGContextSetRGBFillColor(ctx, c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0);
}

void set_stroke(CGContextRef ctx, Color c)
{
    CGContextSetRGBStrokeColor(ctx, c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0);
}

// Draw one CTLine run-by-run instead of via CTLineDraw()/CTFrameDraw(), so a
// run with an explicit kCTForegroundColorAttributeName (mentions, syntax
// highlighting) can't leak its fill color into a later run that relies on
// kCTForegroundColorFromContextAttributeName. CoreText sets the context's
// fill color to draw an explicitly-colored run but never restores it
// afterward, so context-color runs drawn later in the same CTFrameDraw call
// pick up that leftover color instead of `default_c` — observed as message
// text staying tinted after a mention. Resetting the fill color ourselves
// before every context-color run avoids relying on that undocumented state.
void draw_line_runs(CGContextRef ctx, CTLineRef line, CGPoint origin, Color default_c)
{
    // The text matrix isn't part of the graphics state, so whatever else drew
    // into this context last (AppKit, a native control) may have left it
    // flipped, which would draw every glyph upside down. Our CTMs already
    // flip y; the text matrix must be the identity.
    CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
    CGContextSetTextPosition(ctx, origin.x, origin.y);
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    CFIndex nr = CFArrayGetCount(runs);
    for (CFIndex ri = 0; ri < nr; ++ri)
    {
        CTRunRef run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, ri));
        CFDictionaryRef attrs = CTRunGetAttributes(run);
        const void* raw_color =
            attrs ? CFDictionaryGetValue(attrs, kCTForegroundColorAttributeName) : nullptr;
        CGColorRef explicit_color =
            raw_color ? static_cast<CGColorRef>(const_cast<void*>(raw_color)) : nullptr;
        if (explicit_color)
        {
            CGContextSetFillColorWithColor(ctx, explicit_color);
        }
        else
        {
            set_fill(ctx, default_c);
        }
        CTRunDraw(run, ctx, CFRangeMake(0, 0));
    }
}

// Draw the underline and strikethrough of one CTLine's runs. CoreText draws
// neither here: CTRunDraw() (see draw_line_runs) skips underlines, and
// strikethrough is our private tk_strikethrough_key(). Underlines use the
// run font's own position and thickness and the run's colour, so a link's
// underline matches its text. Called in the same flipped CoreText space as
// draw_line_runs, with the line's baseline at `origin`.
void draw_line_decorations(CGContextRef ctx, CTLineRef line, CGPoint origin, Color default_c)
{
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    CFIndex nr = CFArrayGetCount(runs);
    for (CFIndex ri = 0; ri < nr; ++ri)
    {
        CTRunRef run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, ri));
        CFDictionaryRef attrs = CTRunGetAttributes(run);
        if (!attrs)
        {
            continue;
        }

        CFTypeRef strike = CFDictionaryGetValue(attrs, tk_strikethrough_key());
        const bool has_strike = strike && strike != kCFBooleanFalse;
        int underline_style = kCTUnderlineStyleNone;
        if (auto num = static_cast<CFNumberRef>(
                CFDictionaryGetValue(attrs, kCTUnderlineStyleAttributeName)))
        {
            CFNumberGetValue(num, kCFNumberIntType, &underline_style);
        }
        const bool has_underline = underline_style != kCTUnderlineStyleNone;
        if (!has_strike && !has_underline)
        {
            continue;
        }

        CGFloat asc = 0;
        CGFloat run_w = CTRunGetTypographicBounds(run, CFRangeMake(0, 0), &asc, nullptr, nullptr);
        CFIndex loc = CTRunGetStringRange(run).location;
        CGFloat x0 = origin.x + CTLineGetOffsetForStringIndex(line, loc, nullptr);
        CGFloat x1 = x0 + run_w;

        if (has_strike)
        {
            set_stroke(ctx, default_c);
            CGContextSetLineWidth(ctx, 1.0f);
            CGFloat y = origin.y + asc * 0.4f;
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, x0, y);
            CGContextAddLineToPoint(ctx, x1, y);
            CGContextStrokePath(ctx);
        }

        if (has_underline)
        {
            // The font's underline position is the offset of the line's
            // centre from the baseline (negative: below it).
            CGFloat pos = -1.0f;
            CGFloat thickness = 1.0f;
            if (auto font =
                    static_cast<CTFontRef>(CFDictionaryGetValue(attrs, kCTFontAttributeName)))
            {
                pos = CTFontGetUnderlinePosition(font);
                thickness = std::max<CGFloat>(CTFontGetUnderlineThickness(font), 1.0f);
            }
            auto color = static_cast<CGColorRef>(
                const_cast<void*>(CFDictionaryGetValue(attrs, kCTForegroundColorAttributeName)));
            if (color)
            {
                CGContextSetStrokeColorWithColor(ctx, color);
            }
            else
            {
                set_stroke(ctx, default_c);
            }
            CGContextSetLineWidth(ctx, thickness);
            CGFloat y = origin.y + pos;
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, x0, y);
            CGContextAddLineToPoint(ctx, x1, y);
            CGContextStrokePath(ctx);
        }
    }
}

// Build a CGPath for an axis-aligned rounded rect (no native primitive
// in CoreGraphics — we trace four arcs).
CGPathRef rounded_rect_path(Rect r, float radius)
{
    float rr = std::min(radius, std::min(r.w, r.h) * 0.5f);
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathMoveToPoint(p, nullptr, r.x + rr, r.y);
    CGPathAddArcToPoint(p, nullptr, r.x + r.w, r.y, r.x + r.w, r.y + r.h, rr);
    CGPathAddArcToPoint(p, nullptr, r.x + r.w, r.y + r.h, r.x, r.y + r.h, rr);
    CGPathAddArcToPoint(p, nullptr, r.x, r.y + r.h, r.x, r.y, rr);
    CGPathAddArcToPoint(p, nullptr, r.x, r.y, r.x + r.w, r.y, rr);
    CGPathCloseSubpath(p);
    return p;
}

// Query the macOS system body font size once at startup. Passing 0.0 to
// CTFontCreateUIFontForLanguage requests the "appropriate size for the UI
// font type" — typically 13pt on macOS, but respects accessibility settings.
int macos_system_base_pt()
{
    static int base = []() -> int
    {
        CFRetained<CTFontRef> f{CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 0.0, nullptr)};
        if (!f.get())
        {
            return 13;
        }
        return static_cast<int>(std::round(CTFontGetSize(f.get())));
    }();
    return base;
}

// CTRunDelegate callbacks reserving a fixed emoji-sized box for an is_image
// span's carrier U+FFFC code unit (see MessageListView::substitute_image_
// placeholders): a run with an attached delegate is measured via these
// callbacks and never glyph-rendered by CTLineDraw/CTFrameDraw, so no font's
// rendering of U+FFFC itself is ever consulted. The real bitmap is painted
// separately, once decoded, by MessageListView::paint_span_images.
CGFloat image_run_ascent(void* refCon)
{
    return *static_cast<CGFloat*>(refCon);
}

CGFloat image_run_descent(void*)
{
    return 0;
}

CGFloat image_run_width(void* refCon)
{
    return *static_cast<CGFloat*>(refCon);
}

void image_run_dealloc(void* refCon)
{
    delete static_cast<CGFloat*>(refCon);
}

// One delegate is reused across every is_image span in a single
// build_rich_text call; nothing needs per-span identity here.
CTRunDelegateRef create_image_run_delegate(CGFloat box_size)
{
    CTRunDelegateCallbacks callbacks = {kCTRunDelegateVersion1, image_run_dealloc, image_run_ascent,
                                        image_run_descent, image_run_width};
    return CTRunDelegateCreate(&callbacks, new CGFloat(box_size));
}

// Mention-pill run delegate: unlike the fixed-square emoji delegate above,
// each pill has its own width (driven by its label's length) — one delegate
// per pill span, reserving exactly tk::measure_pill()'s box so the inline
// placeholder and the bitmap paint_span_images later draws into it agree on
// size. Ascent/descent are split to match the *surrounding paragraph's* real
// font metrics (not "the whole box is ascent" like the emoji delegate),
// which is what keeps a pill from growing the line taller than plain text
// next to it — CTLine's line height is the max ascent/descent across every
// run sharing the line, so reporting more than the paragraph's own
// ascent+descent here would inflate it.
struct PillRunMetrics
{
    CGFloat width;
    CGFloat ascent;
    CGFloat descent;
};

CGFloat pill_run_ascent(void* refCon)
{
    return static_cast<PillRunMetrics*>(refCon)->ascent;
}

CGFloat pill_run_descent(void* refCon)
{
    return static_cast<PillRunMetrics*>(refCon)->descent;
}

CGFloat pill_run_width(void* refCon)
{
    return static_cast<PillRunMetrics*>(refCon)->width;
}

void pill_run_dealloc(void* refCon)
{
    delete static_cast<PillRunMetrics*>(refCon);
}

CTRunDelegateRef create_pill_run_delegate(CGFloat width, CGFloat ascent, CGFloat descent)
{
    CTRunDelegateCallbacks callbacks = {kCTRunDelegateVersion1, pill_run_dealloc, pill_run_ascent,
                                        pill_run_descent, pill_run_width};
    return CTRunDelegateCreate(&callbacks, new PillRunMetrics{width, ascent, descent});
}

CFStringRef cfstr_from_utf8(std::string_view s);

// The fixed-pitch face at `size`: the user's family (font_config.h), else
// Menlo. Null when neither resolves.
CTFontRef mono_font_with_size(CGFloat size)
{
    const std::string_view user = font_mono_family();
    if (!user.empty())
    {
        CFRetained<CFStringRef> name{cfstr_from_utf8(user)};
        if (name.get())
        {
            if (CTFontRef f = CTFontCreateWithName(name.get(), size, nullptr))
            {
                return f;
            }
        }
    }
    return CTFontCreateWithName(CFSTR("Menlo"), size, nullptr);
}

CTFontRef create_font(FontRole role)
{
    const CGFloat size = static_cast<CGFloat>(font_role_pt(role, macos_system_base_pt()));
    const bool bold = font_role_is_semibold(role);
    CFRetained<CTFontRef> base;
    // A user family (font_config.h) replaces the system UI font; fall back to
    // it when the name doesn't resolve.
    const std::string_view user = font_role_family(role);
    if (!user.empty())
    {
        CFRetained<CFStringRef> name{cfstr_from_utf8(user)};
        if (name.get())
        {
            base = CFRetained<CTFontRef>{CTFontCreateWithName(name.get(), size, nullptr)};
        }
        if (base.get() && bold)
        {
            CFRetained<CTFontRef> bolded{CTFontCreateCopyWithSymbolicTraits(
                base.get(), size, nullptr, kCTFontTraitBold, kCTFontTraitBold)};
            if (bolded.get())
            {
                base = std::move(bolded);
            }
        }
    }
    if (!base.get())
    {
        CTFontUIFontType ui = bold ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem;
        base = CFRetained<CTFontRef>{CTFontCreateUIFontForLanguage(ui, size, nullptr)};
    }
    if (!base.get())
    {
        return nullptr;
    }

    // CTFontCreateUIFontForLanguage does not guarantee Apple Color Emoji in
    // its cascade on all macOS versions/configurations.  Prepend it so emoji
    // characters always fall through to the system colour-emoji font instead
    // of reaching .LastResort and rendering as hex-codepoint boxes.
    CFRetained<CTFontDescriptorRef> emoji_fd{
        CTFontDescriptorCreateWithNameAndSize(CFSTR("Apple Color Emoji"), size)};
    if (!emoji_fd.get())
    {
        return base.release();
    }

    CFRetained<CFArrayRef> existing{
        static_cast<CFArrayRef>(CTFontCopyAttribute(base.get(), kCTFontCascadeListAttribute))};

    CFRetained<CFMutableArrayRef> cascade{
        CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks)};
    CFArrayAppendValue(cascade.get(), emoji_fd.get());
    if (existing.get())
    {
        CFArrayAppendArray(cascade.get(), existing.get(),
                           CFRangeMake(0, CFArrayGetCount(existing.get())));
    }

    CFTypeRef k = kCTFontCascadeListAttribute;
    CFTypeRef v = cascade.get();
    CFRetained<CFDictionaryRef> attrs{CFDictionaryCreate(kCFAllocatorDefault, &k, &v, 1,
                                                         &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks)};
    CFRetained<CTFontDescriptorRef> desc{CTFontDescriptorCreateWithAttributes(attrs.get())};
    if (!desc.get())
    {
        return base.release();
    }

    CTFontRef result = CTFontCreateCopyWithAttributes(base.get(), size, nullptr, desc.get());
    return result ? result : base.release();
}

// Menlo at the role's point size + weight — the fixed-pitch face used for
// TextStyle::monospace (the IRC message layout). Mirrors the per-span
// `code` face swap in build_rich_text.
CTFontRef create_mono_font(FontRole role)
{
    const CGFloat size = static_cast<CGFloat>(font_role_pt(role, macos_system_base_pt()));
    CFRetained<CTFontRef> base{mono_font_with_size(size)};
    if (!base.get())
    {
        return create_font(role);
    }
    if (font_role_is_semibold(role))
    {
        CFRetained<CTFontRef> bold{CTFontCreateCopyWithSymbolicTraits(
            base.get(), size, nullptr, kCTFontTraitBold, kCTFontTraitBold)};
        if (bold.get())
        {
            return bold.release();
        }
    }
    return base.release();
}

CFStringRef cfstr_from_utf8(std::string_view s)
{
    return CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(s.data()),
                                   s.size(), kCFStringEncodingUTF8, false);
}

// Build a CFAttributedString from a UTF-8 string + a CT font + a
// (optional) paragraph-style alignment + a (placeholder) text colour.
// The colour can be overridden per draw call via CGContextSetFillColor.
CFAttributedStringRef build_attr_string(std::string_view utf8, CTFontRef font,
                                        CTTextAlignment align)
{
    CFRetained<CFStringRef> text{cfstr_from_utf8(utf8)};
    if (!text.get())
    {
        return nullptr;
    }

    CTParagraphStyleSetting settings[] = {
        {kCTParagraphStyleSpecifierAlignment, sizeof(CTTextAlignment), &align},
    };
    CFRetained<CTParagraphStyleRef> style{
        CTParagraphStyleCreate(settings, sizeof(settings) / sizeof(settings[0]))};

    // kCTForegroundColorFromContextAttributeName = kCFBooleanTrue lets
    // CTFrameDraw / CTLineDraw pick up the CGContext's fill colour, so
    // the caller controls the colour at draw time rather than baking it
    // into the attributed string at build time.
    CFTypeRef keys[] = {kCTFontAttributeName, kCTParagraphStyleAttributeName,
                        kCTForegroundColorFromContextAttributeName};
    CFTypeRef values[] = {font, style.get(), kCFBooleanTrue};
    CFRetained<CFDictionaryRef> attrs{CFDictionaryCreate(kCFAllocatorDefault, keys, values, 3,
                                                         &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks)};

    return CFAttributedStringCreate(kCFAllocatorDefault, text.get(), attrs.get());
}

// The word-split policy is shared (tk::initials_of), which converges away the
// old fragile `>= 8` byte bound. Apply CoreText's locale-aware uppercasing to
// the result before drawing.
std::string initials_upper(std::string_view name, AvatarText text)
{
    std::string base = text == AvatarText::Literal ? std::string(name) : initials_of(name);
    CFRetained<CFStringRef> s{cfstr_from_utf8(base)};
    if (!s.get())
    {
        return base;
    }
    CFRetained<CFMutableStringRef> upper{
        CFStringCreateMutableCopy(kCFAllocatorDefault, 0, s.get())};
    CFStringUppercase(upper.get(), nullptr);

    CFIndex used = 0;
    CFIndex ulen = CFStringGetLength(upper.get());
    CFStringGetBytes(upper.get(), CFRangeMake(0, ulen), kCFStringEncodingUTF8, 0, false, nullptr, 0,
                     &used);
    std::string out(static_cast<size_t>(used), '\0');
    CFStringGetBytes(upper.get(), CFRangeMake(0, ulen), kCFStringEncodingUTF8, 0, false,
                     reinterpret_cast<UInt8*>(out.data()), static_cast<CFIndex>(out.size()),
                     nullptr);
    return out;
}

// True when the pixel size ImageIO reports in `props` is within the decode
// budget. Covers formats tk::decode_size_allowed cannot probe (TIFF, BMP,
// HEIF...). Missing or non-positive dimensions are refused.
bool props_dims_allowed(CFDictionaryRef props, bool animated)
{
    if (!props)
    {
        return false;
    }
    CFIndex w = 0, h = 0;
    if (auto* wv =
            static_cast<CFNumberRef>(CFDictionaryGetValue(props, kCGImagePropertyPixelWidth)))
    {
        CFNumberGetValue(wv, kCFNumberCFIndexType, &w);
    }
    if (auto* hv =
            static_cast<CFNumberRef>(CFDictionaryGetValue(props, kCGImagePropertyPixelHeight)))
    {
        CFNumberGetValue(hv, kCFNumberCFIndexType, &h);
    }
    if (w <= 0 || h <= 0)
    {
        return false;
    }
    return tk::decode_dims_allowed(static_cast<std::uint64_t>(w), static_cast<std::uint64_t>(h),
                                   animated);
}

// The longest side to decode a still at so that, as displayed, it fits
// max_w x max_h; its own longest side when unbounded or already smaller.
CFIndex bounded_still_dim(CFDictionaryRef props, int max_w, int max_h)
{
    const auto number = [props](CFStringRef key)
    {
        CFIndex v = 0;
        if (auto* n = static_cast<CFNumberRef>(CFDictionaryGetValue(props, key)))
        {
            CFNumberGetValue(n, kCFNumberCFIndexType, &v);
        }
        return v;
    };
    CFIndex w = number(kCGImagePropertyPixelWidth);
    CFIndex h = number(kCGImagePropertyPixelHeight);
    const CFIndex longest = std::max(w, h);
    if (max_w <= 0 || max_h <= 0 || w <= 0 || h <= 0)
    {
        return longest;
    }
    // EXIF orientations 5 to 8 are displayed turned a quarter.
    if (number(kCGImagePropertyOrientation) >= 5)
    {
        std::swap(w, h);
    }
    const double scale = std::min(static_cast<double>(max_w) / static_cast<double>(w),
                                  static_cast<double>(max_h) / static_cast<double>(h));
    if (scale >= 1.0)
    {
        return longest;
    }
    return std::max<CFIndex>(1, static_cast<CFIndex>(std::ceil(longest * scale)));
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  CGImageWrapper — tk::Image
// ─────────────────────────────────────────────────────────────────────────

class CGImageWrapper : public Image
{
public:
    explicit CGImageWrapper(CGImageRef img)
        : img_(img), width_(static_cast<int>(CGImageGetWidth(img))),
          height_(static_cast<int>(CGImageGetHeight(img)))
    {
    }
    ~CGImageWrapper() override
    {
        if (img_)
        {
            CGImageRelease(img_);
        }
    }
    CGImageWrapper(const CGImageWrapper&) = delete;
    CGImageWrapper& operator=(const CGImageWrapper&) = delete;

    int width() const override
    {
        return width_;
    }
    int height() const override
    {
        return height_;
    }
    std::size_t memory_bytes() const override
    {
        if (!img_)
        {
            return 0;
        }
        return static_cast<std::size_t>(CGImageGetBytesPerRow(img_)) *
               static_cast<std::size_t>(CGImageGetHeight(img_));
    }
    CGImageRef image() const
    {
        return img_;
    }

private:
    CGImageRef img_;
    int width_;
    int height_;
};

// ─────────────────────────────────────────────────────────────────────────
//  CTLayout — tk::TextLayout
// ─────────────────────────────────────────────────────────────────────────

// The line whose box holds `y` (CTFrame coordinates, y up): the first, from the
// top, whose descent bottom lies below the point. Nearest baseline would give
// the line above for the top of every line.
CFIndex line_at_y(CFArrayRef lines, const std::vector<CGPoint>& origins, CGFloat y)
{
    const CFIndex n = CFArrayGetCount(lines);
    for (CFIndex i = 0; i < n; ++i)
    {
        CGFloat descent = 0;
        CTLineGetTypographicBounds(static_cast<CTLineRef>(CFArrayGetValueAtIndex(lines, i)),
                                   nullptr, &descent, nullptr);
        if (origins[static_cast<std::size_t>(i)].y - descent <= y)
        {
            return i;
        }
    }
    return n - 1;
}

class CTLayout : public TextLayout
{
public:
    struct UrlRange
    {
        CFIndex start, end;
        std::string url;
    };

    CTLayout(CFAttributedStringRef attr, CGFloat max_width, CGFloat max_height,
             bool elide_single_line, CTTextAlignment align, std::string utf8,
             std::vector<UrlRange> url_ranges = {})
        : attr_(attr), max_width_(max_width), max_height_(max_height),
          elide_single_line_(elide_single_line), align_(align), utf8_(std::move(utf8)),
          url_ranges_(std::move(url_ranges))
    {
        framesetter_ = CTFramesetterCreateWithAttributedString(attr_);
        if (framesetter_)
        {
            // SuggestFrameSize returns the smallest frame that fits the text
            // within the constraints — size.width is the natural content width
            // (widest line, <= max_width_), NOT the constraint itself. So
            // measure().w is the natural width — message-bubble hugging relies
            // on this.
            CFRange fit_range = CFRangeMake(0, 0);
            CGSize size = CTFramesetterSuggestFrameSizeWithConstraints(
                framesetter_, CFRangeMake(0, 0), nullptr,
                CGSizeMake(max_width_ > 0 ? max_width_ : CGFLOAT_MAX,
                           max_height_ > 0 ? max_height_ : CGFLOAT_MAX),
                &fit_range);
            measured_ = Size{static_cast<float>(size.width), static_cast<float>(size.height)};

            if (elide_single_line_)
            {
                line_count_ = 1;
                // Build the (possibly truncated) line now so measured_.h
                // reflects the *true* typographic bounds of everything on
                // the line — including any run set in a bigger font (e.g.
                // an inline-emoji run) — rather than just the first
                // character's font (which font_line_height() reads and
                // which used to be used here unconditionally, silently
                // ignoring later, taller runs). Falls back to the plain
                // per-font line height if the line can't be built (e.g.
                // empty text).
                if (ensure_elided_line())
                {
                    CGFloat lh = elided_ascent_ + elided_descent_;
                    measured_.h = static_cast<float>(lh > 0 ? lh : 1);
                    // The framesetter width is the widest *wrapped* line, so an
                    // unbreakable run (a mention pill) wider than max_width_
                    // can overshoot it; the drawn content is the elided line.
                    CGFloat w = elided_width_;
                    if (max_width_ > 0 && w > max_width_)
                    {
                        w = max_width_;
                    }
                    measured_.w = static_cast<float>(w);
                }
                else
                {
                    CGFloat lh = font_line_height();
                    measured_.h = static_cast<float>(lh < 1 ? 1 : lh);
                }
            }
            else
            {
                CGFloat lh = font_line_height();
                if (lh < 1)
                {
                    lh = 1;
                }
                line_count_ = std::max(1, static_cast<int>(std::ceil(size.height / lh)));
            }

            // Pre-build the CTFrame once so draw() never allocates.
            if (!elide_single_line_)
            {
                CGFloat fw = max_width_ > 0 ? max_width_ : measured_.w;
                CGFloat fh = measured_.h;
                if (fw > 0 && fh > 0)
                {
                    CFRetained<CGMutablePathRef> path{CGPathCreateMutable()};
                    CGPathAddRect(path.get(), nullptr, CGRectMake(0, 0, fw, fh));
                    frame_ = CTFramesetterCreateFrame(framesetter_, CFRangeMake(0, 0), path.get(),
                                                      nullptr);
                }
            }
        }
    }

    ~CTLayout() override
    {
        if (frame_)
        {
            CFRelease(frame_);
        }
        if (framesetter_)
        {
            CFRelease(framesetter_);
        }
        if (attr_)
        {
            CFRelease(attr_);
        }
        if (elided_line_)
        {
            CFRelease(elided_line_);
        }
    }
    CTLayout(const CTLayout&) = delete;
    CTLayout& operator=(const CTLayout&) = delete;

    Size measure() const override
    {
        return measured_;
    }
    int line_count() const override
    {
        return line_count_;
    }
    float ascent() const override
    {
        if (elide_single_line_)
        {
            // True typographic ascent of the (possibly truncated) line, so a
            // mixed run sharing this line (e.g. a bigger inline-emoji glyph)
            // grows around the shared CoreText baseline instead of dragging
            // it — and the plain text sharing that baseline — down with it.
            // Always available: elide_single_line_ layouts build the line
            // eagerly in the constructor (see measured_.h above).
            ensure_elided_line();
            return static_cast<float>(elided_ascent_);
        }
        // Apple Color Emoji fills the full line box (ascent + descent), unlike
        // Noto Color Emoji on Linux which leaves the descent area empty. Return
        // the full measured height so centering formulas in views land correctly.
        return static_cast<float>(measured_.h);
    }

    std::string link_at(tk::Point local) const override
    {
        if (url_ranges_.empty())
        {
            return {};
        }
        // Geometric offset-range containment (mirrors selection_rects()'s own
        // x1/x2 = CTLineGetOffsetForStringIndex technique), not
        // CTLineGetStringIndexForPosition: that function is designed for
        // caret placement — it snaps to whichever side of a character's
        // advance width the point is closer to, i.e. the LEFT half of a
        // character reports its own index but the RIGHT half reports the
        // index *after* it. For an ordinary narrow character that's an
        // imperceptible sub-pixel difference, but a mention pill is one
        // *very wide* character (its whole box is a single CTRunDelegate-
        // backed U+FFFC) — clicking its right half reported the *next*
        // character's index, outside this pill's own range, so only the
        // left half of the pill was ever clickable.
        auto range_contains_x = [](CTLineRef line, CGFloat lx, CFIndex lo, CFIndex hi) -> bool
        {
            CGFloat x1 = CTLineGetOffsetForStringIndex(line, lo, nullptr);
            CGFloat x2 = CTLineGetOffsetForStringIndex(line, hi, nullptr);
            return lx >= std::min(x1, x2) && lx <= std::max(x1, x2);
        };
        if (frame_)
        {
            CFArrayRef lines = CTFrameGetLines(frame_);
            CFIndex n = CFArrayGetCount(lines);
            if (n == 0)
            {
                return {};
            }
            std::vector<CGPoint> origins(static_cast<std::size_t>(n));
            CTFrameGetLineOrigins(frame_, CFRangeMake(0, n), origins.data());
            // Convert layout-local Y-down to CTFrame Y-up.
            CGFloat ctframe_y = static_cast<CGFloat>(measured_.h - local.y);
            const CFIndex best_line = line_at_y(lines, origins, ctframe_y);
            CTLineRef line = static_cast<CTLineRef>(CFArrayGetValueAtIndex(lines, best_line));
            CFRange lr = CTLineGetStringRange(line);
            CGFloat lx = static_cast<CGFloat>(local.x) - origins[best_line].x;
            for (const auto& r : url_ranges_)
            {
                CFIndex lo = std::max<CFIndex>(r.start, lr.location);
                CFIndex hi = std::min<CFIndex>(r.end, lr.location + lr.length);
                if (lo < hi && range_contains_x(line, lx, lo, hi))
                {
                    return r.url;
                }
            }
        }
        else if (attr_ && ensure_elided_line())
        {
            // Elided single-line path — reuse the cached line (ascent() /
            // draw() already do), not a redundant fresh one.
            CFRange lr = CTLineGetStringRange(elided_line_);
            for (const auto& r : url_ranges_)
            {
                CFIndex lo = std::max<CFIndex>(r.start, lr.location);
                CFIndex hi = std::min<CFIndex>(r.end, lr.location + lr.length);
                if (lo < hi &&
                    range_contains_x(elided_line_, static_cast<CGFloat>(local.x), lo, hi))
                {
                    return r.url;
                }
            }
        }
        return {};
    }

    void draw(CGContextRef ctx, Point origin, Color c) const
    {
        if (!framesetter_)
        {
            return;
        }

        if (elide_single_line_)
        {
            draw_elided_line(ctx, origin, c);
            return;
        }

        if (!frame_)
        {
            return;
        }

        // The CTFrame origin is (0,0); translate the context to `origin`
        // and flip from AppKit's top-left to CoreText's bottom-up system.
        CGFloat h = measured_.h;
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, origin.x, origin.y + h);
        CGContextScaleCTM(ctx, 1, -1);
        set_fill(ctx, c);
        {
            CFArrayRef lines = CTFrameGetLines(frame_);
            CFIndex n = CFArrayGetCount(lines);
            if (n > 0)
            {
                std::vector<CGPoint> origins(static_cast<std::size_t>(n));
                CTFrameGetLineOrigins(frame_, CFRangeMake(0, n), origins.data());
                for (CFIndex li = 0; li < n; ++li)
                {
                    CTLineRef line = static_cast<CTLineRef>(CFArrayGetValueAtIndex(lines, li));
                    draw_line_runs(ctx, line, origins[li], c);
                    draw_line_decorations(ctx, line, origins[li], c);
                }
            }
        }
        CGContextRestoreGState(ctx);
    }

    int char_index_at(tk::Point local) const override
    {
        if (!frame_ && !attr_)
        {
            return -1;
        }
        CFIndex cf_idx = kCFNotFound;
        if (frame_)
        {
            CFArrayRef lines = CTFrameGetLines(frame_);
            CFIndex n = CFArrayGetCount(lines);
            if (n == 0)
            {
                return -1;
            }
            std::vector<CGPoint> origins(static_cast<std::size_t>(n));
            CTFrameGetLineOrigins(frame_, CFRangeMake(0, n), origins.data());
            // Convert tk Y-down to CTFrame Y-up.
            CGFloat ct_y = static_cast<CGFloat>(measured_.h - local.y);
            const CFIndex best = line_at_y(lines, origins, ct_y);
            CTLineRef line = static_cast<CTLineRef>(CFArrayGetValueAtIndex(lines, best));
            CGPoint pt = CGPointMake(static_cast<CGFloat>(local.x) - origins[best].x, 0);
            cf_idx = CTLineGetStringIndexForPosition(line, pt);
        }
        else
        {
            CFRetained<CTLineRef> line{CTLineCreateWithAttributedString(attr_)};
            if (!line.get())
            {
                return -1;
            }
            CGPoint pt = CGPointMake(static_cast<CGFloat>(local.x), 0);
            cf_idx = CTLineGetStringIndexForPosition(line.get(), pt);
        }
        if (cf_idx == kCFNotFound)
        {
            return -1;
        }
        return cf_to_utf8_byte(static_cast<int>(cf_idx));
    }

    std::vector<tk::Rect> selection_rects(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte)
        {
            return {};
        }
        CFIndex cf_start = utf8_byte_to_cf(start_byte);
        CFIndex cf_end = utf8_byte_to_cf(end_byte);
        if (cf_start >= cf_end)
        {
            return {};
        }

        if (!frame_)
        {
            // Elided single-line layout (TextTrim::Ellipsis): there's no
            // CTFrame to walk, only the cached elided CTLine — mirrors
            // link_at()'s own elide_single_line_ fallback above, which
            // already relies on this same string-range/offset technique
            // for hit-testing. Without this branch, inline objects (mention
            // pills) in an elided layout reserve their box width but never
            // get a rect to paint into.
            if (!elide_single_line_ || !ensure_elided_line())
            {
                return {};
            }
            CFRange lr = CTLineGetStringRange(elided_line_);
            CFIndex seg_start = std::max(cf_start, lr.location);
            CFIndex seg_end = std::min(cf_end, lr.location + lr.length);
            if (seg_start >= seg_end)
            {
                return {};
            }
            CGFloat dx = 0;
            if (max_width_ > 0)
            {
                if (align_ == kCTTextAlignmentCenter)
                {
                    dx = CTLineGetPenOffsetForFlush(elided_line_, 0.5, max_width_);
                }
                else if (align_ == kCTTextAlignmentRight)
                {
                    dx = CTLineGetPenOffsetForFlush(elided_line_, 1.0, max_width_);
                }
            }
            CGFloat x1 = CTLineGetOffsetForStringIndex(elided_line_, seg_start, nullptr);
            CGFloat x2 = CTLineGetOffsetForStringIndex(elided_line_, seg_end, nullptr);
            CGFloat h = elided_ascent_ + elided_descent_;
            return {{static_cast<float>(dx + std::min(x1, x2)), 0.0f,
                     static_cast<float>(std::abs(x2 - x1)), static_cast<float>(h)}};
        }

        CFArrayRef lines = CTFrameGetLines(frame_);
        CFIndex n = CFArrayGetCount(lines);
        if (n == 0)
        {
            return {};
        }
        std::vector<CGPoint> origins(static_cast<std::size_t>(n));
        CTFrameGetLineOrigins(frame_, CFRangeMake(0, n), origins.data());

        std::vector<tk::Rect> out;
        for (CFIndex li = 0; li < n; ++li)
        {
            CTLineRef line = static_cast<CTLineRef>(CFArrayGetValueAtIndex(lines, li));
            CFRange lr = CTLineGetStringRange(line);
            CFIndex seg_start = std::max(cf_start, lr.location);
            CFIndex seg_end = std::min(cf_end, lr.location + lr.length);
            if (seg_start >= seg_end)
            {
                continue;
            }
            CGFloat x1 = CTLineGetOffsetForStringIndex(line, seg_start, nullptr);
            CGFloat x2 = CTLineGetOffsetForStringIndex(line, seg_end, nullptr);
            CGFloat asc = 0, desc = 0, lead = 0;
            CTLineGetTypographicBounds(line, &asc, &desc, &lead);
            CGFloat h = asc + desc + lead;
            // Convert from CTFrame Y-up to tk Y-down.
            CGFloat y_top = static_cast<CGFloat>(measured_.h) - (origins[li].y + asc);
            out.push_back({static_cast<float>(origins[li].x + std::min(x1, x2)),
                           static_cast<float>(y_top), static_cast<float>(std::abs(x2 - x1)),
                           static_cast<float>(h)});
        }
        return out;
    }

    std::string text_range(int start_byte, int end_byte) const override
    {
        int lo = std::max(0, start_byte);
        int hi = std::min(end_byte, static_cast<int>(utf8_.size()));
        if (lo >= hi)
        {
            return {};
        }
        return utf8_.substr(lo, hi - lo);
    }

    CGFloat font_line_height() const
    {
        if (!attr_ || CFAttributedStringGetLength(attr_) == 0)
        {
            return 13.0f;
        }
        CFDictionaryRef d = CFAttributedStringGetAttributes(attr_, 0, nullptr);
        if (!d)
        {
            return 13.0f;
        }
        CTFontRef f = static_cast<CTFontRef>(CFDictionaryGetValue(d, kCTFontAttributeName));
        if (!f)
        {
            return 13.0f;
        }
        return CTFontGetAscent(f) + CTFontGetDescent(f) + CTFontGetLeading(f);
    }

private:
    // Build the elided CTLine once and cache it. CTLayout is UI-thread-only
    // and immutable after construction, so lazy mutable init is safe.
    bool ensure_elided_line() const
    {
        if (elided_line_)
        {
            return true;
        }
        if (!attr_ || CFAttributedStringGetLength(attr_) == 0)
        {
            return false;
        }
        CFRetained<CTLineRef> raw{CTLineCreateWithAttributedString(attr_)};
        if (!raw.get())
        {
            return false;
        }
        CFDictionaryRef attrs0 = CFAttributedStringGetAttributes(attr_, 0, nullptr);
        CFRetained<CFAttributedStringRef> token_attr;
        {
            CFStringRef ell = CFSTR("…");
            token_attr = CFRetained<CFAttributedStringRef>{
                CFAttributedStringCreate(kCFAllocatorDefault, ell, attrs0)};
        }
        CFRetained<CTLineRef> token{
            token_attr.get() ? CTLineCreateWithAttributedString(token_attr.get()) : nullptr};
        CFRetained<CTLineRef> elided{
            CTLineCreateTruncatedLine(raw.get(), max_width_ > 0 ? max_width_ : measured_.w,
                                      kCTLineTruncationEnd, token.get())};
        CTLineRef out = elided.get() ? elided.get() : raw.get();
        CFRetain(out);
        elided_line_ = out;
        CGFloat leading = 0;
        elided_width_ =
            CTLineGetTypographicBounds(elided_line_, &elided_ascent_, &elided_descent_, &leading);
        elided_descent_ += leading;
        return true;
    }

    void draw_elided_line(CGContextRef ctx, Point origin, Color c) const
    {
        if (!ensure_elided_line())
        {
            return;
        }
        // A standalone CTLine doesn't apply the paragraph style's alignment
        // (only CTFrame does), so flush it within max_width_ ourselves.
        CGFloat dx = 0;
        if (max_width_ > 0)
        {
            if (align_ == kCTTextAlignmentCenter)
            {
                dx = CTLineGetPenOffsetForFlush(elided_line_, 0.5, max_width_);
            }
            else if (align_ == kCTTextAlignmentRight)
            {
                dx = CTLineGetPenOffsetForFlush(elided_line_, 1.0, max_width_);
            }
        }
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, origin.x + dx, origin.y + elided_ascent_);
        CGContextScaleCTM(ctx, 1, -1);
        set_fill(ctx, c);
        draw_line_runs(ctx, elided_line_, CGPointMake(0, 0), c);
        draw_line_decorations(ctx, elided_line_, CGPointMake(0, 0), c);
        CGContextRestoreGState(ctx);
    }

    // Convert a Unicode code-point's UTF-8 byte length to the number of
    // UTF-16 code units it occupies (1 for BMP, 2 for supplementary).
    static int cp_utf16_units(uint32_t cp)
    {
        return (cp >= 0x10000u) ? 2 : 1;
    }

    // Decode one UTF-8 code point starting at `p`; advance `p` past it.
    // Returns U+FFFD on invalid input.
    static uint32_t next_cp(const char*& p, const char* end)
    {
        if (p >= end)
        {
            return 0xFFFDu;
        }
        unsigned char c = static_cast<unsigned char>(*p);
        uint32_t cp;
        int extra;
        if (c < 0x80)
        {
            cp = c;
            extra = 0;
        }
        else if (c < 0xE0)
        {
            cp = c & 0x1Fu;
            extra = 1;
        }
        else if (c < 0xF0)
        {
            cp = c & 0x0Fu;
            extra = 2;
        }
        else
        {
            cp = c & 0x07u;
            extra = 3;
        }
        ++p;
        for (int i = 0; i < extra && p < end; ++i, ++p)
        {
            cp = (cp << 6) | (static_cast<unsigned char>(*p) & 0x3Fu);
        }
        return cp;
    }

    // UTF-8 byte offset → CF (UTF-16 code-unit) index.
    CFIndex utf8_byte_to_cf(int byte_offset) const
    {
        const char* p = utf8_.c_str();
        const char* end = p + std::min(byte_offset, static_cast<int>(utf8_.size()));
        const char* src = utf8_.c_str();
        CFIndex cf = 0;
        while (src < end)
        {
            cf += cp_utf16_units(next_cp(src, end));
        }
        return cf;
    }

    // CF (UTF-16 code-unit) index → UTF-8 byte offset.
    int cf_to_utf8_byte(int cf_idx) const
    {
        const char* p = utf8_.c_str();
        const char* end = p + utf8_.size();
        int consumed = 0;
        while (p < end && consumed < cf_idx)
        {
            const char* before = p;
            uint32_t cp = next_cp(p, end);
            consumed += cp_utf16_units(cp);
            if (consumed > cf_idx)
            {
                // cf_idx landed inside a surrogate pair — return byte before.
                return static_cast<int>(before - utf8_.c_str());
            }
        }
        return static_cast<int>(p - utf8_.c_str());
    }

    CFAttributedStringRef attr_ = nullptr;
    CTFramesetterRef framesetter_ = nullptr;
    CTFrameRef frame_ = nullptr;
    Size measured_{};
    int line_count_ = 0;
    CGFloat max_width_ = -1;
    CGFloat max_height_ = -1;
    bool elide_single_line_ = false;
    // Paragraph alignment. CTFrame applies this itself, but the elide path
    // draws a bare CTLine (which ignores it) — see draw_elided_line().
    CTTextAlignment align_ = kCTTextAlignmentLeft;
    mutable CTLineRef elided_line_ = nullptr;
    mutable CGFloat elided_width_ = 0;
    mutable CGFloat elided_ascent_ = 0;
    mutable CGFloat elided_descent_ = 0; // includes leading; see ensure_elided_line()
    std::string utf8_;
    std::vector<UrlRange> url_ranges_;
};

// ─────────────────────────────────────────────────────────────────────────
//  CGCanvas — tk::Canvas
// ─────────────────────────────────────────────────────────────────────────

class CGCanvas : public Canvas
{
public:
    explicit CGCanvas(CGContextRef ctx, float scale_override = 0.0f)
        : scale_override_(scale_override), ctx_(ctx)
    {
        CGContextSetShouldAntialias(ctx_, true);
        CGContextSetAllowsAntialiasing(ctx_, true);
        // kCGInterpolationHigh → cubic resampling for CGContextDrawImage,
        // matching the D2D backend's HIGH_QUALITY_CUBIC. The context default
        // (kCGInterpolationDefault) is bilinear-equivalent.
        CGContextSetInterpolationQuality(ctx_, kCGInterpolationHigh);
    }

    void clear(Color c) override
    {
        CGRect bbox = CGContextGetClipBoundingBox(ctx_);
        CGContextSaveGState(ctx_);
        CGContextSetBlendMode(ctx_, kCGBlendModeCopy);
        set_fill(ctx_, c);
        CGContextFillRect(ctx_, bbox);
        CGContextRestoreGState(ctx_);
    }

    void fill_rect(Rect r, Color c) override
    {
        set_fill(ctx_, c);
        CGContextFillRect(ctx_, to_cgrect(r));
    }

    void fill_rounded_rect(Rect r, float radius, Color c) override
    {
        CFRetained<CGPathRef> path{rounded_rect_path(r, radius)};
        set_fill(ctx_, c);
        CGContextAddPath(ctx_, path.get());
        CGContextFillPath(ctx_);
    }

    void stroke_rect(Rect r, Color c, float width) override
    {
        set_stroke(ctx_, c);
        CGContextSetLineWidth(ctx_, width);
        float h = width * 0.5f;
        CGContextStrokeRect(ctx_, CGRectMake(r.x + h, r.y + h, r.w - width, r.h - width));
    }

    void draw_line(Point from, Point to, Color c, float width) override
    {
        set_stroke(ctx_, c);
        CGContextSetLineWidth(ctx_, width);
        CGContextMoveToPoint(ctx_, from.x, from.y);
        CGContextAddLineToPoint(ctx_, to.x, to.y);
        CGContextStrokePath(ctx_);
    }

    void stroke_rounded_rect(Rect r, float radius, Color c, float width) override
    {
        float h = width * 0.5f;
        CFRetained<CGPathRef> path{
            rounded_rect_path({r.x + h, r.y + h, r.w - width, r.h - width}, radius)};
        set_stroke(ctx_, c);
        CGContextSetLineWidth(ctx_, width);
        CGContextAddPath(ctx_, path.get());
        CGContextStrokePath(ctx_);
    }

    void draw_image(const Image& image, Rect dst) override
    {
        const auto& wi = static_cast<const CGImageWrapper&>(image);
        draw_cg_image(wi.image(), dst);
    }

    void draw_image_subregion(const Image& image, Rect src, Rect dst) override
    {
        const auto& wi = static_cast<const CGImageWrapper&>(image);
        CFRetained<CGImageRef> sub{
            CGImageCreateWithImageInRect(wi.image(), CGRectMake(src.x, src.y, src.w, src.h))};
        if (!sub.get())
        {
            return;
        }
        draw_cg_image(sub.get(), dst);
    }

    bool draw_bgra_premult_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                                  Rect dst, bool flip_h = false,
                                  bool /*high_quality*/ = false) override
    {
        // ctx_'s interpolation quality is fixed to kCGInterpolationHigh (cubic)
        // at construction and applies to every CGContextDrawImage call, so
        // there's no cheaper tier to opt out of here — high_quality is a no-op.
        if (!pixels || w == 0 || h == 0)
        {
            return false;
        }
        // pixels is premultiplied BGRA (layout: [B,G,R,A] per pixel, matching
        // CAIRO_FORMAT_ARGB32). CoreGraphics bitmap flags:
        //   kCGBitmapByteOrder32Little  — interpret each 32-bit word as LE
        //   kCGImageAlphaPremultipliedFirst — A in the MS byte of the 32-bit word
        // Together these map to A=byte[3], R=byte[2], G=byte[1], B=byte[0],
        // i.e. exactly the layout we pre-compute on the worker thread.
        CFRetained<CGColorSpaceRef> cs{CGColorSpaceCreateDeviceRGB()};
        CFRetained<CGDataProviderRef> provider{CGDataProviderCreateWithData(
            nullptr, pixels, static_cast<std::size_t>(w) * h * 4,
            nullptr /*releaseData — shared_ptr keeps the buffer alive*/)};
        if (!provider.get())
        {
            return false;
        }
        CGImageRef img = CGImageCreate(static_cast<std::size_t>(w), static_cast<std::size_t>(h), 8,
                                       32, static_cast<std::size_t>(w) * 4, cs.get(),
                                       static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) |
                                           kCGBitmapByteOrder32Little,
                                       provider.get(), nullptr, false, kCGRenderingIntentDefault);
        if (!img)
        {
            return false;
        }
        if (flip_h)
        {
            // draw_cg_image uses translate(x, y+h) + scale(1,-1) to flip Y
            // (CG origin is bottom-left; toolkit uses top-left). For a horizontal
            // mirror we additionally flip X: translate to the right edge, scale(-1,-1).
            CGContextSaveGState(ctx_);
            CGContextTranslateCTM(ctx_, dst.x + dst.w, dst.y + dst.h);
            CGContextScaleCTM(ctx_, -1.0, -1.0);
            CGContextDrawImage(ctx_, CGRectMake(0, 0, dst.w, dst.h), img);
            CGContextRestoreGState(ctx_);
        }
        else
        {
            draw_cg_image(img, dst);
        }
        CGImageRelease(img);
        return true;
    }

    bool draw_rgba_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                          Rect dst) override
    {
        if (!pixels || w == 0 || h == 0)
        {
            return false;
        }
        // Create a CGDataProvider that references the caller's buffer without
        // copying. The buffer belongs to pending_rgba on the tile state, which
        // is stable for the duration of this synchronous paint() call.
        // A nullptr releaseData callback means the provider does not free the
        // buffer when it is released — the caller (pending_rgba) owns it.
        CFRetained<CGColorSpaceRef> cs{CGColorSpaceCreateDeviceRGB()};
        CFRetained<CGDataProviderRef> provider{
            CGDataProviderCreateWithData(nullptr, pixels, static_cast<std::size_t>(w) * h * 4,
                                         nullptr /*releaseData — caller owns the buffer*/)};
        if (!provider.get())
        {
            return false;
        }
        CGImageRef img =
            CGImageCreate(static_cast<std::size_t>(w), static_cast<std::size_t>(h), 8, 32,
                          static_cast<std::size_t>(w) * 4, cs.get(),
                          static_cast<CGBitmapInfo>(kCGImageAlphaLast) | kCGBitmapByteOrderDefault,
                          provider.get(), nullptr, false, kCGRenderingIntentDefault);
        if (!img)
        {
            return false;
        }
        draw_cg_image(img, dst);
        CGImageRelease(img);
        return true;
    }

    void draw_circle_image(const Image& image, Point centre, float diameter) override
    {
        const auto& wi = static_cast<const CGImageWrapper&>(image);
        CGContextSaveGState(ctx_);
        CGContextAddEllipseInRect(ctx_, CGRectMake(centre.x - diameter * 0.5f,
                                                   centre.y - diameter * 0.5f, diameter, diameter));
        CGContextClip(ctx_);
        draw_cg_image(wi.image(),
                      {centre.x - diameter * 0.5f, centre.y - diameter * 0.5f, diameter, diameter});
        CGContextRestoreGState(ctx_);
    }

    void draw_initials_circle_(std::string_view name, Point centre, float diameter, Color bg,
                               Color fg, AvatarText text) override
    {
        set_fill(ctx_, bg);
        CGContextFillEllipseInRect(
            ctx_,
            CGRectMake(centre.x - diameter * 0.5f, centre.y - diameter * 0.5f, diameter, diameter));

        std::string initials = initials_upper(name, text);
        CFRetained<CTFontRef> font{CTFontCreateUIFontForLanguage(
            kCTFontUIFontEmphasizedSystem, diameter * kAvatarInitialsFontRatio, nullptr)};
        CFRetained<CFAttributedStringRef> attr{
            build_attr_string(initials, font.get(), kCTTextAlignmentCenter)};
        if (!attr.get())
        {
            return;
        }
        CFRetained<CTLineRef> line{CTLineCreateWithAttributedString(attr.get())};

        CGFloat ascent = 0;
        CGFloat descent = 0;
        CGFloat leading = 0;
        double w = CTLineGetTypographicBounds(line.get(), &ascent, &descent, &leading);
        double tx = centre.x - w * 0.5;
        // Baseline lands halfway between centre and descent.
        double baseline = centre.y + (ascent - descent) * 0.5;

        CGContextSaveGState(ctx_);
        CGContextTranslateCTM(ctx_, tx, baseline);
        CGContextScaleCTM(ctx_, 1, -1);
        CGContextSetTextMatrix(ctx_, CGAffineTransformIdentity); // see draw_line_runs
        CGContextSetTextPosition(ctx_, 0, 0);
        set_fill(ctx_, fg);
        CTLineDraw(line.get(), ctx_);
        CGContextRestoreGState(ctx_);
    }

    void draw_text(const TextLayout& layout, Point origin, Color c) override
    {
        static_cast<const CTLayout&>(layout).draw(ctx_, origin, c);
    }

    void push_clip_rect(Rect r) override
    {
        CGContextSaveGState(ctx_);
        CGContextClipToRect(ctx_, to_cgrect(r));
    }

    void push_clip_rounded_rect(Rect r, float radius) override
    {
        CGContextSaveGState(ctx_);
        CFRetained<CGPathRef> path{rounded_rect_path(r, radius)};
        CGContextAddPath(ctx_, path.get());
        CGContextClip(ctx_);
    }

    void pop_clip() override
    {
        CGContextRestoreGState(ctx_);
    }

    // CGContextSetAlpha sets an absolute alpha (there's no "get current
    // alpha" query), so correct nesting (an inner push_opacity(0.5) inside
    // an outer push_opacity(0.5) composing to an effective 0.25) needs our
    // own running value tracked alongside the graphics-state save/restore.
    void push_opacity(float alpha) override
    {
        CGContextSaveGState(ctx_);
        opacity_stack_.push_back(opacity_);
        opacity_ *= std::clamp(alpha, 0.0f, 1.0f);
        CGContextSetAlpha(ctx_, opacity_);
    }

    void pop_opacity() override
    {
        CGContextRestoreGState(ctx_);
        if (!opacity_stack_.empty())
        {
            opacity_ = opacity_stack_.back();
            opacity_stack_.pop_back();
        }
    }

    Rect clip_rect() const override
    {
        const CGRect r = CGContextGetClipBoundingBox(ctx_);
        // CGRectIsInfinite means no clip is set — the full-coverage sentinel
        // is correct there. But an empty (zero-area) clip is a real,
        // meaningful result: it means an active clip (e.g. this widget's own
        // bounds intersected with a small animated-image damage rect
        // elsewhere on screen) was reduced to nothing, and callers like
        // ListView::paint rely on seeing that to skip repainting rows that
        // aren't actually dirty. Treating it as full coverage defeats that.
        if (CGRectIsInfinite(r))
        {
            return {0.f, 0.f, 1e9f, 1e9f};
        }
        return {float(r.origin.x), float(r.origin.y), float(r.size.width), float(r.size.height)};
    }

    float scale_factor() const override
    {
        if (scale_override_ > 0.0f)
        {
            return scale_override_;
        }
        // The CTM scales logical → device. Read it back and assume the
        // x/y scales are equal (true under AppKit isFlipped=YES views).
        // Only reliable when this context's CTM was actually set up to
        // reflect the real backing scale — see make_canvas()'s doc comment
        // for the inherited-layer-backing case where it isn't.
        CGAffineTransform t = CGContextGetCTM(ctx_);
        return static_cast<float>(std::fabs(t.a));
    }

private:
    // See push_opacity()/pop_opacity().
    float opacity_ = 1.0f;
    float scale_override_ = 0.0f;
    std::vector<float> opacity_stack_;

    void draw_cg_image(CGImageRef img, Rect dst)
    {
        // CoreText framesetters need a bottom-up context; CGImage drawing
        // is the same — CGContextDrawImage paints with origin at the
        // bottom-left of the destination rect, then the host NSView's
        // isFlipped=YES inverts it. We mirror locally so the toolkit's
        // top-left semantics hold either way.
        CGContextSaveGState(ctx_);
        CGContextTranslateCTM(ctx_, dst.x, dst.y + dst.h);
        CGContextScaleCTM(ctx_, 1, -1);
        CGContextDrawImage(ctx_, CGRectMake(0, 0, dst.w, dst.h), img);
        CGContextRestoreGState(ctx_);
    }

    CGContextRef ctx_;
};

std::unique_ptr<Canvas> make_canvas(CGContextRef ctx, float scale_override)
{
    return std::make_unique<CGCanvas>(ctx, scale_override);
}

// ─────────────────────────────────────────────────────────────────────────
//  CGFactory — tk::CanvasFactory
// ─────────────────────────────────────────────────────────────────────────

// Offscreen render target backing CGFactory::create_offscreen() — used by
// tk::pill.h's render_pill_bitmap() so the composer can rasterize a mention
// pill to a bitmap. Owns the bitmap context directly (CGCanvas itself never
// owns/releases the CGContextRef it's given).
class CGOffscreenSurface : public CanvasFactory::OffscreenSurface
{
public:
    CGOffscreenSurface(CGContextRef ctx, std::unique_ptr<Canvas> canvas)
        : ctx_(ctx), canvas_(std::move(canvas))
    {
    }
    ~CGOffscreenSurface() override
    {
        if (ctx_)
        {
            CGContextRelease(ctx_);
        }
    }
    CGOffscreenSurface(const CGOffscreenSurface&) = delete;
    CGOffscreenSurface& operator=(const CGOffscreenSurface&) = delete;

    Canvas& canvas() override
    {
        return *canvas_;
    }

    std::unique_ptr<Image> finish() override
    {
        CGImageRef img = CGBitmapContextCreateImage(ctx_);
        return img ? std::make_unique<CGImageWrapper>(img) : nullptr;
    }

    bool finish_bgra(std::vector<std::uint8_t>& out, std::uint32_t& w, std::uint32_t& h) override
    {
        // kCGBitmapByteOrder32Host | kCGImageAlphaPremultipliedFirst is premultiplied B, G, R, A
        // in memory on the little-endian Macs we run on; the first row is the top of the picture.
        const auto* data = static_cast<const std::uint8_t*>(CGBitmapContextGetData(ctx_));
        const std::size_t iw = CGBitmapContextGetWidth(ctx_);
        const std::size_t ih = CGBitmapContextGetHeight(ctx_);
        const std::size_t stride = CGBitmapContextGetBytesPerRow(ctx_);
        if (!data || iw == 0 || ih == 0 || stride < iw * 4)
        {
            return false;
        }
        out.resize(iw * 4 * ih);
        for (std::size_t y = 0; y < ih; ++y)
        {
            std::memcpy(out.data() + y * iw * 4, data + y * stride, iw * 4);
        }
        w = static_cast<std::uint32_t>(iw);
        h = static_cast<std::uint32_t>(ih);
        return true;
    }

private:
    CGContextRef ctx_;
    std::unique_ptr<Canvas> canvas_;
};

// Downscale `src` (aspect-ratio-preserving, independent axis limits) to fit
// within max_w x max_h via an offline CGBitmapContext + CGContextDrawImage.
// Returns nullptr (caller keeps `src`) if it already fits or max_w/max_h <=
// 0. Shared by CGFactory::scale_image (below), decode_image_bytes's
// animated-frame downscale, and canvas_cg_webp.cpp's libwebp-decoded frames
// (declared in canvas_cg.h so that file can reuse it too), so there is
// exactly one place implementing this sequence — see
// create_thumbnail_at_native_size's doc comment further down for the
// confirmed R/B channel-swap bug this same CGContextDrawImage pattern caused
// elsewhere; this path uses it too and has not had the same "confirmed by
// testing" verification on real hardware. If a red/blue channel swap shows
// up on decoded frames, this is the first place to suspect.
CGImageRef scale_cgimage(CGImageRef src, int max_w, int max_h)
{
    if (max_w <= 0 || max_h <= 0 || !src)
    {
        return nullptr;
    }
    const int sw = static_cast<int>(CGImageGetWidth(src));
    const int sh = static_cast<int>(CGImageGetHeight(src));
    if (sw <= 0 || sh <= 0 || (sw <= max_w && sh <= max_h))
    {
        return nullptr;
    }
    const float scale = std::min(static_cast<float>(max_w) / sw, static_cast<float>(max_h) / sh);
    const int tw = std::max(1, static_cast<int>(std::ceil(sw * scale)));
    const int th = std::max(1, static_cast<int>(std::ceil(sh * scale)));
    CFRetained<CGColorSpaceRef> cs{CGColorSpaceCreateDeviceRGB()};
    CGContextRef bctx =
        CGBitmapContextCreate(nullptr, tw, th, 8, 0, cs.get(),
                              kCGBitmapByteOrder32Host | kCGImageAlphaPremultipliedFirst);
    if (!bctx)
    {
        return nullptr;
    }
    CGContextSetInterpolationQuality(bctx, kCGInterpolationHigh);
    CGContextDrawImage(bctx, CGRectMake(0, 0, tw, th), src);
    CGImageRef scaled = CGBitmapContextCreateImage(bctx);
    CGContextRelease(bctx);
    return scaled;
}

namespace
{
CGImageRef create_thumbnail_at_native_size(CGImageSourceRef src, std::size_t index,
                                           CFIndex native_dim); // defined below
} // namespace

class CGFactory : public CanvasFactory
{
public:
    std::unique_ptr<Image> decode_image(std::span<const std::uint8_t> bytes) override
    {
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_still(*this, bytes);
        }
        if (bytes.empty())
        {
            return nullptr;
        }
        if (!tk::decode_size_allowed(bytes, /*animated=*/false))
        {
            return nullptr;
        }
        CFRetained<CFDataRef> data{
            CFDataCreate(kCFAllocatorDefault, bytes.data(), static_cast<CFIndex>(bytes.size()))};
        if (!data.get())
        {
            return nullptr;
        }
        CFRetained<CGImageSourceRef> src{CGImageSourceCreateWithData(data.get(), nullptr)};
        if (!src.get())
        {
            return nullptr;
        }
        CFRetained<CFDictionaryRef> props{
            CGImageSourceCopyPropertiesAtIndex(src.get(), 0, nullptr)};
        if (!props_dims_allowed(props.get(), /*animated=*/false))
        {
            return nullptr;
        }
        // The thumbnail generator applies the EXIF orientation;
        // CGImageSourceCreateImageAtIndex returns the stored pixels.
        CFIndex native_dim = 0;
        for (CFStringRef key : {kCGImagePropertyPixelWidth, kCGImagePropertyPixelHeight})
        {
            CFIndex v = 0;
            auto* n = props.get() ? static_cast<CFNumberRef>(CFDictionaryGetValue(props.get(), key))
                                  : nullptr;
            if (n && CFNumberGetValue(n, kCFNumberCFIndexType, &v) && v > native_dim)
            {
                native_dim = v;
            }
        }
        CGImageRef img = create_thumbnail_at_native_size(src.get(), 0, native_dim);
        if (!img)
        {
            return nullptr;
        }
        return std::make_unique<CGImageWrapper>(img);
    }

    std::unique_ptr<Image> create_image_rgba(const std::uint8_t* pixels, int w, int h) override
    {
        return make_image_rgba(pixels, w, h);
    }

    std::unique_ptr<Image> scale_image(const Image& src, int max_w, int max_h) override
    {
        const auto& wi = static_cast<const CGImageWrapper&>(src);
        CGImageRef scaled = scale_cgimage(wi.image(), max_w, max_h);
        if (!scaled)
        {
            return nullptr;
        }
        return std::make_unique<CGImageWrapper>(scaled);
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
        // Each frame is already downscaled to max_px inside decode_image_bytes
        // (per-frame, as it is produced) — no separate scaling pass needed.
        DecodedFrames d = decode_image_bytes(bytes, max_px, max_px);
        if (d.frames.size() < 2)
        {
            return nullptr;
        }
        return std::make_unique<AnimatedImage>(std::move(d.frames), std::move(d.delays_ms));
    }

    // Cheap plain-string path — a one-font CFAttributedString, no per-span
    // loop, for a single is_plain() run. Only reached for !s.wrap (see
    // build_rich_text), so it stays one line; hard breaks folded first
    // (CoreText honours them regardless).
    std::unique_ptr<TextLayout> build_plain_(std::string_view text_in, const TextStyle& s)
    {
        CFRetained<CTFontRef> font{s.monospace ? create_mono_font(s.role) : create_font(s.role)};
        if (!font.get())
        {
            return nullptr;
        }

        CTTextAlignment align = kCTTextAlignmentLeft;
        switch (s.halign)
        {
        case TextHAlign::Leading:
            align = kCTTextAlignmentLeft;
            break;
        case TextHAlign::Center:
            align = kCTTextAlignmentCenter;
            break;
        case TextHAlign::Trailing:
            align = kCTTextAlignmentRight;
            break;
        }
        const std::string folded = fold_hard_breaks_utf8(text_in);
        CFAttributedStringRef attr = build_attr_string(folded, font.get(), align);
        if (!attr)
        {
            return nullptr;
        }

        bool elide = (s.trim == TextTrim::Ellipsis);
        CGFloat max_w = s.max_width > 0 ? s.max_width : -1;
        CGFloat max_h = s.max_height > 0 ? s.max_height : -1;
        return std::make_unique<CTLayout>(attr, max_w, max_h, elide, align, folded);
    }

    std::unique_ptr<TextLayout> build_rich_text(std::span<const TextSpan> spans,
                                                const TextStyle& s) override
    {
        if (spans.empty())
        {
            return nullptr;
        }

        // A single unformatted, single-line run == a plain label: the cheap
        // one-font path (this is what build_text's !wrap branch did before
        // the merge). Wrapped text keeps the per-span path (parity with Qt6).
        if (spans.size() == 1 && is_plain(spans[0]) && !s.wrap)
        {
            return build_plain_(spans[0].text, s);
        }

        CTTextAlignment align = kCTTextAlignmentLeft;
        switch (s.halign)
        {
        case TextHAlign::Leading:
            align = kCTTextAlignmentLeft;
            break;
        case TextHAlign::Center:
            align = kCTTextAlignmentCenter;
            break;
        case TextHAlign::Trailing:
            align = kCTTextAlignmentRight;
            break;
        }
        CTParagraphStyleSetting ps[] = {
            {kCTParagraphStyleSpecifierAlignment, sizeof(CTTextAlignment), &align}};
        CFRetained<CTParagraphStyleRef> para{CTParagraphStyleCreate(ps, 1)};

        CFRetained<CFMutableAttributedStringRef> mattr{
            CFAttributedStringCreateMutable(kCFAllocatorDefault, 0)};
        if (!mattr.get())
        {
            return nullptr;
        }

        const CGFloat base_size =
            static_cast<CGFloat>(font_role_pt(s.role, macos_system_base_pt()));
        std::vector<CTLayout::UrlRange> url_ranges;
        std::vector<CFRange> image_ranges;
        // Mention pills (TextSpan::pill_kind != Generic): unlike plain
        // is_image spans (custom emoji, always a fixed square), each pill's
        // width depends on its label, so every one gets its own delegate
        // sized by tk::measure_pill() rather than sharing image_ranges'
        // single square delegate.
        struct PillRange
        {
            CFRange range;
            CGFloat width;
        };
        std::vector<PillRange> pill_ranges;
        // Ascent/descent of the paragraph's own role (not InlineEmoji) —
        // computed lazily, once, only if a pill span is actually present.
        CGFloat role_ascent = 0, role_descent = 0;
        bool have_role_metrics = false;
        CFIndex char_offset = 0;
        std::string plain_utf8;
        for (const auto& sp : spans)
        {
            plain_utf8 += sp.text;
        }

        // Reused for per-span syntax-highlight colors (created lazily below).
        CFRetained<CGColorSpaceRef> rgb_cs{CGColorSpaceCreateDeviceRGB()};

        for (const auto& span : spans)
        {
            if (span.text.empty())
            {
                continue;
            }
            CFRetained<CFStringRef> text{cfstr_from_utf8(span.text)};
            if (!text.get() || CFStringGetLength(text.get()) == 0)
            {
                continue;
            }
            CFIndex span_len = CFStringGetLength(text.get());

            CFRetained<CTFontRef> span_font;
            if (span.code)
            {
                span_font = CFRetained<CTFontRef>{mono_font_with_size(base_size)};
                if (!span_font.get())
                {
                    span_font = CFRetained<CTFontRef>{create_font(s.role)};
                }
            }
            else
            {
                FontRole span_role = span.is_emoji_run
                                         ? (s.role == FontRole::BigEmoji ? FontRole::BigEmoji
                                                                         : FontRole::InlineEmoji)
                                         : s.role;
                CFRetained<CTFontRef> base{(s.monospace && !span.is_emoji_run)
                                               ? create_mono_font(span_role)
                                               : create_font(span_role)};
                CTFontSymbolicTraits need = 0;
                if (span.bold || span.semibold)
                {
                    need |= kCTFontTraitBold;
                }
                if (span.italic)
                {
                    need |= kCTFontTraitItalic;
                }
                if (need)
                {
                    CFRetained<CTFontRef> styled{
                        CTFontCreateCopyWithSymbolicTraits(base.get(), 0.0, nullptr, need, need)};
                    span_font = styled.get() ? std::move(styled) : std::move(base);
                }
                else
                {
                    span_font = std::move(base);
                }
            }

            CFTypeRef st_flag = span.strikethrough ? kCFBooleanTrue : kCFBooleanFalse;

            // Mention pills keep their url for hit-testing but are drawn
            // without the link underline and colour (the pill background is
            // drawn by the view).
            const bool is_link = !span.url.empty() && !span.is_mention;

            // Syntax-highlighted runs carry an explicit foreground color, and
            // links take the theme's link colour; everything else inherits
            // the context color set by draw_text().
            CFTypeRef fg_key = kCTForegroundColorFromContextAttributeName;
            CFTypeRef fg_val = kCFBooleanTrue;
            CFRetained<CGColorRef> fg_color;
            std::optional<Color> run_color;
            if (span.has_color)
            {
                run_color = span.color;
            }
            else if (is_link)
            {
                run_color = g_link_color;
            }
            if (run_color)
            {
                CGFloat comps[4] = {run_color->r / 255.0, run_color->g / 255.0,
                                    run_color->b / 255.0, run_color->a / 255.0};
                fg_color = CFRetained<CGColorRef>{CGColorCreate(rgb_cs.get(), comps)};
                if (fg_color.get())
                {
                    fg_key = kCTForegroundColorAttributeName;
                    fg_val = fg_color.get();
                }
            }

            static const int kUnderlineSingle = kCTUnderlineStyleSingle;
            static CFNumberRef underline_single =
                CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &kUnderlineSingle);

            CFTypeRef keys[] = {
                kCTFontAttributeName,   kCTParagraphStyleAttributeName, fg_key,
                tk_strikethrough_key(), kCTUnderlineStyleAttributeName,
            };
            CFTypeRef vals[] = {span_font.get(), para.get(), fg_val, st_flag, underline_single};
            CFRetained<CFDictionaryRef> attrs{CFDictionaryCreate(
                kCFAllocatorDefault, keys, vals, is_link ? 5 : 4, &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks)};
            CFRetained<CFAttributedStringRef> aspan{
                CFAttributedStringCreate(kCFAllocatorDefault, text.get(), attrs.get())};
            if (!aspan.get())
            {
                continue;
            }
            CFAttributedStringReplaceAttributedString(
                mattr.get(), CFRangeMake(CFAttributedStringGetLength(mattr.get()), 0), aspan.get());

            if (!span.url.empty())
            {
                url_ranges.push_back({char_offset, char_offset + span_len, span.url});
            }
            if (span.is_image && span.pill_kind != PillKind::Generic)
            {
                if (!have_role_metrics)
                {
                    // Not tk::role_line_metrics(): on this backend, a plain
                    // (non-elided) CTLayout::ascent() always reports the
                    // *entire* measured height as ascent (kept so Apple
                    // Color Emoji, which fills the whole line box, centers
                    // correctly elsewhere), so the descent it derives from
                    // that is always 0. Handing CoreText a delegate with
                    // ascent = the *whole* line and descent = 0 makes the
                    // pill's ascent contribution to this line taller than
                    // the surrounding text's real ascent while its descent
                    // contributes nothing, inflating the line's total height
                    // beyond either component alone (CoreText takes the max
                    // of each independently) — this is what made a pill span
                    // measurably taller than plain text sharing its line.
                    // real_line_metrics() gets the genuine split straight
                    // from CTFontGetAscent/GetDescent, matching what
                    // host_macos.mm's composer path already uses for the
                    // same reason.
                    const tk::cg::RealLineMetrics lm = real_line_metrics(s.role);
                    role_ascent = lm.ascent;
                    role_descent = lm.descent;
                    have_role_metrics = true;
                }
                tk::PillSpec pspec;
                pspec.text = span.image_alt;
                pspec.kind = span.pill_kind;
                pspec.reserve_leading_visual = pill_reserves_leading_visual(span.pill_kind);
                pspec.text_role = s.role;
                const tk::PillMetrics m = tk::measure_pill(*this, pspec, role_ascent, role_descent);
                pill_ranges.push_back(
                    {CFRangeMake(char_offset, span_len), static_cast<CGFloat>(m.width)});
            }
            else if (span.is_image)
            {
                image_ranges.push_back(CFRangeMake(char_offset, span_len));
            }
            char_offset += span_len;
        }

        if (CFAttributedStringGetLength(mattr.get()) == 0)
        {
            return nullptr;
        }

        if (!image_ranges.empty())
        {
            // Custom-emoticon (MSC2545, TextSpan::is_image) box size:
            // BigEmoji for an emoji-only body, else InlineCustomEmoji —
            // independent of the InlineEmoji role used for native
            // is_emoji_run text sizing elsewhere in this function (still a
            // deliberate same-as-body no-op).
            const FontRole custom_emoji_role =
                (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineCustomEmoji;
            const CGFloat box_size =
                static_cast<CGFloat>(font_role_pt(custom_emoji_role, macos_system_base_pt()));
            CFRetained<CTRunDelegateRef> delegate{create_image_run_delegate(box_size)};
            if (delegate.get())
            {
                for (const CFRange& r : image_ranges)
                {
                    CFAttributedStringSetAttribute(mattr.get(), r, kCTRunDelegateAttributeName,
                                                   delegate.get());
                }
            }
        }
        // Each pill gets its own delegate (its width varies by label) —
        // ascent/descent match the paragraph's own role so the line's height
        // is never inflated (see PillRunMetrics's comment above).
        for (const PillRange& pr : pill_ranges)
        {
            CFRetained<CTRunDelegateRef> delegate{
                create_pill_run_delegate(pr.width, role_ascent, role_descent)};
            if (delegate.get())
            {
                CFAttributedStringSetAttribute(mattr.get(), pr.range, kCTRunDelegateAttributeName,
                                               delegate.get());
            }
        }

        CFRetained<CFAttributedStringRef> iattr{
            CFAttributedStringCreateCopy(kCFAllocatorDefault, mattr.get())};
        if (!iattr.get())
        {
            return nullptr;
        }

        bool elide = (s.trim == TextTrim::Ellipsis);
        CGFloat max_w = s.max_width > 0 ? s.max_width : -1;
        CGFloat max_h = s.max_height > 0 ? s.max_height : -1;
        return std::make_unique<CTLayout>(iattr.release(), max_w, max_h, elide, align,
                                          std::move(plain_utf8), std::move(url_ranges));
    }

    std::unique_ptr<CanvasFactory::OffscreenSurface> create_offscreen(Size logical_size,
                                                                      float scale_factor) override
    {
        if (logical_size.w <= 0 || logical_size.h <= 0 || scale_factor <= 0)
        {
            return nullptr;
        }
        const int pw = static_cast<int>(std::ceil(logical_size.w * scale_factor));
        const int ph = static_cast<int>(std::ceil(logical_size.h * scale_factor));
        if (pw <= 0 || ph <= 0)
        {
            return nullptr;
        }
        CFRetained<CGColorSpaceRef> cs{CGColorSpaceCreateDeviceRGB()};
        CGContextRef bctx = CGBitmapContextCreate(
            nullptr, static_cast<size_t>(pw), static_cast<size_t>(ph), 8, 0, cs.get(),
            kCGBitmapByteOrder32Host | kCGImageAlphaPremultipliedFirst);
        if (!bctx)
        {
            return nullptr;
        }
        // A fresh CGBitmapContext is bottom-left-origin/y-up; every other
        // CGCanvas in this app is backed by an isFlipped=YES NSView, which
        // AppKit already presents as top-left/y-down to match tk::'s
        // semantics. Flip + scale here the same way draw_cg_image() does for
        // a single sub-rect blit, but for the whole surface: translate to
        // the top, then scale with a negated y (device pixels per logical
        // unit). CGCanvas::scale_factor() reads back `scale_factor` correctly
        // afterward since a flip only negates the CTM's y-scale component.
        CGContextTranslateCTM(bctx, 0, ph);
        CGContextScaleCTM(bctx, scale_factor, -scale_factor);
        return std::make_unique<CGOffscreenSurface>(bctx, std::make_unique<CGCanvas>(bctx));
    }

    bool can_render_emoji(std::string_view glyph) override
    {
        CFRetained<CTFontRef> font{create_font(FontRole::EmojiPickerCell)};
        if (!font.get())
        {
            return false;
        }
        CFRetained<CFAttributedStringRef> attr{
            build_attr_string(glyph, font.get(), kCTTextAlignmentLeft)};
        if (!attr.get())
        {
            return false;
        }
        CFRetained<CTLineRef> line{CTLineCreateWithAttributedString(attr.get())};
        if (!line.get())
        {
            return false;
        }

        // A codepoint no font has lands on .LastResort (a hex box); a
        // sequence the font doesn't know falls apart into several visible
        // glyphs. Zero-advance glyphs (a shaped-away VS16/ZWJ) don't count.
        int visible = 0;
        CFArrayRef runs = CTLineGetGlyphRuns(line.get());
        for (CFIndex r = 0; r < CFArrayGetCount(runs); ++r)
        {
            auto run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, r));
            auto run_font = static_cast<CTFontRef>(
                CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName));
            if (run_font)
            {
                CFRetained<CFStringRef> name{CTFontCopyPostScriptName(run_font)};
                if (name.get() &&
                    CFStringFind(name.get(), CFSTR("LastResort"), 0).location != kCFNotFound)
                {
                    return false;
                }
            }
            const CFIndex n = CTRunGetGlyphCount(run);
            std::vector<CGGlyph> glyphs(static_cast<std::size_t>(n));
            std::vector<CGSize> adv(static_cast<std::size_t>(n));
            CTRunGetGlyphs(run, CFRangeMake(0, 0), glyphs.data());
            CTRunGetAdvances(run, CFRangeMake(0, 0), adv.data());
            for (CFIndex i = 0; i < n; ++i)
            {
                if (adv[static_cast<std::size_t>(i)].width <= 0)
                {
                    continue;
                }
                if (glyphs[static_cast<std::size_t>(i)] == 0)
                {
                    return false;
                }
                ++visible;
            }
        }
        return visible == 1;
    }
};

std::unique_ptr<CanvasFactory> make_factory()
{
    return std::make_unique<CGFactory>();
}

std::unique_ptr<Image> make_image_rgba(const std::uint8_t* pixels, int w, int h)
{
    if (!pixels || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    // Copy into CFData so the provider owns the buffer lifetime.
    CFRetained<CFDataRef> data{
        CFDataCreate(kCFAllocatorDefault, pixels, static_cast<CFIndex>(w) * h * 4)};
    if (!data.get())
    {
        return nullptr;
    }
    CFRetained<CGDataProviderRef> provider{CGDataProviderCreateWithCFData(data.get())};
    if (!provider.get())
    {
        return nullptr;
    }
    CFRetained<CGColorSpaceRef> cs{CGColorSpaceCreateDeviceRGB()};
    CGImageRef img =
        CGImageCreate(static_cast<size_t>(w), static_cast<size_t>(h),
                      8,  // bits per component
                      32, // bits per pixel
                      static_cast<size_t>(w * 4), cs.get(),
                      static_cast<CGBitmapInfo>(kCGImageAlphaLast) | kCGBitmapByteOrderDefault,
                      provider.get(), nullptr, false, kCGRenderingIntentDefault);
    if (!img)
    {
        return nullptr;
    }
    return std::make_unique<CGImageWrapper>(img);
}

std::unique_ptr<Image> make_image(CGImageRef img)
{
    if (!img)
    {
        return nullptr;
    }
    CGImageRetain(img); // CGImageWrapper releases in its destructor
    return std::make_unique<CGImageWrapper>(img);
}

namespace
{

// Look up a frame's delay for one animated-format property dictionary
// (GIF/APNG/WebP each nest their delay under their own dictionary key, with
// an "unclamped" delay preferred over the legacy clamped one). Leaves
// `delay_ms` unchanged if the dictionary or delay isn't present.
void try_frame_delay(CFDictionaryRef props, CFStringRef format_dict_key, CFStringRef unclamped_key,
                     CFStringRef clamped_key, int& delay_ms)
{
    auto* fmt_dict = static_cast<CFDictionaryRef>(CFDictionaryGetValue(props, format_dict_key));
    if (!fmt_dict)
    {
        return;
    }
    auto* v = static_cast<CFNumberRef>(CFDictionaryGetValue(fmt_dict, unclamped_key));
    if (!v)
    {
        v = static_cast<CFNumberRef>(CFDictionaryGetValue(fmt_dict, clamped_key));
    }
    if (!v)
    {
        return;
    }
    double secs = 0;
    CFNumberGetValue(v, kCFNumberDoubleType, &secs);
    if (secs > 0)
    {
        delay_ms = static_cast<int>(secs * 1000.0);
    }
}

// Decode one frame via CGImageSourceCreateThumbnailAtIndex rather than
// CGImageSourceCreateImageAtIndex, requesting a max pixel size equal to the
// frame's own native dimension (from `native_dim`, or a generous fallback
// if that couldn't be determined) — i.e. no actual downscaling, only a
// different ImageIO code path for producing the same size output.
// CGImageSourceCreateImageAtIndex's plain frame-extraction path hands back a
// CGImage that CGContextDrawImage's accelerated minification mishandles
// (R/B channel swap) when later drawn into a small destination rect — e.g.
// the Room List last-message thumbnail or a sticker-picker pack tab icon,
// as opposed to the Timeline or the sticker-picker grid tile, which draw at
// a size CG doesn't need to minify as aggressively. Going through ImageIO's
// dedicated thumbnail generator instead avoids it, confirmed by testing.
CGImageRef create_thumbnail_at_native_size(CGImageSourceRef src, std::size_t index,
                                           CFIndex native_dim)
{
    if (native_dim <= 0)
    {
        native_dim = 8192; // generous fallback — no property data to size from
    }
    CFRetained<CFNumberRef> max_px{
        CFNumberCreate(kCFAllocatorDefault, kCFNumberCFIndexType, &native_dim)};
    CFTypeRef opt_keys[] = {
        kCGImageSourceShouldCacheImmediately,
        kCGImageSourceCreateThumbnailFromImageAlways,
        kCGImageSourceCreateThumbnailWithTransform,
        kCGImageSourceThumbnailMaxPixelSize,
    };
    CFTypeRef opt_values[] = {kCFBooleanTrue, kCFBooleanTrue, kCFBooleanTrue, max_px.get()};
    CFRetained<CFDictionaryRef> opts{CFDictionaryCreate(kCFAllocatorDefault, opt_keys, opt_values,
                                                        4, &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks)};
    return CGImageSourceCreateThumbnailAtIndex(src, index, opts.get());
}

// Decode frame `index` from an already-open CGImageSourceRef, shared across
// every frame of one animation decode (decode_image_bytes' loop and
// CGAnimSession both parse the source exactly once and pass it here per
// frame, in increasing index order). Returns nullptr on failure
// (out_delay_ms left unchanged) — the same "skip this frame" contract
// decode_image_bytes' own loop has via `continue`. Caller owns the returned
// CGImageRef (CGImageRelease it, or hand it to CGImageWrapper).
//
// GIF/APNG only — animated WebP is decoded by canvas_cg_webp.cpp's
// libwebp-backed path instead (see that file's doc comment): ImageIO's
// CGImageSourceCreateThumbnailAtIndex was measured costing more per call the
// higher the requested index, even walked in increasing order on one shared
// source (e.g. ~4ms for frame 0 vs. ~125ms for frame 77 of a 78-frame
// animation) — it appears to recomposite the animation from frame 0 on every
// call rather than resuming from the previous one, making a whole-animation
// decode effectively O(frames²) — and a follow-up test forcing eager
// pixel realization showed CreateImageAtIndex has the same underlying cost,
// just deferred until something draws the (lazily-backed) result; neither
// API avoids it for WebP. GIF/APNG are not confirmed to have this problem
// (no report found either way), so they stay on CreateImageAtIndex here,
// which is at least the API actually built for sequential access (the one
// every native Apple animated-GIF player has used for this purpose —
// NSImageView's built-in GIF animation, WebKit's <img> GIF rendering, etc.),
// with kCGImageSourceShouldCache passed explicitly rather than left to the
// default. If a similar slowdown ever shows up on GIF/APNG, this is where to
// look — and the earlier discarded alternative (CreateThumbnailAtIndex, plus
// see the plan/CHANGES.md for the two historical R/B-swap bugs that
// combination of shared-source + CreateImageAtIndex once caused before this
// file existed, `e6a24fa1`/`52d6becb`) is the fallback if a color issue turns
// up here instead of a performance one.
CGImageRef decode_frame_from_source(CGImageSourceRef src, std::size_t index, int max_w, int max_h,
                                    int& out_delay_ms)
{
    int delay_ms = 100;
    CFRetained<CFDictionaryRef> props{CGImageSourceCopyPropertiesAtIndex(src, index, nullptr)};
    if (props.get())
    {
        try_frame_delay(props.get(), kCGImagePropertyGIFDictionary,
                        kCGImagePropertyGIFUnclampedDelayTime, kCGImagePropertyGIFDelayTime,
                        delay_ms);
        try_frame_delay(props.get(), kCGImagePropertyPNGDictionary,
                        kCGImagePropertyAPNGUnclampedDelayTime, kCGImagePropertyAPNGDelayTime,
                        delay_ms);
        if (__builtin_available(macOS 11.0, *))
        {
            try_frame_delay(props.get(), kCGImagePropertyWebPDictionary,
                            kCGImagePropertyWebPDelayTime, kCGImagePropertyWebPDelayTime, delay_ms);
        }
    }

    if (!props_dims_allowed(props.get(), /*animated=*/true))
    {
        return nullptr;
    }

    CFTypeRef decode_opt_keys[] = {kCGImageSourceShouldCache};
    CFTypeRef decode_opt_values[] = {kCFBooleanTrue};
    CFRetained<CFDictionaryRef> decode_opts{
        CFDictionaryCreate(kCFAllocatorDefault, decode_opt_keys, decode_opt_values, 1,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)};
    CGImageRef cg = CGImageSourceCreateImageAtIndex(src, index, decode_opts.get());
    if (!cg)
    {
        return nullptr;
    }
    if (CGImageRef scaled = scale_cgimage(cg, max_w, max_h))
    {
        CGImageRelease(cg);
        cg = scaled;
    }
    out_delay_ms = tk::normalize_frame_delay_ms(delay_ms);
    return cg;
}

} // namespace

DecodedFrames
decode_image_bytes(std::span<const std::uint8_t> bytes, int max_w, int max_h,
                   const std::function<void(std::unique_ptr<Image>, int)>* on_first_frame,
                   const std::function<void(int, std::unique_ptr<Image>, int)>* on_extra_frame)
{
    DecodedFrames d;
    if (bytes.empty())
    {
        return d;
    }

    CFRetained<CFDataRef> data{
        CFDataCreate(kCFAllocatorDefault, bytes.data(), static_cast<CFIndex>(bytes.size()))};
    if (!data.get())
    {
        return d;
    }
    CFRetained<CGImageSourceRef> src{CGImageSourceCreateWithData(data.get(), nullptr)};
    if (!src.get())
    {
        return d;
    }

    // Hard cap on decoded frame count — shared with every other platform's
    // decoder (tk::kAnimDecodeMaxFrames). A pathological/malicious animated
    // image (huge frame count) would otherwise allocate one full-canvas
    // CGImage per frame with no ceiling.
    const std::size_t count =
        std::min<std::size_t>(CGImageSourceGetCount(src.get()), tk::kAnimDecodeMaxFrames);

    // Multi-picture stills (MPO JPEG, ICO, TIFF) are not animations.
    if (count > 1 && tk::bytes_may_be_animated(bytes))
    {
        // Decode smaller when all the frames would not fit in memory.
        {
            CFRetained<CFDictionaryRef> props{
                CGImageSourceCopyPropertiesAtIndex(src.get(), 0, nullptr)};
            CFIndex w = 0, h = 0;
            if (props.get())
            {
                if (auto* wv = static_cast<CFNumberRef>(
                        CFDictionaryGetValue(props.get(), kCGImagePropertyPixelWidth)))
                {
                    CFNumberGetValue(wv, kCFNumberCFIndexType, &w);
                }
                if (auto* hv = static_cast<CFNumberRef>(
                        CFDictionaryGetValue(props.get(), kCGImagePropertyPixelHeight)))
                {
                    CFNumberGetValue(hv, kCFNumberCFIndexType, &h);
                }
            }
            const auto box =
                tk::anim_budget_box(static_cast<int>(w), static_cast<int>(h), count, max_w, max_h);
            max_w = box.max_w;
            max_h = box.max_h;
        }

        // Animated WebP decodes via libwebp instead — see
        // canvas_cg_webp.cpp's file-level doc comment for why ImageIO's
        // CGImageSourceCreateImageAtIndex/CreateThumbnailAtIndex can't
        // provide this without a per-frame cost that scales with a frame's
        // position in the animation, confirmed unavoidable via any public
        // ImageIO entry point. GIF/APNG (not confirmed to have this bug)
        // keep using the loop below unchanged.
        if (is_webp_data(bytes))
        {
            return decode_webp_bytes_libwebp(bytes, max_w, max_h, on_first_frame, on_extra_frame);
        }

        d.frames.reserve(count);
        d.delays_ms.reserve(count);
        bool any_frame_emitted = false;
        // Streaming mode (both callbacks supplied): whichever frame is the
        // first to actually decode successfully becomes "frame 0" via
        // on_first_frame, regardless of its original index i — so a bad-
        // but-recoverable frame 0 doesn't leave a later frame silently
        // paired with on_extra_frame despite on_first_frame never firing
        // (mirrors the Windows/GTK4 decoders' identical fix).
        const bool streaming = on_first_frame && on_extra_frame;
        bool first_emitted = false;
        int extra_index = 0;
        for (std::size_t i = 0; i < count; ++i)
        {
            int delay = 100;
            CGImageRef cg = decode_frame_from_source(src.get(), i, max_w, max_h, delay);
            if (!cg)
            {
                continue;
            }
            any_frame_emitted = true;
            if (streaming)
            {
                if (!first_emitted)
                {
                    first_emitted = true;
                    (*on_first_frame)(std::make_unique<CGImageWrapper>(cg), delay);
                }
                else
                {
                    (*on_extra_frame)(extra_index++, std::make_unique<CGImageWrapper>(cg), delay);
                }
            }
            else
            {
                d.frames.push_back(std::make_unique<CGImageWrapper>(cg));
                d.delays_ms.push_back(delay);
            }
        }
        if (any_frame_emitted)
        {
            return d;
        }
        d.delays_ms.clear(); // fall through to the still-image decode below
    }

    CFRetained<CFDictionaryRef> still_props{
        CGImageSourceCopyPropertiesAtIndex(src.get(), 0, nullptr)};
    if (!props_dims_allowed(still_props.get(), /*animated=*/false))
    {
        return d;
    }
    // ImageIO scales while decoding, so a bounded still never sits in the
    // caches at its full size.
    CGImageRef img = create_thumbnail_at_native_size(
        src.get(), 0, bounded_still_dim(still_props.get(), max_w, max_h));
    if (!img)
    {
        return d;
    }
    d.still = std::make_unique<CGImageWrapper>(img);
    return d;
}

namespace
{

// tk::AnimDecodeSession for CoreGraphics/ImageIO. Holds one CGImageSourceRef
// — parsed once by decode_image_bytes_windowed() and moved in here — for the
// session's whole lifetime, and extracts frames from it on demand via
// decode_frame_from_source() (random access: any index can be decoded
// independently, at any time, in any order), so unlike the GTK4/Qt6 sessions
// and Windows' WIC GIF compositor, no separate sequential-replay cursor into
// a decoder is needed — restart() is just resetting our own dispatch
// cursor_. Also retains the backing CFDataRef alongside the source (rather
// than relying on the source's own internal retain of it) purely to keep
// the ownership relationship explicit here, mirroring how the two are kept
// paired everywhere else in this file. An earlier version of this class
// held no source at all, only a raw copy of the source bytes, and re-parsed
// a fresh CGImageSourceRef per decode_next_batch() call — see
// decode_frame_from_source's doc comment for why that was dropped.
class CGAnimSession final : public tk::AnimDecodeSession
{
public:
    CGAnimSession(CFRetained<CFDataRef> data, CFRetained<CGImageSourceRef> src,
                  std::size_t total_frames, int max_w, int max_h)
        : data_(std::move(data)), src_(std::move(src)), total_frames_(total_frames), max_w_(max_w),
          max_h_(max_h)
    {
    }

    std::size_t memory_bytes() const override
    {
        return data_.get() ? static_cast<std::size_t>(CFDataGetLength(data_.get())) : 0;
    }

    int decode_next_batch(
        int n, const std::function<void(int, std::unique_ptr<tk::Image>, int)>& on_frame) override
    {
        int produced = 0;
        for (int attempted = 0; attempted < n && cursor_ < total_frames_; ++attempted)
        {
            const std::size_t idx = cursor_++;
            int delay_ms = 100;
            CGImageRef cg = decode_frame_from_source(src_.get(), idx, max_w_, max_h_, delay_ms);
            if (!cg)
            {
                continue; // matches decode_image_bytes: skip failed frames
            }
            on_frame(static_cast<int>(idx), std::make_unique<CGImageWrapper>(cg), delay_ms);
            ++produced;
        }
        return produced;
    }

    bool exhausted() const override
    {
        return cursor_ >= total_frames_;
    }

    void restart() override
    {
        cursor_ = 0;
    }

private:
    CFRetained<CFDataRef> data_;
    CFRetained<CGImageSourceRef> src_;
    std::size_t total_frames_;
    int max_w_, max_h_;
    std::size_t cursor_ = 0;
};

} // namespace

// Windowed variant of decode_image_bytes' streaming mode. Returned
// DecodedFrames is always empty here — success/failure is whether
// on_first_frame fired, exactly like decode_image_bytes' own streaming
// mode (both callbacks non-null) already works; macos::MainWindow::
// decode_image_streamed_windowed_ tracks that with its own wrapping
// closure, the same way macos::MainWindow::decode_image_streamed_ already does.
DecodedFrames decode_image_bytes_windowed(
    std::span<const std::uint8_t> bytes, int max_w, int max_h, int window_threshold_frames,
    const std::function<void(std::unique_ptr<Image>, int, std::shared_ptr<tk::AnimDecodeSession>,
                             std::size_t)>& on_first_frame,
    const std::function<void(int, std::unique_ptr<Image>, int)>& on_extra_frame)
{
    DecodedFrames d;
    if (bytes.empty())
    {
        return d;
    }

    CFRetained<CFDataRef> data{
        CFDataCreate(kCFAllocatorDefault, bytes.data(), static_cast<CFIndex>(bytes.size()))};
    if (!data.get())
    {
        return d;
    }
    CFRetained<CGImageSourceRef> src{CGImageSourceCreateWithData(data.get(), nullptr)};
    if (!src.get())
    {
        return d;
    }

    const std::size_t count =
        std::min<std::size_t>(CGImageSourceGetCount(src.get()), tk::kAnimDecodeMaxFrames);
    if (count <= 1 || !tk::bytes_may_be_animated(bytes))
    {
        return d; // not animated — caller falls back to the still decode
    }

    // Animated WebP decodes (and windows) via libwebp instead — see
    // decode_image_bytes' matching dispatch and canvas_cg_webp.cpp's
    // file-level doc comment.
    if (is_webp_data(bytes))
    {
        return decode_webp_bytes_windowed_libwebp(bytes, max_w, max_h, window_threshold_frames,
                                                  on_first_frame, on_extra_frame);
    }

    if (count <= static_cast<std::size_t>(window_threshold_frames))
    {
        // Short enough that windowing isn't worth it — fall back to the
        // existing whole-batch streaming decode.
        std::function<void(std::unique_ptr<Image>, int)> first_cb =
            [&](std::unique_ptr<Image> img, int delay_ms)
        {
            on_first_frame(std::move(img), delay_ms, nullptr, 0);
        };
        decode_image_bytes(bytes, max_w, max_h, &first_cb, &on_extra_frame);
        return d;
    }

    auto session =
        std::make_shared<CGAnimSession>(std::move(data), std::move(src), count, max_w, max_h);
    bool got_first = false;
    session->decode_next_batch(tk::kAnimDecodeInitialBatchFrames,
                               [&](int idx, std::unique_ptr<Image> img, int delay_ms)
                               {
                                   if (!got_first)
                                   {
                                       got_first = true;
                                       on_first_frame(std::move(img), delay_ms, session,
                                                      static_cast<std::size_t>(count));
                                   }
                                   else
                                   {
                                       on_extra_frame(idx, std::move(img), delay_ms);
                                   }
                               });
    return d;
}

NativeImageHandle to_native_image(const Image& img)
{
    return static_cast<const CGImageWrapper&>(img).image();
}

RealLineMetrics real_line_metrics(FontRole role)
{
    RealLineMetrics out;
    CFRetained<CTFontRef> font{create_font(role)};
    if (!font.get())
    {
        return out;
    }
    out.ascent = static_cast<float>(CTFontGetAscent(font.get()));
    out.descent = static_cast<float>(CTFontGetDescent(font.get()));
    return out;
}

void set_link_color(Color c)
{
    g_link_color = c;
}

} // namespace tk::cg
