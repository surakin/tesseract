#include "host_gtk.h"
#include "anim_image_cache.h"
#include "i18n.h"
#include "canvas_cairo.h"
#include "emoji_support.h"
#include "device_listing.h"
#include "platform/linux/gst_device_listing.h"
#include "platform/linux/kio_fuse.h"
#include "gtk_accessible.h"
#include "emoji_segmentation.h"
#include "pill.h"
#include "pixmap_cache.h"
#include "tk/image_sniff.h"

#include <gio/gio.h>
#include <gtk/gtk.h>
#if defined(TESSERACT_WAYLAND_POINTER_LOCK) && defined(GDK_WINDOWING_WAYLAND)
#define TESSERACT_GTK_WAYLAND_LOCK 1
#include <gdk/wayland/gdkwayland.h>
#include "platform/linux/wayland_pointer_lock.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>
#include <cstring>
#include <functional>
#include <optional>
#include <thread>
#include <utility>

namespace tk::gtk4
{

// ─────────────────────────────────────────────────────────────────────────
//  Popup occlusion for native text controls
// ─────────────────────────────────────────────────────────────────────────
//
// Opacity 0 hides a native control from the screen but not from GTK's
// picking, so a canvas popup painted over it (an emoji picker overlapping
// the composer) would otherwise lose every click, hover and wheel event in
// the overlap to the control — a sibling of the drawing area inside the
// GtkOverlay, so the drawing area's controllers (and with them Host's popup
// routing) never see them. GtkWidget's contains() can't help: picking
// tries a widget's children before consulting its contains().
//
// Instead the Host stacks an invisible, targetable "shield" overlay child at
// the open popup's rect, above every native control, carrying the drawing
// area's own pointer controllers — GTK's real stacking order then matches
// what the canvas paints. The popup's own native controls (a picker's search
// field) are restacked above the shield. See Host::refresh_popup_shield_ and
// NativeTextField::set_occlusion_query.

class GtkOcclusionClient;

struct GtkOcclusionRegistry
{
    std::vector<GtkOcclusionClient*> clients;
    // Set when a control registers or gets its query, so the Host restacks
    // even though the popup itself didn't change.
    bool dirty = false;
};

class GtkOcclusionClient
{
public:
    explicit GtkOcclusionClient(std::weak_ptr<GtkOcclusionRegistry> registry)
        : registry_(std::move(registry))
    {
        if (auto r = registry_.lock())
        {
            r->clients.push_back(this);
            r->dirty = true;
        }
    }
    virtual ~GtkOcclusionClient()
    {
        if (auto r = registry_.lock())
        {
            std::erase(r->clients, this);
        }
    }
    GtkOcclusionClient(const GtkOcclusionClient&) = delete;
    GtkOcclusionClient& operator=(const GtkOcclusionClient&) = delete;

    // While a popup is open: moves this control's overlay child to the top
    // of `overlay`'s stacking order when the control belongs to that popup
    // (its query reports no popup over it), keeping it above the shield.
    void raise_if_popup_owned(GtkWidget* overlay)
    {
        GtkWidget* w = occlusion_widget_();
        if (!w || !occlusion_query_ || occlusion_query_())
        {
            return;
        }
        gtk_widget_insert_before(w, overlay, nullptr);
    }

protected:
    void set_occlusion_query_(std::function<std::optional<Rect>()> fn)
    {
        occlusion_query_ = std::move(fn);
        if (auto r = registry_.lock())
        {
            r->dirty = true;
        }
    }
    // The control's own GtkOverlay child.
    virtual GtkWidget* occlusion_widget_() const = 0;

private:
    std::weak_ptr<GtkOcclusionRegistry> registry_;
    std::function<std::optional<Rect>()> occlusion_query_;
};

// GTK theme body size in pt (gtk-font-name) — mirrors gtk_system_font() in
// canvas_cairo.cpp so native controls match FontRole rendering.
static int gtk_theme_base_pt()
{
    int base_pt = 11;
    if (GtkSettings* settings = gtk_settings_get_default())
    {
        gchar* font_name = nullptr;
        g_object_get(settings, "gtk-font-name", &font_name, nullptr);
        if (font_name)
        {
            if (PangoFontDescription* d = pango_font_description_from_string(font_name))
            {
                const int sz = pango_font_description_get_size(d);
                if (sz > 0)
                {
                    base_pt = std::max(sz / PANGO_SCALE, 8);
                }
                pango_font_description_free(d);
            }
            g_free(font_name);
        }
    }
    return base_pt;
}

// Replaces (creating on first use) a per-instance display-wide CSS provider
// scoped by `css_class` so `role`'s size, family and weight reach one native
// control. A bare selector would hit every control; gtk_widget_get_style_context
// (per-widget scoping) is deprecated in GTK4.
static void apply_role_font_css(GtkCssProvider*& provider, const std::string& css_class,
                                FontRole role)
{
    std::string rule = "." + css_class +
                       " { font-size: " + std::to_string(font_role_pt(role, gtk_theme_base_pt())) +
                       "pt;";
    const std::string_view family = font_role_family(role);
    if (!family.empty())
    {
        gchar* esc = g_strescape(std::string(family).c_str(), nullptr);
        rule += " font-family: \"" + std::string(esc) + "\";";
        g_free(esc);
    }
    rule += font_role_is_semibold(role) ? " font-weight: 600; }" : " font-weight: 400; }";
    if (!provider)
    {
        provider = gtk_css_provider_new();
        if (GdkDisplay* dpy = gdk_display_get_default())
        {
            gtk_style_context_add_provider_for_display(dpy, GTK_STYLE_PROVIDER(provider),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        }
    }
    gtk_css_provider_load_from_string(provider, rule.c_str());
}

static void release_role_font_css(GtkCssProvider*& provider)
{
    if (!provider)
    {
        return;
    }
    if (GdkDisplay* dpy = gdk_display_get_default())
    {
        gtk_style_context_remove_provider_for_display(dpy, GTK_STYLE_PROVIDER(provider));
    }
    g_object_unref(provider);
    provider = nullptr;
}

// ─────────────────────────────────────────────────────────────────────────
//  GtkNativeTextField — GtkEntry-backed NativeTextField overlay
// ─────────────────────────────────────────────────────────────────────────
//
// One per Host::make_text_field(). The GtkEntry is added as a GtkOverlay
// overlay child; we position it inside the overlay via margins + a fixed
// size request, since GtkOverlay positions children with halign/valign
// + margin rather than (x, y).

// Drops the handlers carrying `data` on `widget` and on its event controllers.
void disconnect_widget_handlers(GtkWidget* widget, gpointer data)
{
    g_signal_handlers_disconnect_by_data(widget, data);
    GListModel* controllers = gtk_widget_observe_controllers(widget);
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i)
    {
        auto* controller = static_cast<GObject*>(g_list_model_get_item(controllers, i));
        g_signal_handlers_disconnect_by_data(controller, data);
        g_object_unref(controller);
    }
    g_object_unref(controllers);
}

class GtkNativeTextField : public NativeTextField, public GtkOcclusionClient
{
public:
    // `canvas` is the drawing-area surface widget to hand GTK focus back to
    // when this field's focus is explicitly cleared (set_focused(false)) —
    // may be null for callers that don't care (focus then simply stays put).
    GtkNativeTextField(GtkWidget* overlay, GtkWidget* canvas,
                       std::weak_ptr<GtkOcclusionRegistry> occlusion)
        : GtkOcclusionClient(std::move(occlusion)), overlay_(overlay), canvas_(canvas),
          entry_(gtk_entry_new())
    {
        gtk_widget_set_halign(entry_, GTK_ALIGN_START);
        gtk_widget_set_valign(entry_, GTK_ALIGN_START);
        // The overlay needs to know not to centre this child; this is
        // the default for added overlays in GTK4.
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay_), entry_);

        // Canvas-drawn-text spike (see NativeTextField::rendered_image()'s
        // doc comment in host.h): a GtkOverlay's main child always paints
        // *below* every overlay child, structurally, with no way to flip
        // that — so unlike Qt's WA_DontShowOnScreen (which can suppress a
        // widget's own on-screen paint while leaving it otherwise live),
        // GTK4 has no equivalent "mapped but excluded from compositing"
        // widget state. Opacity 0 is the standard idiomatic "stays fully
        // allocated/focusable/IME-capable, just invisible" GTK4 mechanism
        // (does not affect input — GTK4 hit-testing ignores opacity).
        // refresh_image() below flips it to fully opaque only for the
        // duration of each (synchronous) capture call — see that function's
        // comment for why a *fresh* render, not a cached one, is required.
        gtk_widget_set_opacity(entry_, 0.0);

        // Every field in the app is a single-line input. The default-theme
        // GtkEntry is much taller than the slot the cross-platform layout
        // allocates (the same slot Qt's QLineEdit fills exactly), so default to
        // the compact style (min-height:0 + tight padding) for all of them.
        set_compact(true);

        changed_id_ = g_signal_connect(entry_, "changed",
                                       G_CALLBACK(&GtkNativeTextField::on_changed_cb), this);
        g_signal_connect(entry_, "notify::cursor-position",
                         G_CALLBACK(&GtkNativeTextField::refresh_image_cb), this);
        g_signal_connect(entry_, "notify::selection-bound",
                         G_CALLBACK(&GtkNativeTextField::refresh_image_cb), this);
        // Composing text (IME, dead keys) changes no buffer.
        g_signal_connect(entry_, "preedit-changed",
                         G_CALLBACK(+[](GtkText*, const char*, gpointer p)
                                    {
                                        static_cast<GtkNativeTextField*>(p)->request_capture();
                                    }),
                         this);
        activate_id_ = g_signal_connect(entry_, "activate",
                                        G_CALLBACK(&GtkNativeTextField::on_activate_cb), this);

        // Intercept Up / Down / Escape for a popup the field drives (the
        // Ctrl+K quick switcher). Capture phase so it wins over the entry's
        // default caret handling.
        GtkEventController* key = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
        g_signal_connect(key, "key-pressed", G_CALLBACK(&GtkNativeTextField::on_key_pressed_cb),
                         this);
        gtk_widget_add_controller(entry_, key);

        GtkEventController* focus = gtk_event_controller_focus_new();
        g_signal_connect(focus, "enter", G_CALLBACK(&GtkNativeTextField::on_focus_enter_cb), this);
        g_signal_connect(focus, "leave", G_CALLBACK(&GtkNativeTextField::on_focus_leave_cb), this);
        gtk_widget_add_controller(entry_, focus);

        // Observe every press, even one that doesn't change focus (the
        // entry was already focused) — capture phase so it fires
        // regardless of whether the entry's own click handling claims the
        // sequence. Never claimed here, so normal caret-placement behavior
        // is unaffected. See NativeTextField::set_on_pointer_down's doc
        // comment for why this is needed (dismissing a register_popup()'d
        // popup on a click into an already-focused field).
        GtkGesture* click = gtk_gesture_click_new();
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
        g_signal_connect(click, "pressed", G_CALLBACK(&GtkNativeTextField::on_pointer_down_cb),
                         this);
        gtk_widget_add_controller(entry_, GTK_EVENT_CONTROLLER(click));
    }

    ~GtkNativeTextField() override
    {
        if (blink_timer_id_)
        {
            g_source_remove(blink_timer_id_);
        }
        if (capture_source_id_)
        {
            g_source_remove(capture_source_id_);
        }
        if (!entry_)
        {
            return;
        }
        // Also the focus, key and click controllers: removing a focused
        // widget reports focus-leave after this object is gone.
        disconnect_widget_handlers(entry_, this);
        release_role_font_css(font_css_);
        gtk_overlay_remove_overlay(GTK_OVERLAY(overlay_), entry_);
    }

    void set_font_role(FontRole role) override
    {
        if (!entry_)
        {
            return;
        }
        if (font_css_class_.empty())
        {
            font_css_class_ = "tesseract-native-textfield-" +
                              std::to_string(reinterpret_cast<std::uintptr_t>(this));
            gtk_widget_add_css_class(entry_, font_css_class_.c_str());
        }
        apply_role_font_css(font_css_, font_css_class_, role);
        refresh_image();
    }

    void set_rect(Rect r) override
    {
        if (!entry_)
        {
            return;
        }
        // Size the entry to the slot the cross-platform layout allocated —
        // exactly like the Qt QLineEdit does — rather than to the entry's
        // measured natural height. GTK's gtk_widget_measure() can report a
        // stale/inflated minimum here (it lagged the entry's old allocation,
        // e.g. 145px for a 13px-font single-line entry), and the old code fed
        // that bogus value into the size request, leaving the field far taller
        // than its slot. The compact CSS (min-height:0 on the entry + its inner
        // text node) keeps the entry's real minimum small enough that the slot
        // height is honoured.
        gtk_widget_set_margin_start(entry_, static_cast<int>(std::floor(r.x)));
        gtk_widget_set_margin_top(entry_, static_cast<int>(std::floor(r.y)));
        gtk_widget_set_size_request(entry_, static_cast<int>(std::round(r.w)),
                                    static_cast<int>(std::round(r.h)));
        // Applied rect, in the same units as `r` — see rendered_image_rect().
        // gtk_widget_set_size_request() only sets a hint; GTK doesn't
        // actually re-measure/re-allocate entry_ until its next layout
        // pass (driven by the frame clock, not synchronous with this
        // call), so gtk_widget_get_width()/get_height() can still read the
        // *previous* allocation for a call or two after a resize. Track
        // the rect we just requested ourselves and size the capture
        // surface from it (see refresh_image()) instead of trusting GTK's
        // allocation to already be current — otherwise the old, stale-
        // sized capture gets drawn stretched into the new, correctly-sized
        // rect.
        applied_rect_ = r;
        refresh_image();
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
    void forward_pointer_down(Point /*world*/) override
    {
        // GDK4's GdkEvent is opaque/immutable with no public constructors —
        // GTK4 removed the GTK3-era synthetic-event pattern entirely, so
        // there's no supported way to inject a synthetic click at a precise
        // position the way Qt's QApplication::sendEvent does. Grabbing focus
        // is the pragmatic subset: click-to-focus works, click-to-position-
        // caret and drag-select do not (caret lands wherever GtkEntry's own
        // state already has it). Follow-up work if this spike proceeds.
        if (entry_)
        {
            gtk_widget_grab_focus(entry_);
        }
    }

    void set_text(std::string text) override
    {
        if (!entry_)
        {
            return;
        }
        g_signal_handler_block(entry_, changed_id_);
        gtk_editable_set_text(GTK_EDITABLE(entry_), text.c_str());
        g_signal_handler_unblock(entry_, changed_id_);
        // "changed" was blocked above, so request_capture() (wired to it)
        // never ran — without this, set_text() callers would see the old
        // cached bitmap until some later, unrelated event triggered capture.
        request_capture();
    }

    std::string text() const override
    {
        if (!entry_)
        {
            return {};
        }
        return gtk_editable_get_text(GTK_EDITABLE(entry_));
    }

    void set_placeholder(std::string text) override
    {
        if (!entry_)
        {
            return;
        }
        gtk_entry_set_placeholder_text(GTK_ENTRY(entry_), text.c_str());
    }

    void set_focused(bool focused) override
    {
        if (!entry_)
        {
            return;
        }
        if (focused)
        {
            gtk_widget_grab_focus(entry_);
        }
        else if (canvas_)
        {
            // Yield focus back to the canvas surface rather than leaving it
            // on this entry — matches the bidirectional behaviour callers
            // (e.g. Host::request_focus() handing focus to a canvas widget)
            // expect from set_focused(false).
            gtk_widget_grab_focus(canvas_);
        }
    }

    void set_visible(bool visible) override
    {
        if (!entry_)
        {
            return;
        }
        gtk_widget_set_visible(entry_, visible);
    }

    void set_enabled(bool enabled) override
    {
        if (!entry_)
        {
            return;
        }
        gtk_widget_set_sensitive(entry_, enabled);
    }
    void set_password(bool password) override
    {
        if (!entry_)
        {
            return;
        }
        gtk_entry_set_visibility(GTK_ENTRY(entry_), password ? FALSE : TRUE);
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
    void set_occlusion_query(std::function<std::optional<Rect>()> fn) override
    {
        set_occlusion_query_(std::move(fn));
    }
    void set_compact(bool compact) override
    {
        if (!entry_)
        {
            return;
        }
        // Register the compact CSS class once for the whole display.
        static bool css_installed = false;
        if (compact && !css_installed)
        {
            css_installed = true;
            GtkCssProvider* css = gtk_css_provider_new();
            // Reset min-height + padding on BOTH the entry node and its inner
            // GtkText node: a chunky theme can put the tall min-height on the
            // inner `text` node, which `entry { min-height:0 }` alone does not
            // reach (this left the field ~100px tall even with compact applied).
            gtk_css_provider_load_from_string(css, "entry.tesseract-compact {"
                                                   "  min-height: 0;"
                                                   "  padding: 4px 8px;"
                                                   "}"
                                                   "entry.tesseract-compact > text {"
                                                   "  min-height: 0;"
                                                   "  margin: 0;"
                                                   "  padding: 0;"
                                                   "}");
            gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                                       GTK_STYLE_PROVIDER(css),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            g_object_unref(css);
        }
        if (compact)
        {
            gtk_widget_add_css_class(entry_, "tesseract-compact");
        }
        else
        {
            gtk_widget_remove_css_class(entry_, "tesseract-compact");
        }
    }

protected:
    GtkWidget* occlusion_widget_() const override
    {
        return entry_;
    }

private:
    static void on_changed_cb(GtkEditable*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        self->request_capture();
        if (self->on_changed_)
        {
            self->on_changed_(self->text());
        }
    }
    static void refresh_image_cb(GObject*, GParamSpec*, gpointer p)
    {
        static_cast<GtkNativeTextField*>(p)->request_capture();
    }
    static gboolean on_blink_tick_cb(gpointer p)
    {
        static_cast<GtkNativeTextField*>(p)->refresh_image();
        return G_SOURCE_CONTINUE;
    }
    // Coalesces "changed"/"notify::cursor-position"/"notify::selection-
    // bound" into a single refresh_image() per main-loop iteration instead
    // of one independent full gtk_widget_snapshot_child() capture per
    // signal — a single keystroke commonly fires 2+ of these. g_idle_add
    // runs once the current call stack unwinds back to the main loop,
    // after every signal for this iteration has already fired synchronously
    // (GTK dispatches signal emission synchronously, same as Qt), so this
    // reliably collapses them to one refresh_image() call. Doesn't replace
    // refresh_image()'s own rendering_/refresh_pending_ reentrancy guard
    // (still needed for the documented case of GTK re-firing a property-
    // notify signal *from inside* gtk_widget_snapshot_child() itself) —
    // this just means that guard rarely has anything to defer in the common
    // case, since captures no longer happen mid-signal-storm.
    void request_capture()
    {
        if (capture_scheduled_ || !entry_)
        {
            return;
        }
        capture_scheduled_ = true;
        capture_source_id_ = g_idle_add(&GtkNativeTextField::on_capture_idle_cb, this);
    }
    static gboolean on_capture_idle_cb(gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        self->capture_source_id_ = 0;
        self->capture_scheduled_ = false;
        self->refresh_image();
        return G_SOURCE_REMOVE;
    }
    static void on_activate_cb(GtkEntry*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        if (self->on_submit_)
        {
            self->on_submit_();
        }
    }
    static gboolean on_key_pressed_cb(GtkEventControllerKey*, guint keyval, guint /*keycode*/,
                                      GdkModifierType /*state*/, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        if (!self->popup_nav_)
        {
            return FALSE;
        }
        NavKey nk{};
        bool is_nav = true;
        if (keyval == GDK_KEY_Up)
        {
            nk = NavKey::Up;
        }
        else if (keyval == GDK_KEY_Down)
        {
            nk = NavKey::Down;
        }
        else if (keyval == GDK_KEY_Escape)
        {
            nk = NavKey::Escape;
        }
        else if (keyval == GDK_KEY_Tab)
        {
            nk = NavKey::Tab;
        }
        else if (keyval == GDK_KEY_ISO_Left_Tab)
        {
            nk = NavKey::ShiftTab;
        }
        else
        {
            is_nav = false;
        }
        if (is_nav && self->popup_nav_(nk))
        {
            return TRUE;
        }
        return FALSE;
    }

    static void on_focus_enter_cb(GtkEventControllerFocus*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        self->refresh_image();
        // Cursor-blink re-render: nothing else tells us when GtkEntry's own
        // blink cycle flips the caret, since entry_ never actually paints to
        // screen (opacity 0) for us to observe. Runs only while focused.
        // Hardcodes a ~530ms half-cycle rather than reading
        // GtkSettings:gtk-cursor-blink-time, matching the Qt backend's
        // fallback constant.
        if (!self->blink_timer_id_)
        {
            self->blink_timer_id_ = g_timeout_add(530, &GtkNativeTextField::on_blink_tick_cb, self);
        }
        if (self->on_focus_changed_)
        {
            self->on_focus_changed_(true);
        }
    }
    static void on_focus_leave_cb(GtkEventControllerFocus*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        if (self->blink_timer_id_)
        {
            g_source_remove(self->blink_timer_id_);
            self->blink_timer_id_ = 0;
        }
        self->refresh_image();
        if (self->on_focus_changed_)
        {
            self->on_focus_changed_(false);
        }
    }
    static void on_pointer_down_cb(GtkGestureClick*, gint /*n_press*/, gdouble /*x*/, gdouble /*y*/,
                                   gpointer p)
    {
        auto* self = static_cast<GtkNativeTextField*>(p);
        if (self->on_pointer_down_)
        {
            self->on_pointer_down_();
        }
    }

    // Renders entry_ into a fresh cached_image_ and notifies
    // on_repaint_needed_.
    //
    // Uses gtk_widget_snapshot_child() rather than a GtkWidgetPaintable:
    // GtkWidgetPaintable's gdk_paintable_snapshot() replays a *cached*
    // render_node that GTK only (re)computes during its own ambient
    // frame-clock PAINT pass — there's no public API to force that pass to
    // run synchronously, so the cache is frequently stale (confirmed on
    // real hardware: it came back blank every time, since our own paint
    // never gets driven by that ambient pass at all). gtk_widget_snapshot_child()
    // is a genuinely fresh, synchronous build of the render node — the
    // exact same private machinery GTK's ambient pass would use, just
    // reachable through public API — so it works here the same way a plain
    // "draw right now" call does on the other three platforms.
    //
    // gtk_widget_create_render_node() wraps the content in an opacity node
    // based on entry_'s *current* opacity, so building the snapshot while
    // entry_ sits at its resting opacity of 0 would produce a blank node
    // just the same. Flip to fully opaque immediately before the snapshot
    // and back immediately after — the whole sequence is synchronous (no
    // GTK main-loop iteration runs in between), so the compositor never
    // gets a chance to actually draw the real window at the temporarily
    // full value, and there's no visible flash (mirrors the same
    // opacity-flip-around-a-synchronous-capture pattern used on macOS's
    // NSView.alphaValue).
    // Reentrancy guard: GTK can emit further signals (e.g. a
    // "notify::cursor-position" from a focus-driven state change)
    // synchronously *during* gtk_widget_snapshot_child(), which are wired
    // to call refresh_image() again — recursing into GTK's own snapshot
    // machinery while it's already mid-call crashes deep inside libgtk.
    // Mirrors the same reentrancy guard already used on Qt's
    // QWidget::render(). Unlike Qt's guard, a reentrant call here can't
    // simply be dropped: the state that triggered it (e.g. the cursor
    // actually moving) is real and distinct from what the outer call is
    // about to capture, so silently discarding it left keystrokes visibly
    // un-rendered until some later, unrelated event (the blink timer)
    // happened to trigger a fresh capture. Defer instead — remember that a
    // refresh was requested, and run one more, non-reentrant capture
    // immediately after the outer one finishes.
    void refresh_image()
    {
        if (!entry_)
        {
            return;
        }
        if (rendering_)
        {
            refresh_pending_ = true;
            return;
        }
        GtkWidget* parent = gtk_widget_get_parent(entry_);
        if (!parent)
        {
            return;
        }
        // Size the capture surface from the rect we last told the caller
        // we'd applied, not GTK's own gtk_widget_get_width()/get_height()
        // — those only update on GTK's next layout pass (async, not
        // synchronous with set_rect()'s size request), so reading them
        // right after a resize can still return the *previous* size,
        // producing a capture that then gets drawn stretched into the new
        // rect.
        // Rasterize at the display's actual device-pixel density — without
        // this, the capture is always 1 device-pixel-per-logical-unit
        // regardless of scale, visibly blurrier than surrounding canvas
        // content on any HiDPI display.
        const int scale = std::max(1, gtk_widget_get_scale_factor(entry_));
        int w = static_cast<int>(std::round(applied_rect_.w)) * scale;
        int h = static_cast<int>(std::round(applied_rect_.h)) * scale;
        if (w <= 0 || h <= 0)
        {
            return;
        }
        // gtk_widget_snapshot_child() wraps the child's own render_node in a
        // transform reflecting entry_'s position *within parent* (it's
        // designed to be called by parent's own snapshot vfunc, where the
        // snapshot's origin is already at parent's top-left) — since our
        // snapshot starts at identity, the resulting node is offset by
        // entry_'s allocation within parent, not (0, 0). Compute that offset
        // and cancel it out on the Cairo context so the captured content
        // lands at the origin of our w×h surface.
        graphene_rect_t bounds;
        if (!gtk_widget_compute_bounds(entry_, parent, &bounds))
        {
            return;
        }
        rendering_ = true;
        gtk_widget_set_opacity(entry_, 1.0);
        GtkSnapshot* snap = gtk_snapshot_new();
        gtk_widget_snapshot_child(parent, entry_, snap);
        GskRenderNode* node = gtk_snapshot_free_to_node(snap);
        gtk_widget_set_opacity(entry_, 0.0);
        rendering_ = false;
        if (!node)
        {
            if (std::exchange(refresh_pending_, false))
            {
                refresh_image();
            }
            return;
        }
        cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_surface_set_device_scale(surf, scale, scale);
        cairo_t* cr = cairo_create(surf);
        cairo_translate(cr, -bounds.origin.x, -bounds.origin.y);
        gsk_render_node_draw(node, cr);
        cairo_destroy(cr);
        gsk_render_node_unref(node);
        // device_scale was only needed above, to make gsk_render_node_draw's
        // internal GTK rendering land at the right density on this w×h
        // (already device-pixel-sized) buffer. CairoImage/scaled_surface_for
        // (canvas_cairo.cpp) — the generic path every decoded image (avatars,
        // stickers) goes through to reach the screen — always treats a
        // surface's raw pixel dimensions as its whole size and never expects
        // non-1 device_scale metadata; cairo_set_source_surface() honors it
        // when compositing, so leaving it set here silently shrinks this
        // capture by another 1/scale on top of scaled_surface_for's own
        // resize, compounding to 1/scale² (visually: this widget's content
        // renders tiny, anchored at the pattern's origin) every time it's
        // painted. Reset it once the capture itself is done — the pixels
        // stay exactly as rendered, only the now-unwanted scale hint clears.
        cairo_surface_set_device_scale(surf, 1.0, 1.0);
        cached_image_ = tk::cairo_pango::make_image(surf); // takes ownership
        if (on_repaint_needed_)
        {
            on_repaint_needed_(applied_rect_);
        }
        if (std::exchange(refresh_pending_, false))
        {
            refresh_image();
        }
    }

    // Force an unconditional recapture at the display's current scale
    // factor — see tk::NativeTextField::invalidate_for_scale_change()'s
    // doc comment in host.h.
    void invalidate_for_scale_change() override
    {
        refresh_image();
    }

    GtkWidget* overlay_;
    GtkWidget* canvas_ = nullptr;
    GtkWidget* entry_ = nullptr;
    GtkCssProvider* font_css_ = nullptr;
    std::string font_css_class_; // unique per instance; see set_font_role
    guint blink_timer_id_ = 0;
    gulong changed_id_ = 0;
    gulong activate_id_ = 0;
    bool rendering_ = false;
    bool refresh_pending_ = false;
    // Guards request_capture()'s pending g_idle_add — see its doc comment.
    bool capture_scheduled_ = false;
    // The g_idle_add source behind capture_scheduled_, so the destructor can
    // cancel it: an idle callback left queued would run on a freed widget.
    guint capture_source_id_ = 0;
    // Rect actually applied to entry_ by the last set_rect() call — see
    // rendered_image_rect(). Same units as set_rect()'s `r`.
    Rect applied_rect_{};
    std::unique_ptr<tk::Image> cached_image_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<bool(NavKey)> popup_nav_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
};

// ─────────────────────────────────────────────────────────────────────────
//  GtkNativeTextArea — GtkTextView in a GtkScrolledWindow overlay
// ─────────────────────────────────────────────────────────────────────────
//
// Multi-line compose-bar variant. Enter submits (without Shift); Shift+
// Enter inserts a newline. natural_height() asks Pango for the natural
// height of the TextView; on_height_changed fires whenever the buffer's
// changed signal produces a height delta.

namespace
{

// Loads a GFile into a payload (size/empty guards, content-type sniff).
// Blocks on I/O and is safe on a worker thread. Returns nullopt when the
// file is unreadable, empty or over kMaxDroppedFileBytes.
std::optional<tk::FileDropPayload> read_gfile_payload(GFile* file)
{
    if (!file)
    {
        return std::nullopt;
    }
    GFileInfo* info =
        g_file_query_info(file,
                          G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_STANDARD_NAME
                                                         "," G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                          G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    if (!info)
    {
        return std::nullopt;
    }
    const goffset sz = g_file_info_get_size(info);
    if (sz <= 0 || std::cmp_greater(sz, kMaxDroppedFileBytes))
    {
        g_object_unref(info);
        return std::nullopt;
    }
    GBytes* gb = g_file_load_bytes(file, nullptr, nullptr, nullptr);
    if (!gb)
    {
        g_object_unref(info);
        return std::nullopt;
    }
    gsize len = 0;
    gconstpointer data = g_bytes_get_data(gb, &len);
    if (!data || len == 0)
    {
        g_bytes_unref(gb);
        g_object_unref(info);
        return std::nullopt;
    }

    const char* declared = g_file_info_get_content_type(info);
    gchar* guessed = g_content_type_guess(g_file_info_get_name(info),
                                          static_cast<const guchar*>(data), len, nullptr);
    const char* content_type = declared ? declared : guessed;
    gchar* mime_c = content_type ? g_content_type_get_mime_type(content_type) : nullptr;
    std::string mime = mime_c ? mime_c : "application/octet-stream";

    std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(data),
                                    static_cast<const std::uint8_t*>(data) + len);

    char* basename = g_file_get_basename(file);
    std::string filename = basename ? basename : "";
    if (basename)
    {
        g_free(basename);
    }

    if (mime_c)
    {
        g_free(mime_c);
    }
    if (guessed)
    {
        g_free(guessed);
    }
    g_bytes_unref(gb);
    g_object_unref(info);

    return tk::FileDropPayload{std::move(bytes), std::move(mime), std::move(filename)};
}

struct RemoteFileLoad
{
    std::optional<tk::FileDropPayload> payload;
    bool kio_fuse_missing = false;
};

// Reads a non-native GFile (sftp://, smb://, ...) on a worker thread, then
// delivers the outcome on the main loop. A remote URI kio-fuse can serve
// is read through its FUSE mount; otherwise (or on failure) GIO/GVfs is
// asked directly. `done` is skipped if `alive` expired meanwhile.
// Handler plus liveness token handed to the async clipboard file-list read.
struct PendingImagePaste
{
    std::function<void(std::vector<std::uint8_t>, std::string)> handler;
    std::weak_ptr<bool> alive;
};

struct PendingFilePaste
{
    std::function<void(std::vector<tk::FileDropPayload>)> handler;
    std::weak_ptr<bool> alive;
};

void load_remote_gfile_async(GFile* file, std::weak_ptr<bool> alive,
                             std::function<void(RemoteFileLoad)> done)
{
    char* uri_c = g_file_get_uri(file);
    std::string uri = uri_c ? uri_c : "";
    g_free(uri_c);
    GFile* held = G_FILE(g_object_ref(file));
    std::thread(
        [held, uri = std::move(uri), alive = std::move(alive), done = std::move(done)]() mutable
        {
            RemoteFileLoad out;
            if (tesseract::kio_fuse::is_remote_uri(uri))
            {
                const auto r = tesseract::kio_fuse::mount_url(uri);
                if (r.status == tesseract::kio_fuse::Status::Ok)
                {
                    GFile* local = g_file_new_for_path(r.path.c_str());
                    out.payload = read_gfile_payload(local);
                    g_object_unref(local);
                }
                else if (r.status == tesseract::kio_fuse::Status::Unavailable)
                {
                    out.kio_fuse_missing = true;
                }
            }
            if (!out.payload)
            {
                out.payload = read_gfile_payload(held);
            }
            g_object_unref(held);

            auto* task = new std::function<void()>(
                [alive = std::move(alive), done = std::move(done), out = std::move(out)]() mutable
                {
                    if (alive.lock())
                    {
                        done(std::move(out));
                    }
                });
            g_idle_add(
                [](gpointer p) -> gboolean
                {
                    std::unique_ptr<std::function<void()>> fn(
                        static_cast<std::function<void()>*>(p));
                    (*fn)();
                    return G_SOURCE_REMOVE;
                },
                task);
        })
        .detach();
}

} // namespace

namespace
{
// Defined with the Surface's key handling.
KeyEvent translate_key_event(guint keyval, GdkModifierType state);
guint latin_shortcut_keyval(guint keyval, guint keycode);
} // namespace

class GtkNativeTextArea : public NativeTextArea, public GtkOcclusionClient
{
public:
    // `canvas` is the drawing-area surface widget to hand GTK focus back to
    // when this area's focus is explicitly cleared (set_focused(false)) —
    // may be null for callers that don't care (focus then simply stays put).
    GtkNativeTextArea(GtkWidget* overlay, GtkWidget* canvas,
                      std::weak_ptr<GtkOcclusionRegistry> occlusion)
        : GtkOcclusionClient(std::move(occlusion)), overlay_(overlay), canvas_(canvas),
          scroll_(gtk_scrolled_window_new()), view_(gtk_text_view_new())
    {
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view_), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view_), 6);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(view_), 6);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view_), 8);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view_), 8);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_NEVER,
                                       GTK_POLICY_AUTOMATIC);
        // "compose-area" triggers the transparent-background rule in
        // theme_css_provider_ so the canvas-painted card fill shows through.
        gtk_widget_add_css_class(view_, "compose-area");
        // Unique class for set_font_role's per-instance font-size provider —
        // see font_css_class_.
        font_css_class_ =
            "tesseract-native-textarea-" + std::to_string(reinterpret_cast<std::uintptr_t>(this));
        gtk_widget_add_css_class(view_, font_css_class_.c_str());
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), view_);
        gtk_widget_set_halign(scroll_, GTK_ALIGN_START);
        gtk_widget_set_valign(scroll_, GTK_ALIGN_START);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay_), scroll_);

        // Canvas-drawn-text spike — see GtkNativeTextField's ctor comment
        // for the full rationale (opacity 0 keeps scroll_/view_ mapped,
        // allocated, and focusable/IME-capable without ever compositing on
        // screen; tk::TextArea::paint() draws rendered_image() instead).
        // placeholder_label_ below is deliberately left untouched — it's
        // non-interactive (can-target FALSE) decorative text, not part of
        // the native-input problem this spike addresses.
        gtk_widget_set_opacity(scroll_, 0.0);
        // Caret rendering is owned by the canvas from here on (see
        // caret_rect()/caret_blink_visible() below) — GtkTextView exposes a
        // per-widget knob (unlike GtkText/GtkEntry, which does not) to
        // suppress its own caret paint so it never gets baked into the
        // capture, and the blink timer can toggle canvas-side visibility
        // without ever needing to recapture the whole control.
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view_), FALSE);

        buffer_ = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view_));

        // GtkTextView has no native placeholder. We overlay a GtkLabel that
        // tracks the text area's position and is hidden once the buffer has
        // content.
        placeholder_label_ = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(placeholder_label_), 0.0f);
        gtk_widget_set_halign(placeholder_label_, GTK_ALIGN_START);
        gtk_widget_set_valign(placeholder_label_, GTK_ALIGN_START);
        gtk_widget_add_css_class(placeholder_label_, "dim-label");
        gtk_widget_set_can_target(placeholder_label_, FALSE);
        // A placeholder long enough to need two lines must actually wrap
        // instead of overflowing — set_rect() constrains its width via
        // gtk_widget_set_size_request() so this has something to wrap at.
        gtk_label_set_wrap(GTK_LABEL(placeholder_label_), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(placeholder_label_), PANGO_WRAP_WORD_CHAR);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay_), placeholder_label_);

        // Composing text (IME, dead keys) changes no buffer.
        g_signal_connect(view_, "preedit-changed",
                         G_CALLBACK(+[](GtkTextView*, const char*, gpointer p)
                                    {
                                        static_cast<GtkNativeTextArea*>(p)->request_capture();
                                    }),
                         this);
        changed_id_ = g_signal_connect(buffer_, "changed",
                                       G_CALLBACK(&GtkNativeTextArea::on_changed_cb), this);
        g_signal_connect(buffer_, "notify::cursor-position",
                         G_CALLBACK(&GtkNativeTextArea::on_cursor_position_changed_cb), this);
        g_signal_connect(buffer_, "notify::has-selection",
                         G_CALLBACK(&GtkNativeTextArea::refresh_image_cb), this);
        // A pure scroll (mouse wheel, PageUp/Down, scrollbar drag) doesn't
        // fire "changed"/notify::cursor-position/notify::has-selection —
        // without this, the captured image goes stale after scrolling to
        // content that was never visible in a prior capture.
        g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll_)),
                         "value-changed", G_CALLBACK(&GtkNativeTextArea::on_vadjustment_changed_cb),
                         this);

        // Intercept Enter (without Shift) for submit.
        GtkEventController* key = gtk_event_controller_key_new();
        g_signal_connect(key, "key-pressed", G_CALLBACK(&GtkNativeTextArea::on_key_pressed_cb),
                         this);
        gtk_widget_add_controller(view_, key);

        GtkEventController* focus = gtk_event_controller_focus_new();
        g_signal_connect(focus, "enter", G_CALLBACK(&GtkNativeTextArea::on_focus_enter_cb), this);
        g_signal_connect(focus, "leave", G_CALLBACK(&GtkNativeTextArea::on_focus_leave_cb), this);
        gtk_widget_add_controller(view_, focus);

        // Observe every press, even one that doesn't change focus — see
        // GtkNativeTextField's identical controller for the rationale.
        GtkGesture* click = gtk_gesture_click_new();
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
        g_signal_connect(click, "pressed", G_CALLBACK(&GtkNativeTextArea::on_pointer_down_cb),
                         this);
        gtk_widget_add_controller(view_, GTK_EVENT_CONTROLLER(click));

        // Image-paste interception. The "paste-clipboard" action runs before
        // the default text-paste, so we can check for image content,
        // suppress the default, and fire our handler instead.
        paste_id_ = g_signal_connect(view_, "paste-clipboard",
                                     G_CALLBACK(&GtkNativeTextArea::on_paste_cb), this);
    }

    ~GtkNativeTextArea() override
    {
        if (blink_timer_id_)
        {
            g_source_remove(blink_timer_id_);
        }
        if (capture_source_id_)
        {
            g_source_remove(capture_source_id_);
        }
        // Also the focus, key and click controllers: removing a focused
        // widget reports focus-leave after this object is gone.
        if (buffer_)
        {
            g_signal_handlers_disconnect_by_data(buffer_, this);
        }
        if (view_)
        {
            disconnect_widget_handlers(view_, this);
        }
        if (scroll_)
        {
            gtk_overlay_remove_overlay(GTK_OVERLAY(overlay_), scroll_);
        }
        if (placeholder_label_)
        {
            gtk_overlay_remove_overlay(GTK_OVERLAY(overlay_), placeholder_label_);
        }
        release_role_font_css(font_css_);
    }

    void set_rect(Rect r) override
    {
        if (!scroll_)
        {
            return;
        }
        // Update the placeholder's wrap width *before* the natural_height()
        // call below, which measures the placeholder wrapped at exactly
        // this width — otherwise natural_height() sees the width left over
        // from the previous set_rect() call, one step stale. If the field's
        // width shrinks a lot between calls (window resize, sidebar toggle,
        // room switch) while the buffer is empty, that stale (too-narrow)
        // width can wrap the placeholder character-by-character into many
        // stacked lines, wildly inflating the reserved height.
        if (placeholder_label_)
        {
            // Constrain wrapping to the field's content width (matches
            // view_'s 8px left/right margins). natural_height() measures
            // against this same stored width, so the two stay in sync.
            placeholder_content_w_ = std::max(1, static_cast<int>(std::round(r.w)) - 16);
            gtk_widget_set_size_request(placeholder_label_, placeholder_content_w_, -1);
        }
        // GtkTextView draws text top-aligned. Centre the scroller within
        // the rect when its natural height is shorter than the rect (a
        // single line in a tall card); fill the rect when content
        // overflows so it scrolls instead. Mirrors GtkNativeTextField.
        int rh = static_cast<int>(std::round(r.h));
        int nh = static_cast<int>(natural_height());
        int h = (nh > 0 && nh < rh) ? nh : rh;
        int y = static_cast<int>(std::floor(r.y)) + (rh - h) / 2;
        gtk_widget_set_margin_start(scroll_, static_cast<int>(std::floor(r.x)));
        gtk_widget_set_margin_top(scroll_, y);
        gtk_widget_set_size_request(scroll_, static_cast<int>(std::round(r.w)), h);
        // Applied rect, in the same units as `r` — see rendered_image_rect().
        applied_rect_ = {r.x, static_cast<float>(y), r.w, static_cast<float>(h)};
        // Align placeholder label with the text content area (matching the
        // text view's 8 px left-margin and 6 px top-margin).
        if (placeholder_label_)
        {
            gtk_widget_set_margin_start(placeholder_label_, static_cast<int>(std::floor(r.x)) + 8);
            gtk_widget_set_margin_top(placeholder_label_, y + 6);
        }
        refresh_image();
    }
    void set_text(std::string text) override
    {
        if (!buffer_)
        {
            return;
        }
        g_signal_handler_block(buffer_, changed_id_);
        gtk_text_buffer_set_text(buffer_, text.c_str(), static_cast<int>(text.size()));
        g_signal_handler_unblock(buffer_, changed_id_);
        reformat_emoji_runs();
        // changed signal was blocked; sync placeholder visibility manually.
        if (placeholder_label_)
        {
            gtk_widget_set_visible(placeholder_label_, text.empty());
        }
        // Deferred, not a direct refresh_image() — GTK hasn't necessarily
        // finished processing the buffer mutation above yet (its own
        // internal render-tree rebuild for GtkTextView happens on the next
        // frame-clock tick, not synchronously inline), so an immediate
        // snapshot here can capture a stale render node showing the
        // previous text. Matches GtkNativeTextField::set_text()'s identical
        // signal-blocked-mutation handling. The height re-check also rides
        // this same deferral (see on_capture_idle_cb) rather than running
        // synchronously here, for the same reason — natural_height() right
        // after toggling placeholder_label_'s visibility above is
        // unreliable.
        request_capture();
    }
    std::string text() const override
    {
        if (!buffer_)
        {
            return {};
        }
        GtkTextIter begin, end;
        gtk_text_buffer_get_bounds(buffer_, &begin, &end);
        // get_slice (not get_text) keeps the U+FFFC placeholder for each
        // mention-pill child anchor, so byte offsets stay consistent with
        // cursor_byte_pos() and insert_mention(). Identical to get_text when
        // there are no pills.
        gchar* raw = gtk_text_buffer_get_slice(buffer_, &begin, &end, FALSE);
        std::string out = raw ? raw : "";
        g_free(raw);
        return out;
    }
    void set_placeholder(std::string text) override
    {
        if (placeholder_label_)
        {
            gtk_label_set_text(GTK_LABEL(placeholder_label_), text.c_str());
            // A placeholder can now wrap to multiple lines while the
            // buffer is empty (see natural_height()'s placeholder branch),
            // so re-report the height the same way set_text() does.
            float h = natural_height();
            if (h != last_height_ && on_height_changed_)
            {
                last_height_ = h;
                on_height_changed_(h);
            }
        }
    }
    void set_focused(bool focused) override
    {
        if (!view_)
        {
            return;
        }
        if (focused)
        {
            gtk_widget_grab_focus(view_);
        }
        else if (canvas_)
        {
            // Yield focus back to the canvas surface — see
            // GtkNativeTextField::set_focused's identical false branch.
            gtk_widget_grab_focus(canvas_);
        }
    }
    void set_visible(bool visible) override
    {
        visible_ = visible;
        if (scroll_)
        {
            gtk_widget_set_visible(scroll_, visible);
        }
        if (placeholder_label_)
        {
            gtk_widget_set_visible(placeholder_label_, visible && text().empty());
        }
    }
    bool visible() const override
    {
        return visible_;
    }
    void set_enabled(bool enabled) override
    {
        if (view_)
        {
            gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), enabled);
        }
        if (scroll_)
        {
            gtk_widget_set_sensitive(scroll_, enabled);
        }
    }
    float natural_height() const override
    {
        if (!view_)
        {
            return 0.f;
        }
        const bool buffer_empty = !buffer_ || gtk_text_buffer_get_char_count(buffer_) == 0;
        const char* placeholder_text =
            placeholder_label_ ? gtk_label_get_text(GTK_LABEL(placeholder_label_)) : nullptr;
        if (buffer_empty && placeholder_text && placeholder_text[0] != '\0')
        {
            const int vmargins = gtk_text_view_get_top_margin(GTK_TEXT_VIEW(view_)) +
                                 gtk_text_view_get_bottom_margin(GTK_TEXT_VIEW(view_));
            // gtk_widget_measure()'s "natural" query for this label has
            // been observed live (temporary debug logging) to return wildly
            // inflated values — e.g. 845px for a one-line "Message…" at
            // 781px width — while gtk_widget_get_height(), the label's
            // actual already-rendered allocation, stayed correct (17px) at
            // the exact same moment. Not reproducible in an isolated
            // 2-widget harness (matching CSS classes, real window
            // presentation/allocation, even the opacity-flip capture
            // dance refresh_image() does) — placeholder_label_'s parent
            // overlay_ is shared with every other native-widget spike in
            // the real window, unlike the isolated repro, so the exact
            // mechanism is unconfirmed. Prefer the label's real, already-
            // settled allocation once GTK has actually allocated it at
            // the width we asked for; only fall back to measure() before
            // any real allocation exists yet (construction-time
            // bootstrap, or right after content_w changed and GTK hasn't
            // caught up — see set_rect()'s ordering comment above).
            const int label_h = gtk_widget_get_height(placeholder_label_);
            const int label_w = gtk_widget_get_width(placeholder_label_);
            if (label_h > 0 && label_w == placeholder_content_w_)
            {
                return static_cast<float>(label_h + vmargins);
            }
            int minimum = 0, natural = 0, mb = 0, nb = 0;
            gtk_widget_measure(placeholder_label_, GTK_ORIENTATION_VERTICAL,
                               placeholder_content_w_ > 0 ? placeholder_content_w_ : -1, &minimum,
                               &natural, &mb, &nb);
            return static_cast<float>(natural + vmargins);
        }
        int minimum = 0, natural = 0, mb = 0, nb = 0;
        gtk_widget_measure(view_, GTK_ORIENTATION_VERTICAL, -1, &minimum, &natural, &mb, &nb);
        return static_cast<float>(natural);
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
    void insert_at_cursor(std::string text) override
    {
        if (!buffer_)
        {
            return;
        }
        gtk_text_buffer_insert_at_cursor(buffer_, text.c_str(), static_cast<int>(text.size()));
    }

    tk::Rect cursor_rect() const override
    {
        GdkRectangle rect;
        gtk_text_view_get_cursor_locations(GTK_TEXT_VIEW(view_), nullptr, &rect, nullptr);
        int wx, wy;
        gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(view_), GTK_TEXT_WINDOW_TEXT, rect.x,
                                              rect.y, &wx, &wy);
        double ox = 0, oy = 0;
        GtkWidget* toplevel =
            gtk_widget_get_root(view_) ? GTK_WIDGET(gtk_widget_get_root(view_)) : nullptr;
        if (toplevel)
        {
            graphene_point_t pt_in{static_cast<float>(wx), static_cast<float>(wy)};
            graphene_point_t pt_out{};
            if (!gtk_widget_compute_point(view_, toplevel, &pt_in, &pt_out))
            {
                pt_out = {};
            }
            ox = pt_out.x;
            oy = pt_out.y;
        }
        return {static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(rect.width),
                static_cast<float>(rect.height)};
    }
    // gtk_text_view_set_cursor_visible(FALSE) in the ctor means GTK never
    // draws a caret into the capture — the canvas draws its own, driven by
    // caret_rect()/caret_blink_visible() below.
    bool caret_owned_by_canvas() const override
    {
        return true;
    }
    bool caret_blink_visible() const override
    {
        return has_focus_ && caret_blink_visible_;
    }
    // Deliberately not implemented via cursor_rect() above, which maps to
    // the *toplevel* window's coordinate space (for AT-SPI/popup use) —
    // not the same space as applied_rect_/set_rect()'s `r`. This instead
    // mirrors refresh_image()'s own gtk_widget_compute_bounds(scroll_,
    // parent, ...) technique, targeting scroll_'s immediate parent (the
    // same reference frame applied_rect_ already uses) via a point
    // transform instead of a bounds transform.
    Rect caret_rect() const override
    {
        if (!view_ || !scroll_)
        {
            return {};
        }
        GtkWidget* parent = gtk_widget_get_parent(scroll_);
        if (!parent)
        {
            return {};
        }
        GdkRectangle rect;
        gtk_text_view_get_cursor_locations(GTK_TEXT_VIEW(view_), nullptr, &rect, nullptr);
        int wx = 0, wy = 0;
        gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(view_), GTK_TEXT_WINDOW_TEXT, rect.x,
                                              rect.y, &wx, &wy);
        graphene_point_t pt_in{static_cast<float>(wx), static_cast<float>(wy)};
        graphene_point_t pt_out{};
        if (!gtk_widget_compute_point(view_, parent, &pt_in, &pt_out))
        {
            return {};
        }
        return {pt_out.x, pt_out.y, static_cast<float>(rect.width),
                static_cast<float>(rect.height)};
    }

    // One user action is one undo step (the delete and insert included).
    void begin_edit_group() override
    {
        if (buffer_)
        {
            gtk_text_buffer_begin_user_action(buffer_);
        }
    }
    void end_edit_group() override
    {
        if (buffer_)
        {
            gtk_text_buffer_end_user_action(buffer_);
        }
    }

    void replace_range(int start, int end, std::string text) override
    {
        if (!buffer_)
        {
            return;
        }
        GtkTextIter si, ej;
        gtk_text_buffer_get_start_iter(buffer_, &si);
        gtk_text_buffer_get_end_iter(buffer_, &ej);
        gchar* buf_text = gtk_text_buffer_get_slice(buffer_, &si, &ej, FALSE);
        int char_start = utf8_byte_to_char_offset(buf_text, start);
        int char_end = utf8_byte_to_char_offset(buf_text, end);
        g_free(buf_text);
        gtk_text_buffer_get_iter_at_offset(buffer_, &si, char_start);
        gtk_text_buffer_get_iter_at_offset(buffer_, &ej, char_end);
        gtk_text_buffer_delete(buffer_, &si, &ej);
        gtk_text_buffer_insert(buffer_, &si, text.c_str(), static_cast<int>(text.size()));
    }

    std::pair<int, int> selection_byte_range() const override
    {
        if (!buffer_)
        {
            return {0, 0};
        }
        GtkTextIter a, b, start;
        // Both ends sit on the caret when nothing is selected.
        gtk_text_buffer_get_selection_bounds(buffer_, &a, &b);
        gtk_text_buffer_get_start_iter(buffer_, &start);
        const auto bytes_to = [this, &start](const GtkTextIter& it)
        {
            gchar* slice = gtk_text_buffer_get_slice(buffer_, &start, &it, FALSE);
            const int n = slice ? static_cast<int>(std::strlen(slice)) : 0;
            g_free(slice);
            return n;
        };
        return {bytes_to(a), bytes_to(b)};
    }

    void set_selection_byte_range(int start, int end) override
    {
        if (!buffer_)
        {
            return;
        }
        GtkTextIter si, ei;
        gtk_text_buffer_get_bounds(buffer_, &si, &ei);
        gchar* buf_text = gtk_text_buffer_get_slice(buffer_, &si, &ei, FALSE);
        const int char_start = utf8_byte_to_char_offset(buf_text, start);
        const int char_end = utf8_byte_to_char_offset(buf_text, end);
        g_free(buf_text);
        GtkTextIter a, b;
        gtk_text_buffer_get_iter_at_offset(buffer_, &a, char_start);
        gtk_text_buffer_get_iter_at_offset(buffer_, &b, char_end);
        gtk_text_buffer_select_range(buffer_, &b, &a); // caret at the end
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
    void set_occlusion_query(std::function<std::optional<Rect>()> fn) override
    {
        set_occlusion_query_(std::move(fn));
    }

    void set_on_edit_last(std::function<bool()> fn) override
    {
        on_edit_last_ = std::move(fn);
    }

    int cursor_byte_pos() const override
    {
        if (!buffer_)
        {
            return 0;
        }
        GtkTextMark* ins = gtk_text_buffer_get_insert(buffer_);
        GtkTextIter it, start;
        gtk_text_buffer_get_iter_at_mark(buffer_, &it, ins);
        gtk_text_buffer_get_start_iter(buffer_, &start);
        gchar* slice = gtk_text_buffer_get_slice(buffer_, &start, &it, FALSE);
        int n = slice ? static_cast<int>(std::strlen(slice)) : 0;
        g_free(slice);
        return n;
    }

    void set_cursor_byte_pos(int byte_pos) override
    {
        if (!buffer_)
        {
            return;
        }
        GtkTextIter si, ei;
        gtk_text_buffer_get_start_iter(buffer_, &si);
        gtk_text_buffer_get_end_iter(buffer_, &ei);
        gchar* buf_text = gtk_text_buffer_get_slice(buffer_, &si, &ei, FALSE);
        int char_off = utf8_byte_to_char_offset(buf_text, byte_pos);
        g_free(buf_text);
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_offset(buffer_, &it, char_off);
        gtk_text_buffer_place_cursor(buffer_, &it);
    }

    void insert_mention(int start, int end, const std::string& user_id,
                        const std::string& display_name, bool is_room,
                        const tk::Image* avatar) override
    {
        if (!buffer_)
        {
            return;
        }

        // Rasterize the pill via the shared renderer every platform uses,
        // sized from tk::role_line_metrics(FontRole::Body) — the same
        // cross-platform metrics query the timeline and every other platform
        // use — rather than this view's own live Pango context, so it never
        // grows the line height it sits in and never drifts from the other
        // platforms' pill heights. pill_cache_ mirrors the macOS/Qt backends'
        // pinning scheme (see pill_cache_'s comment): reuse an identical
        // already-rasterized pill when cached, otherwise render once and pin
        // the result via g_object_set_data_full on the anchor. Done before
        // touching the buffer at all — same rationale as insert_emoticon's
        // `if (!image) { replace_range(...); return; }` early-out below: a
        // failed rasterization must fall back to plain text before start/end
        // stop being valid offsets into (still-)unmodified buffer content.
        if (!pill_factory_)
        {
            pill_factory_ = tk::cairo_pango::make_factory();
        }
        const tk::LineMetrics lm = tk::role_line_metrics(*pill_factory_, tk::FontRole::Body);
        const float scale = static_cast<float>(gtk_widget_get_scale_factor(view_));

        tk::PillSpec spec;
        spec.text = is_room ? "room" : display_name;
        spec.kind = is_room ? tk::PillKind::Room : tk::PillKind::User;
        spec.image = avatar;
        // Reserve the leading-avatar slot's width even when `avatar` is
        // still null (not yet cached) — otherwise a mention inserted before
        // its avatar resolves gets a narrower pill, and
        // refresh_mention_avatar() (called once it does resolve) can only
        // swap the GtkPicture's paintable *content*, not the width already
        // fixed by gtk_widget_set_size_request() below, so the
        // avatar-including re-render would get squeezed into the original
        // no-avatar width. Unlike a received timeline pill, a composer
        // @room insertion is always a genuine self-mention (the popup only
        // ever offers @room for this room), so both kinds always reserve
        // the slot — no url-ambiguity to check.
        spec.reserve_leading_visual = true;
        spec.bg = mention_colors_.bg;
        spec.fg = mention_colors_.fg;
        spec.initials_bg = mention_colors_.initials_bg;
        spec.initials_fg = mention_colors_.initials_fg;
        tk::ImageRef pinned = tk::render_pill_bitmap_cached(*pill_factory_, pill_cache_, spec,
                                                            lm.ascent, lm.descent, scale);
        if (!pinned)
        {
            // No pill chrome in this fallback, so the '@' is the only visual
            // cue left that this is a mention — unlike spec.text (the
            // pill's own label), which drops it since the pill shape
            // already conveys that.
            replace_range(start, end, is_room ? "@room" : "@" + display_name);
            return;
        }

        g_signal_handler_block(buffer_, changed_id_);

        GtkTextIter b0, b1;
        gtk_text_buffer_get_bounds(buffer_, &b0, &b1);
        gchar* slice = gtk_text_buffer_get_slice(buffer_, &b0, &b1, FALSE);
        int cs = utf8_byte_to_char_offset(slice, start);
        int ce = utf8_byte_to_char_offset(slice, end);
        g_free(slice);

        GtkTextIter a, c;
        gtk_text_buffer_get_iter_at_offset(buffer_, &a, cs);
        gtk_text_buffer_get_iter_at_offset(buffer_, &c, ce);
        gtk_text_buffer_delete(buffer_, &a, &c);

        GtkTextChildAnchor* anchor = gtk_text_buffer_create_child_anchor(buffer_, &a);
        auto* data = new MentionData{user_id, display_name, is_room};
        g_object_set_data_full(G_OBJECT(anchor), "tesseract-mention", data,
                               &GtkNativeTextArea::free_mention_data);
        // Pin pill_cache_'s entry alive for as long as this anchor exists —
        // GTK calls the GDestroyNotify when the anchor itself is finalized
        // (mention deleted/edited away), dropping the pin automatically.
        g_object_set_data_full(G_OBJECT(anchor), "tesseract-mention-pill-pin",
                               new tk::ImageRef(pinned), &GtkNativeTextArea::free_pill_pin);

        cairo_surface_t* surface = tk::cairo_pango::to_native_image(*pinned);
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        GdkPixbuf* pixbuf =
            gdk_pixbuf_get_from_surface(surface, 0, 0, cairo_image_surface_get_width(surface),
                                        cairo_image_surface_get_height(surface));
        GdkTexture* tex = gdk_texture_new_for_pixbuf(pixbuf);
        G_GNUC_END_IGNORE_DEPRECATIONS
        g_object_unref(pixbuf);
        GtkWidget* pic = gtk_picture_new_for_paintable(GDK_PAINTABLE(tex));
        g_object_unref(tex);
        gtk_widget_set_size_request(pic, static_cast<int>(pinned->width() / scale),
                                    static_cast<int>(pinned->height() / scale));
        // Non-owning: refresh_mention_avatar() looks the picture widget back
        // up from its anchor to swap its paintable in place once a not-yet-
        // cached avatar decodes. The anchor (not the widget) owns this data
        // slot's lifetime, and the widget itself is owned by view_ via
        // add_child_at_anchor below, so no destroy-notify is needed here.
        g_object_set_data(G_OBJECT(anchor), "tesseract-mention-pic", pic);
        gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(view_), pic, anchor);

        // Shift the anchor down by the pill's real descent via a "rise" tag
        // (negative = below baseline, in Pango units) rather than relying
        // on GtkTextView's default anchored-child placement, which reserves
        // no descent below the widget's own full requested height — the
        // pill bitmap is rasterized assuming a full ascent+descent box, so
        // the default plants it too high relative to surrounding text.
        // gtk_widget_set_valign(GTK_ALIGN_BASELINE_FILL) was tried first and
        // had no visible effect: GtkTextView's child-anchor placement does
        // not consult a child widget's valign the way a baseline-aware
        // container (GtkBox, GtkGrid) would. "rise" is a real
        // PangoAttribute the text layout itself applies to whatever
        // occupies this range, anchor included.
        GtkTextIter rise_start;
        gtk_text_buffer_get_iter_at_child_anchor(buffer_, &rise_start, anchor);
        GtkTextIter rise_end = rise_start;
        gtk_text_iter_forward_char(&rise_end);
        GtkTextTag* rise_tag = gtk_text_buffer_create_tag(
            buffer_, nullptr, "rise", -static_cast<gint>(lm.descent * PANGO_SCALE), nullptr);
        gtk_text_buffer_apply_tag(buffer_, rise_tag, &rise_start, &rise_end);

        // Trailing space after the pill so typing continues as normal text.
        GtkTextIter after;
        gtk_text_buffer_get_iter_at_child_anchor(buffer_, &after, anchor);
        gtk_text_iter_forward_char(&after); // step past the anchor
        gtk_text_buffer_insert(buffer_, &after, " ", 1);
        gtk_text_buffer_place_cursor(buffer_, &after);

        g_signal_handler_unblock(buffer_, changed_id_);
        // "changed" was blocked above, so request_capture() (wired to it)
        // never ran for this edit. In practice placing the cursor above
        // still fires the unblocked "notify::cursor-position" signal, which
        // triggers a capture incidentally — but that's not something to
        // depend on, so request one explicitly. Deferred (not a direct
        // refresh_image()) for the same reason as set_text(): GTK hasn't
        // necessarily finished processing the buffer mutation above yet.
        request_capture();
        std::string t = text();
        if (placeholder_label_)
        {
            gtk_widget_set_visible(placeholder_label_, t.empty());
        }
        if (on_changed_)
        {
            on_changed_(t);
        }
    }

    void insert_emoticon(int start, int end, const std::string& shortcode,
                         const std::string& mxc_url, const tk::Image* image) override
    {
        if (!buffer_)
        {
            return;
        }
        if (!image)
        {
            replace_range(start, end, ":" + shortcode + ":");
            return;
        }
        g_signal_handler_block(buffer_, changed_id_);

        GtkTextIter b0, b1;
        gtk_text_buffer_get_bounds(buffer_, &b0, &b1);
        gchar* slice = gtk_text_buffer_get_slice(buffer_, &b0, &b1, FALSE);
        int cs = utf8_byte_to_char_offset(slice, start);
        int ce = utf8_byte_to_char_offset(slice, end);
        g_free(slice);

        GtkTextIter a, c;
        gtk_text_buffer_get_iter_at_offset(buffer_, &a, cs);
        gtk_text_buffer_get_iter_at_offset(buffer_, &c, ce);
        gtk_text_buffer_delete(buffer_, &a, &c);

        GtkTextChildAnchor* anchor = gtk_text_buffer_create_child_anchor(buffer_, &a);
        auto* data = new EmoticonData{shortcode, mxc_url};
        g_object_set_data_full(G_OBJECT(anchor), "tesseract-emoticon", data,
                               &GtkNativeTextArea::free_emoticon_data);

        cairo_surface_t* surface = tk::cairo_pango::to_native_image(*image);
        // gdk_pixbuf_get_from_surface/gdk_texture_new_for_pixbuf are
        // deprecated as of GTK 4.20 but still fully functional and the most
        // broadly-compatible cairo-surface-to-texture path across the range
        // of GTK4 versions this project actually targets (no minimum pin
        // newer than plain "gtk4" in CMakeLists.txt).
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        GdkPixbuf* pixbuf =
            gdk_pixbuf_get_from_surface(surface, 0, 0, cairo_image_surface_get_width(surface),
                                        cairo_image_surface_get_height(surface));
        GdkTexture* tex = gdk_texture_new_for_pixbuf(pixbuf);
        G_GNUC_END_IGNORE_DEPRECATIONS
        g_object_unref(pixbuf);
        GtkWidget* pic = gtk_picture_new_for_paintable(GDK_PAINTABLE(tex));
        g_object_unref(tex);
        constexpr int kSide = 20; // matches the reaction-chip inline image size
        gtk_widget_set_size_request(pic, kSide, kSide);
        gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(view_), pic, anchor);

        // Trailing space after the pill so typing continues as normal text.
        GtkTextIter after;
        gtk_text_buffer_get_iter_at_child_anchor(buffer_, &after, anchor);
        gtk_text_iter_forward_char(&after); // step past the anchor
        gtk_text_buffer_insert(buffer_, &after, " ", 1);
        gtk_text_buffer_place_cursor(buffer_, &after);

        g_signal_handler_unblock(buffer_, changed_id_);
        // See insert_mention()'s comment: request a capture explicitly
        // (deferred, not a direct refresh_image()) rather than relying on
        // the incidental cursor-position notify.
        request_capture();
        std::string t = text();
        if (placeholder_label_)
        {
            gtk_widget_set_visible(placeholder_label_, t.empty());
        }
        if (on_changed_)
        {
            on_changed_(t);
        }
    }

    std::vector<tesseract::MentionSeg> composer_draft() const override
    {
        std::vector<tesseract::MentionSeg> segs;
        if (!buffer_)
        {
            return segs;
        }
        std::string pending;
        auto flush_text = [&]()
        {
            if (!pending.empty())
            {
                tesseract::MentionSeg s;
                s.kind = tesseract::MentionSeg::Kind::Text;
                s.text = pending;
                segs.push_back(std::move(s));
                pending.clear();
            }
        };
        GtkTextIter it;
        gtk_text_buffer_get_start_iter(buffer_, &it);
        while (!gtk_text_iter_is_end(&it))
        {
            GtkTextChildAnchor* a = gtk_text_iter_get_child_anchor(&it);
            if (a)
            {
                auto* d =
                    static_cast<MentionData*>(g_object_get_data(G_OBJECT(a), "tesseract-mention"));
                auto* e = static_cast<EmoticonData*>(
                    g_object_get_data(G_OBJECT(a), "tesseract-emoticon"));
                if (d)
                {
                    flush_text();
                    tesseract::MentionSeg s;
                    s.kind = tesseract::MentionSeg::Kind::Mention;
                    s.user_id = d->user_id;
                    s.display_name = d->display_name;
                    s.is_room = d->is_room;
                    segs.push_back(std::move(s));
                }
                else if (e)
                {
                    flush_text();
                    tesseract::MentionSeg s;
                    s.kind = tesseract::MentionSeg::Kind::Emoticon;
                    s.shortcode = e->shortcode;
                    s.mxc_url = e->mxc_url;
                    segs.push_back(std::move(s));
                }
            }
            else
            {
                gunichar ch = gtk_text_iter_get_char(&it);
                if (ch)
                {
                    char buf[6];
                    int n = g_unichar_to_utf8(ch, buf);
                    pending.append(buf, n);
                }
            }
            gtk_text_iter_forward_char(&it);
        }
        flush_text();
        return segs;
    }

    void set_mention_colors(const tk::MentionColors& colors) override
    {
        mention_colors_ = colors;
    }

    // Same anchor-scan technique as composer_draft() above, but swapping
    // each matching anchor's GtkPicture paintable in place rather than
    // reading the anchor's data — no buffer text touched, so this is safe
    // regardless of what's been typed since insert_mention.
    void refresh_mention_avatar(const std::string& user_id, const tk::Image* avatar) override
    {
        if (!buffer_ || !avatar)
        {
            return;
        }
        if (!pill_factory_)
        {
            pill_factory_ = tk::cairo_pango::make_factory();
        }
        const tk::LineMetrics lm = tk::role_line_metrics(*pill_factory_, tk::FontRole::Body);
        const float scale = static_cast<float>(gtk_widget_get_scale_factor(view_));
        GtkTextIter it;
        gtk_text_buffer_get_start_iter(buffer_, &it);
        while (!gtk_text_iter_is_end(&it))
        {
            GtkTextChildAnchor* a = gtk_text_iter_get_child_anchor(&it);
            if (a)
            {
                auto* d =
                    static_cast<MentionData*>(g_object_get_data(G_OBJECT(a), "tesseract-mention"));
                auto* pic = static_cast<GtkWidget*>(
                    g_object_get_data(G_OBJECT(a), "tesseract-mention-pic"));
                if (d && pic && !d->is_room && d->user_id == user_id)
                {
                    tk::PillSpec spec;
                    spec.text = d->display_name;
                    spec.kind = tk::PillKind::User;
                    spec.image = avatar;
                    spec.bg = mention_colors_.bg;
                    spec.fg = mention_colors_.fg;
                    spec.initials_bg = mention_colors_.initials_bg;
                    spec.initials_fg = mention_colors_.initials_fg;
                    tk::ImageRef pinned = tk::render_pill_bitmap_cached(
                        *pill_factory_, pill_cache_, spec, lm.ascent, lm.descent, scale);
                    if (pinned)
                    {
                        cairo_surface_t* surface = tk::cairo_pango::to_native_image(*pinned);
                        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
                        GdkPixbuf* pixbuf = gdk_pixbuf_get_from_surface(
                            surface, 0, 0, cairo_image_surface_get_width(surface),
                            cairo_image_surface_get_height(surface));
                        GdkTexture* tex = gdk_texture_new_for_pixbuf(pixbuf);
                        G_GNUC_END_IGNORE_DEPRECATIONS
                        g_object_unref(pixbuf);
                        gtk_picture_set_paintable(GTK_PICTURE(pic), GDK_PAINTABLE(tex));
                        g_object_unref(tex);
                        // Re-pin the new render; the old ImageRef this
                        // anchor pinned is dropped when
                        // "tesseract-mention-pill-pin" is overwritten.
                        g_object_set_data_full(G_OBJECT(a), "tesseract-mention-pill-pin",
                                               new tk::ImageRef(pinned),
                                               &GtkNativeTextArea::free_pill_pin);
                    }
                }
            }
            gtk_text_iter_forward_char(&it);
        }
    }

    // Mirrors refresh_mention_avatar above, but for every @room pill
    // instead of matching a specific user id.
    void refresh_room_mention_avatar(const tk::Image* avatar) override
    {
        if (!buffer_ || !avatar)
        {
            return;
        }
        if (!pill_factory_)
        {
            pill_factory_ = tk::cairo_pango::make_factory();
        }
        const tk::LineMetrics lm = tk::role_line_metrics(*pill_factory_, tk::FontRole::Body);
        const float scale = static_cast<float>(gtk_widget_get_scale_factor(view_));
        GtkTextIter it;
        gtk_text_buffer_get_start_iter(buffer_, &it);
        while (!gtk_text_iter_is_end(&it))
        {
            GtkTextChildAnchor* a = gtk_text_iter_get_child_anchor(&it);
            if (a)
            {
                auto* d =
                    static_cast<MentionData*>(g_object_get_data(G_OBJECT(a), "tesseract-mention"));
                auto* pic = static_cast<GtkWidget*>(
                    g_object_get_data(G_OBJECT(a), "tesseract-mention-pic"));
                if (d && pic && d->is_room)
                {
                    tk::PillSpec spec;
                    spec.text = "room";
                    spec.kind = tk::PillKind::Room;
                    spec.image = avatar;
                    spec.reserve_leading_visual = true;
                    spec.bg = mention_colors_.bg;
                    spec.fg = mention_colors_.fg;
                    spec.initials_bg = mention_colors_.initials_bg;
                    spec.initials_fg = mention_colors_.initials_fg;
                    tk::ImageRef pinned = tk::render_pill_bitmap_cached(
                        *pill_factory_, pill_cache_, spec, lm.ascent, lm.descent, scale);
                    if (pinned)
                    {
                        cairo_surface_t* surface = tk::cairo_pango::to_native_image(*pinned);
                        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
                        GdkPixbuf* pixbuf = gdk_pixbuf_get_from_surface(
                            surface, 0, 0, cairo_image_surface_get_width(surface),
                            cairo_image_surface_get_height(surface));
                        GdkTexture* tex = gdk_texture_new_for_pixbuf(pixbuf);
                        G_GNUC_END_IGNORE_DEPRECATIONS
                        g_object_unref(pixbuf);
                        gtk_picture_set_paintable(GTK_PICTURE(pic), GDK_PAINTABLE(tex));
                        g_object_unref(tex);
                        g_object_set_data_full(G_OBJECT(a), "tesseract-mention-pill-pin",
                                               new tk::ImageRef(pinned),
                                               &GtkNativeTextArea::free_pill_pin);
                    }
                }
            }
            gtk_text_iter_forward_char(&it);
        }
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
    void forward_pointer_down(Point /*world*/) override
    {
        // See GtkNativeTextField::forward_pointer_down — same GDK4
        // synthetic-event limitation and the same pragmatic subset
        // (focus-grab only, no precise caret placement/drag-select).
        if (view_)
        {
            gtk_widget_grab_focus(view_);
        }
    }

    void set_font_role(FontRole role) override
    {
        const int base_pt = gtk_theme_base_pt();
        apply_role_font_css(font_css_, font_css_class_, role);

        // Match the canvas's emoji-run size (canvas_cairo build_rich_text) so
        // a composed emoji is the same size in the input as in a message row —
        // shared tweak knob + GTK stock compensation.
        const int emoji_pt =
            std::max(static_cast<int>(font_role_pt(FontRole::InlineEmoji, base_pt) *
                                          tk::cairo_pango::kGtkEmojiStockComp * kEmojiSizeAdjust +
                                      0.5),
                     6);
        if (buffer_)
        {
            if (!emoji_tag_)
            {
                emoji_tag_ = gtk_text_buffer_create_tag(buffer_, nullptr, "size-points",
                                                        static_cast<gdouble>(emoji_pt), nullptr);
            }
            else
            {
                g_object_set(emoji_tag_, "size-points", static_cast<gdouble>(emoji_pt), nullptr);
            }
        }
    }

protected:
    GtkWidget* occlusion_widget_() const override
    {
        return scroll_;
    }

private:
    struct MentionData
    {
        std::string user_id;
        std::string display_name;
        bool is_room;
    };
    static void free_mention_data(gpointer p)
    {
        delete static_cast<MentionData*>(p);
    }
    struct EmoticonData
    {
        std::string shortcode;
        std::string mxc_url;
    };
    static void free_emoticon_data(gpointer p)
    {
        delete static_cast<EmoticonData*>(p);
    }
    // GDestroyNotify for the tk::ImageRef pin g_object_set_data_full attaches
    // to a mention's GtkTextChildAnchor — see insert_mention()'s comment.
    static void free_pill_pin(gpointer p)
    {
        delete static_cast<tk::ImageRef*>(p);
    }
    // Cache key for a rasterized pill: everything that affects its pixels.
    // Colors are included rather than retinted in place — set_mention_colors()
    // (a theme change) means "regenerate", not "recolor an existing bitmap".
    static int utf8_byte_to_char_offset(const gchar* utf8_str, int byte_offset)
    {
        const gchar* p = utf8_str;
        int chars = 0;
        int bytes = 0;
        while (bytes < byte_offset && *p)
        {
            const gchar* next = g_utf8_next_char(p);
            bytes += static_cast<int>(next - p);
            p = next;
            ++chars;
        }
        return chars;
    }

    // Re-scan the buffer and reapply emoji_tag_ to exactly the current emoji
    // runs, clearing it everywhere else first — full reset-and-reapply on
    // every change avoids tracking stale ranges across undo/paste/IME edits.
    // Applying/removing a GtkTextTag does not mutate buffer content, so it
    // does not itself re-fire "changed" — the signal block below is
    // defense-in-depth, matching this file's style elsewhere.
    void reformat_emoji_runs()
    {
        if (!buffer_ || !emoji_tag_)
        {
            return;
        }
        std::string t = text();
        g_signal_handler_block(buffer_, changed_id_);
        GtkTextIter start, end;
        gtk_text_buffer_get_bounds(buffer_, &start, &end);
        gtk_text_buffer_remove_tag(buffer_, emoji_tag_, &start, &end);
        for (const auto& r : tk::find_emoji_byte_ranges(t))
        {
            int cs = utf8_byte_to_char_offset(t.c_str(), static_cast<int>(r.start_byte));
            int ce = utf8_byte_to_char_offset(t.c_str(), static_cast<int>(r.end_byte));
            GtkTextIter a, b;
            gtk_text_buffer_get_iter_at_offset(buffer_, &a, cs);
            gtk_text_buffer_get_iter_at_offset(buffer_, &b, ce);
            gtk_text_buffer_apply_tag(buffer_, emoji_tag_, &a, &b);
        }
        g_signal_handler_unblock(buffer_, changed_id_);
    }

    static void on_changed_cb(GtkTextBuffer*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        self->reformat_emoji_runs();
        self->request_capture();
        std::string t = self->text();
        if (self->placeholder_label_)
        {
            gtk_widget_set_visible(self->placeholder_label_, t.empty());
        }
        if (self->on_changed_)
        {
            self->on_changed_(t);
        }
    }
    static void refresh_image_cb(GObject*, GParamSpec*, gpointer p)
    {
        static_cast<GtkNativeTextArea*>(p)->request_capture();
    }
    static void on_cursor_position_changed_cb(GObject*, GParamSpec*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        // Force the caret solid and restart the blink phase — without this,
        // a move landing mid-"off" blink phase leaves the caret invisible
        // until the next tick, and rapid arrowing would otherwise look like
        // it's blinking while moving. See on_focus_enter_cb for the
        // identical g_timeout_add re-arm rationale.
        self->caret_blink_visible_ = true;
        if (self->blink_timer_id_)
        {
            g_source_remove(self->blink_timer_id_);
            self->blink_timer_id_ = g_timeout_add(530, &GtkNativeTextArea::on_blink_tick_cb, self);
        }
        self->request_capture();
    }
    // GtkAdjustment's "value-changed" marshals as (GtkAdjustment*, gpointer)
    // — a distinct signature from the notify::* signals refresh_image_cb
    // above handles, so it needs its own correctly-typed trampoline rather
    // than reusing that one.
    static void on_vadjustment_changed_cb(GtkAdjustment*, gpointer p)
    {
        static_cast<GtkNativeTextArea*>(p)->request_capture();
    }
    static gboolean on_blink_tick_cb(gpointer p)
    {
        // Caret is canvas-owned (see caret_rect()/caret_blink_visible()
        // below) — each tick only toggles caret_blink_visible_ and requests
        // a scoped repaint of the caret's own small rect, not a full
        // refresh_image() capture.
        auto* self = static_cast<GtkNativeTextArea*>(p);
        self->caret_blink_visible_ = !self->caret_blink_visible_;
        if (self->on_repaint_needed_)
        {
            self->on_repaint_needed_(self->caret_rect());
        }
        return G_SOURCE_CONTINUE;
    }
    // See GtkNativeTextField::request_capture — same "changed"/
    // "notify::cursor-position"/"notify::selection-bound" coalescing
    // rationale, mirrored here for the multi-line control.
    void request_capture()
    {
        if (capture_scheduled_ || !scroll_)
        {
            return;
        }
        capture_scheduled_ = true;
        capture_source_id_ = g_idle_add(&GtkNativeTextArea::on_capture_idle_cb, this);
    }
    static gboolean on_capture_idle_cb(gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        self->capture_source_id_ = 0;
        self->capture_scheduled_ = false;
        self->refresh_image();
        // Deferred to this idle callback rather than computed synchronously
        // right after the buffer mutation that scheduled it — every caller
        // (on_changed_cb, set_text) toggles placeholder_label_'s visibility
        // just before requesting this capture, and gtk_widget_measure() on
        // a widget that was just made visible moments earlier, before GTK
        // has run a real allocate pass for it, can return a wildly wrong
        // natural size (observed live: 858px for a one-line placeholder).
        // That bad value would otherwise get latched into last_height_ and
        // propagated to on_height_changed_ with nothing ever correcting it
        // afterward, since only text-content changes re-check height, not
        // the plain set_rect() calls a resize/relayout triggers.
        //
        // NOTE: an attempt to *also* move the placeholder_label_ visibility
        // toggle itself into this same deferred callback (to close a
        // separate, still-unresolved artifact where the canvas-drawn
        // previous-text image and the native placeholder widget can
        // disagree for a frame) regressed this fix — even chained across
        // two separate g_idle_add turns, it came back broken. Reverted;
        // the visibility toggle stays synchronous at each mutation call
        // site (on_changed_cb/set_text/insert_mention/insert_emoticon).
        // See docs/TODO-cross-platform-verification.md.
        float h = self->natural_height();
        if (h != self->last_height_ && self->on_height_changed_)
        {
            self->last_height_ = h;
            self->on_height_changed_(h);
        }
        return G_SOURCE_REMOVE;
    }
    static gboolean on_key_pressed_cb(GtkEventControllerKey*, guint keyval, guint keycode,
                                      GdkModifierType state, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        if (self->on_shortcut_ && (state & (GDK_CONTROL_MASK | GDK_META_MASK)) &&
            self->on_shortcut_(translate_key_event(latin_shortcut_keyval(keyval, keycode), state),
                               true))
        {
            return TRUE;
        }
        if (self->popup_nav_)
        {
            NativeTextArea::NavKey nk{};
            bool is_nav = true;
            if (keyval == GDK_KEY_Up)
            {
                nk = NativeTextArea::NavKey::Up;
            }
            else if (keyval == GDK_KEY_Down)
            {
                nk = NativeTextArea::NavKey::Down;
            }
            else if (keyval == GDK_KEY_Left)
            {
                nk = NativeTextArea::NavKey::Left;
            }
            else if (keyval == GDK_KEY_Right)
            {
                nk = NativeTextArea::NavKey::Right;
            }
            else if (keyval == GDK_KEY_Escape)
            {
                nk = NativeTextArea::NavKey::Escape;
            }
            else if (keyval == GDK_KEY_Tab)
            {
                nk = NativeTextArea::NavKey::Tab;
            }
            else if (keyval == GDK_KEY_ISO_Left_Tab)
            {
                nk = NativeTextArea::NavKey::ShiftTab;
            }
            else
            {
                is_nav = false;
            }
            if (is_nav && self->popup_nav_(nk))
            {
                return TRUE;
            }
        }
        // Up in an empty composer (popup didn't consume it) → edit the
        // last own message (Element/Slack convention).
        if (keyval == GDK_KEY_Up && self->on_edit_last_ && self->buffer_ &&
            gtk_text_buffer_get_char_count(self->buffer_) == 0)
        {
            if (self->on_edit_last_())
            {
                return TRUE;
            }
        }
        bool is_return =
            (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_ISO_Enter);
        bool shift = (state & GDK_SHIFT_MASK) != 0;
        if (is_return && !shift)
        {
            if (self->on_submit_)
            {
                self->on_submit_();
            }
            return TRUE;
        }
        return FALSE;
    }

    static void on_focus_enter_cb(GtkEventControllerFocus*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        self->has_focus_ = true;
        self->caret_blink_visible_ = true;
        self->refresh_image();
        // See GtkNativeTextField::on_focus_enter_cb — same caret-blink
        // re-render rationale, mirrored here for the multi-line control.
        if (!self->blink_timer_id_)
        {
            self->blink_timer_id_ = g_timeout_add(530, &GtkNativeTextArea::on_blink_tick_cb, self);
        }
        if (self->on_focus_changed_)
        {
            self->on_focus_changed_(true);
        }
    }
    static void on_focus_leave_cb(GtkEventControllerFocus*, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        self->has_focus_ = false;
        if (self->blink_timer_id_)
        {
            g_source_remove(self->blink_timer_id_);
            self->blink_timer_id_ = 0;
        }
        self->refresh_image();
        if (self->on_focus_changed_)
        {
            self->on_focus_changed_(false);
        }
    }
    static void on_pointer_down_cb(GtkGestureClick*, gint /*n_press*/, gdouble /*x*/, gdouble /*y*/,
                                   gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        if (self->on_pointer_down_)
        {
            self->on_pointer_down_();
        }
    }

    // Renders scroll_ (the scroller + its text-view content) into a fresh
    // cached_image_ and notifies on_repaint_needed_. See
    // GtkNativeTextField::refresh_image for the full rationale: uses
    // gtk_widget_snapshot_child() for a genuinely fresh, synchronous render
    // (not a GtkWidgetPaintable's cached one), with the same
    // temporary-flip-to-opacity-1.0 trick, allocation-offset cancellation
    // via gtk_widget_compute_bounds(), deferred-reentrancy guard, and
    // applied_rect_-sized capture surface (GTK's own
    // gtk_widget_get_width()/get_height() can still read the *previous*
    // allocation for a call or two after a resize — see
    // GtkNativeTextField::refresh_image).
    void refresh_image()
    {
        if (!scroll_)
        {
            return;
        }
        if (rendering_)
        {
            refresh_pending_ = true;
            return;
        }
        GtkWidget* parent = gtk_widget_get_parent(scroll_);
        if (!parent)
        {
            return;
        }
        // Rasterize at the display's actual device-pixel density — without
        // this, the capture is always 1 device-pixel-per-logical-unit
        // regardless of scale, visibly blurrier than surrounding canvas
        // content on any HiDPI display.
        const int scale = std::max(1, gtk_widget_get_scale_factor(scroll_));
        int w = static_cast<int>(std::round(applied_rect_.w)) * scale;
        int h = static_cast<int>(std::round(applied_rect_.h)) * scale;
        if (w <= 0 || h <= 0)
        {
            return;
        }
        graphene_rect_t bounds;
        if (!gtk_widget_compute_bounds(scroll_, parent, &bounds))
        {
            return;
        }
        rendering_ = true;
        gtk_widget_set_opacity(scroll_, 1.0);
        GtkSnapshot* snap = gtk_snapshot_new();
        gtk_widget_snapshot_child(parent, scroll_, snap);
        GskRenderNode* node = gtk_snapshot_free_to_node(snap);
        gtk_widget_set_opacity(scroll_, 0.0);
        rendering_ = false;
        if (!node)
        {
            if (std::exchange(refresh_pending_, false))
            {
                refresh_image();
            }
            return;
        }
        cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_surface_set_device_scale(surf, scale, scale);
        cairo_t* cr = cairo_create(surf);
        cairo_translate(cr, -bounds.origin.x, -bounds.origin.y);
        gsk_render_node_draw(node, cr);
        cairo_destroy(cr);
        gsk_render_node_unref(node);
        // device_scale was only needed above, to make gsk_render_node_draw's
        // internal GTK rendering land at the right density on this w×h
        // (already device-pixel-sized) buffer. CairoImage/scaled_surface_for
        // (canvas_cairo.cpp) — the generic path every decoded image (avatars,
        // stickers) goes through to reach the screen — always treats a
        // surface's raw pixel dimensions as its whole size and never expects
        // non-1 device_scale metadata; cairo_set_source_surface() honors it
        // when compositing, so leaving it set here silently shrinks this
        // capture by another 1/scale on top of scaled_surface_for's own
        // resize, compounding to 1/scale² (visually: this widget's content
        // renders tiny, anchored at the pattern's origin) every time it's
        // painted. Reset it once the capture itself is done — the pixels
        // stay exactly as rendered, only the now-unwanted scale hint clears.
        cairo_surface_set_device_scale(surf, 1.0, 1.0);
        cached_image_ = tk::cairo_pango::make_image(surf); // takes ownership
        if (on_repaint_needed_)
        {
            on_repaint_needed_(applied_rect_);
        }
        if (std::exchange(refresh_pending_, false))
        {
            refresh_image();
        }
    }

    // Force an unconditional recapture at the display's current scale
    // factor — see tk::NativeTextField::invalidate_for_scale_change()'s
    // doc comment in host.h.
    void invalidate_for_scale_change() override
    {
        refresh_image();
    }

    // ── Clipboard image paste ────────────────────────────────────────────
    //
    // GtkTextView emits "paste-clipboard" before its built-in handler runs
    // the text paste. We probe the clipboard's content formats; if there's
    // image data, stop the signal so the text path is skipped, then async-
    // read a GdkTexture and PNG-encode it into a byte buffer.
    static void on_paste_cb(GtkWidget* view, gpointer p)
    {
        auto* self = static_cast<GtkNativeTextArea*>(p);
        if (!self->on_image_paste_ && !self->on_file_paste_)
        {
            return;
        }

        GdkClipboard* clip = gtk_widget_get_clipboard(view);
        if (!clip)
        {
            return;
        }
        GdkContentFormats* fmts = gdk_clipboard_get_formats(clip);
        if (!fmts)
        {
            return;
        }

        // GTK4 already exposes a unified "image" content type via texture.
        gboolean has_image = gdk_content_formats_contain_gtype(fmts, GDK_TYPE_TEXTURE);
        if (!has_image)
        {
            // Some sources advertise mime types only.
            const char* image_mimes[] = {
                "image/png", "image/jpeg", "image/webp", "image/bmp", "image/gif",
            };
            for (const char* m : image_mimes)
            {
                if (gdk_content_formats_contain_mime_type(fmts, m))
                {
                    has_image = TRUE;
                    break;
                }
            }
        }
        if (has_image && self->on_image_paste_)
        {
            // Suppress the default text-paste; the texture-read landing in
            // the async callback will deliver bytes via on_image_paste_.
            g_signal_stop_emission_by_name(view, "paste-clipboard");

            gdk_clipboard_read_texture_async(
                clip, nullptr, &GtkNativeTextArea::on_texture_ready_cb,
                new PendingImagePaste{self->on_image_paste_, self->alive_});
            return;
        }

        // Files copied in a file manager (Nautilus/Dolphin "Copy", not a
        // drag) advertise GDK_TYPE_FILE_LIST rather than an image type.
        if (self->on_file_paste_ && gdk_content_formats_contain_gtype(fmts, GDK_TYPE_FILE_LIST))
        {
            g_signal_stop_emission_by_name(view, "paste-clipboard");

            gdk_clipboard_read_value_async(
                clip, GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT, nullptr,
                &GtkNativeTextArea::on_file_list_ready_cb,
                new PendingFilePaste{self->on_file_paste_, self->alive_});
        }
    }

    // Reads a single clipboard-pasted GFile into a tk::FileDropPayload.
    // Mirrors ingest_native_file_drop's size/content-type logic above, minus
    // the position-based dispatch (paste has no drop point) and the
    // on_file_drop_error_ reporting (this widget has no such hook — an
    // unreadable file is just skipped, same as an unreadable dropped file
    // that never reaches a widget).
    static std::optional<tk::FileDropPayload> read_gfile_for_paste(GFile* file)
    {
        return read_gfile_payload(file);
    }

    static void on_file_list_ready_cb(GObject* source, GAsyncResult* res, gpointer p)
    {
        std::unique_ptr<PendingFilePaste> pending(static_cast<PendingFilePaste*>(p));
        if (pending->alive.expired())
        {
            return; // the text area was destroyed while the clipboard read ran
        }
        const auto* handler = &pending->handler;
        GError* err = nullptr;
        const GValue* value = gdk_clipboard_read_value_finish(GDK_CLIPBOARD(source), res, &err);
        if (!value || err)
        {
            if (err)
            {
                g_error_free(err);
            }
            return;
        }

        std::vector<tk::FileDropPayload> files;
        if (G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
        {
            GSList* list = static_cast<GSList*>(g_value_get_boxed(value));
            for (GSList* it = list; it != nullptr; it = it->next)
            {
                GFile* f = G_FILE(it->data);
                if (!g_file_is_native(f))
                {
                    // Remote file: read off the main thread, delivered as a
                    // paste of its own once it arrives.
                    const FilePasteHandler h = *handler;
                    load_remote_gfile_async(f, pending->alive,
                                            [h](RemoteFileLoad r)
                                            {
                                                if (r.payload)
                                                {
                                                    std::vector<tk::FileDropPayload> one;
                                                    one.push_back(std::move(*r.payload));
                                                    h(std::move(one));
                                                }
                                            });
                    continue;
                }
                if (auto payload = read_gfile_for_paste(f))
                {
                    files.push_back(std::move(*payload));
                }
            }
        }

        if (!files.empty())
        {
            (*handler)(std::move(files));
        }
    }

    static void on_texture_ready_cb(GObject* source, GAsyncResult* res, gpointer p)
    {
        std::unique_ptr<PendingImagePaste> pending(static_cast<PendingImagePaste*>(p));
        GError* err = nullptr;
        GdkTexture* tex = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(source), res, &err);
        if (err)
        {
            g_error_free(err);
            return;
        }
        if (!tex)
        {
            return;
        }
        if (pending->alive.expired())
        {
            g_object_unref(tex);
            return; // the text area was destroyed while the clipboard read ran
        }

        // gdk_texture_save_to_png_bytes(GdkTexture*) → GBytes* (GTK 4.6+).
        GBytes* gb = gdk_texture_save_to_png_bytes(tex);
        if (gb)
        {
            gsize len = 0;
            const guint8* raw = static_cast<const guint8*>(g_bytes_get_data(gb, &len));
            std::vector<std::uint8_t> bytes(raw, raw + len);
            pending->handler(std::move(bytes), "image/png");
            g_bytes_unref(gb);
        }
        g_object_unref(tex);
    }

    GtkWidget* overlay_;
    GtkWidget* canvas_ = nullptr;
    GtkWidget* scroll_;
    GtkWidget* view_;
    guint blink_timer_id_ = 0;
    bool rendering_ = false;
    bool refresh_pending_ = false;
    // Guards request_capture()'s pending g_idle_add — see its doc comment.
    bool capture_scheduled_ = false;
    guint capture_source_id_ = 0; // cancelled in the destructor, see the field
    // Tracks on_focus_enter_cb/on_focus_leave_cb — see caret_blink_visible()
    // above.
    bool has_focus_ = false;
    // Current canvas-caret blink phase, flipped on each blink_timer_id_
    // tick and reset to visible on every focus change — see
    // caret_blink_visible() above and on_blink_tick_cb.
    bool caret_blink_visible_ = true;
    // Rect actually applied to scroll_ by the last set_rect() call — see
    // rendered_image_rect(). Same units as set_rect()'s `r`.
    Rect applied_rect_{};
    std::unique_ptr<tk::Image> cached_image_;
    std::function<void(Rect)> on_repaint_needed_;
    GtkWidget* placeholder_label_ = nullptr;
    // Width last passed to placeholder_label_'s size-request by set_rect()
    // — natural_height() measures the placeholder at this same width so
    // the two stay in sync. 0 until the first set_rect() call.
    int placeholder_content_w_ = 0;
    GtkTextBuffer* buffer_ = nullptr;
    gulong changed_id_ = 0;
    gulong paste_id_ = 0;
    GtkCssProvider* font_css_ = nullptr;
    // Unique per-instance CSS class so font_css_'s display-wide provider (see
    // set_font_role) only ever matches this one text view, not every
    // textview on the display.
    std::string font_css_class_;
    tk::MentionColors mention_colors_{Color{0x2E, 0x3B, 0x5E}, Color{0xA8, 0xC5, 0xFF},
                                      Color{0x1F, 0x3A, 0x66}, Color{0xBF, 0xD8, 0xFF}};
    // Lazily created — CanvasFactory is a stateless-ish per-backend wrapper,
    // cheap to own here rather than threading a Surface reference through
    // just for this one rasterization call.
    std::unique_ptr<CanvasFactory> pill_factory_;
    // Small, dedicated mark-and-sweep cache for rasterized mention-pill
    // bitmaps — see the macOS backend's identical pill_cache_ comment for
    // why this is a separate small budget rather than reusing the app's
    // network-media caches. Unlike Qt, no manual per-run pruning is needed
    // here: the pin (see insert_mention()) is attached to the
    // GtkTextChildAnchor via g_object_set_data_full, which GTK already
    // releases correctly when the anchor is destroyed (mention deleted).
    tk::PixmapCache pill_cache_{4u * 1024u * 1024u, std::chrono::seconds{30}};
    // Owned by buffer_'s tag table; no manual cleanup needed. Sized (and
    // (re)created) in set_font_role() so it tracks FontRole::InlineEmoji.
    GtkTextTag* emoji_tag_ = nullptr;
    float last_height_ = 0.f;
    // Tracks the last value passed to set_visible(). Mirrors GtkWidget's
    // default-visible state on construction.
    bool visible_ = true;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<void(float)> on_height_changed_;
    ImagePasteHandler on_image_paste_;
    FilePasteHandler on_file_paste_;
    // Expires with this widget; lets async clipboard/remote-file reads
    // notice it is gone before invoking on_file_paste_.
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::function<bool(NativeTextArea::NavKey)> popup_nav_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
    std::function<bool()> on_edit_last_;
    ShortcutHandler on_shortcut_;
};

// ─────────────────────────────────────────────────────────────────────────
//  Host — owns the widget tree, paints into the GtkDrawingArea
// ─────────────────────────────────────────────────────────────────────────

namespace
{
// Bounding-box intersection; empty (w/h <= 0) when the rects don't overlap.
Rect intersect_rect(const Rect& a, const Rect& b)
{
    float x0 = std::max(a.x, b.x);
    float y0 = std::max(a.y, b.y);
    float x1 = std::min(a.right(), b.right());
    float y1 = std::min(a.bottom(), b.bottom());
    x1 = std::max(x1, x0);
    y1 = std::max(y1, y0);
    return {x0, y0, x1 - x0, y1 - y0};
}
} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  GtkPopupSurfaceHandle — GtkPopover-backed tk::PopupSurfaceHandle
// ─────────────────────────────────────────────────────────────────────────
//
// One per Host::make_popup_surface(). Mirrors the hand-rolled GtkPopover
// construction previously duplicated per popup type in each shell's
// RoomWindow.cpp (mention/slash/shortcode/gif popups) — non-autohide, since
// the caller (a focused native field elsewhere) drives visibility/dismissal
// explicitly rather than relying on GTK's own outside-click handling, which
// would otherwise steal keyboard focus from whatever field opened this.
class GtkPopupSurfaceHandle : public tk::PopupSurfaceHandle
{
public:
    GtkPopupSurfaceHandle(GtkWidget* parent_overlay, const Theme& theme)
        : parent_overlay_(parent_overlay)
    {
        popover_ = gtk_popover_new();
        gtk_widget_set_parent(popover_, parent_overlay);
        gtk_popover_set_position(GTK_POPOVER(popover_), GTK_POS_BOTTOM);
        gtk_popover_set_has_arrow(GTK_POPOVER(popover_), FALSE);
        gtk_popover_set_autohide(GTK_POPOVER(popover_), FALSE);
        surface_ = std::make_unique<Surface>(theme);
    }

    ~GtkPopupSurfaceHandle() override
    {
        uninstall_click_watch_();
        if (round_css_)
        {
            if (GdkDisplay* dpy = gdk_display_get_default())
            {
                gtk_style_context_remove_provider_for_display(dpy, GTK_STYLE_PROVIDER(round_css_));
            }
            g_object_unref(round_css_);
        }
        if (popover_)
        {
            gtk_widget_unparent(popover_);
        }
    }

    void set_root(std::unique_ptr<Widget> root) override
    {
        surface_->set_root(std::move(root));
        gtk_popover_set_child(GTK_POPOVER(popover_), surface_->widget());
    }

    // Strip the GtkPopover's own frame and padding and clip it to a rounded
    // rect, for content that paints its own rounded card; keep a drop shadow.
    void set_corner_radius(float radius_dip) override
    {
        if (radius_dip <= 0.f)
        {
            return;
        }
        char cls[48];
        std::snprintf(cls, sizeof(cls), "tk-rounded-popup-%p", static_cast<void*>(this));
        for (char* c = cls; *c; ++c)
        {
            if (*c == 'x' || *c == '.')
            {
                *c = '-';
            }
        }
        if (!round_css_)
        {
            round_css_ = gtk_css_provider_new();
            if (GdkDisplay* dpy = gdk_display_get_default())
            {
                gtk_style_context_add_provider_for_display(dpy, GTK_STYLE_PROVIDER(round_css_),
                                                           GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            }
        }
        const std::string rule =
            std::string("popover.") + cls +
            " > contents { background: none; "
            "border: none; padding: 0; border-radius: " +
            std::to_string(static_cast<int>(radius_dip + 0.5f)) +
            "px; overflow: hidden; box-shadow: 0 1px 8px rgba(0, 0, 0, 0.25); }";
        gtk_css_provider_load_from_string(round_css_, rule.c_str());
        gtk_widget_add_css_class(popover_, cls);
    }

    void set_rect(Rect anchor_world_rect, Size size, tk::PopupPlacement placement) override
    {
        // GtkPopover auto-flips to the other side when the preferred one
        // doesn't fit, so this is just the preference, not a hard fallback
        // computation like the Qt backend needs.
        gtk_popover_set_position(GTK_POPOVER(popover_), placement == tk::PopupPlacement::PreferAbove
                                                            ? GTK_POS_TOP
                                                            : GTK_POS_BOTTOM);
        gtk_widget_set_size_request(surface_->widget(), std::max(1, static_cast<int>(size.w)),
                                    std::max(1, static_cast<int>(size.h)));
        GdkRectangle r{static_cast<int>(anchor_world_rect.x), static_cast<int>(anchor_world_rect.y),
                       std::max(1, static_cast<int>(anchor_world_rect.w)),
                       std::max(1, static_cast<int>(anchor_world_rect.h))};
        gtk_popover_set_pointing_to(GTK_POPOVER(popover_), &r);
        // Explicit, not left to GTK's "resize" signal — that only fires when
        // the size actually changes, but the popup's content can change
        // (re-ranked rows, same count) without a size change.
        surface_->relayout();
    }

    void set_visible(bool visible) override
    {
        if (visible == visible_)
        {
            return;
        }
        visible_ = visible;
        if (visible)
        {
            gtk_popover_popup(GTK_POPOVER(popover_));
            // Deliberately not GTK's own autohide (see the class comment) —
            // observe presses on the shared parent overlay ourselves instead,
            // in capture phase so it fires even for a press that lands on a
            // sibling native text field/area overlay and never reaches this
            // popover's own widgets. Only watched while a caller actually
            // wants to know (on_dismiss_requested set), mirroring the Qt
            // backend's filter_installed_ guard.
            if (on_dismiss_requested && !click_controller_)
            {
                GtkGesture* click = gtk_gesture_click_new();
                gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click),
                                                           GTK_PHASE_CAPTURE);
                g_signal_connect(click, "pressed",
                                 G_CALLBACK(&GtkPopupSurfaceHandle::on_pointer_down_cb), this);
                click_controller_ = GTK_EVENT_CONTROLLER(click);
                gtk_widget_add_controller(parent_overlay_, click_controller_);
            }
        }
        else
        {
            gtk_popover_popdown(GTK_POPOVER(popover_));
            uninstall_click_watch_();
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
    static void on_pointer_down_cb(GtkGestureClick*, gint /*n_press*/, gdouble x, gdouble y,
                                   gpointer p)
    {
        auto* self = static_cast<GtkPopupSurfaceHandle*>(p);
        if (!self->visible_ || !self->popover_)
        {
            return;
        }
        graphene_rect_t bounds;
        if (!gtk_widget_compute_bounds(self->popover_, self->parent_overlay_, &bounds))
        {
            return;
        }
        graphene_point_t pt{static_cast<float>(x), static_cast<float>(y)};
        if (!graphene_rect_contains_point(&bounds, &pt))
        {
            if (self->on_dismiss_requested)
            {
                self->on_dismiss_requested();
            }
        }
    }

    void uninstall_click_watch_()
    {
        if (click_controller_)
        {
            gtk_widget_remove_controller(parent_overlay_, click_controller_);
            click_controller_ = nullptr;
        }
    }

    GtkWidget* parent_overlay_ = nullptr;
    GtkWidget* popover_ = nullptr;
    GtkCssProvider* round_css_ = nullptr;
    std::unique_ptr<Surface> surface_;
    bool visible_ = false;
    GtkEventController* click_controller_ = nullptr;
};

class Host : public tk::Host, public tk::AnimDamageSink
{
public:
    Host(GtkWidget* overlay, GtkWidget* drawing_area, const Theme& theme, bool transparent = false)
        : overlay_(overlay), drawing_area_(drawing_area), theme_(&theme),
          factory_(tk::cairo_pango::make_factory()), transparent_(transparent)
    {
    }

    // Cursor requested by the hovered tk widget (Widget::cursor()); set on
    // the surface overlay, the same widget the shells' link hooks write to.
    void apply_cursor_(tk::CursorShape shape) override
    {
        if (!overlay_)
        {
            return;
        }
        const char* name = "default";
        switch (shape)
        {
        case tk::CursorShape::Default:
            name = "default";
            break;
        case tk::CursorShape::Pointer:
            name = "pointer";
            break;
        case tk::CursorShape::Text:
            name = "text";
            break;
        case tk::CursorShape::Grab:
            name = "grab";
            break;
        case tk::CursorShape::Grabbing:
            name = "grabbing";
            break;
        case tk::CursorShape::ResizeH:
            name = "col-resize";
            break;
        }
        gtk_widget_set_cursor_from_name(overlay_, name);
    }

    // Mouse capture: only through Wayland's pointer-constraints protocol (GTK offers no pointer
    // lock of its own); on X11 this refuses and the view keeps its drag-to-look controls.
    bool apply_pointer_lock_(bool locked) override
    {
#ifdef TESSERACT_GTK_WAYLAND_LOCK
        if (!locked)
        {
            const bool was = wayland_lock_ != nullptr;
            wayland_lock_.reset();
            if (was && overlay_)
            {
                gtk_widget_set_cursor_from_name(overlay_, "default");
            }
            return false;
        }
        GtkNative* native = drawing_area_ ? gtk_widget_get_native(drawing_area_) : nullptr;
        GdkSurface* surface = native ? gtk_native_get_surface(native) : nullptr;
        if (!surface || !GDK_IS_WAYLAND_SURFACE(surface))
        {
            return false;
        }
        GdkDisplay* display = gdk_surface_get_display(surface);
        GdkDevice* pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
        auto lock = std::make_unique<tesseract::platform::WaylandPointerLock>();
        if (!pointer || !lock->lock(
                            gdk_wayland_display_get_wl_display(display),
                            gdk_wayland_surface_get_wl_surface(surface),
                            gdk_wayland_device_get_wl_pointer(pointer),
                            [this](float dx, float dy)
                            {
                                dispatch_pointer_motion(dx, dy);
                            },
                            [this]()
                            {
                                // The compositor ended it (focus moved); this runs inside the lock's callback.
                                defer_pointer_lock_lost();
                            }))
        {
            return false;
        }
        wayland_lock_ = std::move(lock);
        gtk_widget_set_cursor_from_name(overlay_, "none");
        return true;
#else
        (void)locked;
        return false;
#endif
    }

    void request_repaint() override
    {
        if (drawing_area_)
        {
            gtk_widget_queue_draw(drawing_area_);
        }
    }

    void request_relayout() override
    {
        // relayout() (below) already ends with gtk_widget_queue_draw(), so
        // no separate request_repaint() call is needed here.
        relayout();
    }

    void set_anim_cache(const tk::AnimImageCache* cache)
    {
        anim_cache_ = cache;
    }

    std::vector<FontFamilyInfo> list_font_families() override
    {
        static const std::vector<FontFamilyInfo> cached = []
        {
            std::vector<FontFamilyInfo> out;
            PangoFontFamily** fams = nullptr;
            int n = 0;
            pango_font_map_list_families(pango_cairo_font_map_get_default(), &fams, &n);
            out.reserve(n);
            for (int i = 0; i < n; ++i)
            {
                out.push_back({pango_font_family_get_name(fams[i]),
                               pango_font_family_is_monospace(fams[i]) != FALSE});
            }
            g_free(static_cast<void*>(fams));
            std::sort(out.begin(), out.end(),
                      [](const FontFamilyInfo& a, const FontFamilyInfo& b)
                      {
                          return a.name < b.name;
                      });
            return out;
        }();
        return cached;
    }

    // AnimDamageSink: record the on-screen rect of every animated image drawn
    // this paint, clipped against the current canvas clip (so a row that's
    // half-scrolled off only reports its visible slice). sync_anim_overlays_()
    // (called at the end of on_draw()) turns this into overlay widget
    // creates/updates/destroys — GTK4 has no partial-rect invalidation for a
    // single widget, but invalidating a *different*, small widget doesn't
    // touch the rest of the tree's cached render nodes, which is what this is
    // built on.
    void note_image(const tk::CacheKey& key, Rect world) override
    {
        if (!anim_cache_ || !anim_cache_->has(key) || !current_canvas_)
        {
            return;
        }
        Rect visible = intersect_rect(world, current_canvas_->clip_rect());
        if (visible.w <= 0.f || visible.h <= 0.f)
        {
            return;
        }
        const auto [slot, first] = painted_this_pass_.try_emplace(key);
        PaintedAnim& painted = slot->second;
        // One overlay per key: a second copy on screen is painted by the
        // canvas, like a covered one, so that both move.
        if (!first && (painted.world.x != world.x || painted.world.y != world.y))
        {
            painted.covered = true;
            return;
        }
        painted = {world, visible};
        // Its overlay sits above the whole canvas, so whatever is painted over
        // it from here on (menus, dialogs, tooltips, badges) would be hidden.
        tk::cairo_pango::watch_rect(*current_canvas_, visible, &painted.covered);
    }

    void paint_decoration(const tk::CacheKey& key, tk::Canvas& canvas,
                          std::function<void(tk::Canvas&)> paint) override
    {
        const auto it = painted_this_pass_.find(key);
        if (it == painted_this_pass_.end() || it->second.covered)
        {
            paint(canvas);
            return;
        }
        tk::cairo_pango::paint_unwatched(canvas, &it->second.covered, paint);
        it->second.decoration = std::move(paint);
    }

    bool draws_on_own_layer(const tk::CacheKey& key, Rect world) const override
    {
        const auto it = live_overlays_.find(key);
        return it != live_overlays_.end() && it->second.world.x == world.x &&
               it->second.world.y == world.y && it->second.world.w == world.w &&
               it->second.world.h == world.h;
    }

    // Queue a redraw of just the live per-image overlay widgets — never
    // drawing_area_ itself — for the next animation tick.
    void invalidate_anim_damage()
    {
        // A covered animation is painted by the canvas itself.
        if (anim_covered_ && drawing_area_)
        {
            gtk_widget_queue_draw(drawing_area_);
        }
        for (auto& [key, ov] : live_overlays_)
        {
            if (ov.widget)
            {
                gtk_widget_queue_draw(ov.widget);
            }
        }
    }

    // Public so the free-function draw-func trampoline (anim_overlay_draw_cb,
    // defined after this class) can call it — same reason on_draw() is public.
    void draw_anim_overlay_(cairo_t* cr, const tk::CacheKey& key)
    {
        auto it = live_overlays_.find(key);
        if (it == live_overlays_.end() || !anim_cache_)
        {
            return;
        }
        const tk::Image* frame = anim_cache_->current_frame(key);
        if (!frame)
        {
            return;
        }
        auto canvas = tk::cairo_pango::make_canvas(
            cr, static_cast<float>(gtk_widget_get_scale_factor(drawing_area_)));
        const AnimOverlay& ov = it->second;
        // Translate so the image's true origin lands correctly within this
        // small widget's own (0,0,w,h) — if the row is scrolled half off, part
        // of local_full sits outside the widget bounds and cairo's implicit
        // surface clip cuts it off with a straight edge, same as the main
        // canvas's own viewport clip does for a fully-visible row. The rounded
        // corners only ever land where they're a real image edge.
        const float ox = ov.visible.x - ov.world.x;
        const float oy = ov.visible.y - ov.world.y;
        Rect local_full{-ox, -oy, ov.world.w, ov.world.h};
        {
            ClipScope clip(*canvas, local_full, 8.0f);
            canvas->draw_image(*frame, local_full);
        }
        if (ov.decoration)
        {
            // It was recorded in the drawing area's coordinates.
            cairo_translate(cr, -ov.visible.x, -ov.visible.y);
            ov.decoration(*canvas);
        }
    }

    bool pointer_ctrl_held() const override
    {
        return (last_pointer_state_ & GDK_CONTROL_MASK) != 0;
    }

    // Called by the click gestures before dispatching press/release so that
    // pointer_ctrl_held() reflects the modifiers of the event being handled.
    void set_last_pointer_state_(GdkModifierType state)
    {
        last_pointer_state_ = state;
    }

    void post_to_ui(std::function<void()> task) override
    {
        // Heap-allocate a std::function we can hand to GLib's idle queue;
        // the callback frees it after running. g_idle_add is part of GLib
        // 2.32+, predating any GTK4 release — safe baseline.
        struct Bundle
        {
            std::function<void()> fn;
        };
        auto* bundle = new Bundle{std::move(task)};
        g_idle_add(
            [](gpointer p) -> gboolean
            {
                // Owns the bundle so it is freed even if the callback throws;
                // an exception must not unwind through GLib's C frames.
                std::unique_ptr<Bundle> b(static_cast<Bundle*>(p));
                try
                {
                    if (b->fn)
                    {
                        b->fn();
                    }
                }
                catch (const std::exception& e)
                {
                    std::fprintf(stderr, "[tk] UI task threw: %s\n", e.what());
                }
                catch (...)
                {
                    std::fprintf(stderr, "[tk] UI task threw an unknown exception\n");
                }
                return G_SOURCE_REMOVE;
            },
            bundle);
    }

    void post_delayed(int ms, std::function<void()> fn) override
    {
        // Same heap-bundle pattern as post_to_ui, but on a one-shot
        // g_timeout source so the callback fires after `ms` on the GTK
        // main loop. g_timeout_add predates GTK4 — safe baseline.
        struct Bundle
        {
            std::function<void()> fn;
        };
        auto* bundle = new Bundle{std::move(fn)};
        g_timeout_add(
            ms < 0 ? 0 : static_cast<guint>(ms),
            [](gpointer p) -> gboolean
            {
                // Owns the bundle so it is freed even if the callback throws;
                // an exception must not unwind through GLib's C frames.
                std::unique_ptr<Bundle> b(static_cast<Bundle*>(p));
                try
                {
                    if (b->fn)
                    {
                        b->fn();
                    }
                }
                catch (const std::exception& e)
                {
                    std::fprintf(stderr, "[tk] UI task threw: %s\n", e.what());
                }
                catch (...)
                {
                    std::fprintf(stderr, "[tk] UI task threw an unknown exception\n");
                }
                return G_SOURCE_REMOVE;
            },
            bundle);
    }

    bool is_network_available() const override
    {
        GNetworkMonitor* monitor = g_network_monitor_get_default();
        if (!monitor)
        {
            return true;
        }
        return g_network_monitor_get_network_available(monitor) != FALSE;
    }

    std::unique_ptr<NativeTextField> make_text_field() override
    {
        return std::make_unique<GtkNativeTextField>(overlay_, drawing_area_, occlusion_);
    }
    std::unique_ptr<NativeTextArea> make_text_area() override
    {
        return std::make_unique<GtkNativeTextArea>(overlay_, drawing_area_, occlusion_);
    }

    std::unique_ptr<tk::PopupSurfaceHandle> make_popup_surface() override
    {
        return std::make_unique<GtkPopupSurfaceHandle>(overlay_, *theme_);
    }

    std::unique_ptr<AudioPlayer> make_audio_player() override;
    std::unique_ptr<AudioCapture> make_audio_capture() override;
    std::unique_ptr<VideoPlayer> make_video_player() override;
    std::unique_ptr<AudioPlayback> make_audio_playback() override;

    std::vector<tk::DeviceListing> enumerate_audio_inputs() const override;
    std::vector<tk::DeviceListing> enumerate_audio_outputs() const override;
    std::vector<tk::DeviceListing> enumerate_cameras() const override;

    EncodedImage encode_for_send(const std::uint8_t* data, std::size_t len, bool compress) override
    {
        return encode_image_(data, len, compress);
    }

    ImageEncoder image_encoder() override
    {
        return &encode_image_;
    }

    static EncodedImage encode_image_(const std::uint8_t* data, std::size_t len, bool compress)
    {
        EncodedImage out{};
        if (!data || len == 0)
        {
            return out;
        }

        // Decode once via GdkPixbufLoader (incremental, format-sniffing).
        GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
        GError* err = nullptr;
        gboolean ok = gdk_pixbuf_loader_write(loader, data, len, &err);
        if (err)
        {
            g_error_free(err);
            err = nullptr;
        }
        if (ok)
        {
            gdk_pixbuf_loader_close(loader, &err);
        }
        if (err)
        {
            g_error_free(err);
            err = nullptr;
        }

        GdkPixbufFormat* fmt = gdk_pixbuf_loader_get_format(loader);
        GdkPixbuf* pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);
        if (!pixbuf)
        {
            g_object_unref(loader);
            return out;
        }
        g_object_ref(pixbuf); // outlive the loader
        g_object_unref(loader);

        // Bake in EXIF orientation: the JPEG re-encode below drops the tag.
        if (GdkPixbuf* upright = gdk_pixbuf_apply_embedded_orientation(pixbuf))
        {
            g_object_unref(pixbuf);
            pixbuf = upright;
        }

        const int src_w = gdk_pixbuf_get_width(pixbuf);
        const int src_h = gdk_pixbuf_get_height(pixbuf);

        if (!compress)
        {
            out.bytes.assign(data, data + len);
            std::string mime = "image/png";
            if (fmt)
            {
                // The loader's own name is not the MIME type ("svg", "heif/avif").
                gchar** types = gdk_pixbuf_format_get_mime_types(fmt);
                if (types && types[0])
                {
                    mime = types[0];
                }
                g_strfreev(types);
            }
            out.mime = mime;
            out.width = static_cast<std::uint32_t>(src_w);
            out.height = static_cast<std::uint32_t>(src_h);
            g_object_unref(pixbuf);
            return out;
        }

        // Cap to 1600×1200 preserving AR.
        constexpr int kMaxW = 1600;
        constexpr int kMaxH = 1200;
        GdkPixbuf* scaled = pixbuf;
        if (src_w > kMaxW || src_h > kMaxH)
        {
            double s = std::min(
                {1.0, static_cast<double>(kMaxW) / src_w, static_cast<double>(kMaxH) / src_h});
            int dst_w = std::max(1, static_cast<int>(std::round(src_w * s)));
            int dst_h = std::max(1, static_cast<int>(std::round(src_h * s)));
            scaled = gdk_pixbuf_scale_simple(pixbuf, dst_w, dst_h, GDK_INTERP_BILINEAR);
            g_object_unref(pixbuf);
            if (!scaled)
            {
                return EncodedImage{};
            }
        }

        // gdk-pixbuf's JPEG encoder fails outright on a pixbuf that carries an
        // alpha channel (even a fully-opaque one). Flatten onto white first so
        // PNGs (which always decode with alpha) can be compressed to JPEG.
        if (gdk_pixbuf_get_has_alpha(scaled))
        {
            const int fw = gdk_pixbuf_get_width(scaled);
            const int fh = gdk_pixbuf_get_height(scaled);
            GdkPixbuf* flat = gdk_pixbuf_new(GDK_COLORSPACE_RGB, /*has_alpha=*/FALSE, 8, fw, fh);
            if (!flat)
            {
                g_object_unref(scaled);
                return EncodedImage{};
            }
            gdk_pixbuf_fill(flat, 0xFFFFFFFF); // opaque white background
            gdk_pixbuf_composite(scaled, flat, 0, 0, fw, fh, 0.0, 0.0, 1.0, 1.0, GDK_INTERP_NEAREST,
                                 255);
            g_object_unref(scaled);
            scaled = flat;
        }

        gchar* buffer = nullptr;
        gsize buf_size = 0;
        err = nullptr;
        gboolean saved = gdk_pixbuf_save_to_buffer(scaled, &buffer, &buf_size, "jpeg", &err,
                                                   "quality", "75", NULL);
        if (!saved)
        {
            if (err)
            {
                g_error_free(err);
            }
            g_object_unref(scaled);
            return EncodedImage{};
        }

        out.bytes.assign(reinterpret_cast<const std::uint8_t*>(buffer),
                         reinterpret_cast<const std::uint8_t*>(buffer) + buf_size);
        out.mime = "image/jpeg";
        out.width = static_cast<std::uint32_t>(gdk_pixbuf_get_width(scaled));
        out.height = static_cast<std::uint32_t>(gdk_pixbuf_get_height(scaled));
        g_free(buffer);
        g_object_unref(scaled);
        return out;
    }

    void set_clipboard_text(std::string_view text) override
    {
        if (!drawing_area_)
        {
            return;
        }
        GdkDisplay* display = gtk_widget_get_display(drawing_area_);
        if (!display)
        {
            return;
        }
        GdkClipboard* cb = gdk_display_get_clipboard(display);
        if (cb)
        {
            gdk_clipboard_set_text(cb, std::string(text).c_str());
        }
    }

    void set_clipboard_secret(std::string_view text) override
    {
        if (!drawing_area_)
        {
            return;
        }
        GdkDisplay* display = gtk_widget_get_display(drawing_area_);
        GdkClipboard* cb = display ? gdk_display_get_clipboard(display) : nullptr;
        if (!cb)
        {
            return;
        }
        // The text, plus the hint clipboard managers read to skip it.
        GBytes* hint = g_bytes_new_static("secret", 6);
        GdkContentProvider* providers[] = {
            gdk_content_provider_new_typed(G_TYPE_STRING, std::string(text).c_str()),
            gdk_content_provider_new_for_bytes("x-kde-passwordManagerHint", hint),
        };
        g_bytes_unref(hint);
        GdkContentProvider* all = gdk_content_provider_new_union(providers, 2);
        gdk_clipboard_set_content(cb, all);
        g_object_unref(all);
    }

    bool set_clipboard_image(std::span<const std::uint8_t> encoded_bytes) override
    {
        if (encoded_bytes.empty() || !drawing_area_)
        {
            return false;
        }
        GdkDisplay* display = gtk_widget_get_display(drawing_area_);
        if (!display)
        {
            return false;
        }
        GdkClipboard* cb = gdk_display_get_clipboard(display);
        if (!cb)
        {
            return false;
        }

        // Decode the encoded blob straight into a GdkTexture (GTK 4.6+). Its
        // built-in loaders cover PNG/JPEG/TIFF; anything it can't decode (e.g.
        // some GIF/WebP) fails gracefully.
        GBytes* gb = g_bytes_new(encoded_bytes.data(), encoded_bytes.size());
        GError* err = nullptr;
        GdkTexture* tex = gdk_texture_new_from_bytes(gb, &err);
        if (err)
        {
            g_error_free(err);
        }

        // An animated GIF/WebP also goes out as its original bytes so apps
        // that understand it keep the animation; the texture stays the
        // fallback for the rest.
        std::string anim_mime;
        if (tk::bytes_may_be_animated(encoded_bytes))
        {
            const std::string_view m = tk::sniff_image_mime(encoded_bytes);
            if (m == "image/gif" || m == "image/webp")
            {
                anim_mime = std::string(m);
            }
        }
        GdkContentProvider* anim_provider =
            anim_mime.empty() ? nullptr : gdk_content_provider_new_for_bytes(anim_mime.c_str(), gb);
        g_bytes_unref(gb);

        GdkContentProvider* tex_provider =
            tex ? gdk_content_provider_new_typed(GDK_TYPE_TEXTURE, tex) : nullptr;
        if (tex)
        {
            g_object_unref(tex);
        }
        if (!tex_provider && !anim_provider)
        {
            return false;
        }
        GdkContentProvider* provider = nullptr;
        if (tex_provider && anim_provider)
        {
            GdkContentProvider* both[] = {anim_provider, tex_provider};
            provider = gdk_content_provider_new_union(both, 2);
        }
        else
        {
            provider = tex_provider ? tex_provider : anim_provider;
        }
        const bool ok = gdk_clipboard_set_content(cb, provider);
        g_object_unref(provider);
        return ok;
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
    // Destroys the widget tree while the GTK widgets it overlays are still
    // alive (see Surface::~Surface).
    void release_root()
    {
        root_.reset();
    }
    const Theme& theme() const override
    {
        return *theme_;
    }
    void set_theme(const Theme& t)
    {
        theme_ = &t;
    }
    CanvasFactory& factory()
    {
        return *factory_;
    }

    void relayout()
    {
        if (!root_ || !drawing_area_)
        {
            return;
        }
        int w = gtk_widget_get_width(drawing_area_);
        int h = gtk_widget_get_height(drawing_area_);
        LayoutCtx ctx{*factory_, *theme_};
        Rect bounds{0, 0, static_cast<float>(std::max(0, w)), static_cast<float>(std::max(0, h))};
        begin_relayout_pass_();
        root_->measure(ctx, {bounds.w, bounds.h});
        root_->arrange(ctx, bounds);
        end_relayout_pass_();
        for (auto& cb : layout_listeners_)
        {
            cb();
        }
        gtk_widget_queue_draw(drawing_area_);
    }

    void add_layout_listener(std::function<void()> cb)
    {
        layout_listeners_.push_back(std::move(cb));
    }

    void set_on_file_drop_error(FileDropErrorHandler cb)
    {
        on_file_drop_error_ = std::move(cb);
    }

    // Read a single dropped GFile and forward it into the widget tree via
    // the shared Host::dispatch_file_drop. Returns true if some widget
    // claimed it. Used to iterate over multi-file drops. `pos` is the drop
    // location in the same widget-local space motion_cb/click_pressed_cb
    // already use for tk::Point — no conversion needed.
    bool ingest_native_file_drop(GFile* file, tk::Point pos)
    {
        // A surface that isn't currently shown (e.g. the Settings window
        // while a different top-level has focus) shouldn't process a drop
        // even if its GtkDropTarget is still registered.
        if (!file || !drawing_area_ || !gtk_widget_get_visible(drawing_area_))
        {
            return false;
        }

        if (!g_file_is_native(file))
        {
            // Remote file (sftp://, smb://, ...): the drop is accepted now,
            // the bytes are fetched off the main thread and dispatched to
            // the drop point when they arrive.
            load_remote_gfile_async(file, alive_,
                                    [this, pos](RemoteFileLoad r)
                                    {
                                        if (r.payload)
                                        {
                                            dispatch_file_drop(pos, *r.payload);
                                        }
                                        else if (on_file_drop_error_)
                                        {
                                            on_file_drop_error_(
                                                r.kio_fuse_missing
                                                    ? tk::tr("Could not read the remote file (is "
                                                             "kio-fuse installed?)")
                                                    : tk::tr("Could not read file"));
                                        }
                                    });
            return true;
        }

        GError* err = nullptr;
        GFileInfo* info = g_file_query_info(file,
                                            G_FILE_ATTRIBUTE_STANDARD_SIZE
                                            "," G_FILE_ATTRIBUTE_STANDARD_NAME
                                            "," G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                                            G_FILE_QUERY_INFO_NONE, nullptr, &err);
        if (err)
        {
            g_error_free(err);
            err = nullptr;
        }
        if (!info)
        {
            if (on_file_drop_error_)
            {
                on_file_drop_error_(tk::tr("Could not read file"));
            }
            return false;
        }
        const goffset sz = g_file_info_get_size(info);
        if (sz <= 0 || std::cmp_greater(sz, kMaxDroppedFileBytes))
        {
            g_object_unref(info);
            return false;
        }

        GBytes* gb = g_file_load_bytes(file, nullptr, nullptr, &err);
        if (err)
        {
            g_error_free(err);
            err = nullptr;
        }
        if (!gb)
        {
            if (on_file_drop_error_)
            {
                on_file_drop_error_(tk::tr("Could not read file"));
            }
            g_object_unref(info);
            return false;
        }

        gsize len = 0;
        gconstpointer data = g_bytes_get_data(gb, &len);
        if (!data || len == 0)
        {
            g_bytes_unref(gb);
            g_object_unref(info);
            return false;
        }

        const char* declared = g_file_info_get_content_type(info);
        gchar* guessed = g_content_type_guess(g_file_info_get_name(info),
                                              static_cast<const guchar*>(data), len, nullptr);
        const char* content_type = declared ? declared : guessed;

        gchar* mime_c = content_type ? g_content_type_get_mime_type(content_type) : nullptr;
        std::string mime = mime_c ? mime_c : "application/octet-stream";

        std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(data),
                                        static_cast<const std::uint8_t*>(data) + len);

        char* basename = g_file_get_basename(file);
        std::string filename = basename ? basename : "";
        if (basename)
        {
            g_free(basename);
        }

        tk::FileDropPayload payload{std::move(bytes), std::move(mime), std::move(filename)};
        const bool claimed = dispatch_file_drop(pos, payload) != nullptr;

        if (mime_c)
        {
            g_free(mime_c);
        }
        if (guessed)
        {
            g_free(guessed);
        }
        g_bytes_unref(gb);
        g_object_unref(info);
        return claimed;
    }

    // Drag-hover entry points for the GtkDropTarget "motion"/"leave"
    // callbacks (plain free functions, not Host members — need a public
    // wrapper around the protected shared dispatch, mirroring
    // ingest_native_file_drop above).
    Widget* on_native_drag_hover(Point world)
    {
        return dispatch_native_drag_hover(world);
    }
    void on_native_drag_leave()
    {
        dispatch_native_drag_leave();
    }

    void on_draw(cairo_t* cr, int w, int h)
    {
        if (!root_)
        {
            return;
        }
        auto canvas = tk::cairo_pango::make_canvas(
            cr, static_cast<float>(gtk_widget_get_scale_factor(drawing_area_)));
        canvas->clear(transparent_ ? Color{0, 0, 0, 0} : theme_->palette.bg);
        pending_popup_.reset();
        pending_popup_trigger_.reset();
        painted_this_pass_.clear();
        current_canvas_ = canvas.get();
        run_pre_paint_hook_();
        PaintCtx ctx{*canvas, *factory_, *theme_, this, this};
        root_->paint(ctx);
        popup_ = pending_popup_;
        popup_trigger_ = pending_popup_trigger_;
        refresh_popup_shield_();
        root_->paint_overlay(ctx);
        const Rect surface_bounds{0, 0, static_cast<float>(w), static_cast<float>(h)};
        paint_tooltip_overlay(ctx, surface_bounds);
        paint_focus_overlay(ctx);
        paint_toast_overlay(ctx, surface_bounds);
        paint_drag_overlay(ctx, surface_bounds);
        current_canvas_ = nullptr;
        sync_anim_overlays_();
    }

    void on_resize(int /*w*/, int /*h*/)
    {
        relayout();
    }

    void on_pointer_down(double x, double y)
    {
        dispatch_pointer_down({static_cast<float>(x), static_cast<float>(y)});
    }

    void on_right_click(double x, double y)
    {
        if (!root_)
        {
            return;
        }
        Point pt{static_cast<float>(x), static_cast<float>(y)};
        if (dispatch_right_click(pt))
        {
            request_repaint();
        }
    }

    void on_pointer_up(double x, double y)
    {
        dispatch_pointer_up({static_cast<float>(x), static_cast<float>(y)});
    }

    void on_pointer_move(double x, double y)
    {
        dispatch_pointer_move({static_cast<float>(x), static_cast<float>(y)});
    }

    void on_pointer_leave()
    {
        dispatch_pointer_leave();
    }

    void on_wheel(double x, double y, double dx, double dy, bool is_touchpad = false)
    {
        fire_user_activity_();
        if (!root_)
        {
            return;
        }
        // GTK reports dy as "scrolled toward the bottom of the page",
        // matching our positive-dy-scrolls-down convention. The wheel
        // event itself doesn't carry a position; we use the last pointer
        // location captured by the motion controller. As a fallback when
        // we never received a motion event, drop into the centre of the
        // surface so wheel still hits the listview.
        if (x < 0 || y < 0)
        {
            x = gtk_widget_get_width(drawing_area_) * 0.5;
            y = gtk_widget_get_height(drawing_area_) * 0.5;
        }
        if (dispatch_wheel({static_cast<float>(x), static_cast<float>(y)}, static_cast<float>(dx),
                           static_cast<float>(dy), is_touchpad))
        {
            request_repaint();
            on_pointer_move(x, y);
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

    void cache_pointer_pos(double x, double y)
    {
        last_pointer_x_ = x;
        last_pointer_y_ = y;
    }
    double last_pointer_x() const
    {
        return last_pointer_x_;
    }
    double last_pointer_y() const
    {
        return last_pointer_y_;
    }

    GtkWidget* overlay() const
    {
        return overlay_;
    }

    void detach_widgets()
    {
        // Tear down every live overlay first — overlay_ is what
        // gtk_overlay_remove_overlay needs, and it's about to go null.
        for (auto& [key, ov] : live_overlays_)
        {
            if (overlay_ && ov.widget)
            {
                gtk_overlay_remove_overlay(GTK_OVERLAY(overlay_), ov.widget);
            }
        }
        live_overlays_.clear();
        if (overlay_ && popup_shield_)
        {
            gtk_overlay_remove_overlay(GTK_OVERLAY(overlay_), popup_shield_);
        }
        popup_shield_ = nullptr;
        overlay_ = nullptr;
        drawing_area_ = nullptr;
    }

protected:
    Widget* input_root_() const override
    {
        return root_.get();
    }

public:
    std::uint16_t supported_emoji_version() override
    {
        return tk::cached_emoji_version(
            []
            {
                return tk::cairo_pango::make_factory();
            });
    }

protected:
    // Announces ordinary tk-level Tab-focus moves to AT-SPI/Orca — without
    // this, only ListView/GridView row navigation was ever reported (see
    // notify_current_row() in gtk_accessible.cpp), and nothing (a plain
    // Button, a TextField/TextArea) landing tk-level keyboard focus was
    // announced at all. See tk::Host::on_focus_changed_'s doc comment.
    void on_focus_changed_(Widget* /*old*/, Widget* now) override
    {
        notify_focus_changed(overlay_, now);
    }

    void on_announce_(const std::string& text, Politeness p) override
    {
        tk::gtk4::announce(overlay_, text, p == Politeness::Assertive);
    }

private:
    // Diff painted_this_pass_ (freshly rebuilt this on_draw()) against
    // live_overlays_ and create/reposition/destroy overlay widgets to match.
    // Defined after the anim_overlay_draw_cb/anim_overlay_draw_ctx_free
    // trampolines below, which it references.
    void sync_anim_overlays_();

    // Shows/positions/restacks popup_shield_ when the open popup changed or
    // moved, or a native control registered — see GtkOcclusionRegistry.
    void refresh_popup_shield_()
    {
        const Widget* p = popup();
        const Rect r = p ? p->bounds() : Rect{};
        if (!occlusion_->dirty && p == shield_popup_ && r.x == shield_rect_.x &&
            r.y == shield_rect_.y && r.w == shield_rect_.w && r.h == shield_rect_.h)
        {
            return;
        }
        occlusion_->dirty = false;
        shield_popup_ = p;
        shield_rect_ = r;
        if (!overlay_)
        {
            return;
        }
        if (!p)
        {
            if (popup_shield_)
            {
                gtk_widget_set_visible(popup_shield_, FALSE);
            }
            return;
        }
        ensure_popup_shield_();
        position_anim_overlay_(popup_shield_, r);
        gtk_widget_set_visible(popup_shield_, TRUE);
        gtk_widget_insert_before(popup_shield_, overlay_, nullptr);
        const std::vector<GtkOcclusionClient*> clients = occlusion_->clients;
        for (GtkOcclusionClient* c : clients)
        {
            c->raise_if_popup_owned(overlay_);
        }
    }
    // Creates popup_shield_ on first use. Defined after the pointer
    // callbacks it attaches.
    void ensure_popup_shield_();

    // Shared by both the create and reposition paths in sync_anim_overlays_.
    static void position_anim_overlay_(GtkWidget* w, const Rect& visible)
    {
        gtk_widget_set_margin_start(w, static_cast<int>(std::floor(visible.x)));
        gtk_widget_set_margin_top(w, static_cast<int>(std::floor(visible.y)));
        gtk_widget_set_size_request(w, static_cast<int>(std::ceil(visible.w)),
                                    static_cast<int>(std::ceil(visible.h)));
    }

    GtkWidget* overlay_;
#ifdef TESSERACT_GTK_WAYLAND_LOCK
    std::unique_ptr<tesseract::platform::WaylandPointerLock>
        wayland_lock_; // see apply_pointer_lock_
#endif
    // Expires with the Host; lets worker-thread results (remote file drops)
    // notice the Host is gone before touching it.
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    GtkWidget* drawing_area_;
    const Theme* theme_;
    std::unique_ptr<CanvasFactory> factory_;
    bool transparent_ = false;
    // Declared before root_ so it outlives every native control root_'s
    // widgets own (they unregister from it on destruction).
    std::shared_ptr<GtkOcclusionRegistry> occlusion_ = std::make_shared<GtkOcclusionRegistry>();
    GtkWidget* popup_shield_ = nullptr;    // owned by overlay_
    const Widget* shield_popup_ = nullptr; // identity only, never deref'd
    Rect shield_rect_{};
    std::unique_ptr<Widget> root_;
    std::vector<std::function<void()>> layout_listeners_;
    double last_pointer_x_ = -1;
    double last_pointer_y_ = -1;
    GdkModifierType last_pointer_state_ = static_cast<GdkModifierType>(0);
    FileDropErrorHandler on_file_drop_error_;
    const tk::AnimImageCache* anim_cache_ = nullptr;

    // Valid only during on_draw()'s call into root_->paint(ctx); note_image()
    // reads it to clip an animated image's reported rect against the current
    // viewport before deciding whether/where to place its overlay.
    Canvas* current_canvas_ = nullptr;

    struct PaintedAnim
    {
        Rect world;           // full image rect as reported by note_image
        Rect visible;         // world clipped against the viewport this pass
        bool covered = false; // something was painted over it
        std::function<void(tk::Canvas&)> decoration;
    };
    bool anim_covered_ = false;
    // Scratch, rebuilt every on_draw(); consumed and left populated by
    // sync_anim_overlays_() (overwritten wholesale next on_draw(), so it
    // doesn't need clearing there).
    std::unordered_map<tk::CacheKey, PaintedAnim, tk::CacheKeyHash> painted_this_pass_;

    struct AnimOverlay
    {
        GtkWidget* widget = nullptr;
        Rect world;
        Rect visible;
        std::function<void(tk::Canvas&)> decoration;
    };
    // Persists across paints — this is the whole point. One entry per
    // currently-animating, currently-visible image; bounded in practice by
    // how many such images can be on screen at once, not by list length.
    std::unordered_map<tk::CacheKey, AnimOverlay, tk::CacheKeyHash> live_overlays_;
};

// ─────────────────────────────────────────────────────────────────────────
//  Surface — public glue
// ─────────────────────────────────────────────────────────────────────────

namespace
{

// Trampolines from GTK signal callbacks into the Host.

void draw_cb(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer p)
{
    static_cast<Host*>(p)->on_draw(cr, w, h);
}

// Per-overlay draw-func context. Heap-allocated in
// Host::sync_anim_overlays_(), freed via anim_overlay_draw_ctx_free when the
// overlay widget itself is destroyed (gtk_drawing_area_set_draw_func's
// GDestroyNotify), so its lifetime is tied to the widget's, not the Host's.
struct AnimOverlayDrawCtx
{
    Host* host = nullptr;
    tk::CacheKey key;
};

void anim_overlay_draw_cb(GtkDrawingArea*, cairo_t* cr, int /*w*/, int /*h*/, gpointer p)
{
    auto* ctx = static_cast<AnimOverlayDrawCtx*>(p);
    ctx->host->draw_anim_overlay_(cr, ctx->key);
}

void anim_overlay_draw_ctx_free(gpointer p)
{
    delete static_cast<AnimOverlayDrawCtx*>(p);
}

// Registered once for the whole display, mirroring the compact-entry CSS
// pattern above (GtkNativeTextField::set_compact) — a plain GtkDrawingArea
// shouldn't have a themed background painted behind its transparent content.
void ensure_anim_overlay_css()
{
    static bool installed = false;
    if (installed)
    {
        return;
    }
    installed = true;
    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, ".tesseract-anim-overlay { background: none; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

void resize_cb(GtkDrawingArea*, int w, int h, gpointer p)
{
    static_cast<Host*>(p)->on_resize(w, h);
}

// GTK4 forwards its GdkSurface's scale-factor changes (monitor move, OS
// scaling-setting change) onto the widget's own "scale-factor" property —
// fires whenever this drawing area's effective scale changes, including
// before first realize (initial mount at whatever scale the surface starts
// at). Pushes the new scale through the whole widget tree so native-control
// image captures (tk::NativeTextField/NativeTextArea) don't stay
// stale/blurry — see Widget::apply_scale_change()'s doc comment in widget.h.
void scale_factor_cb(GObject* obj, GParamSpec*, gpointer p)
{
    auto* host = static_cast<Host*>(p);
    const int scale = gtk_widget_get_scale_factor(GTK_WIDGET(obj));
    if (Widget* r = host->root())
    {
        r->apply_scale_change(static_cast<float>(scale));
    }
}

void click_pressed_cb(GtkGestureClick* g, int /*n_press*/, double x, double y, gpointer p)
{
    auto* host = static_cast<Host*>(p);
    host->set_last_pointer_state_(
        gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g)));
    host->on_pointer_down(x, y);
}

void click_released_cb(GtkGestureClick* g, int /*n_press*/, double x, double y, gpointer p)
{
    auto* host = static_cast<Host*>(p);
    host->set_last_pointer_state_(
        gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g)));
    host->on_pointer_up(x, y);
}

void click_pressed_secondary_cb(GtkGestureClick*, int /*n_press*/, double x, double y, gpointer p)
{
    static_cast<Host*>(p)->on_right_click(x, y);
}

void motion_cb(GtkEventControllerMotion*, double x, double y, gpointer p)
{
    Host* host = static_cast<Host*>(p);
    host->cache_pointer_pos(x, y);
    host->on_pointer_move(x, y);
}

void leave_cb(GtkEventControllerMotion*, gpointer p)
{
    static_cast<Host*>(p)->on_pointer_leave();
}

gboolean scroll_cb(GtkEventControllerScroll* controller, double dx, double dy, gpointer p)
{
    Host* host = static_cast<Host*>(p);
    const bool is_touchpad =
        gtk_event_controller_scroll_get_unit(controller) == GDK_SCROLL_UNIT_SURFACE;
    if (is_touchpad)
    {
        // Surface-unit deltas are already near-pixel — no notch scaling.
        host->on_wheel(host->last_pointer_x(), host->last_pointer_y(), dx, dy, true);
    }
    else
    {
        // Wheel-unit scroll reports 1.0 per notch; scale to px like Qt/Win32
        // (90 px/notch).
        host->on_wheel(host->last_pointer_x(), host->last_pointer_y(), dx * 90.0, dy * 90.0, false);
    }
    return TRUE;
}

// Popup shield (see GtkOcclusionRegistry): its controllers run the drawing
// area's own callbacks, translated from shield-local to drawing-area
// coordinates.
void shield_to_canvas(GtkEventController* c, double& x, double& y)
{
    GtkWidget* shield = gtk_event_controller_get_widget(c);
    GtkWidget* overlay = gtk_widget_get_parent(shield);
    GtkWidget* canvas = overlay ? gtk_overlay_get_child(GTK_OVERLAY(overlay)) : nullptr;
    const graphene_point_t in = GRAPHENE_POINT_INIT(static_cast<float>(x), static_cast<float>(y));
    graphene_point_t out;
    if (canvas && gtk_widget_compute_point(shield, canvas, &in, &out))
    {
        x = out.x;
        y = out.y;
    }
}

void shield_click_pressed_cb(GtkGestureClick* g, int n_press, double x, double y, gpointer p)
{
    shield_to_canvas(GTK_EVENT_CONTROLLER(g), x, y);
    click_pressed_cb(g, n_press, x, y, p);
}

void shield_click_released_cb(GtkGestureClick* g, int n_press, double x, double y, gpointer p)
{
    shield_to_canvas(GTK_EVENT_CONTROLLER(g), x, y);
    click_released_cb(g, n_press, x, y, p);
}

void shield_click_pressed_secondary_cb(GtkGestureClick* g, int n_press, double x, double y,
                                       gpointer p)
{
    shield_to_canvas(GTK_EVENT_CONTROLLER(g), x, y);
    click_pressed_secondary_cb(g, n_press, x, y, p);
}

void shield_motion_cb(GtkEventControllerMotion* m, double x, double y, gpointer p)
{
    shield_to_canvas(GTK_EVENT_CONTROLLER(m), x, y);
    motion_cb(m, x, y, p);
}

} // namespace

void Host::ensure_popup_shield_()
{
    if (popup_shield_ || !overlay_)
    {
        return;
    }
    // Draws nothing (no draw func); opacity 0 is belt-and-braces. Mirrors
    // the drawing area's controller set in Surface::Surface. scroll_cb reads
    // the pointer position motion cached, so it needs no translation.
    GtkWidget* w = gtk_drawing_area_new();
    gtk_widget_set_opacity(w, 0.0);
    gtk_widget_set_can_focus(w, FALSE);
    gtk_widget_set_focusable(w, FALSE);
    gtk_widget_set_halign(w, GTK_ALIGN_START);
    gtk_widget_set_valign(w, GTK_ALIGN_START);
    gtk_widget_set_visible(w, FALSE);

    GtkGesture* click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    g_signal_connect(click, "pressed", G_CALLBACK(&shield_click_pressed_cb), this);
    g_signal_connect(click, "released", G_CALLBACK(&shield_click_released_cb), this);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(click));

    GtkGesture* click_secondary = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click_secondary), GDK_BUTTON_SECONDARY);
    g_signal_connect(click_secondary, "pressed", G_CALLBACK(&shield_click_pressed_secondary_cb),
                     this);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(click_secondary));

    GtkEventController* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(&shield_motion_cb), this);
    g_signal_connect(motion, "leave", G_CALLBACK(&leave_cb), this);
    gtk_widget_add_controller(w, motion);

    GtkEventController* scroll =
        gtk_event_controller_scroll_new(static_cast<GtkEventControllerScrollFlags>(
            GTK_EVENT_CONTROLLER_SCROLL_VERTICAL | GTK_EVENT_CONTROLLER_SCROLL_HORIZONTAL));
    g_signal_connect(scroll, "scroll", G_CALLBACK(&scroll_cb), this);
    gtk_widget_add_controller(w, scroll);

    gtk_overlay_add_overlay(GTK_OVERLAY(overlay_), w);
    popup_shield_ = w;
}

namespace
{

Key key_from_gdk(guint keyval)
{
    switch (keyval)
    {
    case GDK_KEY_Escape:
        return Key::Escape;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
    case GDK_KEY_ISO_Enter:
        return Key::Enter;
    case GDK_KEY_space:
        return Key::Space;
    case GDK_KEY_Tab:
        return Key::Tab;
    case GDK_KEY_ISO_Left_Tab:
        return Key::Backtab;
    case GDK_KEY_KP_Up:
    case GDK_KEY_Up:
        return Key::Up;
    case GDK_KEY_KP_Down:
    case GDK_KEY_Down:
        return Key::Down;
    case GDK_KEY_KP_Left:
    case GDK_KEY_Left:
        return Key::Left;
    case GDK_KEY_KP_Right:
    case GDK_KEY_Right:
        return Key::Right;
    case GDK_KEY_KP_Home:
    case GDK_KEY_Home:
        return Key::Home;
    case GDK_KEY_KP_End:
    case GDK_KEY_End:
        return Key::End;
    case GDK_KEY_KP_Page_Up:
    case GDK_KEY_Page_Up:
        return Key::PageUp;
    case GDK_KEY_KP_Page_Down:
    case GDK_KEY_Page_Down:
        return Key::PageDown;
    case GDK_KEY_BackSpace:
        return Key::Backspace;
    case GDK_KEY_KP_Delete:
    case GDK_KEY_Delete:
        return Key::Delete;
    case GDK_KEY_Menu:
        return Key::Menu;
    case GDK_KEY_F10:
        return Key::F10;
    case GDK_KEY_F1:
        return Key::F1;
    default:
        return Key::Unknown;
    }
}

std::string character_text_from_gdk(guint keyval)
{
    gunichar ch = gdk_keyval_to_unicode(keyval);
    if (ch == 0 || !g_unichar_isprint(ch))
    {
        return {};
    }

    char buf[7]{};
    int len = g_unichar_to_utf8(ch, buf);
    return len > 0 ? std::string(buf, static_cast<std::size_t>(len)) : std::string{};
}

// XKB hardware keycodes: layout-independent key positions.
PhysicalKey physical_key_from_keycode(guint keycode)
{
    switch (keycode)
    {
    case 25:
        return PhysicalKey::W;
    case 65:
        return PhysicalKey::Space;
    case 38:
        return PhysicalKey::A;
    case 39:
        return PhysicalKey::S;
    case 40:
        return PhysicalKey::D;
    case 50:
        return PhysicalKey::ShiftLeft;
    case 62:
        return PhysicalKey::ShiftRight;
    case 37:
        return PhysicalKey::ControlLeft;
    case 111:
        return PhysicalKey::Up;
    case 116:
        return PhysicalKey::Down;
    case 113:
        return PhysicalKey::Left;
    case 114:
        return PhysicalKey::Right;
    default:
        return PhysicalKey::Unknown;
    }
}

KeyEvent translate_key_event(guint keyval, GdkModifierType state)
{
    KeyEvent out{};
    out.key = key_from_gdk(keyval);
    out.ctrl = state & GDK_CONTROL_MASK;
    out.shift = state & GDK_SHIFT_MASK;
    out.alt = state & GDK_ALT_MASK;
    out.meta = state & GDK_META_MASK;
    if (out.key == Key::Unknown)
    {
        out.text = character_text_from_gdk(keyval);
        if (!out.text.empty())
        {
            out.key = Key::Character;
        }
    }
    return out;
}

// For a Ctrl/Meta shortcut on a non-Latin layout (Cyrillic, Greek, ...),
// the keyval is the layout's own letter — Ctrl+C arrives as Cyrillic_es —
// so shared shortcut matching on 'c' would never fire. Mirror GTK's own
// accelerator matching: find a Latin letter on the same physical key in
// any installed layout group. Returns `keyval` unchanged when there's none.
guint latin_shortcut_keyval(guint keyval, guint keycode)
{
    // Only a non-Latin letter needs the keymap lookup — skip it for ASCII,
    // named keys (Ctrl+arrows, Ctrl+Tab autorepeat) and anything else.
    if (keyval < 0x80 || key_from_gdk(keyval) != Key::Unknown ||
        !g_unichar_isalpha(gdk_keyval_to_unicode(keyval)))
    {
        return keyval;
    }
    GdkDisplay* display = gdk_display_get_default();
    GdkKeymapKey* keys = nullptr;
    guint* keyvals = nullptr;
    int n = 0;
    if (!display || !gdk_display_map_keycode(display, keycode, &keys, &keyvals, &n))
    {
        return keyval;
    }
    guint latin = keyval;
    for (int i = 0; i < n; ++i)
    {
        if (keys[i].level == 0 && keyvals[i] < 0x80 &&
            g_ascii_isalpha(static_cast<gchar>(keyvals[i])))
        {
            latin = keyvals[i];
            break;
        }
    }
    g_free(keys);
    g_free(keyvals);
    return latin;
}

gboolean key_pressed_cb(GtkEventControllerKey*, guint keyval, guint keycode, GdkModifierType state,
                        gpointer p)
{
    Host* host = static_cast<Host*>(p);
    if (!host)
    {
        return FALSE;
    }
    if (state & (GDK_CONTROL_MASK | GDK_META_MASK))
    {
        keyval = latin_shortcut_keyval(keyval, keycode);
    }
    KeyEvent event = translate_key_event(keyval, state);
    event.physical = physical_key_from_keycode(keycode);
    // A modifier has a physical key but no logical one; the pointer-lock owner needs it.
    if (event.key == Key::Unknown &&
        !(event.physical != PhysicalKey::Unknown && host->pointer_locked()))
    {
        return FALSE;
    }
    return host->on_key_down(event) ? TRUE : FALSE;
}

gboolean key_released_cb(GtkEventControllerKey*, guint keyval, guint keycode, GdkModifierType state,
                         gpointer p)
{
    Host* host = static_cast<Host*>(p);
    if (!host)
    {
        return FALSE;
    }
    if (state & (GDK_CONTROL_MASK | GDK_META_MASK))
    {
        keyval = latin_shortcut_keyval(keyval, keycode);
    }
    KeyEvent event = translate_key_event(keyval, state);
    event.physical = physical_key_from_keycode(keycode);
    if (event.key == Key::Unknown && event.physical == PhysicalKey::Unknown)
    {
        return FALSE;
    }
    return host->on_key_up(event) ? TRUE : FALSE;
}

void focus_leave_cb(GtkEventControllerFocus*, gpointer p)
{
    if (Host* host = static_cast<Host*>(p))
    {
        host->on_keys_released();
    }
}

// GtkDropTarget "drop" signal. Receives a GValue holding either a
// GdkFileList (multi-file drag from Nautilus) or a single GFile (URI
// drag from Firefox etc.). Iterates over every dropped file; the shell
// dispatches by mime.
gboolean drop_cb(GtkDropTarget* /*target*/, const GValue* value, double x, double y, gpointer p)
{
    Host* host = static_cast<Host*>(p);
    if (!host || !value)
    {
        return FALSE;
    }

    host->on_native_drag_leave();

    const tk::Point pos{static_cast<float>(x), static_cast<float>(y)};
    bool any = false;
    if (G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
    {
        GSList* list = static_cast<GSList*>(g_value_get_boxed(value));
        for (GSList* it = list; it != nullptr; it = it->next)
        {
            GFile* f = G_FILE(it->data);
            if (host->ingest_native_file_drop(f, pos))
            {
                any = true;
            }
        }
    }
    else if (G_VALUE_HOLDS(value, G_TYPE_FILE))
    {
        GFile* f = G_FILE(g_value_get_object(value));
        if (host->ingest_native_file_drop(f, pos))
        {
            any = true;
        }
    }
    return any ? TRUE : FALSE;
}

GdkDragAction drop_enter_cb(GtkDropTarget* /*target*/, double /*x*/, double /*y*/, gpointer p)
{
    return p ? GDK_ACTION_COPY : static_cast<GdkDragAction>(0);
}

// GtkDropTarget "motion" signal — fires continuously as the drag moves over
// the target. Feeds the shared per-widget drag-hover dispatch (the
// per-widget replacement for the old whole-surface "Drop to attach"
// overlay); the OS-level accept/reject decision stays in drop_enter_cb.
GdkDragAction drop_motion_cb(GtkDropTarget* /*target*/, double x, double y, gpointer p)
{
    Host* host = static_cast<Host*>(p);
    if (host)
    {
        host->on_native_drag_hover({static_cast<float>(x), static_cast<float>(y)});
        return GDK_ACTION_COPY;
    }
    return static_cast<GdkDragAction>(0);
}

void drop_leave_cb(GtkDropTarget* /*target*/, gpointer p)
{
    Host* host = static_cast<Host*>(p);
    if (host)
    {
        host->on_native_drag_leave();
    }
}

} // namespace

void Host::sync_anim_overlays_()
{
    anim_covered_ = false;
    // The base paint may have left a frame out, or in, for the overlays as
    // they were: paint once more when that changes.
    bool repaint = false;
    for (auto it = painted_this_pass_.begin(); it != painted_this_pass_.end();)
    {
        if (it->second.covered)
        {
            anim_covered_ = true;
            repaint = repaint || live_overlays_.contains(it->first);
            it = painted_this_pass_.erase(it);
        }
        else
        {
            ++it;
        }
    }
    // Destroy overlays for keys that weren't (re-)painted this pass — the row
    // scrolled off, the image stopped animating, or the row was removed.
    for (auto it = live_overlays_.begin(); it != live_overlays_.end();)
    {
        if (!painted_this_pass_.contains(it->first))
        {
            if (overlay_ && it->second.widget)
            {
                gtk_overlay_remove_overlay(GTK_OVERLAY(overlay_), it->second.widget);
            }
            it = live_overlays_.erase(it);
        }
        else
        {
            ++it;
        }
    }

    if (!overlay_)
    {
        return;
    }

    // Create or reposition/resize an overlay for every key painted this pass.
    for (auto& [key, painted] : painted_this_pass_)
    {
        auto it = live_overlays_.find(key);
        if (it == live_overlays_.end())
        {
            ensure_anim_overlay_css();
            GtkWidget* w = gtk_drawing_area_new();
            gtk_widget_set_can_target(w, FALSE); // must not steal clicks/hover
            gtk_widget_set_can_focus(w, FALSE);  // from the row underneath
            gtk_widget_set_halign(w, GTK_ALIGN_START);
            gtk_widget_set_valign(w, GTK_ALIGN_START);
            gtk_widget_add_css_class(w, "tesseract-anim-overlay");
            auto* dctx = new AnimOverlayDrawCtx{this, key};
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(w), &anim_overlay_draw_cb, dctx,
                                           &anim_overlay_draw_ctx_free);
            gtk_overlay_add_overlay(GTK_OVERLAY(overlay_), w);
            position_anim_overlay_(w, painted.visible);
            live_overlays_[key] = {w, painted.world, painted.visible, painted.decoration};
            repaint = true;
        }
        else
        {
            const Rect& was = it->second.world;
            repaint = repaint || was.x != painted.world.x || was.y != painted.world.y ||
                      was.w != painted.world.w || was.h != painted.world.h;
            position_anim_overlay_(it->second.widget, painted.visible);
            it->second.world = painted.world;
            it->second.visible = painted.visible;
            it->second.decoration = painted.decoration;
        }
    }
    if (repaint)
    {
        // Posted: a redraw queued from inside the draw function is dropped.
        post_to_ui(
            [alive = std::weak_ptr<bool>(alive_), this]
            {
                if (alive.lock() && drawing_area_)
                {
                    gtk_widget_queue_draw(drawing_area_);
                }
            });
    }
}

Surface::Surface(const Theme& theme, bool transparent)
{
    GtkWidget* overlay = gtk_overlay_new();
    GtkWidget* drawing_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(drawing_area, TRUE);
    gtk_widget_set_vexpand(drawing_area, TRUE);
    gtk_widget_set_focusable(drawing_area, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), drawing_area);

    host_ = std::make_unique<Host>(overlay, drawing_area, theme, transparent);

    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(drawing_area), &draw_cb, host_.get(), nullptr);
    g_signal_connect(drawing_area, "resize", G_CALLBACK(&resize_cb), host_.get());
    g_signal_connect(drawing_area, "notify::scale-factor", G_CALLBACK(&scale_factor_cb),
                     host_.get());

    // Mouse events: GtkGestureClick for press/release, motion controller
    // for hover. Both attached to the drawing area; the overlaid native
    // widgets get their own input independently.
    GtkGesture* click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    g_signal_connect(click, "pressed", G_CALLBACK(&click_pressed_cb), host_.get());
    g_signal_connect(click, "released", G_CALLBACK(&click_released_cb), host_.get());
    gtk_widget_add_controller(drawing_area, GTK_EVENT_CONTROLLER(click));

    GtkGesture* click_secondary = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click_secondary), GDK_BUTTON_SECONDARY);
    g_signal_connect(click_secondary, "pressed", G_CALLBACK(&click_pressed_secondary_cb),
                     host_.get());
    gtk_widget_add_controller(drawing_area, GTK_EVENT_CONTROLLER(click_secondary));

    GtkEventController* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(&motion_cb), host_.get());
    g_signal_connect(motion, "leave", G_CALLBACK(&leave_cb), host_.get());
    gtk_widget_add_controller(drawing_area, motion);

    // No GTK_EVENT_CONTROLLER_SCROLL_DISCRETE here (deliberately): that flag
    // forces every source — including a touchpad's two-finger scroll — into
    // fake wheel-notch units, which is what made trackpad scrolling
    // indistinguishable from a mouse wheel to begin with. Without it, GTK
    // reports a touchpad's native GDK_SCROLL_UNIT_SURFACE (near-pixel,
    // continuous) deltas, which scroll_cb below detects via
    // gtk_event_controller_scroll_get_unit() to drive trackpad momentum.
    GtkEventController* scroll =
        gtk_event_controller_scroll_new(static_cast<GtkEventControllerScrollFlags>(
            GTK_EVENT_CONTROLLER_SCROLL_VERTICAL | GTK_EVENT_CONTROLLER_SCROLL_HORIZONTAL));
    g_signal_connect(scroll, "scroll", G_CALLBACK(&scroll_cb), host_.get());
    gtk_widget_add_controller(drawing_area, scroll);

    GtkEventController* key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_BUBBLE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(&key_pressed_cb), host_.get());
    g_signal_connect(key, "key-released", G_CALLBACK(&key_released_cb), host_.get());
    gtk_widget_add_controller(drawing_area, key);

    GtkEventController* surface_focus = gtk_event_controller_focus_new();
    g_signal_connect(surface_focus, "leave", G_CALLBACK(&focus_leave_cb), host_.get());
    gtk_widget_add_controller(drawing_area, surface_focus);

    // Drop target — accepts both single-file (Firefox URI) and
    // multi-file (Nautilus) drags, routed automatically through the widget
    // tree (Host::dispatch_file_drop / dispatch_native_drag_hover) rather than a
    // registered handler.
    //
    // Attached to `overlay` (not `drawing_area`) and set to the CAPTURE
    // phase: the native text field/text area overlays added later via
    // gtk_overlay_add_overlay() are *siblings* of drawing_area within this
    // same GtkOverlay, not its descendants, so a drop target on
    // drawing_area is structurally unreachable while a drag hovers over one
    // of them (GTK dispatches to the topmost widget under the pointer and
    // its own ancestors — a sibling's controllers are never visited).
    // `overlay` is an ancestor of every overlay child, and CAPTURE-phase
    // controllers run top-down before the picked widget's own (default
    // bubble-phase) controllers — including GtkTextView/GtkText's built-in
    // drop handling, which otherwise claims the drag and inserts the
    // dropped file's path as plain text instead of letting it reach here.
    GtkDropTarget* drop = gtk_drop_target_new(G_TYPE_INVALID, GDK_ACTION_COPY);
    GType drop_types[] = {GDK_TYPE_FILE_LIST, G_TYPE_FILE};
    gtk_drop_target_set_gtypes(drop, drop_types, G_N_ELEMENTS(drop_types));
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drop), GTK_PHASE_CAPTURE);
    g_signal_connect(drop, "drop", G_CALLBACK(&drop_cb), host_.get());
    g_signal_connect(drop, "enter", G_CALLBACK(&drop_enter_cb), host_.get());
    g_signal_connect(drop, "motion", G_CALLBACK(&drop_motion_cb), host_.get());
    g_signal_connect(drop, "leave", G_CALLBACK(&drop_leave_cb), host_.get());
    gtk_widget_add_controller(overlay, GTK_EVENT_CONTROLLER(drop));

    // The overlay is owned by whoever embeds it. Sink the floating
    // reference here so widget() can hand out a strong-ref to the caller.
    g_object_ref_sink(overlay);

    // Native GtkAccessible bridge — see tk/gtk_accessible.h.
    attach_accessible_bridge(*this);
}

Surface::~Surface()
{
    GtkWidget* overlay = host_ ? host_->overlay() : nullptr;
    if (host_)
    {
        // Widget tree first: native text fields remove their GtkText from
        // `overlay` and disconnect its signals in their destructors, so the
        // overlay and its children must still exist. The unref below
        // finalizes them.
        host_->release_root();
        host_->detach_widgets();
    }
    // The widgets can outlive the Host while their window is torn down.
    if (overlay && host_)
    {
        disconnect_widget_handlers(overlay, host_.get());
        if (GtkWidget* area = gtk_overlay_get_child(GTK_OVERLAY(overlay)))
        {
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), nullptr, nullptr, nullptr);
            disconnect_widget_handlers(area, host_.get());
        }
    }
    if (overlay)
    {
        g_object_unref(overlay);
    }
}

GtkWidget* Surface::widget() const
{
    return host_ ? host_->overlay() : nullptr;
}

tk::Host& Surface::host()
{
    return *host_;
}
CanvasFactory& Surface::factory()
{
    return host_->factory();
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

void Surface::set_anim_cache(const AnimImageCache* cache)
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

void Surface::set_on_file_drop_error(FileDropErrorHandler cb)
{
    host_->set_on_file_drop_error(std::move(cb));
}

// Defined in audio_gtk.cpp.
std::unique_ptr<tk::AudioPlayer> make_audio_player_gtk();

std::unique_ptr<tk::AudioPlayer> Host::make_audio_player()
{
    return make_audio_player_gtk();
}

// Defined in audio_capture_gtk.cpp.
std::unique_ptr<tk::AudioCapture> make_audio_capture_gtk(tk::AudioCapturePostFn post);

std::unique_ptr<tk::AudioCapture> Host::make_audio_capture()
{
    return make_audio_capture_gtk(
        [this](std::function<void()> fn)
        {
            post_to_ui(std::move(fn));
        });
}

// Defined in video_gtk.cpp.
std::unique_ptr<tk::VideoPlayer> make_video_player_gtk();

std::unique_ptr<tk::VideoPlayer> Host::make_video_player()
{
    return make_video_player_gtk();
}

std::unique_ptr<::tk::AudioPlayback> Host::make_audio_playback()
{
    return tk::make_audio_playback_gtk();
}

// ─────────────────────────────────────────────────────────────────────────
//  Device enumeration — GstDeviceMonitor helpers
// ─────────────────────────────────────────────────────────────────────────

// Enumeration itself is shared with the Qt6 shell — see
// ui/shared/platform/linux/gst_device_listing.cpp.

std::vector<tk::DeviceListing> Host::enumerate_audio_inputs() const
{
    return tk::enumerate_gst_devices("Audio/Source", "audio/x-raw");
}

std::vector<tk::DeviceListing> Host::enumerate_audio_outputs() const
{
    return tk::enumerate_gst_devices("Audio/Sink", "audio/x-raw");
}

std::vector<tk::DeviceListing> Host::enumerate_cameras() const
{
    // Some webcams offer MJPEG only.
    return tk::enumerate_gst_devices("Video/Source", "video/x-raw;image/jpeg");
}

} // namespace tk::gtk4
