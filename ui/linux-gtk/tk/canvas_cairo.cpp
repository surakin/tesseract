#include "canvas_cairo.h"
#include "tk/anim_decode_session.h"
#include "app/jxl_decode.h"
#include "tk/image_sniff.h"
#include "pill.h"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <pango/pango-attributes.h>
#include <pango/pango-layout.h>
#include <pango/pangocairo.h>

#include "emoji_segmentation.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tk::cairo_pango
{

namespace
{

// Theme link colour (see set_link_color), as a Pango "#RRGGBB" string. The
// default stands in until the shell applies a theme.
std::string g_link_color = "#2563EB";

// Query the GTK theme body font once at first call (family and size won't
// change while the process runs). Returns the system font family name and pt.
struct SystemFont
{
    std::string family;
    int pt;
};

const SystemFont& gtk_system_font()
{
    static const SystemFont sf = []() -> SystemFont
    {
        GtkSettings* settings = gtk_settings_get_default();
        if (!settings)
        {
            return {"Sans", 11};
        }
        gchar* font_name = nullptr;
        g_object_get(settings, "gtk-font-name", &font_name, nullptr);
        if (!font_name)
        {
            return {"Sans", 11};
        }
        PangoFontDescription* d = pango_font_description_from_string(font_name);
        g_free(font_name);
        if (!d)
        {
            return {"Sans", 11};
        }
        const char* fam = pango_font_description_get_family(d);
        int size = pango_font_description_get_size(d);
        int pt = (size > 0) ? std::max(size / PANGO_SCALE, 8) : 11;
        SystemFont result{fam ? fam : "Sans", pt};
        pango_font_description_free(d);
        return result;
    }();
    return sf;
}

// Map FontRole → PangoFontDescription. Family and base size come from the
// GTK theme (GtkSettings gtk-font-name); per-role sizes via font_role_pt().
PangoFontDescription* desc_for(FontRole role, bool monospace = false)
{
    const SystemFont& sf = gtk_system_font();
    PangoFontDescription* d = pango_font_description_new();
    // "monospace" is Pango's generic fixed-pitch family alias — the same one
    // the <tt> markup used by `TextSpan::code` resolves to.
    // User families (font_config.h) win over the GTK theme font; the mono one
    // replaces Pango's generic "monospace" alias.
    std::string user_family(monospace ? font_mono_family() : font_role_family(role));
    pango_font_description_set_family(d, !user_family.empty()
                                             ? user_family.c_str()
                                             : (monospace ? "monospace" : sf.family.c_str()));
    pango_font_description_set_size(d, font_role_pt(role, sf.pt) * PANGO_SCALE);
    pango_font_description_set_weight(d, font_role_is_semibold(role) ? PANGO_WEIGHT_SEMIBOLD
                                                                     : PANGO_WEIGHT_NORMAL);
    return d;
}

// The word-split policy is shared (tk::initials_of); apply Pango/GLib's
// locale-aware uppercasing to the result before drawing.
std::string initials_upper(std::string_view name, AvatarText text)
{
    std::string base = text == AvatarText::Literal ? std::string(name) : initials_of(name);
    char* up = g_utf8_strup(base.c_str(), static_cast<gssize>(base.size()));
    std::string out(up);
    g_free(up);
    return out;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  CairoImage — tk::Image
// ─────────────────────────────────────────────────────────────────────────
//
// Decoded once into an ARGB32 cairo_image_surface_t so subsequent paints
// don't repeat the PNG decode. The surface is reference-counted; we hold
// one ref for the lifetime of this object.

class CairoImage : public Image
{
public:
    explicit CairoImage(cairo_surface_t* surface)
        : surface_(surface), width_(cairo_image_surface_get_width(surface)),
          height_(cairo_image_surface_get_height(surface))
    {
    }

    ~CairoImage() override
    {
        if (surface_)
        {
            cairo_surface_destroy(surface_);
        }
        for (auto& e : scaled_cache_)
        {
            cairo_surface_destroy(e.surface);
        }
    }
    CairoImage(const CairoImage&) = delete;
    CairoImage& operator=(const CairoImage&) = delete;

    int width() const override
    {
        return width_;
    }
    int height() const override
    {
        return height_;
    }

    // The decoded pixels, for painting at a scale without a resampled copy.
    // A video frame is drawn once: a cubic resample into a cached copy would
    // cost more than the frame interval.
    bool one_shot = false;

    cairo_surface_t* source_surface() const
    {
        return surface_;
    }

    std::size_t memory_bytes() const override
    {
        if (!surface_)
        {
            return 0;
        }
        const int stride = cairo_image_surface_get_stride(surface_);
        std::size_t bytes = static_cast<std::size_t>(stride) * static_cast<std::size_t>(height_);
        for (const auto& e : scaled_cache_)
        {
            const int es = cairo_image_surface_get_stride(e.surface);
            bytes += static_cast<std::size_t>(es) * static_cast<std::size_t>(e.h);
        }
        return bytes;
    }

    void trim_derived() const override
    {
        for (auto& e : scaled_cache_)
        {
            cairo_surface_destroy(e.surface);
        }
        scaled_cache_.clear();
    }

    cairo_surface_t* surface() const
    {
        return surface_;
    }

    // Return a cairo surface pre-scaled to (target_w × target_h) via
    // CAIRO_FILTER_BEST (cubic), memoised with a tiny LRU so repeated draws of
    // the same image at the same on-screen size — an animated avatar/sticker
    // redrawn every ~16ms tick — pay the expensive resample once instead of
    // every frame. Mirrors QtImage::scaled_for in canvas_qpainter.cpp. A
    // single avatar mxc URL is shared (via AccountManager::image_cache_)
    // across views drawn at different fixed sizes — read receipts,
    // message-list sender, room list row, header/UserInfo panel, quick
    // switcher, join-room card, etc. — so the cap needs enough headroom to
    // cover that fixed set of layout sizes without evicting on every tick.
    cairo_surface_t* scaled_surface_for(int target_w, int target_h) const
    {
        for (auto it = scaled_cache_.begin(); it != scaled_cache_.end(); ++it)
        {
            if (it->w == target_w && it->h == target_h)
            {
                if (it != scaled_cache_.begin())
                {
                    scaled_cache_.splice(scaled_cache_.begin(), scaled_cache_, it);
                }
                return scaled_cache_.front().surface;
            }
        }
        cairo_surface_t* scaled =
            cairo_image_surface_create(CAIRO_FORMAT_ARGB32, target_w, target_h);
        cairo_t* cr = cairo_create(scaled);
        cairo_scale(cr, static_cast<double>(target_w) / width_,
                    static_cast<double>(target_h) / height_);
        cairo_set_source_surface(cr, surface_, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_destroy(cr);

        scaled_cache_.push_front({target_w, target_h, scaled});
        if (scaled_cache_.size() > kScaledCacheLimit)
        {
            cairo_surface_destroy(scaled_cache_.back().surface);
            scaled_cache_.pop_back();
        }
        return scaled_cache_.front().surface;
    }

private:
    static constexpr std::size_t kScaledCacheLimit = 8;
    struct ScaledEntry
    {
        int w;
        int h;
        cairo_surface_t* surface;
    };

    cairo_surface_t* surface_;
    int width_;
    int height_;
    mutable std::list<ScaledEntry> scaled_cache_;
};

// ─────────────────────────────────────────────────────────────────────────
//  PangoTextLayout — tk::TextLayout
// ─────────────────────────────────────────────────────────────────────────

class PangoTextLayout : public TextLayout
{
public:
    explicit PangoTextLayout(PangoLayout* layout) : layout_(layout)
    {
        // pixel_size width is the logical extent = widest actual line for
        // left-aligned text (the only alignment used for wrapped bodies), NOT
        // the pango_layout_set_width() constraint. So measure().w is the
        // natural content width — message-bubble hugging relies on this.
        // Pango right-aligns a right-to-left paragraph inside the width it was
        // given; views place text by its measured size. Shrink the width to
        // the widest line so the two agree.
        PangoRectangle logical{};
        pango_layout_get_extents(layout_, nullptr, &logical);
        if (logical.x > 0 && pango_layout_get_width(layout_) > 0 &&
            pango_layout_get_alignment(layout_) == PANGO_ALIGN_LEFT)
        {
            pango_layout_set_width(layout_, logical.width);
        }
        int pw = 0, ph = 0;
        pango_layout_get_pixel_size(layout_, &pw, &ph);
        size_ = Size{static_cast<float>(pw), static_cast<float>(ph)};
        line_count_ = pango_layout_get_line_count(layout_);
        // pango_layout_get_baseline returns Pango units (1/PANGO_SCALE pixels)
        ascent_ = static_cast<float>(pango_layout_get_baseline(layout_)) /
                  static_cast<float>(PANGO_SCALE);
    }
    ~PangoTextLayout() override
    {
        g_object_unref(layout_);
    }
    PangoTextLayout(const PangoTextLayout&) = delete;
    PangoTextLayout& operator=(const PangoTextLayout&) = delete;

    // Report one line of the base role's metrics regardless of a taller
    // inline-emoji run on the line. Set by build_rich_text for a `!s.wrap`
    // style (which is already single-line via single_paragraph_mode +
    // ELLIPSIZE_END) so a bigger emoji can't inflate the caller's height
    // math — matching build_text's single elided line and the Qt6 backend.
    void clamp_to_single_line(float nominal_h, float nominal_ascent)
    {
        single_line_ = true;
        nominal_h_ = nominal_h;
        nominal_ascent_ = nominal_ascent;
    }

    Size measure() const override
    {
        return single_line_ ? Size{size_.w, nominal_h_} : size_;
    }
    int line_count() const override
    {
        return single_line_ ? 1 : line_count_;
    }
    float ascent() const override
    {
        return single_line_ ? nominal_ascent_ : ascent_;
    }

    PangoLayout* raw() const
    {
        return layout_;
    }

    int char_index_at(tk::Point local) const override
    {
        int byte_idx = 0, trailing = 0;
        // pango_layout_xy_to_index returns FALSE when the point is outside
        // the layout extents, but still fills byte_idx with the nearest char.
        pango_layout_xy_to_index(layout_, static_cast<int>(local.x * PANGO_SCALE),
                                 static_cast<int>(local.y * PANGO_SCALE), &byte_idx, &trailing);
        // When trailing==1 the hit is past the glyph's midpoint; advance one
        // grapheme cluster so the caret lands after it.
        // trailing counts the characters of the grapheme (a flag or a joined
        // emoji is several), so step over all of them.
        if (trailing)
        {
            const char* text = pango_layout_get_text(layout_);
            const char* p = text + byte_idx;
            for (; trailing > 0 && *p; --trailing)
            {
                p = g_utf8_next_char(p);
            }
            byte_idx = static_cast<int>(p - text);
        }
        return byte_idx;
    }

    std::vector<tk::Rect> selection_rects(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte)
        {
            return {};
        }
        const char* text = pango_layout_get_text(layout_);
        int text_len = static_cast<int>(strlen(text));
        int lo = std::max(0, start_byte);
        int hi = std::min(end_byte, text_len);
        if (lo >= hi)
        {
            return {};
        }

        std::vector<tk::Rect> out;
        int n_lines = pango_layout_get_line_count(layout_);
        PangoLayoutIter* iter = pango_layout_get_iter(layout_);

        for (int li = 0; li < n_lines; ++li)
        {
            PangoLayoutLine* line = pango_layout_get_line_readonly(layout_, li);
            int line_start = line->start_index;
            int line_end = line_start + line->length;

            int seg_start = std::max(lo, line_start);
            int seg_end = std::min(hi, line_end);
            if (seg_start < seg_end)
            {
                int x1_pu = 0, x2_pu = 0;
                pango_layout_line_index_to_x(line, seg_start, FALSE, &x1_pu);
                pango_layout_line_index_to_x(line, seg_end, FALSE, &x2_pu);

                PangoRectangle logical{};
                pango_layout_iter_get_line_extents(iter, nullptr, &logical);

                // A right-to-left line shorter than the layout starts past 0.
                float x1 = static_cast<float>(logical.x + x1_pu) / PANGO_SCALE;
                float x2 = static_cast<float>(logical.x + x2_pu) / PANGO_SCALE;
                float y = static_cast<float>(logical.y) / PANGO_SCALE;
                float h = static_cast<float>(logical.height) / PANGO_SCALE;
                out.push_back({std::min(x1, x2), y, std::abs(x2 - x1), h});
            }

            if (li < n_lines - 1)
            {
                pango_layout_iter_next_line(iter);
            }
        }
        pango_layout_iter_free(iter);
        return out;
    }

    std::string text_range(int start_byte, int end_byte) const override
    {
        const char* text = pango_layout_get_text(layout_);
        int len = static_cast<int>(strlen(text));
        int lo = std::max(0, start_byte);
        int hi = std::min(end_byte, len);
        if (lo >= hi)
        {
            return {};
        }
        return std::string(text + lo, hi - lo);
    }

private:
    PangoLayout* layout_;
    Size size_{};
    int line_count_ = 0;
    float ascent_ = 0;
    bool single_line_ = false;
    float nominal_h_ = 0;
    float nominal_ascent_ = 0;
};

// Extends PangoTextLayout with hyperlink hit-testing for rich-text layouts.
class PangoRichTextLayout : public PangoTextLayout
{
public:
    // Public: CairoPangoFactory::build_rich_text constructs these and passes
    // them to the constructor below, so the type must be nameable there.
    struct UrlRange
    {
        int start_byte, end_byte;
        std::string url;
    };

private:
    std::vector<UrlRange> url_ranges_;

public:
    PangoRichTextLayout(PangoLayout* layout, std::vector<UrlRange> urls)
        : PangoTextLayout(layout), url_ranges_(std::move(urls))
    {
    }

    std::string link_at(tk::Point local) const override
    {
        int byte_idx = 0, trailing = 0;
        if (!pango_layout_xy_to_index(raw(), static_cast<int>(local.x * PANGO_SCALE),
                                      static_cast<int>(local.y * PANGO_SCALE), &byte_idx,
                                      &trailing))
        {
            return {};
        }
        for (const auto& r : url_ranges_)
        {
            if (byte_idx >= r.start_byte && byte_idx < r.end_byte)
            {
                return r.url;
            }
        }
        return {};
    }
};

// ─────────────────────────────────────────────────────────────────────────
//  CairoCanvas — tk::Canvas
// ─────────────────────────────────────────────────────────────────────────

class CairoCanvas : public Canvas
{
public:
    explicit CairoCanvas(cairo_t* cr) : cr_(cr)
    {
    }

    void clear(Color c) override
    {
        cairo_save(cr_);
        cairo_set_source_rgba(cr_, c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0);
        cairo_set_operator(cr_, CAIRO_OPERATOR_SOURCE);
        cairo_paint(cr_);
        cairo_restore(cr_);
    }

    void fill_rect(Rect r, Color c) override
    {
        note_paint(r);
        set_source(c);
        cairo_rectangle(cr_, r.x, r.y, r.w, r.h);
        cairo_fill(cr_);
    }

    void fill_rounded_rect(Rect r, float radius, Color c) override
    {
        note_paint(r);
        set_source(c);
        rounded_path(r, radius);
        cairo_fill(cr_);
    }

    void stroke_rect(Rect r, Color c, float width) override
    {
        set_source(c);
        cairo_set_line_width(cr_, width);
        // Cairo strokes are centred on the path — same convention as D2D.
        float h = width * 0.5f;
        cairo_rectangle(cr_, r.x + h, r.y + h, r.w - width, r.h - width);
        cairo_stroke(cr_);
    }

    void draw_line(Point from, Point to, Color c, float width) override
    {
        set_source(c);
        cairo_set_line_width(cr_, width);
        cairo_move_to(cr_, from.x, from.y);
        cairo_line_to(cr_, to.x, to.y);
        cairo_stroke(cr_);
    }

    void stroke_rounded_rect(Rect r, float radius, Color c, float width) override
    {
        set_source(c);
        cairo_set_line_width(cr_, width);
        float h = width * 0.5f;
        rounded_path({r.x + h, r.y + h, r.w - width, r.h - width}, radius);
        cairo_stroke(cr_);
    }

    void draw_image(const Image& image, Rect dst) override
    {
        blit(static_cast<const CairoImage&>(image), dst);
    }

    bool draw_bgra_premult_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                                  Rect dst, bool flip_h = false, bool high_quality = false) override
    {
        if (!pixels || w == 0 || h == 0 || dst.w <= 0.0f || dst.h <= 0.0f)
        {
            return false;
        }
        const int iw = static_cast<int>(w), ih = static_cast<int>(h);
        // pixels is already premultiplied BGRA in CAIRO_FORMAT_ARGB32 layout.
        // Stride may differ from w*4 (Cairo requires aligned rows), so we copy
        // into a thread-local aligned buffer when needed.
        const int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, iw);
        cairo_surface_t* surf;
        if (stride == iw * 4)
        {
            // Stride matches packed width — wrap directly, zero extra copy.
            surf = cairo_image_surface_create_for_data(const_cast<std::uint8_t*>(pixels),
                                                       CAIRO_FORMAT_ARGB32, iw, ih, stride);
        }
        else
        {
            static thread_local std::vector<unsigned char> buf;
            buf.resize(static_cast<std::size_t>(stride) * static_cast<std::size_t>(ih));
            for (int y = 0; y < ih; ++y)
            {
                std::memcpy(buf.data() + y * stride, pixels + static_cast<std::size_t>(y) * iw * 4,
                            static_cast<std::size_t>(iw) * 4);
            }
            surf = cairo_image_surface_create_for_data(buf.data(), CAIRO_FORMAT_ARGB32, iw, ih,
                                                       stride);
        }
        if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS)
        {
            cairo_surface_destroy(surf);
            return false;
        }
        cairo_save(cr_);
        // For flip_h: translate to the right edge and scale X by -1 so the
        // source surface is drawn mirrored. Cairo already uses a save/restore
        // block here so the transform is fully contained.
        if (flip_h)
        {
            cairo_translate(cr_, dst.x + dst.w, dst.y);
            cairo_scale(cr_, -(dst.w / iw), dst.h / ih);
        }
        else
        {
            cairo_translate(cr_, dst.x, dst.y);
            cairo_scale(cr_, dst.w / iw, dst.h / ih);
        }
        cairo_set_source_surface(cr_, surf, 0, 0);
        // BEST → cubic-quality resampling; GOOD → bilinear. Bilinear is
        // sufficient and substantially faster for ~30fps camera video; screen
        // share (text/UI edges, lower frame rate) is worth the extra cost.
        cairo_pattern_set_filter(cairo_get_source(cr_),
                                 high_quality ? CAIRO_FILTER_BEST : CAIRO_FILTER_GOOD);
        cairo_paint(cr_);
        cairo_restore(cr_);
        cairo_surface_destroy(surf);
        return true;
    }

    bool draw_rgba_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                          Rect dst) override
    {
        if (!pixels || w == 0 || h == 0 || dst.w <= 0.0f || dst.h <= 0.0f)
        {
            return false;
        }
        const int iw = static_cast<int>(w), ih = static_cast<int>(h);
        // Cairo's native pixel format is premultiplied BGRA (CAIRO_FORMAT_ARGB32).
        // Convert straight RGBA → premultiplied BGRA into a temporary buffer.
        const int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, iw);
        // Reuse a thread-local buffer to avoid per-frame heap allocation
        // (GTK4 drawing always runs on the main thread).
        static thread_local std::vector<unsigned char> buf;
        buf.resize(static_cast<std::size_t>(stride) * static_cast<std::size_t>(ih));
        // Video frames are always fully opaque (a=255). In that case
        // premultiplication is an identity (r*255/255 = r), so skip the
        // multiply/divide and just pack the channels directly. The resulting
        // inner loop is a simple bit-pack that the compiler can auto-vectorize.
        const bool opaque = (pixels[3] == 255);
        for (int y = 0; y < ih; ++y)
        {
            const std::uint8_t* src_row = pixels + y * iw * 4;
            auto* dst_row = reinterpret_cast<std::uint32_t*>(buf.data() + y * stride);
            if (opaque)
            {
                for (int x = 0; x < iw; ++x)
                {
                    const unsigned r = src_row[x * 4 + 0];
                    const unsigned g = src_row[x * 4 + 1];
                    const unsigned b = src_row[x * 4 + 2];
                    dst_row[x] = (255u << 24) | (r << 16) | (g << 8) | b;
                }
            }
            else
            {
                for (int x = 0; x < iw; ++x)
                {
                    const unsigned r = src_row[x * 4 + 0];
                    const unsigned g = src_row[x * 4 + 1];
                    const unsigned b = src_row[x * 4 + 2];
                    const unsigned a = src_row[x * 4 + 3];
                    dst_row[x] = (a << 24) | (((r * a + 127) / 255) << 16) |
                                 (((g * a + 127) / 255) << 8) | ((b * a + 127) / 255);
                }
            }
        }
        // Wrap the converted buffer in a non-owning surface (zero additional copy).
        cairo_surface_t* surf =
            cairo_image_surface_create_for_data(buf.data(), CAIRO_FORMAT_ARGB32, iw, ih, stride);
        if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS)
        {
            cairo_surface_destroy(surf);
            return false;
        }
        cairo_save(cr_);
        const double sx = dst.w / iw;
        const double sy = dst.h / ih;
        cairo_translate(cr_, dst.x, dst.y);
        cairo_scale(cr_, sx, sy);
        cairo_set_source_surface(cr_, surf, 0, 0);
        // CAIRO_FILTER_GOOD (bilinear) is sufficient for live video and
        // substantially faster than CAIRO_FILTER_BEST (cubic).
        cairo_pattern_set_filter(cairo_get_source(cr_), CAIRO_FILTER_GOOD);
        cairo_paint(cr_);
        cairo_restore(cr_);
        cairo_surface_destroy(surf);
        return true;
    }

    void draw_image_subregion(const Image& image, Rect src, Rect dst) override
    {
        const auto& ci = static_cast<const CairoImage&>(image);
        // A zero src dimension (corrupt/garbled decoded image) would make
        // sx/sy non-finite; cairo_scale(NaN) then poisons the context for
        // the rest of the frame. Skip the draw instead.
        if (src.w <= 0.0f || src.h <= 0.0f || dst.w <= 0.0f || dst.h <= 0.0f)
        {
            return;
        }
        cairo_save(cr_);
        cairo_rectangle(cr_, dst.x, dst.y, dst.w, dst.h);
        cairo_clip(cr_);
        double sx = dst.w / src.w;
        double sy = dst.h / src.h;
        cairo_translate(cr_, dst.x, dst.y);
        cairo_scale(cr_, sx, sy);
        cairo_translate(cr_, -src.x, -src.y);
        cairo_set_source_surface(cr_, ci.surface(), 0, 0);
        // CAIRO_FILTER_BEST → cubic-quality resampling, matching the D2D
        // backend's HIGH_QUALITY_CUBIC. Default (GOOD) is bilinear.
        cairo_pattern_set_filter(cairo_get_source(cr_), CAIRO_FILTER_BEST);
        cairo_paint(cr_);
        cairo_restore(cr_);
    }

    void draw_circle_image(const Image& image, Point centre, float diameter) override
    {
        const auto& ci = static_cast<const CairoImage&>(image);
        cairo_save(cr_);
        cairo_arc(cr_, centre.x, centre.y, diameter * 0.5f, 0.0, 2.0 * M_PI);
        cairo_clip(cr_);
        Rect dst{centre.x - diameter * 0.5f, centre.y - diameter * 0.5f, diameter, diameter};
        blit(ci, dst);
        cairo_restore(cr_);
    }

    void draw_initials_circle_(std::string_view name, Point centre, float diameter, Color bg,
                               Color fg, AvatarText text) override
    {
        set_source(bg);
        cairo_arc(cr_, centre.x, centre.y, diameter * 0.5f, 0.0, 2.0 * M_PI);
        cairo_fill(cr_);

        // Build a one-shot Pango layout for the initials. Per-frame cost
        // is small (≤ a handful of avatars on screen) and saves us from
        // caching across resizes.
        std::string s = initials_upper(name, text);
        PangoLayout* lay = pango_cairo_create_layout(cr_);
        PangoFontDescription* d = pango_font_description_new();
        pango_font_description_set_weight(d, PANGO_WEIGHT_SEMIBOLD);
        // Pango font sizes use PANGO_SCALE units, with absolute set via
        // set_absolute_size taking device units * PANGO_SCALE.
        pango_font_description_set_absolute_size(d,
                                                 diameter * kAvatarInitialsFontRatio * PANGO_SCALE);
        pango_layout_set_font_description(lay, d);
        pango_font_description_free(d);
        pango_layout_set_text(lay, s.c_str(), static_cast<int>(s.size()));
        pango_layout_set_alignment(lay, PANGO_ALIGN_CENTER);

        int w_px = 0, h_px = 0;
        pango_layout_get_pixel_size(lay, &w_px, &h_px);
        double tx = centre.x - w_px * 0.5;
        double ty = centre.y - h_px * 0.5;
        cairo_move_to(cr_, tx, ty);
        set_source(fg);
        pango_cairo_show_layout(cr_, lay);
        g_object_unref(lay);
    }

    void draw_text(const TextLayout& layout, Point origin, Color c) override
    {
        const auto& pl = static_cast<const PangoTextLayout&>(layout);
        set_source(c);
        cairo_move_to(cr_, origin.x, origin.y);
        pango_cairo_show_layout(cr_, pl.raw());
    }

    void push_clip_rect(Rect r) override
    {
        cairo_save(cr_);
        cairo_rectangle(cr_, r.x, r.y, r.w, r.h);
        cairo_clip(cr_);
    }

    void push_clip_rounded_rect(Rect r, float radius) override
    {
        cairo_save(cr_);
        rounded_path(r, radius);
        cairo_clip(cr_);
    }

    void pop_clip() override
    {
        cairo_restore(cr_);
    }

    // Cairo has no native "global alpha" state (unlike Qt's setOpacity or
    // CoreGraphics' CGContextSetAlpha) — the standard idiom is to redirect
    // drawing into an offscreen group, then composite that group onto the
    // destination at the desired alpha. Nesting composes correctly: an
    // inner group's alpha-composited content becomes part of what the
    // outer group later composites at ITS alpha, with no manual
    // multiplication needed on our side.
    void push_opacity(float alpha) override
    {
        opacity_stack_.push_back(std::clamp(alpha, 0.0f, 1.0f));
        cairo_push_group(cr_);
    }

    void pop_opacity() override
    {
        const float a = opacity_stack_.empty() ? 1.0f : opacity_stack_.back();
        if (!opacity_stack_.empty())
        {
            opacity_stack_.pop_back();
        }
        cairo_pop_group_to_source(cr_);
        cairo_paint_with_alpha(cr_, a);
    }

    // Bounding rect of the current accumulated clip. Cairo tracks this
    // natively (unlike D2D, which needs a hand-rolled stack — see
    // canvas_d2d.cpp), so this is a direct query. Used by note_image() in
    // host_gtk.cpp to clip an animated image's reported rect against the
    // viewport before deciding whether/where to place its overlay widget.
    Rect clip_rect() const override
    {
        double x1, y1, x2, y2;
        cairo_clip_extents(cr_, &x1, &y1, &x2, &y2);
        return {static_cast<float>(x1), static_cast<float>(y1), static_cast<float>(x2 - x1),
                static_cast<float>(y2 - y1)};
    }

    float scale_factor() const override
    {
        // GTK draws into a recording surface of device scale 1 and scales it
        // afterwards, so the widget's scale is passed in.
        cairo_surface_t* target = cairo_get_target(cr_);
        if (!target)
        {
            return widget_scale;
        }
        double sx = 1.0, sy = 1.0;
        cairo_surface_get_device_scale(target, &sx, &sy);
        return std::max(widget_scale, static_cast<float>(sx));
    }

    float widget_scale = 1.0f;

    // Rects something later paints over (see Host::note_image).
    struct Watched
    {
        Rect rect;
        bool* covered;
    };
    std::vector<Watched> watched;

private:
    // Parallel to the number of outstanding push_opacity() calls — see
    // push_opacity()/pop_opacity().
    std::vector<float> opacity_stack_;

    void set_source(Color c)
    {
        cairo_set_source_rgba(cr_, c.r / 255.0, c.g / 255.0, c.b / 255.0, c.a / 255.0);
    }

    void note_paint(Rect r)
    {
        if (watched.empty())
        {
            return;
        }
        const Rect clip = clip_rect();
        const float left = std::max(r.x, clip.x);
        const float top = std::max(r.y, clip.y);
        const float right = std::min(r.x + r.w, clip.x + clip.w);
        const float bottom = std::min(r.y + r.h, clip.y + clip.h);
        for (auto& w : watched)
        {
            if (left < std::min(right, w.rect.x + w.rect.w) &&
                top < std::min(bottom, w.rect.y + w.rect.h) && w.rect.x < right &&
                w.rect.y < bottom && std::max(left, w.rect.x) < right &&
                std::max(top, w.rect.y) < bottom)
            {
                *w.covered = true;
            }
        }
    }

    void rounded_path(Rect r, float radius)
    {
        // Clamp radius to half the smaller side so we don't overlap arcs.
        float rr = std::min(radius, std::min(r.w, r.h) * 0.5f);
        float x = r.x, y = r.y, w = r.w, h = r.h;
        cairo_new_sub_path(cr_);
        cairo_arc(cr_, x + w - rr, y + rr, rr, -M_PI_2, 0);
        cairo_arc(cr_, x + w - rr, y + h - rr, rr, 0, M_PI_2);
        cairo_arc(cr_, x + rr, y + h - rr, rr, M_PI_2, M_PI);
        cairo_arc(cr_, x + rr, y + rr, rr, M_PI, 3 * M_PI_2);
        cairo_close_path(cr_);
    }

    void blit(const CairoImage& image, Rect dst)
    {
        // Guard against a zero-dimension decoded image / dst: a non-finite
        // scale poisons the cairo context for the whole frame.
        if (image.width() <= 0 || image.height() <= 0 || dst.w <= 0.0f || dst.h <= 0.0f)
        {
            return;
        }
        // Resample once per (image, on-screen size) via CairoImage's own LRU
        // (scaled_surface_for, CAIRO_FILTER_BEST/cubic) instead of redoing a
        // cubic resample on every call — an animated avatar/sticker redraws
        // the same cell size every ~16ms tick, so this turns N resamples into
        // 1 + (N-1) cheap 1:1 blits. Mirrors QtImage::scaled_for's tradeoff in
        // canvas_qpainter.cpp; profiled at ~87% of CPU in libpixman before.
        note_paint(dst);
        // Copies are sized in device pixels.
        const float k = scale_factor();
        const int target_w = std::max(1, static_cast<int>(std::lround(dst.w * k)));
        const int target_h = std::max(1, static_cast<int>(std::lround(dst.h * k)));
        // Only a downscale is resampled into a copy. A draw at or above the
        // source size is painted from the source under a scale matrix: a copy
        // at the zoomed size grows without bound (gigabytes at high zoom).
        if (image.one_shot || static_cast<double>(target_w) * target_h >=
                                  static_cast<double>(image.width()) * image.height())
        {
            cairo_save(cr_);
            cairo_translate(cr_, dst.x, dst.y);
            cairo_scale(cr_, dst.w / image.width(), dst.h / image.height());
            cairo_set_source_surface(cr_, image.source_surface(), 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr_),
                                     image.one_shot ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD);
            cairo_paint(cr_);
            cairo_restore(cr_);
            return;
        }
        cairo_surface_t* scaled = image.scaled_surface_for(target_w, target_h);

        cairo_save(cr_);
        cairo_translate(cr_, dst.x, dst.y);
        cairo_scale(cr_, dst.w / target_w, dst.h / target_h);
        cairo_set_source_surface(cr_, scaled, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr_), CAIRO_FILTER_GOOD);
        cairo_paint(cr_);
        cairo_restore(cr_);
    }

    cairo_t* cr_;
};

std::unique_ptr<Canvas> make_canvas(cairo_t* cr, float scale)
{
    auto canvas = std::make_unique<CairoCanvas>(cr);
    canvas->widget_scale = scale;
    return canvas;
}

void watch_rect(Canvas& canvas, Rect rect, bool* covered)
{
    static_cast<CairoCanvas&>(canvas).watched.push_back({rect, covered});
}

void paint_unwatched(Canvas& canvas, bool* covered, const std::function<void(Canvas&)>& paint)
{
    auto& watched = static_cast<CairoCanvas&>(canvas).watched;
    std::vector<CairoCanvas::Watched> paused;
    std::erase_if(watched,
                  [&](const CairoCanvas::Watched& w)
                  {
                      if (w.covered != covered)
                      {
                          return false;
                      }
                      paused.push_back(w);
                      return true;
                  });
    paint(canvas);
    watched.insert(watched.end(), paused.begin(), paused.end());
}

// ─────────────────────────────────────────────────────────────────────────
//  CairoPangoFactory — tk::CanvasFactory
// ─────────────────────────────────────────────────────────────────────────

// Offscreen render target backing CairoPangoFactory::create_offscreen() —
// used by tk::pill.h's render_pill_bitmap() so the composer can rasterize a
// mention pill via the same Canvas API used on-screen.
class CairoOffscreenSurface : public CanvasFactory::OffscreenSurface
{
public:
    CairoOffscreenSurface(cairo_surface_t* surface, cairo_t* cr, std::unique_ptr<Canvas> canvas)
        : surface_(surface), cr_(cr), canvas_(std::move(canvas))
    {
    }
    ~CairoOffscreenSurface() override
    {
        if (cr_)
        {
            cairo_destroy(cr_);
        }
        if (surface_)
        {
            cairo_surface_destroy(surface_);
        }
    }
    CairoOffscreenSurface(const CairoOffscreenSurface&) = delete;
    CairoOffscreenSurface& operator=(const CairoOffscreenSurface&) = delete;

    Canvas& canvas() override
    {
        return *canvas_;
    }

    std::unique_ptr<Image> finish() override
    {
        cairo_destroy(cr_);
        cr_ = nullptr;
        cairo_surface_t* s = surface_; // CairoImage takes ownership below
        surface_ = nullptr;
        return std::make_unique<CairoImage>(s);
    }

    bool finish_bgra(std::vector<std::uint8_t>& out, std::uint32_t& w, std::uint32_t& h) override
    {
        cairo_destroy(cr_);
        cr_ = nullptr;
        cairo_surface_flush(surface_);
        // CAIRO_FORMAT_ARGB32 is premultiplied B, G, R, A in memory on a little-endian host.
        const int iw = cairo_image_surface_get_width(surface_);
        const int ih = cairo_image_surface_get_height(surface_);
        const int stride = cairo_image_surface_get_stride(surface_);
        const unsigned char* data = cairo_image_surface_get_data(surface_);
        if (!data || iw <= 0 || ih <= 0)
        {
            return false;
        }
        const std::size_t row = static_cast<std::size_t>(iw) * 4;
        out.resize(row * static_cast<std::size_t>(ih));
        for (int y = 0; y < ih; ++y)
        {
            std::memcpy(out.data() + static_cast<std::size_t>(y) * row,
                        data + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride), row);
        }
        w = static_cast<std::uint32_t>(iw);
        h = static_cast<std::uint32_t>(ih);
        return true;
    }

private:
    cairo_surface_t* surface_;
    cairo_t* cr_;
    std::unique_ptr<Canvas> canvas_;
};

class CairoPangoFactory : public CanvasFactory
{
public:
    CairoPangoFactory()
    {
        // pango_cairo_font_map_get_default() is a singleton, ref owned by Pango.
        PangoFontMap* fm = pango_cairo_font_map_get_default();
        ctx_ = pango_font_map_create_context(fm);
    }
    ~CairoPangoFactory() override
    {
        if (ctx_)
        {
            g_object_unref(ctx_);
        }
    }
    CairoPangoFactory(const CairoPangoFactory&) = delete;

    std::unique_ptr<Image> decode_image(std::span<const std::uint8_t> bytes) override
    {
        if (bytes.empty())
        {
            return nullptr;
        }
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_still(*this, bytes);
        }
        if (!tk::decode_size_allowed(bytes, /*animated=*/false))
        {
            return nullptr;
        }
        GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
        cap_pixbuf_loader(loader, tk::kMaxStillDecodePixels);
        GError* err = nullptr;
        if (!gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), &err))
        {
            if (err)
            {
                g_error_free(err);
            }
            g_object_unref(loader);
            return nullptr;
        }
        if (!gdk_pixbuf_loader_close(loader, &err))
        {
            if (err)
            {
                g_error_free(err);
            }
            g_object_unref(loader);
            return nullptr;
        }
        GdkPixbuf* pb = gdk_pixbuf_loader_get_pixbuf(loader);
        if (!pb)
        {
            g_object_unref(loader);
            return nullptr;
        }

        // The loader hands over the stored pixels: turn them as the EXIF
        // orientation says.
        GdkPixbuf* turned = gdk_pixbuf_apply_embedded_orientation(pb);
        cairo_surface_t* surface = pixbuf_to_image_surface(turned ? turned : pb);
        if (turned)
        {
            g_object_unref(turned);
        }
        g_object_unref(loader);
        if (!surface)
        {
            return nullptr;
        }
        return std::make_unique<CairoImage>(surface);
    }

    std::unique_ptr<Image> create_image_rgba(const std::uint8_t* pixels, int w, int h) override
    {
        return make_image_rgba(pixels, w, h);
    }

    std::unique_ptr<Image> scale_image(const Image& src, int max_w, int max_h) override
    {
        const auto& ci = static_cast<const CairoImage&>(src);
        int sw = src.width();
        int sh = src.height();
        if (sw <= 0 || sh <= 0 || (sw <= max_w && sh <= max_h))
        {
            return nullptr;
        }
        float scale = std::min(static_cast<float>(max_w) / sw, static_cast<float>(max_h) / sh);
        int tw = static_cast<int>(std::ceil(sw * scale));
        int th = static_cast<int>(std::ceil(sh * scale));

        cairo_surface_t* dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tw, th);
        if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS)
        {
            cairo_surface_destroy(dst);
            return nullptr;
        }
        cairo_t* cr = cairo_create(dst);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, ci.surface(), 0.0, 0.0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_mark_dirty(dst);
        return std::make_unique<CairoImage>(dst);
    }

    std::unique_ptr<AnimatedImage> decode_animated_image(std::span<const std::uint8_t> bytes,
                                                         int max_px) override
    {
        if (bytes.empty())
        {
            return nullptr;
        }
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_animated(*this, bytes, max_px);
        }
        if (!tk::decode_size_allowed(bytes, /*animated=*/true))
        {
            return nullptr;
        }

        GInputStream* stream = g_memory_input_stream_new_from_data(
            bytes.data(), static_cast<gssize>(bytes.size()), nullptr);

        GError* err = nullptr;
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        GdkPixbufAnimation* anim = gdk_pixbuf_animation_new_from_stream(stream, nullptr, &err);
        g_object_unref(stream);
        bool is_static = anim && gdk_pixbuf_animation_is_static_image(anim);
        G_GNUC_END_IGNORE_DEPRECATIONS

        if (!anim || err || is_static)
        {
            if (err)
            {
                g_error_free(err);
            }
            if (anim)
            {
                g_object_unref(anim);
            }
            return nullptr;
        }

        // Synthesise a GTimeVal timeline to step through frames deterministically
        // without depending on wallclock time. GTimeVal is deprecated in GLib 2.62+
        // but GdkPixbufAnimation still requires it — suppress the warnings.
        //
        // Loop detection: GdkPixbuf's GIF loader reuses a single composite
        // GdkPixbuf* and modifies it in place on each advance(). For a looping
        // GIF, advance() always returns TRUE (the frame changed), so we cannot
        // rely on its return value to detect the loop boundary. Instead we
        // snapshot the raw pixel bytes of frame 0 and compare against the
        // current pixbuf after each advance — when they match we have wrapped
        // back to the beginning.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        GTimeVal tv = {0, 0};
        GdkPixbufAnimationIter* iter = gdk_pixbuf_animation_get_iter(anim, &tv);

        std::vector<std::unique_ptr<Image>> frames;
        std::vector<int> delays;

        // Pixel snapshot of frame 0 for loop detection (empty until first frame).
        std::vector<guchar> frame0_pixels;
        gsize frame0_pixel_bytes = 0;
        std::vector<guchar> frame1_pixels;
        bool after_first = false; // the previous frame matched frame 0

        for (;;)
        {
            if (static_cast<int>(frames.size()) >= tk::kAnimDecodeMaxFrames)
            {
                break;
            }

            GdkPixbuf* pb = gdk_pixbuf_animation_iter_get_pixbuf(iter);
            if (!pb)
            {
                break;
            }

            // Snapshot frame 0 so we can detect when the animation loops back.
            const guchar* cur_pixels = gdk_pixbuf_read_pixels(pb);
            const int cur_rowstride = gdk_pixbuf_get_rowstride(pb);
            const int cur_h = gdk_pixbuf_get_height(pb);
            const gsize cur_bytes = static_cast<gsize>(cur_rowstride) * static_cast<gsize>(cur_h);

            if (frames.empty())
            {
                frame0_pixel_bytes = cur_bytes;
                frame0_pixels.assign(cur_pixels, cur_pixels + cur_bytes);
            }
            else
            {
                const bool is_first = cur_bytes == frame0_pixel_bytes &&
                                      std::memcmp(cur_pixels, frame0_pixels.data(), cur_bytes) == 0;
                const bool is_second =
                    cur_bytes == frame1_pixels.size() &&
                    std::memcmp(cur_pixels, frame1_pixels.data(), cur_bytes) == 0;
                // Wrapped only when frame 0 is followed by frame 1 again: an
                // animation may pass through its first pose midway.
                if (after_first && is_second)
                {
                    frames.pop_back(); // the repeated frame 0
                    delays.pop_back();
                    break;
                }
                after_first = is_first;
                if (frames.size() == 1)
                {
                    frame1_pixels.assign(cur_pixels, cur_pixels + cur_bytes);
                }
            }

            int delay =
                tk::normalize_frame_delay_ms(gdk_pixbuf_animation_iter_get_delay_time(iter));

            int w = gdk_pixbuf_get_width(pb);
            int h = gdk_pixbuf_get_height(pb);
            GdkPixbuf* scaled = pb;
            bool owned = false;
            if (w > max_px || h > max_px)
            {
                int nw, nh;
                if (w >= h)
                {
                    nw = max_px;
                    nh = std::max(1, h * max_px / w);
                }
                else
                {
                    nh = max_px;
                    nw = std::max(1, w * max_px / h);
                }
                scaled = gdk_pixbuf_scale_simple(pb, nw, nh, GDK_INTERP_BILINEAR);
                owned = true;
            }

            cairo_surface_t* surf = pixbuf_to_image_surface(scaled);
            if (owned)
            {
                g_object_unref(scaled);
            }
            if (surf)
            {
                frames.push_back(std::make_unique<CairoImage>(surf));
                delays.push_back(delay);
            }

            g_time_val_add(&tv, static_cast<glong>(delay) * 1000L);

            if (!gdk_pixbuf_animation_iter_advance(iter, &tv))
            {
                break; // animation ended (non-looping)
            }
        }
#pragma GCC diagnostic pop

        g_object_unref(iter);
        g_object_unref(anim);

        if (frames.size() < 2)
        {
            return nullptr;
        }
        return std::make_unique<AnimatedImage>(std::move(frames), std::move(delays));
    }

    // Cheap plain-string path (plain PangoLayout, no markup parse) for a
    // single is_plain() run. Only reached for !s.wrap (see build_rich_text),
    // so it stays one line; hard breaks are folded first (otherwise Pango's
    // single_paragraph_mode still renders a visible glyph for each).
    std::unique_ptr<TextLayout> build_plain_(std::string_view text_in, const TextStyle& s)
    {
        const std::string folded = fold_hard_breaks_utf8(text_in);

        PangoLayout* lay = pango_layout_new(ctx_);
        PangoFontDescription* d = desc_for(s.role, s.monospace);
        pango_layout_set_font_description(lay, d);
        pango_font_description_free(d);

        pango_layout_set_text(lay, folded.data(), static_cast<int>(folded.size()));

        PangoAlignment a = PANGO_ALIGN_LEFT;
        switch (s.halign)
        {
        case TextHAlign::Leading:
            a = PANGO_ALIGN_LEFT;
            break;
        case TextHAlign::Center:
            a = PANGO_ALIGN_CENTER;
            break;
        case TextHAlign::Trailing:
            a = PANGO_ALIGN_RIGHT;
            break;
        }
        pango_layout_set_alignment(lay, a);

        // Pango only ellipsizes within a set width; leave the width in place
        // for trim == Ellipsis (room names/previews), else clear it so "no
        // wrap" doesn't wrap.
        if (s.max_width > 0 && s.trim == TextTrim::Ellipsis)
        {
            pango_layout_set_width(lay, static_cast<int>(s.max_width * PANGO_SCALE));
        }
        else
        {
            pango_layout_set_width(lay, -1);
        }
        if (s.max_height > 0)
        {
            pango_layout_set_height(lay, static_cast<int>(s.max_height * PANGO_SCALE));
        }

        pango_layout_set_wrap(lay, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_ellipsize(lay, s.trim == TextTrim::Ellipsis ? PANGO_ELLIPSIZE_END
                                                                     : PANGO_ELLIPSIZE_NONE);
        pango_layout_set_single_paragraph_mode(lay, TRUE);

        return std::make_unique<PangoTextLayout>(lay);
    }

    std::unique_ptr<TextLayout> build_rich_text(std::span<const TextSpan> spans,
                                                const TextStyle& s) override
    {
        // A single unformatted, single-line run == a plain label: take the
        // cheap plain-PangoLayout path (this is what build_text's !wrap
        // branch did before the merge) instead of building + parsing markup.
        // Wrapped text keeps the markup path (parity with Qt6).
        if (spans.size() == 1 && is_plain(spans[0]) && !s.wrap)
        {
            return build_plain_(spans[0].text, s);
        }

        // Emoji-run point size: BigEmoji for an emoji-only body (the
        // build_text shim routes those here), else InlineEmoji; then the
        // shared tweak knob, then GTK's stock-rendering compensation (1.0 —
        // see canvas_cairo.h). Parallel to the Qt6 backend's build_rich_text.
        const FontRole emoji_role =
            (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineEmoji;
        const int emoji_pt =
            std::max(static_cast<int>(font_role_pt(emoji_role, gtk_system_font().pt) *
                                          kEmojiSizeAdjust * kGtkEmojiStockComp +
                                      0.5),
                     6);

        // Custom-emoticon (MSC2545, TextSpan::is_image) box size: BigEmoji
        // for an emoji-only body, else InlineCustomEmoji — independent of
        // emoji_pt above, which only sizes native is_emoji_run glyph runs
        // (still InlineEmoji, a deliberate same-as-body no-op). No stock-
        // rendering compensation here: kGtkEmojiStockComp corrects for
        // color-emoji-font rendering quirks, not an arbitrary bitmap image.
        const FontRole custom_emoji_role =
            (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineCustomEmoji;
        const int custom_emoji_pt =
            std::max(font_role_pt(custom_emoji_role, gtk_system_font().pt), 6);

        // Ascent/descent of this layout's own role — needed to size a pill
        // span's reserved box to exactly what tk::measure_pill() computes,
        // and to give it the *same real ascent/descent split* as the
        // surrounding paragraph (PangoAttrShape's logical_rect supports this
        // directly, unlike Qt's QTextObjectInterface, which only reports one
        // size) so a pill never grows this line taller than plain text next
        // to it would. Computed once since every span here shares one role.
        const tk::LineMetrics role_lm = tk::role_line_metrics(*this, s.role);
        const float role_ascent = role_lm.ascent;
        const float role_descent = role_lm.descent;

        std::string markup;
        markup.reserve(256);
        std::vector<PangoRichTextLayout::UrlRange> url_ranges;
        // Byte ranges (into the plain, markup-tags-stripped text Pango
        // actually indexes attributes against — same offset space
        // byte_offset already tracks below) of each is_image span's U+FFFC
        // carrier code unit. See MessageListView::substitute_image_
        // placeholders: PangoAttrShape reserves this range's box without
        // Pango ever laying out/rendering a fallback glyph for it, unlike
        // the previous placeholder-glyph approach.
        std::vector<std::pair<int, int>> image_ranges;
        // Same idea, but for mention pills: each has its own width (driven
        // by its label), unlike the shared square box every plain
        // custom-emoticon uses via image_ranges above.
        struct PillRange
        {
            int start, end;
            float width;
        };
        std::vector<PillRange> pill_ranges;
        int byte_offset = 0;
        for (const auto& sp : spans)
        {
            if (sp.is_image)
            {
                const int start = byte_offset;
                const int end = byte_offset + static_cast<int>(sp.text.size());
                if (sp.pill_kind != PillKind::Generic)
                {
                    tk::PillSpec pspec;
                    pspec.text = sp.image_alt;
                    pspec.kind = sp.pill_kind;
                    pspec.reserve_leading_visual = pill_reserves_leading_visual(sp.pill_kind);
                    pspec.text_role = s.role;
                    const tk::PillMetrics m =
                        tk::measure_pill(*this, pspec, role_ascent, role_descent);
                    pill_ranges.push_back({start, end, m.width});
                    if (!sp.url.empty())
                    {
                        // Side-channel hit-testing, same as any other link —
                        // no markup wrapping needed since the shape attribute
                        // makes this character invisible regardless of any
                        // <span> styling.
                        url_ranges.push_back({start, end, sp.url});
                    }
                }
                else
                {
                    image_ranges.emplace_back(start, end);
                }
                markup += pango_escape(sp.text);
                byte_offset = end;
                continue;
            }
            std::string t = pango_escape(sp.text);
            if (sp.has_color)
            {
                static const char* kHex = "0123456789ABCDEF";
                std::string col = "#";
                for (std::uint8_t v : {sp.color.r, sp.color.g, sp.color.b})
                {
                    col += kHex[v >> 4];
                    col += kHex[v & 0x0F];
                }
                t = "<span foreground=\"" + col + "\">" + t + "</span>";
            }
            if (sp.code)
            {
                const std::string_view mono = font_mono_family();
                if (mono.empty())
                {
                    t = "<tt>" + t + "</tt>";
                }
                else
                {
                    gchar* fam =
                        g_markup_escape_text(mono.data(), static_cast<gssize>(mono.size()));
                    t = "<span font_family=\"" + std::string(fam) + "\">" + t + "</span>";
                    g_free(fam);
                }
            }
            if (sp.strikethrough)
            {
                t = "<s>" + t + "</s>";
            }
            if (sp.italic)
            {
                t = "<i>" + t + "</i>";
            }
            if (sp.bold)
            {
                t = "<b>" + t + "</b>";
            }
            if (sp.semibold)
            {
                t = "<span weight=\"600\">" + t + "</span>";
            }
            if (!sp.url.empty())
            {
                // Mention pills keep their hit-test range but render without the
                // link underline/colour (the accent colour comes from has_color
                // and the pill background is drawn by the view).
                if (!sp.is_mention)
                {
                    t = "<span underline=\"single\" foreground=\"" + g_link_color + "\">" + t +
                        "</span>";
                }
                url_ranges.push_back(
                    {byte_offset, byte_offset + static_cast<int>(sp.text.size()), sp.url});
            }
            if (sp.is_emoji_run)
            {
                t = "<span size=\"" + std::to_string(emoji_pt * PANGO_SCALE) + "\">" + t +
                    "</span>";
            }
            markup += t;
            byte_offset += static_cast<int>(sp.text.size());
        }
        PangoLayout* lay = pango_layout_new(ctx_);
        PangoFontDescription* d = desc_for(s.role, s.monospace);
        pango_layout_set_font_description(lay, d);
        pango_font_description_free(d);
        pango_layout_set_markup(lay, markup.c_str(), static_cast<int>(markup.size()));
        if (!image_ranges.empty() || !pill_ranges.empty())
        {
            // Extend (not replace) the attribute list pango_set_markup just
            // built from the <span> tags above, so bold/italic/colour runs
            // elsewhere in the same layout are unaffected.
            PangoAttrList* existing = pango_layout_get_attributes(lay);
            PangoAttrList* attrs =
                existing ? pango_attr_list_copy(existing) : pango_attr_list_new();
            const int box = custom_emoji_pt * PANGO_SCALE;
            // Ink/logical rects are relative to the baseline; a negative y
            // of the full box height sits the shape entirely above it, the
            // same way a typical glyph's ink sits mostly above the baseline.
            PangoRectangle rect{0, -box, box, box};
            for (const auto& r : image_ranges)
            {
                PangoAttribute* shape = pango_attr_shape_new(&rect, &rect);
                shape->start_index = static_cast<guint>(r.first);
                shape->end_index = static_cast<guint>(r.second);
                pango_attr_list_insert(attrs, shape); // takes ownership
            }
            // Pills: unlike the emoji box above, split the logical rect's
            // y/height into the paragraph's *real* ascent/descent (not
            // "the whole box is ascent") — this is what keeps a pill from
            // growing the line's reported height beyond plain text next to
            // it, since Pango computes a line's ascent/descent as the max
            // across every shape/glyph run sharing it.
            const int pill_ascent_px = static_cast<int>(role_ascent * PANGO_SCALE);
            const int pill_h_px = static_cast<int>((role_ascent + role_descent) * PANGO_SCALE);
            for (const auto& r : pill_ranges)
            {
                const int w_px = static_cast<int>(r.width * PANGO_SCALE);
                PangoRectangle prect{0, -pill_ascent_px, w_px, pill_h_px};
                PangoAttribute* shape = pango_attr_shape_new(&prect, &prect);
                shape->start_index = static_cast<guint>(r.start);
                shape->end_index = static_cast<guint>(r.end);
                pango_attr_list_insert(attrs, shape); // takes ownership
            }
            pango_layout_set_attributes(lay, attrs);
            pango_attr_list_unref(attrs);
        }
        if (s.max_width > 0)
        {
            pango_layout_set_width(lay, static_cast<int>(s.max_width * PANGO_SCALE));
        }
        else
        {
            pango_layout_set_width(lay, -1);
        }
        pango_layout_set_wrap(lay, PANGO_WRAP_WORD_CHAR);
        if (!s.wrap && s.trim != TextTrim::Ellipsis)
        {
            // See build_text's identical fix — Pango only ellipsizes within
            // a set width, so clearing it here for the no-wrap+ellipsis case
            // (room-list previews) silently disabled truncation entirely.
            pango_layout_set_width(lay, -1);
        }
        // Mirrors build_text's ellipsize handling above — this was missing
        // here entirely, so a single-line, ellipsis-trimmed rich-text style
        // (e.g. the room-list preview) never truncated at all.
        pango_layout_set_ellipsize(lay, s.trim == TextTrim::Ellipsis ? PANGO_ELLIPSIZE_END
                                                                     : PANGO_ELLIPSIZE_NONE);
        pango_layout_set_single_paragraph_mode(lay, !s.wrap || s.trim == TextTrim::Ellipsis);

        std::unique_ptr<PangoTextLayout> out;
        if (!url_ranges.empty())
        {
            out = std::make_unique<PangoRichTextLayout>(lay, std::move(url_ranges));
        }
        else
        {
            out = std::make_unique<PangoTextLayout>(lay);
        }

        if (!s.wrap)
        {
            // Base-role single-line metrics, independent of the emoji runs
            // above — so measure().h / ascent() report one line even when an
            // upsized emoji makes the actual Pango line box taller.
            PangoFontDescription* nd = desc_for(s.role, s.monospace);
            PangoFontMetrics* fm = pango_context_get_metrics(ctx_, nd, nullptr);
            const float asc = static_cast<float>(pango_font_metrics_get_ascent(fm)) / PANGO_SCALE;
            const float desc = static_cast<float>(pango_font_metrics_get_descent(fm)) / PANGO_SCALE;
            pango_font_metrics_unref(fm);
            pango_font_description_free(nd);
            out->clamp_to_single_line(asc + desc, asc);
        }
        return out;
    }

    bool can_render_emoji(std::string_view glyph) override
    {
        PangoLayout* lay = pango_layout_new(ctx_);
        PangoFontDescription* d = desc_for(FontRole::EmojiPickerCell);
        pango_layout_set_font_description(lay, d);
        pango_font_description_free(d);
        pango_layout_set_text(lay, glyph.data(), static_cast<int>(glyph.size()));

        // No installed font has a codepoint → an unknown-glyph box.
        bool ok = pango_layout_get_unknown_glyphs_count(lay) == 0;
        // A sequence the font doesn't know falls apart into several visible
        // glyphs; zero-width ones (a shaped-away VS16/ZWJ) don't count.
        int visible = 0;
        PangoLayoutIter* it = pango_layout_get_iter(lay);
        do
        {
            PangoLayoutRun* run = pango_layout_iter_get_run_readonly(it);
            if (!run)
            {
                continue;
            }
            for (int i = 0; i < run->glyphs->num_glyphs; ++i)
            {
                if (run->glyphs->glyphs[i].geometry.width > 0)
                {
                    ++visible;
                }
            }
        } while (pango_layout_iter_next_run(it));
        pango_layout_iter_free(it);
        g_object_unref(lay);
        return ok && visible == 1;
    }

private:
    PangoContext* ctx_ = nullptr;

    static std::string pango_escape(std::string_view s)
    {
        std::string out;
        out.reserve(s.size());
        for (unsigned char c : s)
        {
            switch (c)
            {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\'':
                out += "&apos;";
                break;
            default:
                // Drop C0 control bytes (except \t \n \r). An embedded
                // NUL would terminate markup.c_str() and silently
                // truncate the whole layout; other control bytes can
                // corrupt Pango markup parsing.
                // Replaced, not dropped: link, pill and emoticon ranges are
                // byte offsets into the original text.
                const bool control = c < 0x20 && c != '\t' && c != '\n' && c != '\r';
                out += control ? ' ' : static_cast<char>(c);
            }
        }
        return out;
    }

    // Convert any GdkPixbuf (RGB or RGBA, 8-bit) to a 32-bit ARGB cairo
    // image surface with premultiplied alpha. We don't take the
    // gdk_cairo_surface_create_from_pixbuf shortcut: that lives in GTK 3's
    // gdk-pixbuf rather than gdk4 proper, and reimplementing the
    // conversion here keeps the toolkit free of legacy headers.
    static cairo_surface_t* pixbuf_to_image_surface(GdkPixbuf* pb)
    {
        int w = gdk_pixbuf_get_width(pb);
        int h = gdk_pixbuf_get_height(pb);
        int channels = gdk_pixbuf_get_n_channels(pb);
        int in_stride = gdk_pixbuf_get_rowstride(pb);
        const guchar* pixels = gdk_pixbuf_read_pixels(pb);

        cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        {
            cairo_surface_destroy(surface);
            return nullptr;
        }
        cairo_surface_flush(surface);
        unsigned char* dst = cairo_image_surface_get_data(surface);
        int out_stride = cairo_image_surface_get_stride(surface);

        for (int y = 0; y < h; ++y)
        {
            const guchar* src_row = pixels + y * in_stride;
            unsigned char* dst_row = dst + y * out_stride;
            for (int x = 0; x < w; ++x)
            {
                guchar r = src_row[x * channels + 0];
                guchar g = src_row[x * channels + 1];
                guchar b = src_row[x * channels + 2];
                guchar a = channels == 4 ? src_row[x * channels + 3] : 255;
                // ARGB32 in cairo is *premultiplied*, native byte order:
                //   little-endian → B, G, R, A in memory.
                unsigned r_p = (r * a + 127) / 255;
                unsigned g_p = (g * a + 127) / 255;
                unsigned b_p = (b * a + 127) / 255;
                dst_row[x * 4 + 0] = static_cast<unsigned char>(b_p);
                dst_row[x * 4 + 1] = static_cast<unsigned char>(g_p);
                dst_row[x * 4 + 2] = static_cast<unsigned char>(r_p);
                dst_row[x * 4 + 3] = a;
            }
        }
        cairo_surface_mark_dirty(surface);
        return surface;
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
        cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
        if (!surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        {
            if (surface)
            {
                cairo_surface_destroy(surface);
            }
            return nullptr;
        }
        // Logical-unit drawing on this surface then maps to its pw×ph
        // pixel buffer at full device density — the same role Qt's
        // QImage::setDevicePixelRatio and CG's CTM scale play in the other
        // two backends' create_offscreen().
        cairo_surface_set_device_scale(surface, scale_factor, scale_factor);
        cairo_t* cr = cairo_create(surface);
        auto canvas = make_canvas(cr);
        return std::make_unique<CairoOffscreenSurface>(surface, cr, std::move(canvas));
    }
};

std::unique_ptr<CanvasFactory> make_factory()
{
    return std::make_unique<CairoPangoFactory>();
}

std::unique_ptr<Image> make_image_rgba(const std::uint8_t* pixels, int w, int h)
{
    if (!pixels || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
    {
        cairo_surface_destroy(surface);
        return nullptr;
    }
    cairo_surface_flush(surface);
    unsigned char* dst = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    for (int y = 0; y < h; ++y)
    {
        const std::uint8_t* src_row = pixels + static_cast<std::size_t>(y) * w * 4;
        unsigned char* dst_row = dst + y * stride;
        for (int x = 0; x < w; ++x)
        {
            unsigned r = src_row[x * 4 + 0];
            unsigned g = src_row[x * 4 + 1];
            unsigned b = src_row[x * 4 + 2];
            unsigned a = src_row[x * 4 + 3];
            // Premultiply + swizzle RGBA (straight) -> BGRA (premultiplied).
            dst_row[x * 4 + 0] = static_cast<unsigned char>((b * a + 127) / 255);
            dst_row[x * 4 + 1] = static_cast<unsigned char>((g * a + 127) / 255);
            dst_row[x * 4 + 2] = static_cast<unsigned char>((r * a + 127) / 255);
            dst_row[x * 4 + 3] = static_cast<unsigned char>(a);
        }
    }
    cairo_surface_mark_dirty(surface);
    return std::make_unique<CairoImage>(surface);
}

std::unique_ptr<Image> make_image(cairo_surface_t* surface)
{
    if (!surface)
    {
        return nullptr;
    }
    cairo_surface_reference(surface); // CairoImage releases in its dtor
    return std::make_unique<CairoImage>(surface);
}

std::unique_ptr<Image> make_video_frame(cairo_surface_t* surface)
{
    auto image = make_image(surface);
    if (auto* cairo_image = static_cast<CairoImage*>(image.get()))
    {
        cairo_image->one_shot = true;
    }
    return image;
}

NativeImageHandle to_native_image(const Image& img)
{
    return static_cast<const CairoImage&>(img).surface();
}

void set_link_color(Color c)
{
    static const char* kHex = "0123456789ABCDEF";
    std::string col = "#";
    for (std::uint8_t v : {c.r, c.g, c.b})
    {
        col += kHex[v >> 4];
        col += kHex[v & 0x0F];
    }
    g_link_color = std::move(col);
}

void cap_pixbuf_loader(GdkPixbufLoader* loader, std::uint64_t max_pixels, int max_w, int max_h)
{
    struct Bounds
    {
        std::uint64_t pixels;
        int w;
        int h;
    };
    g_signal_connect_data(
        loader, "size-prepared",
        G_CALLBACK(+[](GdkPixbufLoader* l, int w, int h, gpointer data)
                   {
                       const Bounds& b = *static_cast<Bounds*>(data);
                       if (w <= 0 || h <= 0)
                       {
                           return;
                       }
                       double s = 1.0;
                       if (b.w > 0 && b.h > 0)
                       {
                           s = std::min({s, double(b.w) / w, double(b.h) / h});
                       }
                       const double px = double(w) * double(h);
                       if (px * s * s > double(b.pixels))
                       {
                           s = std::sqrt(double(b.pixels) / px);
                       }
                       if (s < 1.0)
                       {
                           gdk_pixbuf_loader_set_size(l, std::max(1, int(w * s)),
                                                      std::max(1, int(h * s)));
                       }
                   }),
        new Bounds{max_pixels, max_w, max_h},
        +[](gpointer data, GClosure*)
        {
            delete static_cast<Bounds*>(data);
        },
        GConnectFlags(0));
}

} // namespace tk::cairo_pango
