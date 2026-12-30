#pragma once

// Cairo + Pango + GdkPixbuf implementation of tk::Canvas, tk::Image,
// tk::TextLayout, tk::CanvasFactory. Bind one Canvas to an externally
// owned cairo_t for each GtkDrawingArea::draw / GtkSnapshot frame; the
// factory is application-lifetime.

#include "canvas.h"

#include <functional>

typedef struct _cairo cairo_t;
// Forward-declared at global scope (matching cairo_t above) so it binds to
// the same type as <cairo.h>'s own `typedef struct _cairo_surface
// cairo_surface_t;` once that header is included — an elaborated-type-
// specifier used only inside the tk::cairo_pango namespace below, before
// <cairo.h> has been seen, would otherwise implicitly declare a distinct,
// wrongly-scoped `tk::cairo_pango::_cairo_surface` tag instead.
typedef struct _cairo_surface cairo_surface_t;

typedef struct _GdkPixbufLoader GdkPixbufLoader;

namespace tk::cairo_pango
{

// GTK4's colour-emoji stock-rendering compensation. Cairo/Pango scales Noto
// Color Emoji's CBDT bitmap by `pixelSize / strike_ppem`, keeping the glyph's
// authored ~1.17x em overshoot — so no correction is needed here (1.0). The
// Qt6 backend's kQtEmojiStockComp bumps its emoji to match this. Kept as a
// named constant so the emoji-run size math is parallel across both backends
// and the shared tk::kEmojiSizeAdjust knob resizes both together.
inline constexpr double kGtkEmojiStockComp = 1.0;

// Wrap a borrowed cairo_t for one paint pass. Caller owns the context.
// `scale` is the widget's scale factor, which the draw context does not carry.
std::unique_ptr<Canvas> make_canvas(cairo_t* cr, float scale = 1.0f);

// Sets *covered when a later fill or image on this canvas overlaps `rect`.
void watch_rect(Canvas& canvas, Rect rect, bool* covered);

// Stops reporting to `covered`, for as long as `paint` runs.
void paint_unwatched(Canvas& canvas, bool* covered, const std::function<void(Canvas&)>& paint);

// Build a factory using the default PangoCairoFontMap singleton. Image
// decode goes through GdkPixbufLoader.
std::unique_ptr<CanvasFactory> make_factory();

// Colour for plain hyperlink runs in rich text (links are also underlined).
// Baked into a layout when it is built, so call before the views rebuild
// their text on a theme change.
void set_link_color(Color c);

// Wrap an already-decoded ARGB32 image surface as a tk::Image. The
// wrapper takes ownership of the surface (a refcounted cairo_surface_t)
// and releases it on destruction. Use this when integration code has
// decoded image bytes once and wants to hand the result to the shared
// views without re-decoding on every paint.
std::unique_ptr<Image> make_image(struct _cairo_surface* surface);

// Copy straight RGBA8 pixels (stride = w * 4) into a premultiplied-ARGB32
// tk::Image. Worker-thread safe; used by the shared JPEG XL decode glue
// (app/jxl_decode.h).
// make_image() for a frame that is drawn once: painted bilinear, with no
// cached scaled copy.
std::unique_ptr<Image> make_video_frame(struct _cairo_surface* surface);
std::unique_ptr<Image> make_image_rgba(const std::uint8_t* rgba, int w, int h);

// The reverse of make_image() — extract the underlying native bitmap from
// a tk::Image so it can be embedded into a platform-native rich-text
// control (e.g. a GtkPicture anchored via gtk_text_view_add_child_at_anchor
// for an inline composer emoticon pill). Every backend exposes the same
// name, tk::<backend>::to_native_image, returning its own
// concretely-typed NativeImageHandle — host_gtk.cpp is the only caller,
// and only ever compiles this one backend's header. Borrowed — caller
// does not own the returned surface.
using NativeImageHandle = cairo_surface_t*;
NativeImageHandle to_native_image(const Image& img);

// Keeps what a loader for untrusted bytes renders within max_w x max_h (0 = no
// bound) and max_pixels. gdk-pixbuf only saves memory this way for vector
// images; oversized raster files must be refused first, with
// tk::decode_size_allowed. Connect before the first write.
void cap_pixbuf_loader(GdkPixbufLoader* loader, std::uint64_t max_pixels, int max_w = 0,
                       int max_h = 0);

} // namespace tk::cairo_pango
