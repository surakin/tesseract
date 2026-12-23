#include "host_macos.h"
#include "audio_playback.h"
#include "anim_image_cache.h"
#include "i18n.h"
#include "canvas_cg.h"
#include "emoji_support.h"
#include "controls.h"
#include "macos_accessible.h"
#include "emoji_segmentation.h"
#include "pill.h"
#include "tk/image_sniff.h"
#include "pixmap_cache.h"

#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreAudio/CoreAudio.h>
#import <ImageIO/ImageIO.h>
#import <CoreServices/CoreServices.h>
#import <Carbon/Carbon.h> // TIS input sources: Latin letter for Cmd shortcuts
#import <Network/Network.h>
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <utility>
#include <vector>

namespace tk::macos
{
class NSTextFieldNative;
class NSTextViewNative;
} // namespace tk::macos

@class TKSurfaceView;
@class TKTextFieldBridge;
@class TKTextViewBridge;

namespace tk::macos
{

// ─────────────────────────────────────────────────────────────────────────
//  Host — owns the tree, paints via CoreGraphics + CoreText
// ─────────────────────────────────────────────────────────────────────────

class Host : public tk::Host, public tk::AnimDamageSink
{
public:
    Host(TKSurfaceView* view, const Theme& theme, bool transparent = false)
        : view_(view), theme_(&theme), factory_(cg::make_factory()), transparent_(transparent)
    {
    }

    std::vector<FontFamilyInfo> list_font_families() override
    {
        static const std::vector<FontFamilyInfo> cached = []
        {
            std::vector<FontFamilyInfo> out;
            NSFontManager* fm = [NSFontManager sharedFontManager];
            for (NSString* fam in [fm availableFontFamilies])
            {
                if (fam.length == 0 || [fam hasPrefix:@"."])
                {
                    continue; // hidden system families
                }
                NSFont* mono = [fm fontWithFamily:fam traits:NSFixedPitchFontMask weight:5 size:12];
                out.push_back({std::string(fam.UTF8String), mono != nil});
            }
            std::sort(out.begin(), out.end(),
                      [](const FontFamilyInfo& a, const FontFamilyInfo& b)
                      {
                          return a.name < b.name;
                      });
            return out;
        }();
        return cached;
    }

    // Cursor requested by the hovered tk widget (Widget::cursor()). Same
    // NSCursor push/pop discipline as the shells' link hooks: ours is popped
    // before the dispatch that may push a link cursor, and pushed after the
    // previous widget's leave popped it (see Host::begin_hover_feedback_).
    void apply_cursor_(tk::CursorShape shape) override
    {
        if (cursor_pushed_)
        {
            [NSCursor pop];
            cursor_pushed_ = false;
        }
        NSCursor* c = nil;
        switch (shape)
        {
        case tk::CursorShape::Default:
            break;
        case tk::CursorShape::Pointer:
            c = [NSCursor pointingHandCursor];
            break;
        case tk::CursorShape::Text:
            c = [NSCursor IBeamCursor];
            break;
        case tk::CursorShape::Grab:
            c = [NSCursor openHandCursor];
            break;
        case tk::CursorShape::Grabbing:
            c = [NSCursor closedHandCursor];
            break;
        case tk::CursorShape::ResizeH:
            c = [NSCursor resizeLeftRightCursor];
            break;
        }
        if (c)
        {
            [c push];
            cursor_pushed_ = true;
        }
    }

    void request_repaint() override;
    // Scoped repaint for canvas-drawn native text controls (see
    // NativeTextField::set_on_repaint_needed's doc comment in host.h) —
    // same rect-scoped setNeedsDisplayInRect: primitive invalidate_anim_
    // damage() already uses for animated-image damage, just driven by a
    // caller-supplied rect instead of the anim-damage list. Defined
    // out-of-line (uses TKSurfaceView, only forward-declared here).
    void request_repaint_rect(Rect world) override;
    void request_relayout() override;

    // Point the damage sink at the shell's animation cache so it can tell
    // animated keys (worth partial-repainting) from static ones.
    void set_anim_cache(const AnimImageCache* cache)
    {
        anim_cache_ = cache;
    }

    // AnimDamageSink: record the on-screen rect of an animated image drawn
    // during the current paint pass. Static images are ignored.
    void note_image(const tk::CacheKey& key, Rect world) override
    {
        if (anim_cache_ && anim_cache_->has(key))
        {
            anim_damage_.push_back(world);
        }
    }

    // Invalidate only the regions occupied by animated images on the last
    // paint. setNeedsDisplayInRect: clips drawRect:'s CGContext to the union
    // of these rects, so the whole tree is no longer rasterized per frame.
    // Falls back to a full repaint when no animated rect was recorded.
    // Defined out-of-line (uses TKSurfaceView, only forward-declared here).
    void invalidate_anim_damage();
    void post_to_ui(std::function<void()> task) override;
    void post_delayed(int ms, std::function<void()> fn) override;
    // Defined out-of-line (uses Network.framework, only imported at the
    // top of this file's implementation section).
    bool is_network_available() const override;
    std::unique_ptr<NativeTextField> make_text_field() override;
    std::unique_ptr<NativeTextArea> make_text_area() override;
    // Defined out-of-line (uses TKSurfaceView + NSPanel, only forward-declared
    // here).
    std::unique_ptr<tk::PopupSurfaceHandle> make_popup_surface() override;
    std::unique_ptr<AudioPlayer> make_audio_player() override;
    std::unique_ptr<AudioCapture> make_audio_capture() override;
    std::unique_ptr<VideoPlayer> make_video_player() override;
    std::unique_ptr<AudioPlayback> make_audio_playback() override;
    EncodedImage encode_for_send(const std::uint8_t* data, std::size_t len, bool compress) override;
    ImageEncoder image_encoder() override;
    void set_clipboard_text(std::string_view text) override;
    void set_clipboard_secret(std::string_view text) override;
    bool set_clipboard_image(std::span<const std::uint8_t> encoded_bytes) override;

    std::vector<tk::DeviceListing> enumerate_audio_inputs() const override;
    std::vector<tk::DeviceListing> enumerate_audio_outputs() const override;
    std::vector<tk::DeviceListing> enumerate_cameras() const override;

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
    }
    CanvasFactory& factory()
    {
        return *factory_;
    }
    TKSurfaceView* view() const
    {
        return view_;
    }
    void detach()
    {
        view_ = nil;
    }

    void relayout();
    void add_layout_listener(std::function<void()> cb)
    {
        layout_listeners_.push_back(std::move(cb));
    }

    void on_draw(CGContextRef ctx);
    void on_layout_changed();

    void on_pointer_down(NSPoint p);
    void on_pointer_up(NSPoint p);
    void on_pointer_move(NSPoint p);
    // Relative motion in points (NSEvent deltaX/deltaY) while the pointer is locked.
    void on_pointer_motion(CGFloat dx, CGFloat dy)
    {
        dispatch_pointer_motion(static_cast<float>(dx), static_cast<float>(dy));
    }
    // Mouse capture: the cursor stops following the mouse and is hidden; the motion arrives as
    // event deltas. Restored by unlocking, which the window losing the key does too.
    bool apply_pointer_lock_(bool locked) override
    {
        if (locked == lock_active_)
        {
            return lock_active_;
        }
        lock_active_ = locked;
        CGAssociateMouseAndMouseCursorPosition(locked ? false : true);
        if (locked)
        {
            [NSCursor hide];
        }
        else
        {
            [NSCursor unhide];
        }
        return lock_active_;
    }
    void on_pointer_leave();
    void on_wheel(NSPoint p, CGFloat dx, CGFloat dy, bool is_touchpad = false);
    void on_right_click(NSPoint p);
    bool on_key_down(const KeyEvent& event);
    bool on_key_up(const KeyEvent& event);
    void on_keys_released();

    // Drag-and-drop. `pasteboard_has_dropable` is consulted from
    // -draggingEntered: to gate the cursor; `ingest_native_file_drop` runs
    // the actual decode + tree dispatch from -performDragOperation:.
    void set_on_file_drop_error(FileDropErrorHandler cb)
    {
        on_file_drop_error_ = std::move(cb);
    }
    void set_on_right_click(std::function<void(tk::Point)> cb)
    {
        on_right_click_ = std::move(cb);
    }
    bool pasteboard_has_dropable(NSPasteboard* pb) const;
    bool ingest_native_file_drop(NSPasteboard* pb, tk::Point pos);

    // Drag-hover entry points for -draggingUpdated:/-draggingExited: (plain
    // ObjC++ view methods, not Host members — need a public wrapper around
    // the protected shared dispatch, mirroring ingest_native_file_drop
    // above). The per-widget highlight these drive replaces the old
    // whole-surface "Drop to attach" overlay.
    Widget* on_native_drag_hover(tk::Point world)
    {
        return dispatch_native_drag_hover(world);
    }
    void on_native_drag_leave()
    {
        dispatch_native_drag_leave();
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
                return tk::cg::make_factory();
            });
    }

protected:
    // See tk::Host::claim_native_focus_container_'s doc comment: the newly
    // tk-focused widget has no native AppKit control of its own (e.g. a
    // plain Button reached via Tab from the compose box), so nothing would
    // otherwise hold real first-responder status — leaving the next Tab/key
    // press with no view to deliver it to. Park real first-responder status
    // back on the surface itself, mirroring the same `holds_native_focus()`-
    // conditioned grab -mouseDown: already does for the mouse-click path.
    // Defined out-of-line (uses TKSurfaceView, only forward-declared here).
    void claim_native_focus_container_() override;

    // Posts NSAccessibilityFocusedUIElementChangedNotification for ordinary
    // tk-level Tab-focus moves — see macos_accessible.h's notify_focus_changed
    // doc comment for why macOS needs this where Qt6/GTK4 don't.
    void on_focus_changed_(Widget* old, Widget* now) override
    {
        notify_focus_changed(view_, old, now);
    }

    void on_announce_(const std::string& text, Politeness p) override
    {
        tk::macos::announce(view_, text, p == Politeness::Assertive);
    }

private:
    TKSurfaceView* view_;
    bool cursor_pushed_ = false;
    bool lock_active_ = false; // see apply_pointer_lock_
    const Theme* theme_;
    std::unique_ptr<CanvasFactory> factory_;
    bool transparent_ = false;
    std::unique_ptr<Widget> root_;
    std::vector<std::function<void()>> layout_listeners_;
    FileDropErrorHandler on_file_drop_error_;
    std::function<void(tk::Point)> on_right_click_;
    const AnimImageCache* anim_cache_ = nullptr;
    std::vector<Rect> anim_damage_;
};

} // namespace tk::macos

namespace
{

tk::Key key_from_macos(NSEvent* event)
{
    NSString* chars = event.charactersIgnoringModifiers;
    if (chars.length == 0)
    {
        return tk::Key::Unknown;
    }

    const unichar ch = [chars characterAtIndex:0];
    switch (ch)
    {
    case 0x1B:
        return tk::Key::Escape;
    case '\r':
    case '\n':
    case 0x03: // keypad Enter (NSEnterCharacter)
        return tk::Key::Enter;
    case 0x19: // Shift+Tab (NSBackTabCharacter)
        return tk::Key::Backtab;
    case ' ':
        return tk::Key::Space;
    case '\t':
        return (event.modifierFlags & NSEventModifierFlagShift) ? tk::Key::Backtab : tk::Key::Tab;
    case NSUpArrowFunctionKey:
        return tk::Key::Up;
    case NSDownArrowFunctionKey:
        return tk::Key::Down;
    case NSLeftArrowFunctionKey:
        return tk::Key::Left;
    case NSRightArrowFunctionKey:
        return tk::Key::Right;
    case NSHomeFunctionKey:
        return tk::Key::Home;
    case NSEndFunctionKey:
        return tk::Key::End;
    case NSPageUpFunctionKey:
        return tk::Key::PageUp;
    case NSPageDownFunctionKey:
        return tk::Key::PageDown;
    case 0x7F:
        return tk::Key::Backspace;
    case NSDeleteFunctionKey:
        return tk::Key::Delete;
    case NSF10FunctionKey:
        return tk::Key::F10;
    case NSF1FunctionKey:
        return tk::Key::F1;
    default:
        return tk::Key::Unknown;
    }
}

// The letter `keyCode` types on the user's ASCII-capable keyboard layout
// (their Latin layout, even while a Cyrillic/Greek one is active), or empty
// when it isn't an ASCII letter there.
std::string ascii_layout_letter(unsigned short keyCode, bool shift)
{
    TISInputSourceRef src = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
    if (!src)
    {
        return {};
    }
    std::string out;
    auto data =
        static_cast<CFDataRef>(TISGetInputSourceProperty(src, kTISPropertyUnicodeKeyLayoutData));
    if (data)
    {
        const auto* layout = reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(data));
        UInt32 dead = 0;
        UniChar buf[4];
        UniCharCount len = 0;
        if (UCKeyTranslate(layout, keyCode, kUCKeyActionDown, 0, LMGetKbdType(),
                           kUCKeyTranslateNoDeadKeysBit, &dead, 4, &len, buf) == noErr &&
            len == 1 && buf[0] < 0x80 && std::isalpha(buf[0]))
        {
            const int c = shift ? std::toupper(buf[0]) : std::tolower(buf[0]);
            out.assign(1, static_cast<char>(c));
        }
    }
    CFRelease(src);
    return out;
}

std::string character_text_from_macos(NSEvent* event)
{
    NSString* chars = event.characters;
    if (chars.length == 0)
    {
        return {};
    }

    const unichar ch = [chars characterAtIndex:0];
    // A Cmd shortcut on a non-Latin layout carries the layout's own letter —
    // Cmd+C arrives as "с" — so shared shortcut matching on 'c' would never
    // fire. Match AppKit's own key-equivalent handling: use the letter the
    // same physical key types on the user's Latin layout.
    if ((event.modifierFlags & NSEventModifierFlagCommand) && ch >= 0x80)
    {
        std::string latin =
            ascii_layout_letter(event.keyCode, event.modifierFlags & NSEventModifierFlagShift);
        if (!latin.empty())
        {
            return latin;
        }
    }
    if ([[NSCharacterSet controlCharacterSet] characterIsMember:ch])
    {
        return {};
    }

    const char* utf8 = chars.UTF8String;
    return utf8 ? std::string(utf8) : std::string{};
}

tk::KeyEvent translate_key_event(NSEvent* event)
{
    tk::KeyEvent out{};
    out.key = key_from_macos(event);
    out.ctrl = event.modifierFlags & NSEventModifierFlagControl;
    out.shift = event.modifierFlags & NSEventModifierFlagShift;
    out.alt = event.modifierFlags & NSEventModifierFlagOption;
    out.meta = event.modifierFlags & NSEventModifierFlagCommand;
    out.repeat = event.isARepeat;
    // Hardware key codes (kVK_*): layout-independent key positions. Shift
    // arrives via flagsChanged:, so it stays Unknown here.
    switch (event.keyCode)
    {
    case 13:
        out.physical = tk::PhysicalKey::W;
        break;
    case 49:
        out.physical = tk::PhysicalKey::Space;
        break;
    case 0:
        out.physical = tk::PhysicalKey::A;
        break;
    case 1:
        out.physical = tk::PhysicalKey::S;
        break;
    case 2:
        out.physical = tk::PhysicalKey::D;
        break;
    case 126:
        out.physical = tk::PhysicalKey::Up;
        break;
    case 125:
        out.physical = tk::PhysicalKey::Down;
        break;
    case 123:
        out.physical = tk::PhysicalKey::Left;
        break;
    case 124:
        out.physical = tk::PhysicalKey::Right;
        break;
    default:
        break;
    }
    if (out.key == tk::Key::Unknown)
    {
        out.text = character_text_from_macos(event);
        if (!out.text.empty())
        {
            out.key = tk::Key::Character;
        }
    }
    return out;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  TKSurfaceView — the NSView subclass
// ─────────────────────────────────────────────────────────────────────────
//
// `isFlipped` returns YES so the CG context handed to `drawRect:` has its
// origin at the top-left of the view — matching the convention the shared
// widget tree (and `canvas_cg.cpp`) assumes.

@interface TKSurfaceView : NSView
@property(nonatomic, assign) tk::macos::Host* hostPtr;
@property(nonatomic, strong) NSTrackingArea* trackingArea;
@property(nonatomic, assign) BOOL transparent;
@end

@implementation TKSurfaceView
{
    // A Control-click was taken as a right click: its mouseUp is not a release.
    BOOL _controlClick;
}

- (instancetype)initWithFrame:(NSRect)frame
{
    self = [super initWithFrame:frame];
    if (self)
    {
        self.wantsLayer = NO; // we paint via drawRect: into a fresh CG ctx

        // Drag-and-drop image-file ingest. Accept file URLs (Finder /
        // Safari / most apps), direct PNG / JPEG / TIFF payloads (in-app
        // image drags), and the generic public.image UTI (browser image
        // drags that promise a typed payload). The drop is gated by the
        // host having a handler installed; -draggingEntered: returns
        // NSDragOperationNone when no handler is wired.
        [self registerForDraggedTypes:@[
            NSPasteboardTypeFileURL,
            NSPasteboardTypePNG,
            NSPasteboardTypeTIFF,
            @"public.jpeg",
            @"public.image",
        ]];
    }
    return self;
}

- (BOOL)isFlipped
{
    return YES;
}
// -[NSWindow makeFirstResponder:] checks -acceptsFirstResponder on the NEW
// target before doing anything else — including before asking the CURRENT
// first responder to resign. Confirmed via trace: with this returning an
// unconditional YES, a plain click anywhere on the canvas made AppKit run
// its normal click-routing -makeFirstResponder:self, which resigned the
// native NSTextView (NSTextViewNative) BEFORE -mouseDown:'s body ever ran —
// firing NSTextViewNative::notify_focus_lost -> Host::clear_focus() on the
// compose box unconditionally. A -becomeFirstResponder override alone is
// too late to stop this: resignation of the OLD responder already happened
// by the time becomeFirstResponder is even asked of the new one. Rejecting
// here instead stops the whole resign-then-become sequence before it
// starts — the AppKit-layer equivalent of why Qt needed Qt::TabFocus
// instead of its default Qt::ClickFocus (Qt's own internal click-focus grab
// also runs ahead of any virtual override).
- (BOOL)acceptsFirstResponder
{
    if (self.hostPtr)
    {
        tk::Widget* focused = self.hostPtr->focused_widget();
        if (focused && focused->holds_native_focus())
        {
            return NO;
        }
    }
    return YES;
}
- (BOOL)isOpaque
{
    return !self.transparent;
}

- (void)drawRect:(NSRect)dirtyRect
{
    if (!self.hostPtr)
    {
        return;
    }
    CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
    CGContextClipToRect(ctx, NSRectToCGRect(dirtyRect));
    self.hostPtr->on_draw(ctx);
}

// NSView calls -layout once per re-layout pass (after frame changes,
// constraint updates, etc.). It's the AppKit equivalent of UIKit's
// `layoutSubviews`.
- (void)layout
{
    [super layout];
    if (self.hostPtr)
    {
        self.hostPtr->on_layout_changed();
    }
}

// ── NSAccessibility ─────────────────────────────────────────────────────
// Thin delegation to macos_accessible.mm's bridge (attached in
// Surface::Surface, detached in ~Surface — see there and
// macos_accessible.h's doc comment for the full design). This view plays
// the same "fragment root" role Windows' RootProvider does: its own
// role/label/subrole reflect the root AccessNode directly rather than a
// separate wrapper element, so -isAccessibilityElement is NO (it's a
// container, not itself a leaf) while -accessibilityRole/-accessibilityLabel
// still answer for it.
- (BOOL)isAccessibilityElement
{
    return tk::macos::access_is_element(self);
}
- (NSAccessibilityRole)accessibilityRole
{
    return tk::macos::access_role(self);
}
- (NSString*)accessibilitySubrole
{
    return tk::macos::access_subrole(self);
}
- (NSString*)accessibilityLabel
{
    return tk::macos::access_label(self);
}
- (NSArray*)accessibilityChildren
{
    return tk::macos::access_children(self);
}
- (NSArray*)accessibilityTabs
{
    return tk::macos::access_tabs(self);
}
- (id)accessibilityHitTest:(NSPoint)point
{
    return tk::macos::access_hit_test(self, point);
}
- (id)accessibilityFocusedUIElement
{
    return tk::macos::access_focused_element(self);
}

// Tracking area covers the whole view bounds; hover requires it.
- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (self.trackingArea)
    {
        [self removeTrackingArea:self.trackingArea];
    }
    // ActiveInActiveApp (not ActiveInKeyWindow): popup surfaces
    // (MacosPopupSurfaceHandle) are non-activating NSPanels that are
    // deliberately never made key, so gating on key-window status meant
    // mouseMoved: never fired for PopupMenu/ComboBox/SearchablePicker
    // popups and their hover highlighting never updated.
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                                 NSTrackingActiveInActiveApp | NSTrackingInVisibleRect;
    self.trackingArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                     options:opts
                                                       owner:self
                                                    userInfo:nil];
    [self addTrackingArea:self.trackingArea];
}

// ── Mouse events ────────────────────────────────────────────────────────

- (NSPoint)tkLocationFromEvent:(NSEvent*)e
{
    return [self convertPoint:e.locationInWindow fromView:nil];
}

- (void)mouseDown:(NSEvent*)e
{
    _controlClick = (e.modifierFlags & NSEventModifierFlagControl) != 0;
    if (_controlClick)
    {
        [self rightMouseDown:e];
        return;
    }
    if (self.hostPtr)
    {
        self.hostPtr->on_pointer_down([self tkLocationFromEvent:e]);
        // Grab real first-responder status for the surface itself only if
        // the click didn't just place tk-level focus on a widget that
        // already manages its own real native focus (tk::TextField/
        // TextArea) — grabbing it unconditionally would immediately undo
        // the native focus that widget's own on_focus_gained() (reached via
        // on_pointer_down -> Host::request_focus, above) just correctly
        // asserted. Mirrors Qt's Surface::mousePressEvent.
        tk::Widget* focused = self.hostPtr->focused_widget();
        if (!focused || !focused->holds_native_focus())
        {
            [self.window makeFirstResponder:self];
        }
    }
    else
    {
        [self.window makeFirstResponder:self];
    }
}

- (void)mouseUp:(NSEvent*)e
{
    if (_controlClick)
    {
        _controlClick = NO;
        return;
    }
    if (self.hostPtr)
    {
        self.hostPtr->on_pointer_up([self tkLocationFromEvent:e]);
    }
}

- (void)rightMouseDown:(NSEvent*)e
{
    if (self.hostPtr)
    {
        self.hostPtr->on_right_click([self tkLocationFromEvent:e]);
    }
}

- (void)mouseMoved:(NSEvent*)e
{
    if (self.hostPtr && self.hostPtr->pointer_locked())
    {
        self.hostPtr->on_pointer_motion(e.deltaX, e.deltaY);
    }
    else if (self.hostPtr)
    {
        self.hostPtr->on_pointer_move([self tkLocationFromEvent:e]);
    }
}

- (void)mouseDragged:(NSEvent*)e
{
    if (self.hostPtr && self.hostPtr->pointer_locked())
    {
        self.hostPtr->on_pointer_motion(e.deltaX, e.deltaY);
    }
    else if (self.hostPtr)
    {
        self.hostPtr->on_pointer_move([self tkLocationFromEvent:e]);
    }
}

- (void)mouseExited:(NSEvent*)e
{
    if (self.hostPtr)
    {
        self.hostPtr->on_pointer_leave();
    }
}

// Scroll wheel + trackpad scroll. AppKit reports scroll deltas as pixels
// (with scrollingDeltaX/Y when hasPreciseScrollingDeltas == YES, or
// device units otherwise). Positive deltaY scrolls content downward in
// AppKit's flipped view space, matching the toolkit convention.
- (void)scrollWheel:(NSEvent*)e
{
    if (!self.hostPtr)
    {
        return;
    }
    NSPoint loc = [self tkLocationFromEvent:e];
    CGFloat dx, dy;
    // hasPreciseScrollingDeltas is true only for a trackpad/Magic Mouse
    // smooth-scroll gesture, never a physical mouse wheel's fixed device
    // units — it doubles as the touchpad/momentum-scrolling flag. AppKit
    // itself keeps delivering scrollWheel: calls with decaying deltas
    // during the post-lift momentum phase, so no separate handling of
    // e.phase/e.momentumPhase is needed: tk::KineticScroller's idle-gap
    // detection (see kinetic_scroller.h) treats that decaying stream as
    // one long, naturally-decelerating gesture — by the time it actually
    // goes idle its deltas are already tiny, so the fling this class
    // still arms afterward only adds a negligible extra coast.
    const bool is_touchpad = e.hasPreciseScrollingDeltas;
    if (is_touchpad)
    {
        dx = -e.scrollingDeltaX;
        dy = -e.scrollingDeltaY;
    }
    else
    {
        // 1 detent ≈ 30 pixels — matches the Win32 default.
        dx = -e.scrollingDeltaX * 10.0;
        dy = -e.scrollingDeltaY * 10.0;
    }
    self.hostPtr->on_wheel(loc, dx, dy, is_touchpad);
}

- (void)keyDown:(NSEvent*)e
{
    if (self.hostPtr)
    {
        tk::KeyEvent event = translate_key_event(e);
        // A modifier has a physical key but no logical one; the pointer-lock owner needs it.
        const bool physicalOnly =
            event.physical != tk::PhysicalKey::Unknown && self.hostPtr->pointer_locked();
        if ((event.key != tk::Key::Unknown || physicalOnly) && self.hostPtr->on_key_down(event))
        {
            return;
        }
    }
    [super keyDown:e];
}

- (void)keyUp:(NSEvent*)e
{
    if (self.hostPtr && !e.isARepeat)
    {
        tk::KeyEvent event = translate_key_event(e);
        if ((event.key != tk::Key::Unknown || event.physical != tk::PhysicalKey::Unknown) &&
            self.hostPtr->on_key_up(event))
        {
            return;
        }
    }
    [super keyUp:e];
}

- (BOOL)resignFirstResponder
{
    BOOL ok = [super resignFirstResponder];
    if (ok && self.hostPtr)
    {
        self.hostPtr->on_keys_released();
    }
    return ok;
}

// The left Ctrl key is a modifier: it never reaches keyDown:, only this. Passed on as a key
// press and release of the physical left Ctrl (the 3D view gives the mouse back on it).
- (void)flagsChanged:(NSEvent*)e
{
    if (self.hostPtr && e.keyCode == 59) // kVK_Control
    {
        tk::KeyEvent event{};
        event.ctrl = e.modifierFlags & NSEventModifierFlagControl;
        event.physical = tk::PhysicalKey::ControlLeft;
        const bool down = event.ctrl;
        if (down ? self.hostPtr->on_key_down(event) : self.hostPtr->on_key_up(event))
        {
            return;
        }
    }
    [super flagsChanged:e];
}

// A window that stops being key (Cmd+Tab, another window) must not keep the mouse captured.
- (void)viewDidMoveToWindow
{
    [super viewDidMoveToWindow];
    [[NSNotificationCenter defaultCenter] removeObserver:self
                                                    name:NSWindowDidResignKeyNotification
                                                  object:nil];
    if (self.window)
    {
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(tkWindowResignedKey:)
                                                     name:NSWindowDidResignKeyNotification
                                                   object:self.window];
    }
}

- (void)tkWindowResignedKey:(NSNotification*)n
{
    if (self.hostPtr)
    {
        self.hostPtr->on_keys_released();
    }
}

// ── Drag-and-drop destination ───────────────────────────────────────────

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    if (!self.hostPtr)
    {
        return NSDragOperationNone;
    }
    return self.hostPtr->pasteboard_has_dropable(sender.draggingPasteboard) ? NSDragOperationCopy
                                                                            : NSDragOperationNone;
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender
{
    NSDragOperation op = [self draggingEntered:sender];
    if (op != NSDragOperationNone && self.hostPtr)
    {
        // Same conversion as -performDragOperation: below.
        NSPoint loc = [self convertPoint:sender.draggingLocation fromView:nil];
        self.hostPtr->on_native_drag_hover({static_cast<float>(loc.x), static_cast<float>(loc.y)});
    }
    return op;
}

- (void)draggingExited:(id<NSDraggingInfo>)sender
{
    (void)sender;
    if (self.hostPtr)
    {
        self.hostPtr->on_native_drag_leave();
    }
}

- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender
{
    return self.hostPtr && self.hostPtr->pasteboard_has_dropable(sender.draggingPasteboard);
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    if (!self.hostPtr)
    {
        return NO;
    }
    // Mirrors -tkLocationFromEvent:'s NSEvent.locationInWindow conversion.
    // NSDraggingInfo.draggingLocation's exact coordinate space (window vs.
    // already-view-space) isn't confirmed against this SDK revision on real
    // hardware — flagging this as the one part of the drop-position
    // plumbing that needs on-device verification.
    NSPoint loc = [self convertPoint:sender.draggingLocation fromView:nil];
    tk::Point pos{static_cast<float>(loc.x), static_cast<float>(loc.y)};
    BOOL ok = self.hostPtr->ingest_native_file_drop(sender.draggingPasteboard, pos) ? YES : NO;
    self.hostPtr->on_native_drag_leave();
    return ok;
}

@end

// ─────────────────────────────────────────────────────────────────────────
//  TKTextFieldBridge — NSTextFieldDelegate helper
// ─────────────────────────────────────────────────────────────────────────

namespace tk::macos
{

// True when `p` — in the surface view's (flipped, world-space) coordinates,
// which is what -hitTest: receives on a direct subview — lies under a popup
// drawn over a native text control. See NativeTextField::set_occlusion_query:
// the control's -hitTest: then returns nil, so AppKit falls through to the
// surface view and Host's popup routing instead of the alphaValue-0 control.
static bool occluded_at(const std::function<std::optional<Rect>()>& query, NSPoint p)
{
    if (!query)
    {
        return false;
    }
    const std::optional<Rect> r = query();
    return r && p.x >= r->x && p.y >= r->y && p.x < r->x + r->w && p.y < r->y + r->h;
}

// NSFont for a FontRole honouring the user's font config (family, size);
// system UI font when no family is set or the name doesn't resolve.
static NSFont* ns_font_for_role(FontRole role)
{
    const int base = static_cast<int>(std::round([NSFont systemFontSize]));
    const auto pt = static_cast<CGFloat>(font_role_pt(role, base));
    const bool bold = font_role_is_semibold(role);
    const std::string_view family = font_role_family(role);
    if (!family.empty())
    {
        NSString* name = [[NSString alloc] initWithBytes:family.data()
                                                  length:family.size()
                                                encoding:NSUTF8StringEncoding];
        if (name)
        {
            NSFontDescriptor* d =
                [NSFontDescriptor fontDescriptorWithFontAttributes:@{NSFontFamilyAttribute : name}];
            if (bold)
            {
                d = [d fontDescriptorWithSymbolicTraits:NSFontDescriptorTraitBold];
            }
            if (NSFont* f = [NSFont fontWithDescriptor:d size:pt])
            {
                return f;
            }
        }
    }
    return bold ? [NSFont boldSystemFontOfSize:pt] : [NSFont systemFontOfSize:pt];
}

class NSTextFieldNative : public NativeTextField
{
public:
    NSTextFieldNative(TKSurfaceView* superview);
    ~NSTextFieldNative() override;

    void set_rect(Rect r) override;
    void set_text(std::string text) override;
    std::string text() const override;
    void set_placeholder(std::string text) override;
    void set_focused(bool focused) override;
    void set_visible(bool visible) override;
    void set_enabled(bool enabled) override;
    void set_password(bool password) override;
    void set_font_role(FontRole role) override
    {
        field_.font = ns_font_for_role(role);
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
    void set_on_focus_changed(std::function<void(bool)> cb) override
    {
        on_focus_changed_ = std::move(cb);
    }
    void set_on_pointer_down(std::function<void()> cb) override
    {
        on_pointer_down_ = std::move(cb);
    }
    void set_on_popup_nav(std::function<bool(NavKey)> cb) override
    {
        popup_nav_ = std::move(cb);
    }
    void set_occlusion_query(std::function<std::optional<Rect>()> fn) override
    {
        occlusion_query_ = std::move(fn);
    }
    // Queried per point by the field views' -hitTest: — see occluded_at().
    bool occluded_at(NSPoint p) const
    {
        return macos::occluded_at(occlusion_query_, p);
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
    // Force an unconditional recapture — see tk::NativeTextField::
    // invalidate_for_scale_change()'s doc comment in host.h.
    // bitmapImageRepForCachingDisplayInRect:/cacheDisplayInRect:
    // toBitmapImageRep: (see refresh_image() below) already rasterize at
    // field_'s current backing scale live, so just re-running the capture
    // is sufficient — no geometry step needed (unlike Win32).
    void invalidate_for_scale_change() override
    {
        refresh_image();
    }
    // forward_pointer_down/drag/up are NOT overridden — unlike the Qt/GTK
    // backends, field_ stays a real, alphaValue-0 (not hidden) NSView (see
    // the ctor comment), so it keeps receiving real mouseDown:/drag events
    // directly from AppKit at its real frame; canvas hit-testing never sees
    // them, same reasoning as NativeTextField::set_on_pointer_down's doc
    // comment in host.h.

    void notify_changed();
    void notify_submit();
    void notify_focus_gained();
    void notify_focus_lost();
    void notify_pointer_down();
    void refresh_image();

    // Public so TKTextFieldBridge's doCommandBySelector: can forward Up / Down
    // / Escape to the popup the field drives (the Ctrl+K quick switcher).
    std::function<bool(NavKey)> popup_nav_;

private:
    TKSurfaceView* superview_ = nil;
    NSTextField* field_ = nil;
    TKTextFieldBridge* bridge_ = nil;
    NSTimer* blink_timer_ = nil;
    bool is_password_ = false;
    // Rect actually applied to field_'s frame (in widget-tree coordinates)
    // by the last set_rect() call — see rendered_image_rect().
    Rect applied_rect_{};
    std::unique_ptr<tk::Image> cached_image_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
    std::function<std::optional<Rect>()> occlusion_query_;
};

} // namespace tk::macos

@interface TKTextFieldBridge : NSObject <NSTextFieldDelegate>
@property(nonatomic, assign) tk::macos::NSTextFieldNative* owner;
@end

@implementation TKTextFieldBridge

// Fires on every keystroke.
- (void)controlTextDidChange:(NSNotification*)note
{
    if (self.owner)
    {
        self.owner->notify_changed();
    }
}

// Fires when editing begins (field gains focus / field editor appears).
- (void)controlTextDidBeginEditing:(NSNotification*)note
{
    if (self.owner)
    {
        self.owner->notify_focus_gained();
    }
}

// Up / Down / Escape navigation forwarded to a popup the field drives (the
// Ctrl+K quick switcher). The field editor routes these as command selectors;
// returning YES consumes the command so the caret / field editor ignores it.
- (BOOL)control:(NSControl*)control
               textView:(NSTextView*)textView
    doCommandBySelector:(SEL)commandSelector
{
    if (!self.owner || !self.owner->popup_nav_)
    {
        return NO;
    }
    tk::NavKey nk{};
    bool is_nav = true;
    if (commandSelector == @selector(moveUp:))
    {
        nk = tk::NavKey::Up;
    }
    else if (commandSelector == @selector(moveDown:))
    {
        nk = tk::NavKey::Down;
    }
    else if (commandSelector == @selector(cancelOperation:))
    {
        nk = tk::NavKey::Escape;
    }
    else if (commandSelector == @selector(insertTab:))
    {
        nk = tk::NavKey::Tab;
    }
    else if (commandSelector == @selector(insertBacktab:))
    {
        nk = tk::NavKey::ShiftTab;
    }
    else
    {
        is_nav = false;
    }
    if (is_nav && self.owner->popup_nav_(nk))
    {
        return YES;
    }
    return NO;
}

// Fires when the field ends editing (return key, focus loss). The Return
// key sets userInfo[@"NSTextMovement"] to NSReturnTextMovement, which is
// how we distinguish "submit" from "tab away".
- (void)controlTextDidEndEditing:(NSNotification*)note
{
    NSNumber* movement = note.userInfo[@"NSTextMovement"];
    if (movement && movement.intValue == NSReturnTextMovement)
    {
        if (self.owner)
        {
            self.owner->notify_submit();
        }
    }
    if (self.owner)
    {
        self.owner->notify_focus_lost();
    }
}

@end

// mouseDown: fires on every native mouse-button-down, whether or not it
// changes first-responder status — unlike controlTextDidBeginEditing:,
// which only fires on a not-focused -> focused transition. See
// NativeTextField::set_on_pointer_down's doc comment (host.h) for why this
// is needed. Two tiny subclasses (rather than one) because
// NSSecureTextField is a distinct class from NSTextField that
// set_password() swaps in in place of it — see below.
@interface TKTextFieldView : NSTextField
@property(nonatomic, assign) tk::macos::NSTextFieldNative* owner;
@end

@implementation TKTextFieldView
- (NSView*)hitTest:(NSPoint)point
{
    if (self.owner && self.owner->occluded_at(point))
    {
        return nil;
    }
    return [super hitTest:point];
}
- (void)mouseDown:(NSEvent*)event
{
    [super mouseDown:event];
    if (self.owner)
    {
        self.owner->notify_pointer_down();
    }
}
@end

@interface TKSecureTextFieldView : NSSecureTextField
@property(nonatomic, assign) tk::macos::NSTextFieldNative* owner;
@end

@implementation TKSecureTextFieldView
- (NSView*)hitTest:(NSPoint)point
{
    if (self.owner && self.owner->occluded_at(point))
    {
        return nil;
    }
    return [super hitTest:point];
}
- (void)mouseDown:(NSEvent*)event
{
    [super mouseDown:event];
    if (self.owner)
    {
        self.owner->notify_pointer_down();
    }
}
@end

namespace tk::macos
{

NSTextFieldNative::NSTextFieldNative(TKSurfaceView* superview) : superview_(superview)
{
    TKTextFieldView* tf = [[TKTextFieldView alloc] initWithFrame:NSZeroRect];
    tf.owner = this;
    field_ = tf;
    field_.bezeled = NO;
    field_.bordered = NO;
    field_.drawsBackground = NO;
    field_.focusRingType = NSFocusRingTypeNone;
    field_.editable = YES;
    field_.selectable = YES;
    field_.usesSingleLineMode = YES;
    field_.translatesAutoresizingMaskIntoConstraints = YES;
    // Canvas-drawn-text spike (see NativeTextField::rendered_image()'s doc
    // comment in host.h): alphaValue 0 (not `hidden`) keeps field_ a real,
    // normally-focusable, IME-capable, normally-hit-tested subview that
    // never composites on screen at rest — tk::TextField::paint() draws
    // rendered_image() instead. `hidden` was deliberately avoided: a hidden
    // NSView's -acceptsFirstResponder/responder-chain participation is
    // unreliable. Confirmed on real hardware: -cacheDisplayInRect: itself
    // doesn't render anything when alphaValue is exactly 0 (returns a
    // uniformly blank buffer) and scales rendered alpha proportionally for
    // any value in between — refresh_image() below works around both by
    // temporarily flipping to 1.0 only for the duration of the (synchronous)
    // capture call, so the rest-state value here only matters for the real
    // on-screen composited appearance, which should stay fully invisible.
    field_.alphaValue = 0.0;
    // -cacheDisplayInRect:toBitmapImageRep: (used by refresh_image() below)
    // is Apple's own documented mechanism for rendering a view off-screen,
    // but it's explicitly documented as unreliable for layer-backed views —
    // and this app's own Core Animation/CoreGraphics drawing surfaces make
    // ambient layer-backing likely for any subview added to this hierarchy.
    // Force it off so field_ falls back to the traditional window-backing-
    // store drawing path that API actually targets. First confirmed
    // real-hardware bug in the canvas-drawn-text spike: without this,
    // refresh_image() ran without error but rendered_image() never showed
    // any content — no text, no cursor, no selection, on either this
    // single-line control or the multi-line NSTextViewNative below (same
    // capture technique, same likely cause).
    field_.wantsLayer = NO;
    [superview_ addSubview:field_];

    bridge_ = [[TKTextFieldBridge alloc] init];
    bridge_.owner = this;
    field_.delegate = bridge_;
}

NSTextFieldNative::~NSTextFieldNative()
{
    [blink_timer_ invalidate];
    blink_timer_ = nil;
    if (bridge_)
    {
        bridge_.owner = nullptr;
    }
    field_.delegate = nil;
    [field_ removeFromSuperview];
    field_ = nil;
    bridge_ = nil;
}

void NSTextFieldNative::set_rect(Rect r)
{
    // Superview reports `isFlipped == YES`, so y grows downward —
    // matches the toolkit convention. Use the field's intrinsic height
    // and centre it vertically within the allocated rect.
    CGFloat nat_h = field_.intrinsicContentSize.height;
    CGFloat h = (nat_h > 0) ? nat_h : std::round(r.h);
    CGFloat y = std::floor(r.y) + (std::round(r.h) - h) / 2.0;
    field_.frame = NSMakeRect(std::floor(r.x), y, std::round(r.w), h);
    // Applied rect, in the same widget-tree coordinates as `r` — see
    // rendered_image_rect(). field_'s intrinsic height can be shorter than
    // r.h (a compact field centred in a taller row), so this can differ
    // from bounds_, which tk::TextField::paint() falls back to only when
    // this returns a degenerate rect.
    applied_rect_ = {float(r.x), float(y), float(std::round(r.w)), float(h)};
    refresh_image();
}

void NSTextFieldNative::set_text(std::string text)
{
    NSString* s = [NSString stringWithUTF8String:text.c_str()];
    field_.stringValue = s ?: @"";
    refresh_image();
}

std::string NSTextFieldNative::text() const
{
    NSString* s = field_.stringValue ?: @"";
    return [s UTF8String] ? std::string([s UTF8String]) : std::string{};
}

void NSTextFieldNative::set_placeholder(std::string text)
{
    field_.placeholderString = [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

void NSTextFieldNative::set_focused(bool focused)
{
    if (focused)
    {
        [field_.window makeFirstResponder:field_];
    }
    else
    {
        // Yield first-responder status back to the surface rather than
        // leaving it on this field — matches the bidirectional behaviour
        // Win32/GTK4/Qt already implement for set_focused(false).
        [field_.window makeFirstResponder:superview_];
    }
}

void NSTextFieldNative::set_visible(bool visible)
{
    field_.hidden = !visible;
}
void NSTextFieldNative::set_enabled(bool enabled)
{
    field_.enabled = enabled;
}

void NSTextFieldNative::set_password(bool password)
{
    if (password == is_password_)
    {
        return;
    }
    is_password_ = password;

    // NSSecureTextField is a distinct class from NSTextField; there is no
    // in-place echo-mode toggle like Qt's setEchoMode. Swap the subview.
    NSString* val = field_.stringValue ?: @"";
    NSRect frame = field_.frame;
    NSString* placeholder = field_.placeholderString ?: @"";
    BOOL hidden = field_.hidden;
    BOOL enabled = field_.enabled;
    NSWindow* win = field_.window;

    // Detect whether the field currently owns the key focus (the window's
    // field editor is active and its delegate points back to this field).
    BOOL wasFocused = NO;
    if (win)
    {
        NSResponder* fr = win.firstResponder;
        wasFocused = (fr == field_) || ([fr isKindOfClass:[NSText class]] &&
                                        [(NSText*)fr delegate] == (id<NSTextDelegate>)field_);
    }

    field_.delegate = nil;
    bridge_.owner = nullptr;
    [field_ removeFromSuperview];

    NSTextField* newField;
    if (password)
    {
        TKSecureTextFieldView* sf = [[TKSecureTextFieldView alloc] initWithFrame:frame];
        sf.owner = this;
        newField = sf;
    }
    else
    {
        TKTextFieldView* tf = [[TKTextFieldView alloc] initWithFrame:frame];
        tf.owner = this;
        newField = tf;
    }
    newField.bezeled = NO;
    newField.bordered = NO;
    newField.drawsBackground = NO;
    newField.focusRingType = NSFocusRingTypeNone;
    newField.editable = YES;
    newField.selectable = YES;
    newField.usesSingleLineMode = YES;
    newField.translatesAutoresizingMaskIntoConstraints = YES;
    newField.stringValue = val;
    newField.placeholderString = placeholder;
    newField.hidden = hidden;
    newField.enabled = enabled;
    newField.alphaValue = 0.0; // canvas-drawn-text spike — see the ctor comment
    newField.wantsLayer = NO;  // ditto — layer-backing broke cacheDisplayInRect:
    [superview_ addSubview:newField];

    newField.delegate = bridge_;
    bridge_.owner = this;
    field_ = newField;
    refresh_image();

    if (wasFocused && win)
    {
        [win makeFirstResponder:field_];
    }
}

void NSTextFieldNative::notify_changed()
{
    refresh_image();
    if (on_changed_)
    {
        on_changed_(text());
    }
}
void NSTextFieldNative::notify_submit()
{
    if (on_submit_)
    {
        on_submit_();
    }
}
void NSTextFieldNative::notify_focus_gained()
{
    refresh_image();
    // Cursor-blink re-render: nothing else tells us when AppKit's own blink
    // cycle flips the caret, since field_ never actually composites to
    // screen (alphaValue 0) for us to observe. Runs only while focused;
    // matches the other three backends' ~530ms fallback constant.
    if (!blink_timer_)
    {
        NSTextFieldNative* self_ptr = this; // plain C++ ptr, not an ObjC ref
        blink_timer_ = [NSTimer scheduledTimerWithTimeInterval:0.53
                                                       repeats:YES
                                                         block:^(NSTimer*) {
                                                             self_ptr->refresh_image();
                                                         }];
    }
    if (on_focus_changed_)
    {
        on_focus_changed_(true);
    }
}
void NSTextFieldNative::notify_focus_lost()
{
    [blink_timer_ invalidate];
    blink_timer_ = nil;
    refresh_image();
    if (on_focus_changed_)
    {
        on_focus_changed_(false);
    }
}
void NSTextFieldNative::notify_pointer_down()
{
    if (on_pointer_down_)
    {
        on_pointer_down_();
    }
}

void NSTextFieldNative::refresh_image()
{
    if (!field_ || field_.bounds.size.width <= 0 || field_.bounds.size.height <= 0)
    {
        return;
    }
    NSBitmapImageRep* rep = [field_ bitmapImageRepForCachingDisplayInRect:field_.bounds];
    if (!rep)
    {
        return;
    }
    // Confirmed on real hardware: NSView.alphaValue isn't just an on/off
    // gate for whether AppKit bothers rendering during
    // -cacheDisplayInRect: — it scales the rendered content's alpha too, so
    // capturing at the real (near-zero) on-screen alphaValue produced
    // barely-visible text. Since this call is synchronous, flip to fully
    // opaque immediately before the capture and back immediately after —
    // before the run loop ever gets a chance to actually composite the
    // screen at the temporarily-full value, so there's no visible flash —
    // to get full-fidelity pixels without changing field_'s real on-screen
    // alpha at rest.
    CGFloat saved_alpha = field_.alphaValue;
    field_.alphaValue = 1.0;
    [field_ cacheDisplayInRect:field_.bounds toBitmapImageRep:rep];
    field_.alphaValue = saved_alpha;
    CGImageRef cgImage = rep.CGImage;
    if (!cgImage)
    {
        return;
    }
    cached_image_ = tk::cg::make_image(cgImage);
    if (on_repaint_needed_)
    {
        on_repaint_needed_(applied_rect_);
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  NSTextViewNative — multi-line NSTextView in an NSScrollView overlay
// ─────────────────────────────────────────────────────────────────────────

class NSTextViewNative : public NativeTextArea
{
public:
    NSTextViewNative(TKSurfaceView* superview);
    ~NSTextViewNative() override;

    void set_rect(Rect r) override;
    void set_text(std::string text) override;
    std::string text() const override;
    void set_placeholder(std::string text) override;
    void set_focused(bool focused) override;
    void set_visible(bool visible) override;
    bool visible() const override
    {
        return visible_;
    }
    void set_enabled(bool enabled) override;
    float natural_height() const override;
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
    void insert_at_cursor(std::string text) override;

    void notify_changed();
    void notify_submit();
    // Re-scan the buffer and reapply the InlineEmoji font size to exactly
    // the current emoji runs, resetting the whole range to the base font
    // first. Called from TKTextViewBridge's -textDidChange:. Uses
    // NSLayoutManager temporary attributes rather than NSTextStorage's
    // permanent ones, so it never re-triggers -textDidChange: itself.
    void reformat_emoji_runs();
    // Called from the NSTextView subclass when `-paste:` runs. Returns
    // true when the handler consumed the paste; false to let AppKit
    // proceed with the default text paste.
    bool maybe_handle_paste();

    // Called from TKComposeTextView's NSDraggingDestination overrides.
    // view_ is a subview of superview_ (the Surface's own TKSurfaceView),
    // so without these, NSTextView's built-in drag handling (editable text
    // views accept drops by default) would swallow a file drag — inserting
    // the dropped file's path as text — before the Surface's own
    // -draggingEntered:/-performDragOperation: ever saw it. These mirror
    // TKSurfaceView's own overrides exactly, resolving the drop location
    // into superview_'s coordinate space (what tk::macos::Host::on_native_drag_hover/
    // ingest_native_file_drop expect) instead of this view's local space.
    NSDragOperation dragging_entered(id<NSDraggingInfo> sender) const;
    NSDragOperation dragging_updated(id<NSDraggingInfo> sender) const;
    void dragging_exited(id<NSDraggingInfo> sender) const;
    BOOL prepare_for_drag_operation(id<NSDraggingInfo> sender) const;
    BOOL perform_drag_operation(id<NSDraggingInfo> sender) const;

    tk::Rect cursor_rect() const override;
    // -drawInsertionPointInRect:color:turnedOn:'s no-op override on
    // TKComposeTextView means AppKit never draws a caret into the capture —
    // the canvas draws its own, driven by caret_rect()/caret_blink_visible()
    // below.
    bool caret_owned_by_canvas() const override
    {
        return true;
    }
    bool caret_blink_visible() const override
    {
        return has_focus_ && caret_blink_visible_;
    }
    // cursor_rect() above is already in the same world/DIP space as
    // rendered_image_rect() (converted to superview_ — see its own doc
    // comment), so it's directly reusable here.
    Rect caret_rect() const override
    {
        return cursor_rect();
    }
    void replace_range(int start, int end, std::string text) override;
    int cursor_byte_pos() const override;
    void set_cursor_byte_pos(int byte_pos) override;
    void insert_mention(int start, int end, const std::string& user_id,
                        const std::string& display_name, bool is_room,
                        const tk::Image* avatar) override;
    void insert_emoticon(int start, int end, const std::string& shortcode,
                         const std::string& mxc_url, const tk::Image* image) override;
    std::vector<tesseract::MentionSeg> composer_draft() const override;
    void set_mention_colors(const tk::MentionColors& colors) override;
    void refresh_mention_avatar(const std::string& user_id, const tk::Image* avatar) override;
    void refresh_room_mention_avatar(const tk::Image* avatar) override;
    void set_font_role(FontRole role) override
    {
        NSFont* f = ns_font_for_role(role);
        view_.font = f;
        if (placeholder_)
        {
            placeholder_.font = f;
        }
    }
    void begin_edit_group() override;
    void end_edit_group() override;
    std::pair<int, int> selection_byte_range() const override;
    void set_selection_byte_range(int start, int end) override;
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
        occlusion_query_ = std::move(fn);
    }
    // Queried per point by TKOcclusionScrollView's -hitTest:.
    bool occluded_at(NSPoint p) const
    {
        return macos::occluded_at(occlusion_query_, p);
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
    // See NSTextFieldNative::invalidate_for_scale_change — same rationale,
    // mirrored here for the multi-line control.
    void invalidate_for_scale_change() override
    {
        refresh_image();
    }
    // forward_pointer_down/drag/up are NOT overridden — see
    // NSTextFieldNative's identical comment; scroll_/view_ stay real,
    // alphaValue-0 subviews that keep receiving real AppKit input directly.

    void notify_focus_gained();
    void notify_focus_lost();
    void notify_pointer_down();
    // Called from TKTextViewBridge's -textViewDidChangeSelection: — see that
    // method's doc comment for why this is needed.
    void notify_selection_changed();
    void refresh_image();
    // Wrapped height of placeholder_ at its current frame width — used by
    // natural_height() (while the real document is empty) and by set_rect()
    // to size the placeholder overlay itself. Returns 0 if there's no
    // placeholder to show.
    float placeholder_natural_height() const;

    std::function<bool(NavKey)> popup_nav_;
    std::function<bool()> on_edit_last_;
    ShortcutHandler on_shortcut_;
    ImagePasteHandler on_image_paste_;
    FilePasteHandler on_file_paste_;

private:
    std::function<std::optional<Rect>()> occlusion_query_;
    TKSurfaceView* superview_ = nil;
    NSScrollView* scroll_ = nil;
    NSTextView* view_ = nil;
    TKTextViewBridge* bridge_ = nil;
    NSTextView* placeholder_ = nil;
    // NSViewBoundsDidChange observer on scroll_.contentView — re-captures the
    // bitmap after a native scroll (mouse wheel / caret paging) so the visible
    // canvas image isn't left showing a stale scroll offset.
    id scroll_observer_ = nil;
    NSTimer* blink_timer_ = nil;
    // Tracks notify_focus_gained/notify_focus_lost — see
    // caret_blink_visible() above.
    bool has_focus_ = false;
    // Current canvas-caret blink phase, flipped on each blink_timer_ tick
    // and reset to visible on every focus change — see caret_blink_visible()
    // above and blink_timer_'s block.
    bool caret_blink_visible_ = true;
    float last_height_ = 0.f;
    // Tracks the last value passed to set_visible(). Mirrors the
    // freshly-created NSScrollView's default (hidden=NO ⇒ visible).
    bool visible_ = true;
    std::string placeholder_text_;
    // Rect actually applied to scroll_'s frame (in widget-tree coordinates)
    // by the last set_rect() call — see rendered_image_rect().
    Rect applied_rect_{};
    std::unique_ptr<tk::Image> cached_image_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<void(float)> on_height_changed_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
    // Raw (not NSColor) so insert_mention() can hand them straight to
    // tk::PillSpec / tk::render_pill_bitmap without a lossy round trip.
    tk::MentionColors mention_colors_{};
    // Lazily created — CanvasFactory is a stateless-ish per-backend wrapper
    // (fresh CG objects per call), cheap to own here rather than threading a
    // Surface reference through just for this one rasterization call.
    std::unique_ptr<CanvasFactory> pill_factory_;
    // Small, dedicated mark-and-sweep cache for rasterized mention-pill
    // bitmaps (tk::PixmapCache — same class/eviction policy the app's
    // network-media caches use, sized down since these are tiny synthetic
    // renders, not fetched media). Pinning is exact here (TKMentionAttachment
    // holds the ImageRef for exactly as long as the mention is in the
    // document — see its comment), so plain sweep() (drop expired,
    // unreferenced entries) is enough; the generational peek()/
    // advance_generation() dance ShellBase::run_image_gc_ uses for the
    // network-media caches exists for entries that are merely peek()'d, not
    // exactly pinned, which doesn't apply here.
    tk::PixmapCache pill_cache_{4u * 1024u * 1024u, std::chrono::seconds{30}};
};

} // namespace tk::macos

// NSTextView subclass that defers paste: to the C++ owner. When the owner
// reports it consumed the paste (because there's image data on the
// pasteboard), we skip the super implementation so AppKit doesn't insert
// a placeholder character or attachment for the image.
@interface TKComposeTextView : NSTextView
@property(nonatomic, assign) tk::macos::NSTextViewNative* owner;
@end

@implementation TKComposeTextView

// First-responder transitions are the reliable focus signal for a document
// NSTextView: -textDidBeginEditing: only fires on the first *edit*, not on a
// programmatic makeFirstResponder: (the compose bar's default focus on room
// open), so without this the canvas-drawn caret wouldn't appear until the
// user typed. notify_focus_gained/lost are idempotent, so the delegate hooks
// can still fire too.
- (BOOL)becomeFirstResponder
{
    BOOL ok = [super becomeFirstResponder];
    if (ok && self.owner)
    {
        self.owner->notify_focus_gained();
    }
    return ok;
}
- (BOOL)resignFirstResponder
{
    BOOL ok = [super resignFirstResponder];
    if (ok && self.owner)
    {
        self.owner->notify_focus_lost();
    }
    return ok;
}

- (BOOL)validateMenuItem:(NSMenuItem*)item
{
    if (item.action == @selector(paste:) || item.action == @selector(pasteAsPlainText:))
    {
        if (self.owner && self.owner->on_image_paste_)
        {
            NSPasteboard* pb = [NSPasteboard generalPasteboard];
            if ([pb availableTypeFromArray:@[
                    NSPasteboardTypePNG, NSPasteboardTypeTIFF, (NSPasteboardType) @"public.jpeg",
                    (NSPasteboardType) @"public.webp"
                ]])
            {
                return YES;
            }
        }
        // Files copied in Finder ("Copy", not a drag): Cmd+V is normally
        // dispatched as the Edit menu's key equivalent, which asks this
        // method before -paste: ever runs — without this check the menu
        // reports "disabled" for a file-only pasteboard and the key press
        // never reaches maybe_handle_paste() at all.
        if (self.owner && self.owner->on_file_paste_)
        {
            NSPasteboard* pb = [NSPasteboard generalPasteboard];
            if ([pb canReadObjectForClasses:@[ NSURL.class ]
                                    options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}])
            {
                return YES;
            }
        }
    }
    return [super validateMenuItem:item];
}
- (void)paste:(id)sender
{
    if (self.owner && self.owner->maybe_handle_paste())
    {
        return;
    }
    [super paste:sender];
}
// Cmd+Shift+V — paste-as-plain-text on macOS. Same routing.
- (void)pasteAsPlainText:(id)sender
{
    if (self.owner && self.owner->maybe_handle_paste())
    {
        return;
    }
    [super pasteAsPlainText:sender];
}
// Runs before the menu's key equivalents, so ⌘I is italic here and room info
// elsewhere.
- (BOOL)performKeyEquivalent:(NSEvent*)event
{
    if (self.window.firstResponder == self && self.owner && self.owner->on_shortcut_ &&
        (event.modifierFlags & NSEventModifierFlagCommand) &&
        self.owner->on_shortcut_(translate_key_event(event), true))
    {
        return YES;
    }
    return [super performKeyEquivalent:event];
}
- (void)keyDown:(NSEvent*)event
{
    if (self.owner && self.owner->popup_nav_)
    {
        unsigned short kc = event.keyCode;
        tk::NativeTextArea::NavKey nk{};
        bool is_nav = true;
        if (kc == 126)
        {
            nk = tk::NativeTextArea::NavKey::Up;
        }
        else if (kc == 125)
        {
            nk = tk::NativeTextArea::NavKey::Down;
        }
        else if (kc == 123)
        {
            nk = tk::NativeTextArea::NavKey::Left;
        }
        else if (kc == 124)
        {
            nk = tk::NativeTextArea::NavKey::Right;
        }
        else if (kc == 53)
        {
            nk = tk::NativeTextArea::NavKey::Escape;
        }
        else if (kc == 48)
        {
            nk = (event.modifierFlags & NSEventModifierFlagShift)
                     ? tk::NativeTextArea::NavKey::ShiftTab
                     : tk::NativeTextArea::NavKey::Tab;
        }
        else
        {
            is_nav = false;
        }
        if (is_nav && self.owner->popup_nav_(nk))
        {
            return;
        }
    }
    // Up in an empty composer (popup didn't consume it) → edit the last
    // own message (Element/Slack convention).
    if (self.owner && self.owner->on_edit_last_ && event.keyCode == 126 && self.string.length == 0)
    {
        if (self.owner->on_edit_last_())
        {
            return;
        }
    }
    [super keyDown:event];
}

// Fires on every native mouse-button-down, whether or not it changes first-
// responder status — see NativeTextField::set_on_pointer_down's doc comment
// (host.h) for why this is needed.
- (void)mouseDown:(NSEvent*)event
{
    [super mouseDown:event];
    if (self.owner)
    {
        self.owner->notify_pointer_down();
    }
}

// ── Drag-and-drop destination ───────────────────────────────────────────
// NSTextView is editable, so AppKit's own default drag handling is active
// and would otherwise claim a file drag before the Surface's own
// -draggingEntered:/-performDragOperation: ever sees it (this view is a
// subview of the Surface's TKSurfaceView) — inserting the dropped file's
// path as plain text instead of attaching it. Forward to the same Host
// dispatch the Surface itself uses, via self.owner.

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    return self.owner ? self.owner->dragging_entered(sender) : NSDragOperationNone;
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender
{
    return self.owner ? self.owner->dragging_updated(sender) : NSDragOperationNone;
}

- (void)draggingExited:(id<NSDraggingInfo>)sender
{
    if (self.owner)
    {
        self.owner->dragging_exited(sender);
    }
}

- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender
{
    return self.owner && self.owner->prepare_for_drag_operation(sender);
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    return self.owner ? self.owner->perform_drag_operation(sender) : NO;
}

// Caret rendering is owned by the canvas from here on (see
// NSTextViewNative::caret_rect()/caret_blink_visible()) — this documented
// AppKit override point is how a directly-owned NSTextView subclass (unlike
// NSTextFieldNative's shared window field editor — see its own doc comment
// on why it can't do this) suppresses its own caret paint so it never gets
// baked into the capture, letting the blink timer toggle canvas-side
// visibility without ever needing to recapture the whole control.
- (void)drawInsertionPointInRect:(NSRect)rect color:(NSColor*)color turnedOn:(BOOL)flag
{
    (void)rect;
    (void)color;
    (void)flag;
}

@end

// Non-editable NSTextView used purely to render the placeholder string. It is
// an NSTextView (not an NSTextField) so its glyphs are laid out by the exact
// same TextKit path — same textContainerInset, same lineFragmentPadding — as
// the real compose text in view_, landing in the identical position. hitTest:
// returns nil so a click on the empty field still reaches the text view under
// it.
@interface TKPlaceholderTextView : NSTextView
@end

@implementation TKPlaceholderTextView
- (NSView*)hitTest:(NSPoint)point
{
    (void)point;
    return nil;
}
- (BOOL)acceptsFirstResponder
{
    return NO;
}
@end

// `NSTextViewDelegate` gives us textDidChange + the Return-key trap via
// `textView:doCommandBySelector:`. Shift+Return falls through to
// insertNewline:, so we only swallow plain Return.
//
// `-textDidChange:` also reapplies the InlineEmoji font size to emoji runs
// after every real edit. It fires once per user edit, after that edit's own
// layout processing has fully completed, so — unlike hooking
// NSTextStorageDelegate's `-textStorage:didProcessEditing:...` — reapplying
// attributes here can't race the edit's pending layout-manager notification.
// reformat_emoji_runs() itself uses NSLayoutManager temporary attributes
// rather than NSTextStorage's permanent ones, so it never re-triggers
// -textDidChange: and needs no recursion guard.
@interface TKTextViewBridge : NSObject <NSTextViewDelegate>
@property(nonatomic, assign) tk::macos::NSTextViewNative* owner;
@end

@implementation TKTextViewBridge

- (void)textDidChange:(NSNotification*)note
{
    if (self.owner)
    {
        self.owner->reformat_emoji_runs();
        self.owner->notify_changed();
    }
}

- (BOOL)textView:(NSTextView*)tv doCommandBySelector:(SEL)sel
{
    if (sel == @selector(insertNewline:))
    {
        if (self.owner)
        {
            self.owner->notify_submit();
        }
        return YES; // swallowed — caller doesn't insert the newline
    }
    return NO;
}

// NSTextView (via its NSText ancestry) posts these through the delegate
// regardless of whether the delegate implements NSTextFieldDelegate's
// NSControl-specific hooks — mirrors TKTextFieldBridge's
// controlTextDidBeginEditing:/controlTextDidEndEditing: for the single-line
// field, giving NativeTextArea the same focus-changed signal.
- (void)textDidBeginEditing:(NSNotification*)note
{
    if (self.owner)
    {
        self.owner->notify_focus_gained();
    }
}

- (void)textDidEndEditing:(NSNotification*)note
{
    if (self.owner)
    {
        self.owner->notify_focus_lost();
    }
}

// Fires on every caret move or selection change — keyboard (arrows,
// Home/End, Cmd+A, Shift+arrow) as well as mouse — regardless of whether
// the text content itself changed. Without this, moving the caret with the
// keyboard never recaptures the canvas-owned caret/selection (see
// NSTextViewNative::notify_selection_changed's doc comment): it would rely
// solely on the ~530ms blink timer, which only repaints the caret's current
// rect and leaves stale copies behind as it moves.
- (void)textViewDidChangeSelection:(NSNotification*)notification
{
    if (self.owner)
    {
        self.owner->notify_selection_changed();
    }
}

@end

// Inline mention pill: an atomic NSTextAttachment carrying the mention's
// metadata. AppKit treats the attachment as a single character (U+FFFC), so
// caret movement / backspace are atomic. The pill's actual appearance (bg,
// avatar, label) is rasterized once via tk::render_pill_bitmap — the same
// shared renderer every other platform uses — and set as this attachment's
// image via TKImagePillCell, rather than a bespoke NSBezierPath+NSColor
// drawing implementation living only on macOS.
@interface TKMentionAttachment : NSTextAttachment
{
@public
    // Pins the rasterized bitmap in NSTextViewNative::pill_cache_ un-evictable
    // for exactly as long as this attachment is alive. Objective-C++
    // default-constructs/destructs non-trivial C++ ivars in +alloc/-dealloc,
    // so this drops automatically — no manual "run removed" hook needed: the
    // attachment's own ARC lifetime (retained by NSTextStorage while the
    // mention is present, released on delete/edit) IS the pin/unpin signal.
    tk::ImageRef pillPin_;
}
@property(nonatomic, copy) NSString* userId;
@property(nonatomic, copy) NSString* displayName;
@property(nonatomic, assign) BOOL isRoom;
@end

@implementation TKMentionAttachment
@end

// Inline MSC2545 custom-emoticon pill: an atomic NSTextAttachment carrying
// the shortcode/mxc source, drawn as a bitmap by its cell. Same atomic-
// character behaviour as TKMentionAttachment (caret/backspace move over it
// as one unit).
@interface TKEmoticonAttachment : NSTextAttachment
@property(nonatomic, copy) NSString* shortcode;
@property(nonatomic, copy) NSString* mxcUrl;
@end

@implementation TKEmoticonAttachment
@end

// Minimal NSTextAttachmentCell that just draws a pre-rendered bitmap at its
// own size. Shared by both TKEmoticonAttachment (MSC2545 custom emoticons)
// and TKMentionAttachment (mention pills, via tk::render_pill_bitmap) — once
// the pixels are already rasterized, "draw this image, sized to fill the
// attachment" is identical for both, so there is no per-kind drawing code.
@interface TKImagePillCell : NSTextAttachmentCell
// How far below the text view's baseline the bitmap's own bottom edge
// should sit — i.e. the pill's real descent. 0 (the default, used for
// TKEmoticonAttachment) reproduces the previous behavior: the cell's
// bottom flush with the baseline. Only mention pills set this non-zero
// (see insert_mention/refresh_mention_avatar below).
@property(nonatomic, assign) CGFloat pillDescent;
@end

@implementation TKImagePillCell
- (NSSize)cellSize
{
    return self.image ? self.image.size : NSMakeSize(20, 20);
}
- (void)drawWithFrame:(NSRect)frame inView:(NSView*)controlView
{
    (void)controlView;
    [self.image drawInRect:frame];
}
// The actual lever for an attachment's vertical placement — NSTextAttachment
// .bounds.origin.y turned out NOT to move anything (confirmed empirically:
// setting it away from the AppKit default had no visible effect, the same
// no-op pattern GTK's gtk_widget_set_valign(GTK_ALIGN_BASELINE_FILL) and
// Windows' GetMetrics().baseline both turned out to be for their respective
// native text engines). "Returns the offset of the cell's bottom from the
// line fragment's baseline" per NSTextAttachmentCell's own documented
// contract — negative moves the cell's bottom below the baseline, which is
// what reserves the pill's real descent space instead of planting its
// bottom flush with the baseline.
- (NSPoint)cellBaselineOffset
{
    return NSMakePoint(0, -self.pillDescent);
}
@end

// scroll_ is the text area's outermost subview of the surface, so it is the
// view whose -hitTest: must decline a point under a popup — declining in
// the text view inside it would just leave the click to the clip/scroll
// view. See occluded_at().
@interface TKOcclusionScrollView : NSScrollView
@property(nonatomic, assign) tk::macos::NSTextViewNative* owner;
@end

@implementation TKOcclusionScrollView
- (NSView*)hitTest:(NSPoint)point
{
    if (self.owner && self.owner->occluded_at(point))
    {
        return nil;
    }
    return [super hitTest:point];
}
@end

namespace tk::macos
{

NSTextViewNative::NSTextViewNative(TKSurfaceView* superview) : superview_(superview)
{
    TKOcclusionScrollView* sv = [[TKOcclusionScrollView alloc] initWithFrame:NSZeroRect];
    sv.owner = this;
    scroll_ = sv;
    scroll_.borderType = NSNoBorder;
    scroll_.hasVerticalScroller = YES;
    scroll_.hasHorizontalScroller = NO;
    scroll_.autohidesScrollers = YES;
    scroll_.drawsBackground = NO;

    TKComposeTextView* tv = [[TKComposeTextView alloc] initWithFrame:NSMakeRect(0, 0, 200, 40)];
    tv.owner = this;
    view_ = tv;
    view_.minSize = NSMakeSize(0, 0);
    view_.maxSize = NSMakeSize(FLT_MAX, FLT_MAX);
    view_.verticallyResizable = YES;
    view_.horizontallyResizable = NO;
    view_.autoresizingMask = NSViewWidthSizable;
    // Drive the wrap width explicitly from set_rect() rather than letting the
    // container track the text view's frame: this NSScrollView is alpha-0 and
    // only ever cacheDisplayInRect:'d, so it never goes through a normal tile
    // pass and widthTracksTextView was leaving the container unbounded — long
    // lines scrolled horizontally instead of wrapping.
    view_.textContainer.widthTracksTextView = NO;
    view_.textContainer.containerSize = NSMakeSize(0, FLT_MAX);
    view_.drawsBackground = NO;
    view_.richText = NO;
    view_.usesFontPanel = NO;
    view_.allowsUndo = YES;
    view_.textContainerInset = NSMakeSize(4, 6);

    scroll_.documentView = view_;
    scroll_.contentView.postsBoundsChangedNotifications = YES;
    {
        NSTextViewNative* self_ptr = this;
        scroll_observer_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSViewBoundsDidChangeNotification
                        object:scroll_.contentView
                         queue:nil
                    usingBlock:^(NSNotification*) {
                        self_ptr->refresh_image();
                    }];
    }
    // Canvas-drawn-text spike — see NSTextFieldNative's ctor comment for the
    // full rationale, including refresh_image()'s temporary-flip-to-1.0
    // fix for the confirmed-on-hardware alpha-scaling bug. placeholder_
    // below is deliberately left untouched (real, visible, alphaValue 1) —
    // it's non-interactive decorative text, not part of the native-input
    // problem this spike addresses, mirroring GtkNativeTextArea's placeholder.
    scroll_.alphaValue = 0.0;
    // See NSTextFieldNative's ctor comment on wantsLayer=NO — same fix,
    // same confirmed-on-hardware bug. view_ (the actual NSTextView content,
    // not scroll_'s own chrome) is what draws glyphs/cursor/selection, so
    // it needs this even more than scroll_ does.
    scroll_.wantsLayer = NO;
    view_.wantsLayer = NO;
    [superview_ addSubview:scroll_];

    // Placeholder overlay — shown when text is empty and a placeholder string
    // is set. A non-editable NSTextView configured identically to view_ so
    // TextKit lays its glyphs in the exact same spot as real typed text.
    // Sibling of scroll_, above it in z-order.
    TKPlaceholderTextView* ph =
        [[TKPlaceholderTextView alloc] initWithFrame:NSMakeRect(0, 0, 200, 40)];
    placeholder_ = ph;
    placeholder_.editable = NO;
    placeholder_.selectable = NO;
    placeholder_.drawsBackground = NO;
    placeholder_.richText = NO;
    placeholder_.verticallyResizable = YES;
    placeholder_.horizontallyResizable = NO;
    placeholder_.autoresizingMask = NSViewWidthSizable;
    placeholder_.textContainerInset = view_.textContainerInset;
    placeholder_.textContainer.lineFragmentPadding = view_.textContainer.lineFragmentPadding;
    // Container width is driven explicitly (set_rect / placeholder_natural_height)
    // rather than tracking the view, so a measurement pass can't be undone by a
    // later auto-resize.
    placeholder_.textContainer.widthTracksTextView = NO;
    placeholder_.wantsLayer = NO;
    // Apply FontRole::Body so both view_ and placeholder_ get the correct size
    // in one call (set_font_role sets both). placeholder_ must exist first.
    set_font_role(FontRole::Body);
    view_.textColor = NSColor.textColor;
    placeholder_.textColor = NSColor.placeholderTextColor;
    placeholder_.hidden = YES;
    [superview_ addSubview:placeholder_];

    bridge_ = [[TKTextViewBridge alloc] init];
    bridge_.owner = this;
    view_.delegate = bridge_;
}

NSTextViewNative::~NSTextViewNative()
{
    [blink_timer_ invalidate];
    blink_timer_ = nil;
    if (scroll_observer_)
    {
        [[NSNotificationCenter defaultCenter] removeObserver:scroll_observer_];
        scroll_observer_ = nil;
    }
    if (bridge_)
    {
        bridge_.owner = nullptr;
    }
    view_.delegate = nil;
    if ([view_ isKindOfClass:[TKComposeTextView class]])
    {
        static_cast<TKComposeTextView*>(view_).owner = nullptr;
    }
    static_cast<TKOcclusionScrollView*>(scroll_).owner = nullptr;
    [scroll_ removeFromSuperview];
    [placeholder_ removeFromSuperview];
    scroll_ = nil;
    view_ = nil;
    bridge_ = nil;
    placeholder_ = nil;
}

void NSTextViewNative::set_rect(Rect r)
{
    // Superview is flipped (y grows downward). NSTextView draws text
    // top-aligned, so centre the scroller within the rect when its
    // natural height is shorter than the rect (a single line in a tall
    // card); fill the rect when content overflows so it scrolls instead.
    // Mirrors NSTextFieldNative::set_rect.
    const CGFloat rw = std::round(r.w);
    // Constrain the text container to the target width up front, so
    // natural_height() below measures the wrapped height and long lines wrap
    // instead of scrolling sideways. (widthTracksTextView is off — see ctor.)
    view_.textContainer.containerSize =
        NSMakeSize(std::max<CGFloat>(0.0, rw - view_.textContainerInset.width * 2), FLT_MAX);
    {
        NSRect vf = view_.frame;
        vf.size.width = rw;
        view_.frame = vf;
    }
    CGFloat rh = std::round(r.h);
    CGFloat nh = natural_height();
    CGFloat h = (nh > 0 && nh < rh) ? nh : rh;
    // Pin x/y to integers: refresh_image() rasterises the glyphs from scroll_
    // at this origin and TextArea::paint() blits that bitmap back at
    // applied_rect_ — a fractional delta between the two subpixel-resamples the
    // captured text (reads as a slightly different weight).
    CGFloat x = std::floor(r.x);
    CGFloat y = std::floor(r.y) + (rh - h) / 2.0;
    scroll_.frame = NSMakeRect(x, y, rw, h);
    // Applied rect, in the same widget-tree coordinates as `r` — see
    // rendered_image_rect().
    applied_rect_ = {float(x), float(y), float(rw), float(h)};
    if (placeholder_)
    {
        // Exact same frame as scroll_: placeholder_ carries the identical
        // textContainerInset + lineFragmentPadding + font, so matching the
        // frames makes its glyphs land where real typed text would.
        placeholder_.frame = scroll_.frame;
        placeholder_.textContainer.containerSize = NSMakeSize(
            std::max<CGFloat>(0.0, rw - placeholder_.textContainerInset.width * 2), FLT_MAX);
    }
    refresh_image();
}

// Attributes for text the composer inserts programmatically: the view's
// font plus an explicit dynamic text colour. Without a foreground-colour key
// AppKit draws the run black, and typing next to such a run inherits it
// (typingAttributes comes from the preceding character). An emptied text
// storage also resets typingAttributes to a colourless default, so a restored
// draft copied from it would render black until the next keystroke.
static NSDictionary* composer_text_attributes(NSTextView* view)
{
    NSMutableDictionary* attrs =
        [view.typingAttributes mutableCopy] ?: [NSMutableDictionary dictionary];
    if (view.font)
    {
        attrs[NSFontAttributeName] = view.font;
    }
    attrs[NSForegroundColorAttributeName] = NSColor.textColor;
    return attrs;
}

void NSTextViewNative::set_text(std::string t)
{
    NSString* s = [NSString stringWithUTF8String:t.c_str()] ?: @"";
    // Set through an attributed string carrying the view's typing attributes
    // (font, colour, paragraph style) rather than editing textStorage's bare
    // mutableString: the latter leaves the inserted characters with no font
    // attribute, so a restored draft renders in the layout manager's fallback
    // font instead of the control's own — visibly different weight/size from
    // freshly typed text on the same line. Mirrors what -insertText: applies
    // on a real keystroke.
    NSAttributedString* as =
        [[NSAttributedString alloc] initWithString:s attributes:composer_text_attributes(view_)];
    [view_.textStorage setAttributedString:as];
    // New content, not an edit: Cmd+Z must not bring the old text (another
    // room's draft) back.
    [view_.undoManager removeAllActions];
    // Re-run emoji sizing the same way a user edit does (textDidChange:),
    // so restored drafts match typed text for emoji too.
    reformat_emoji_runs();
    if (placeholder_)
    {
        placeholder_.hidden = !t.empty() || placeholder_text_.empty();
    }
    refresh_image();
}

std::string NSTextViewNative::text() const
{
    NSString* s = view_.textStorage.string ?: @"";
    return [s UTF8String] ? std::string([s UTF8String]) : std::string{};
}

void NSTextViewNative::set_placeholder(std::string ph)
{
    placeholder_text_ = ph;
    NSString* s = [NSString stringWithUTF8String:ph.c_str()] ?: @"";
    NSDictionary* attrs = @{
        NSFontAttributeName :
            (placeholder_.font ?: [NSFont systemFontOfSize:[NSFont systemFontSize]]),
        NSForegroundColorAttributeName : NSColor.placeholderTextColor,
    };
    [placeholder_.textStorage
        setAttributedString:[[NSAttributedString alloc] initWithString:s attributes:attrs]];
    placeholder_.hidden = scroll_.hidden || !text().empty() || ph.empty();
    // A placeholder can now wrap to multiple lines while the document is
    // empty (see natural_height()'s placeholder branch), so re-report the
    // height the same way notify_changed() does for real content edits.
    float h = natural_height();
    if (h != last_height_ && on_height_changed_)
    {
        last_height_ = h;
        on_height_changed_(h);
    }
}

float NSTextViewNative::placeholder_natural_height() const
{
    if (!placeholder_ || placeholder_text_.empty())
    {
        return 0.f;
    }
    // Wrapped height of just the glyphs, WITHOUT container inset — the caller
    // (natural_height()) adds the inset once, same as its real-content branch.
    CGFloat w = scroll_.frame.size.width;
    if (w <= 0)
    {
        w = placeholder_.frame.size.width;
    }
    placeholder_.textContainer.containerSize =
        NSMakeSize(std::max<CGFloat>(0.0, w - placeholder_.textContainerInset.width * 2), FLT_MAX);
    [placeholder_.layoutManager ensureLayoutForTextContainer:placeholder_.textContainer];
    NSRect used = [placeholder_.layoutManager usedRectForTextContainer:placeholder_.textContainer];
    return static_cast<float>(used.size.height);
}

void NSTextViewNative::set_focused(bool focused)
{
    if (focused)
    {
        [view_.window makeFirstResponder:view_];
    }
    else
    {
        // Yield first-responder status back to the surface rather than
        // leaving it on this view — matches NSTextFieldNative::set_focused's
        // bidirectional behaviour and the Win32/GTK4/Qt backends.
        [view_.window makeFirstResponder:superview_];
    }
}
void NSTextViewNative::set_visible(bool visible)
{
    visible_ = visible;
    scroll_.hidden = !visible;
    if (placeholder_)
    {
        placeholder_.hidden = !visible || !text().empty() || placeholder_text_.empty();
    }
}
void NSTextViewNative::set_enabled(bool enabled)
{
    view_.editable = enabled;
    view_.selectable = enabled;
}

float NSTextViewNative::natural_height() const
{
    if (!view_)
    {
        return 0.f;
    }
    if (text().empty() && !placeholder_text_.empty())
    {
        // An empty NSTextView reports just one line's height, which clips
        // a placeholder long enough to wrap — measure the placeholder
        // itself instead. Add the same textContainerInset padding the
        // non-empty branch below adds, or the reserved row height falls
        // short of what view_ actually needs once focused/typed into,
        // making the document overflow scroll_'s frame (cursor rendering
        // low, a sliver of the vertical scroller peeking in).
        return placeholder_natural_height() +
               static_cast<float>(view_.textContainerInset.height * 2);
    }
    [view_.layoutManager ensureLayoutForTextContainer:view_.textContainer];
    NSRect used = [view_.layoutManager usedRectForTextContainer:view_.textContainer];
    return static_cast<float>(used.size.height + view_.textContainerInset.height * 2);
}

void NSTextViewNative::notify_changed()
{
    refresh_image();
    if (on_changed_)
    {
        on_changed_(text());
    }
    if (placeholder_)
    {
        placeholder_.hidden = scroll_.hidden || !text().empty() || placeholder_text_.empty();
    }
    float h = natural_height();
    if (h != last_height_ && on_height_changed_)
    {
        last_height_ = h;
        on_height_changed_(h);
    }
}
void NSTextViewNative::notify_submit()
{
    if (on_submit_)
    {
        on_submit_();
    }
}
void NSTextViewNative::notify_focus_gained()
{
    // Idempotent: reached both from -becomeFirstResponder (fires on a
    // programmatic makeFirstResponder:, e.g. the compose bar's default focus on
    // room open) and from the -textDidBeginEditing: delegate hook (fires on the
    // first user edit). Whichever lands first wins; the other is a no-op.
    if (has_focus_)
    {
        return;
    }
    has_focus_ = true;
    caret_blink_visible_ = true;
    refresh_image();
    if (!blink_timer_)
    {
        NSTextViewNative* self_ptr = this;
        // Caret is canvas-owned (see caret_rect()/caret_blink_visible()
        // below, and -drawInsertionPointInRect:color:turnedOn:'s no-op
        // override on TKComposeTextView) — each tick only toggles
        // caret_blink_visible_ and requests a scoped repaint of the
        // caret's own small rect, not a full refresh_image() capture.
        blink_timer_ = [NSTimer
            scheduledTimerWithTimeInterval:0.53
                                   repeats:YES
                                     block:^(NSTimer*) {
                                         self_ptr->caret_blink_visible_ =
                                             !self_ptr->caret_blink_visible_;
                                         if (self_ptr->on_repaint_needed_)
                                         {
                                             self_ptr->on_repaint_needed_(self_ptr->caret_rect());
                                         }
                                     }];
    }
    if (on_focus_changed_)
    {
        on_focus_changed_(true);
    }
}
void NSTextViewNative::notify_focus_lost()
{
    if (!has_focus_)
    {
        return;
    }
    has_focus_ = false;
    [blink_timer_ invalidate];
    blink_timer_ = nil;
    refresh_image();
    if (on_focus_changed_)
    {
        on_focus_changed_(false);
    }
}
void NSTextViewNative::notify_selection_changed()
{
    // Arrow/Home/End/Cmd+A movement and keyboard selection change the
    // caret/selection synchronously inside AppKit's own key handling, but
    // nothing else notices — the caret is canvas-owned (see
    // caret_rect()/caret_blink_visible() above) and the selection highlight
    // lives in the captured bitmap. Recapture right away instead of waiting
    // for the next blink tick, which only repaints the caret's *current*
    // rect — the stale one it just moved away from is never erased
    // (visible as caret afterimages left behind while arrowing across a
    // long line) — and force the caret solid so it doesn't render invisible
    // mid-move just because it landed on an "off" blink phase.
    caret_blink_visible_ = true;
    if (blink_timer_)
    {
        [blink_timer_ setFireDate:[NSDate dateWithTimeIntervalSinceNow:0.53]];
    }
    refresh_image();
}

void NSTextViewNative::refresh_image()
{
    if (!scroll_ || scroll_.bounds.size.width <= 0 || scroll_.bounds.size.height <= 0)
    {
        return;
    }
    NSBitmapImageRep* rep = [scroll_ bitmapImageRepForCachingDisplayInRect:scroll_.bounds];
    if (!rep)
    {
        return;
    }
    // See NSTextFieldNative::refresh_image — same confirmed-on-hardware
    // alphaValue-scales-rendered-content fix.
    CGFloat saved_alpha = scroll_.alphaValue;
    scroll_.alphaValue = 1.0;
    [scroll_ cacheDisplayInRect:scroll_.bounds toBitmapImageRep:rep];
    scroll_.alphaValue = saved_alpha;
    CGImageRef cgImage = rep.CGImage;
    if (!cgImage)
    {
        return;
    }
    cached_image_ = tk::cg::make_image(cgImage);
    if (on_repaint_needed_)
    {
        on_repaint_needed_(applied_rect_);
    }
}
void NSTextViewNative::notify_pointer_down()
{
    if (on_pointer_down_)
    {
        on_pointer_down_();
    }
}

void NSTextViewNative::reformat_emoji_runs()
{
    if (!view_)
    {
        return;
    }
    NSString* s = view_.textStorage.string ?: @"";
    std::string utf8 = [s UTF8String] ? std::string([s UTF8String]) : std::string{};
    auto ranges = tk::find_emoji_byte_ranges(utf8);

    NSUInteger len = s.length;
    NSFont* base_font = view_.font;
    NSLayoutManager* lm = view_.layoutManager;
    // Reset the whole range to the base font first — full reset-and-reapply
    // on every change avoids tracking stale emoji ranges across undo/paste.
    // Applied as NSLayoutManager *temporary* attributes rather than
    // NSTextStorage's permanent ones: this is Apple's documented mechanism
    // for overlaying a visual attribute onto text as it's edited (also used
    // for e.g. spelling-squiggle underlines), and it fully participates in
    // layout (glyph advance / line height) without going through
    // NSTextStorage's beginEditing/endEditing edit-processing cycle — the
    // permanent-attribute version of this raced the same edit's own pending
    // layout-manager notification and produced 0-width emoji glyphs.
    if (base_font && len > 0)
    {
        [lm setTemporaryAttributes:@{NSFontAttributeName : base_font}
                 forCharacterRange:NSMakeRange(0, len)];
    }
    if (!ranges.empty())
    {
        const int base_pt = static_cast<int>(std::round([NSFont systemFontSize]));
        const CGFloat emoji_pt = static_cast<CGFloat>(font_role_pt(FontRole::InlineEmoji, base_pt));
        NSFont* emoji_font = [NSFont systemFontOfSize:emoji_pt];

        NSData* utf8data = [s dataUsingEncoding:NSUTF8StringEncoding];
        for (const auto& r : ranges)
        {
            NSString* prefix_s = [[NSString alloc]
                initWithData:[utf8data subdataWithRange:NSMakeRange(0, r.start_byte)]
                    encoding:NSUTF8StringEncoding];
            NSString* prefix_e = [[NSString alloc]
                initWithData:[utf8data subdataWithRange:NSMakeRange(0, r.end_byte)]
                    encoding:NSUTF8StringEncoding];
            NSRange range = NSMakeRange(prefix_s.length, prefix_e.length - prefix_s.length);
            [lm addTemporaryAttributes:@{NSFontAttributeName : emoji_font} forCharacterRange:range];
        }
    }
}

void NSTextViewNative::insert_at_cursor(std::string text)
{
    if (!view_)
    {
        return;
    }
    NSString* s = [NSString stringWithUTF8String:text.c_str()];
    if (!s)
    {
        return;
    }
    NSRange sel = view_.selectedRange;
    if ([view_ shouldChangeTextInRange:sel replacementString:s])
    {
        // Attributed, not a bare string: into an emptied storage (draft replay
        // after a room switch) a bare string has no neighbour to inherit
        // font/colour from and draws black.
        NSAttributedString* as =
            [[NSAttributedString alloc] initWithString:s
                                            attributes:composer_text_attributes(view_)];
        [view_.textStorage replaceCharactersInRange:sel withAttributedString:as];
        [view_ didChangeText];
        NSRange after = NSMakeRange(sel.location + s.length, 0);
        [view_ setSelectedRange:after];
    }
}

tk::Rect NSTextViewNative::cursor_rect() const
{
    if (!view_)
    {
        return {};
    }
    NSRange sel = view_.selectedRange;
    NSRange glyph = [view_.layoutManager glyphRangeForCharacterRange:NSMakeRange(sel.location, 0)
                                                actualCharacterRange:nullptr];
    NSRect cr = [view_.layoutManager boundingRectForGlyphRange:NSMakeRange(glyph.location, 0)
                                               inTextContainer:view_.textContainer];
    if (view_.textStorage.length == 0)
    {
        // Empty document: there's no glyph, so boundingRectForGlyphRange
        // returns a zero rect and the canvas would skip painting the caret
        // entirely — it wouldn't show until the first keystroke. Place it at
        // the first-glyph origin with a real line height instead.
        NSFont* f = view_.font ?: [NSFont systemFontOfSize:[NSFont systemFontSize]];
        NSRect extra = [view_.layoutManager extraLineFragmentRect];
        CGFloat lh = extra.size.height > 0.0 ? extra.size.height
                                             : [view_.layoutManager defaultLineHeightForFont:f];
        cr = NSMakeRect(view_.textContainer.lineFragmentPadding, 0.0, 0.0, lh);
    }
    cr.origin.x += view_.textContainerInset.width;
    cr.origin.y += view_.textContainerInset.height;
    // Convert to the TKSurfaceView (superview_) so the result is in the same
    // y-down coordinate space as the rest of the tk widget tree — not to
    // view_.superview (NSClipView), which is buried inside the NSScrollView
    // and has a different origin.
    NSRect inSuper = [view_ convertRect:cr toView:superview_];
    return {float(inSuper.origin.x), float(inSuper.origin.y), float(inSuper.size.width),
            float(inSuper.size.height)};
}

void NSTextViewNative::replace_range(int start, int end, std::string text)
{
    if (!view_)
    {
        return;
    }
    NSString* ns = view_.string;
    NSData* utf8 = [ns dataUsingEncoding:NSUTF8StringEncoding];
    int bounded_start = std::min(start, (int)utf8.length);
    int bounded_end = std::min(end, (int)utf8.length);
    NSString* prefix_s =
        [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, bounded_start)]
                              encoding:NSUTF8StringEncoding];
    NSString* prefix_e =
        [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, bounded_end)]
                              encoding:NSUTF8StringEncoding];
    NSRange range = NSMakeRange(prefix_s.length, prefix_e.length - prefix_s.length);
    [view_ insertText:[NSString stringWithUTF8String:text.c_str()] replacementRange:range];
}

void NSTextViewNative::begin_edit_group()
{
    if (view_)
    {
        [view_ breakUndoCoalescing];
        [view_.undoManager beginUndoGrouping];
    }
}

void NSTextViewNative::end_edit_group()
{
    if (view_)
    {
        [view_.undoManager endUndoGrouping];
        [view_ breakUndoCoalescing];
    }
}

std::pair<int, int> NSTextViewNative::selection_byte_range() const
{
    if (!view_)
    {
        return {0, 0};
    }
    NSString* s = view_.string ?: @"";
    const NSRange sel = view_.selectedRange;
    const auto bytes_to = [s](NSUInteger units)
    {
        NSString* prefix = [s substringToIndex:std::min(units, (NSUInteger)s.length)];
        return (int)[prefix dataUsingEncoding:NSUTF8StringEncoding].length;
    };
    return {bytes_to(sel.location), bytes_to(NSMaxRange(sel))};
}

void NSTextViewNative::set_selection_byte_range(int start, int end)
{
    if (!view_)
    {
        return;
    }
    NSData* utf8 = [(view_.string ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    const auto units_to = [utf8](int bytes)
    {
        const int bounded = std::clamp(bytes, 0, (int)utf8.length);
        NSString* prefix =
            [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, bounded)]
                                  encoding:NSUTF8StringEncoding];
        return prefix.length;
    };
    const NSUInteger from = units_to(start);
    [view_ setSelectedRange:NSMakeRange(from, units_to(end) - from)];
}

int NSTextViewNative::cursor_byte_pos() const
{
    if (!view_)
    {
        return 0;
    }
    NSString* s = view_.string ?: @"";
    NSUInteger loc = std::min((NSUInteger)view_.selectedRange.location, (NSUInteger)s.length);
    NSString* prefix = [s substringToIndex:loc];
    NSData* d = [prefix dataUsingEncoding:NSUTF8StringEncoding];
    return (int)d.length;
}

void NSTextViewNative::set_cursor_byte_pos(int byte_pos)
{
    if (!view_)
    {
        return;
    }
    NSString* ns = view_.string ?: @"";
    NSData* utf8 = [ns dataUsingEncoding:NSUTF8StringEncoding];
    int bounded = std::min(byte_pos, (int)utf8.length);
    NSString* prefix =
        [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, bounded)]
                              encoding:NSUTF8StringEncoding];
    [view_ setSelectedRange:NSMakeRange(prefix.length, 0)];
}

void NSTextViewNative::insert_mention(int start, int end, const std::string& user_id,
                                      const std::string& display_name, bool is_room,
                                      const tk::Image* avatar)
{
    if (!view_)
    {
        return;
    }

    // Rasterize the pill via the shared renderer every platform uses, sized
    // from tk::role_line_metrics(FontRole::Body) rather than the live text
    // view's font/NSTextView.font (which reflects the font at the insertion
    // point/selection — nil for a heterogeneous selection — so it can drift
    // per-caret-position, e.g. next to a locally-resized emoji run, and make
    // pills for different mentions come out different heights). On failure
    // (should not happen on macOS — this backend always implements
    // create_offscreen — but degrade the same way insert_emoticon() does for
    // a missing image rather than inserting an attachment with no visible
    // content), fall back to a plain-text mention.
    if (!pill_factory_)
    {
        pill_factory_ = tk::cg::make_factory();
    }
    tk::PillSpec spec;
    spec.text = is_room ? "room" : display_name;
    spec.kind = is_room ? tk::PillKind::Room : tk::PillKind::User;
    spec.image = avatar;
    // Reserve the leading-avatar slot's width even when `avatar` is still
    // null (not yet cached) — otherwise a mention inserted before its
    // avatar resolves gets a narrower pill, and refresh_mention_avatar()
    // (called once it does resolve) can only swap the attachment cell's
    // image *content*, not the width already fixed in att.bounds/cellSize,
    // so the avatar-including re-render would get squeezed into the
    // original no-avatar width. Unlike a received timeline pill, a composer
    // @room insertion is always a genuine self-mention (the popup only
    // ever offers @room for this room), so both kinds always reserve the
    // slot — no url-ambiguity to check.
    spec.reserve_leading_visual = true;
    spec.bg = mention_colors_.bg;
    spec.fg = mention_colors_.fg;
    spec.initials_bg = mention_colors_.initials_bg;
    spec.initials_fg = mention_colors_.initials_fg;
    const CGFloat scale = view_.window.backingScaleFactor ?: 2.0;

    // Reuse an already-rasterized identical pill (same kind/text/colors/
    // scale) when one is still cached, pinning it un-evictable again;
    // otherwise rasterize once and store it in the cache. pill_cache_ is a
    // small, dedicated tk::PixmapCache — the same mark-and-sweep class the
    // app's network-media caches use — so repeatedly mentioning the same
    // user across a long-lived compose session doesn't grow it unbounded:
    // each attachment holds its own pin (pillPin_) for exactly as long as
    // that mention stays in the document (see TKMentionAttachment's
    // comment).
    // Deliberately NOT tk::role_line_metrics() here: on this backend a
    // plain (non-elided) CTLayout::ascent() always reports the *entire*
    // measured height as ascent (kept for Apple Color Emoji centering
    // elsewhere — see CTLayout::ascent()'s non-elided branch), so descent
    // computed out that way is always 0. tk::cg::real_line_metrics() gets
    // the real split directly via CTFontGetAscent/GetDescent.
    const tk::cg::RealLineMetrics lm = tk::cg::real_line_metrics(tk::FontRole::Body);
    tk::ImageRef pinned = tk::render_pill_bitmap_cached(
        *pill_factory_, pill_cache_, spec, lm.ascent, lm.descent, static_cast<float>(scale));
    if (!pinned)
    {
        // No pill chrome in this fallback, so the '@' is the only visual cue
        // left that this is a mention — unlike spec.text (the pill's own
        // label), which drops it since the pill shape already conveys that.
        replace_range(start, end, is_room ? "@room" : "@" + display_name);
        return;
    }

    NSString* ns = view_.string;
    NSData* utf8 = [ns dataUsingEncoding:NSUTF8StringEncoding];
    int bs = std::min(start, (int)utf8.length);
    int be = std::min(end, (int)utf8.length);
    NSString* ps = [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, bs)]
                                         encoding:NSUTF8StringEncoding];
    NSString* pe = [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, be)]
                                         encoding:NSUTF8StringEncoding];
    NSRange range = NSMakeRange(ps.length, pe.length - ps.length);

    TKMentionAttachment* att = [[TKMentionAttachment alloc] init];
    att.userId = [NSString stringWithUTF8String:user_id.c_str()];
    att.displayName = [NSString stringWithUTF8String:display_name.c_str()];
    att.isRoom = is_room ? YES : NO;
    att->pillPin_ = pinned; // keep pill_cache_'s entry alive while this mention is

    CGImageRef cg = tk::cg::to_native_image(*pinned);
    TKImagePillCell* cell = [[TKImagePillCell alloc] init];
    const CGFloat img_w = pinned->width() / scale;
    const CGFloat img_h = pinned->height() / scale;
    cell.image = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(img_w, img_h)];
    // Reserve the pill's real descent below the baseline — see
    // TKImagePillCell's -cellBaselineOffset, the property AppKit actually
    // consults for this (NSTextAttachment.bounds.origin.y, tried first,
    // turned out to have no effect on vertical placement at all).
    cell.pillDescent = lm.descent;
    att.attachmentCell = cell;

    NSMutableAttributedString* a = [[NSMutableAttributedString alloc]
        initWithAttributedString:[NSAttributedString attributedStringWithAttachment:att]];
    // Trailing space (with the view's font) so typing continues normally.
    [a appendAttributedString:[[NSAttributedString alloc]
                                  initWithString:@" "
                                      attributes:composer_text_attributes(view_)]];

    if ([view_ shouldChangeTextInRange:range replacementString:a.string])
    {
        [view_.textStorage replaceCharactersInRange:range withAttributedString:a];
        NSUInteger caret = range.location + a.length;
        [view_ setSelectedRange:NSMakeRange(caret, 0)];
        [view_ didChangeText];
    }
    notify_changed();
}

void NSTextViewNative::insert_emoticon(int start, int end, const std::string& shortcode,
                                       const std::string& mxc_url, const tk::Image* image)
{
    if (!view_)
    {
        return;
    }
    if (!image)
    {
        replace_range(start, end, ":" + shortcode + ":");
        return;
    }
    NSString* ns = view_.string;
    NSData* utf8 = [ns dataUsingEncoding:NSUTF8StringEncoding];
    int bs = std::min(start, (int)utf8.length);
    int be = std::min(end, (int)utf8.length);
    NSString* ps = [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, bs)]
                                         encoding:NSUTF8StringEncoding];
    NSString* pe = [[NSString alloc] initWithData:[utf8 subdataWithRange:NSMakeRange(0, be)]
                                         encoding:NSUTF8StringEncoding];
    NSRange range = NSMakeRange(ps.length, pe.length - ps.length);

    constexpr CGFloat kSide = 20; // matches the reaction-chip inline image size
    CGImageRef cg = tk::cg::to_native_image(*image);
    NSImage* nsImage = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(kSide, kSide)];

    TKEmoticonAttachment* att = [[TKEmoticonAttachment alloc] init];
    att.shortcode = [NSString stringWithUTF8String:shortcode.c_str()];
    att.mxcUrl = [NSString stringWithUTF8String:mxc_url.c_str()];
    TKImagePillCell* cell = [[TKImagePillCell alloc] init];
    cell.image = nsImage;
    att.attachmentCell = cell;

    NSMutableAttributedString* a = [[NSMutableAttributedString alloc]
        initWithAttributedString:[NSAttributedString attributedStringWithAttachment:att]];
    // Trailing space (with the view's font) so typing continues normally.
    [a appendAttributedString:[[NSAttributedString alloc]
                                  initWithString:@" "
                                      attributes:composer_text_attributes(view_)]];

    if ([view_ shouldChangeTextInRange:range replacementString:a.string])
    {
        [view_.textStorage replaceCharactersInRange:range withAttributedString:a];
        NSUInteger caret = range.location + a.length;
        [view_ setSelectedRange:NSMakeRange(caret, 0)];
        [view_ didChangeText];
    }
    notify_changed();
}

std::vector<tesseract::MentionSeg> NSTextViewNative::composer_draft() const
{
    std::vector<tesseract::MentionSeg> segs;
    if (!view_)
    {
        return segs;
    }
    NSAttributedString* a = view_.textStorage;
    NSString* str = a.string;
    std::string pending;
    auto flush = [&]()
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
    NSUInteger i = 0;
    NSUInteger n = a.length;
    while (i < n)
    {
        NSRange eff;
        id att = [a attribute:NSAttachmentAttributeName atIndex:i effectiveRange:&eff];
        if ([att isKindOfClass:[TKMentionAttachment class]])
        {
            flush();
            TKMentionAttachment* m = (TKMentionAttachment*)att;
            tesseract::MentionSeg s;
            s.kind = tesseract::MentionSeg::Kind::Mention;
            s.user_id = m.userId.UTF8String ? m.userId.UTF8String : "";
            s.display_name = m.displayName.UTF8String ? m.displayName.UTF8String : "";
            s.is_room = m.isRoom;
            segs.push_back(std::move(s));
        }
        else if ([att isKindOfClass:[TKEmoticonAttachment class]])
        {
            flush();
            TKEmoticonAttachment* e = (TKEmoticonAttachment*)att;
            tesseract::MentionSeg s;
            s.kind = tesseract::MentionSeg::Kind::Emoticon;
            s.shortcode = e.shortcode.UTF8String ? e.shortcode.UTF8String : "";
            s.mxc_url = e.mxcUrl.UTF8String ? e.mxcUrl.UTF8String : "";
            segs.push_back(std::move(s));
        }
        else
        {
            NSString* sub = [str substringWithRange:eff];
            if (sub.UTF8String)
            {
                pending += sub.UTF8String;
            }
        }
        i = eff.location + eff.length;
    }
    flush();
    return segs;
}

void NSTextViewNative::set_mention_colors(const tk::MentionColors& colors)
{
    mention_colors_ = colors;
}

void NSTextViewNative::refresh_mention_avatar(const std::string& user_id, const tk::Image* avatar)
{
    if (!view_ || !avatar)
    {
        return;
    }
    // Same attachment-scan technique as composer_draft() above, but
    // mutating each matching attachment's cell image in place rather than
    // reading it — no text/attributes touched, so this is safe regardless
    // of what's been typed since insert_mention.
    NSAttributedString* a = view_.textStorage;
    NSUInteger i = 0;
    NSUInteger n = a.length;
    bool changed = false;
    while (i < n)
    {
        NSRange eff;
        id att = [a attribute:NSAttachmentAttributeName atIndex:i effectiveRange:&eff];
        if ([att isKindOfClass:[TKMentionAttachment class]])
        {
            TKMentionAttachment* m = (TKMentionAttachment*)att;
            std::string uid = m.userId.UTF8String ? m.userId.UTF8String : "";
            if (!m.isRoom && uid == user_id)
            {
                if (!pill_factory_)
                {
                    pill_factory_ = tk::cg::make_factory();
                }
                tk::PillSpec spec;
                spec.text = m.displayName.UTF8String ? m.displayName.UTF8String : "";
                spec.kind = tk::PillKind::User;
                spec.image = avatar;
                spec.bg = mention_colors_.bg;
                spec.fg = mention_colors_.fg;
                spec.initials_bg = mention_colors_.initials_bg;
                spec.initials_fg = mention_colors_.initials_fg;
                const tk::cg::RealLineMetrics lm = tk::cg::real_line_metrics(tk::FontRole::Body);
                const CGFloat scale = view_.window.backingScaleFactor ?: 2.0;
                tk::ImageRef pinned =
                    tk::render_pill_bitmap_cached(*pill_factory_, pill_cache_, spec, lm.ascent,
                                                  lm.descent, static_cast<float>(scale));
                if (pinned)
                {
                    const CGFloat img_w = pinned->width() / scale;
                    const CGFloat img_h = pinned->height() / scale;
                    CGImageRef cg = tk::cg::to_native_image(*pinned);
                    TKImagePillCell* cell = (TKImagePillCell*)m.attachmentCell;
                    cell.image = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(img_w, img_h)];
                    cell.pillDescent = lm.descent;
                    m->pillPin_ = pinned;
                    changed = true;
                }
            }
        }
        i = eff.location + eff.length;
    }
    if (changed)
    {
        [view_ setNeedsDisplay:YES];
    }
}

void NSTextViewNative::refresh_room_mention_avatar(const tk::Image* avatar)
{
    if (!view_ || !avatar)
    {
        return;
    }
    // Mirrors refresh_mention_avatar above, but for every @room attachment
    // instead of matching a specific user id.
    NSAttributedString* a = view_.textStorage;
    NSUInteger i = 0;
    NSUInteger n = a.length;
    bool changed = false;
    while (i < n)
    {
        NSRange eff;
        id att = [a attribute:NSAttachmentAttributeName atIndex:i effectiveRange:&eff];
        if ([att isKindOfClass:[TKMentionAttachment class]])
        {
            TKMentionAttachment* m = (TKMentionAttachment*)att;
            if (m.isRoom)
            {
                if (!pill_factory_)
                {
                    pill_factory_ = tk::cg::make_factory();
                }
                tk::PillSpec spec;
                spec.text = "room";
                spec.kind = tk::PillKind::Room;
                spec.image = avatar;
                spec.reserve_leading_visual = true;
                spec.bg = mention_colors_.bg;
                spec.fg = mention_colors_.fg;
                spec.initials_bg = mention_colors_.initials_bg;
                spec.initials_fg = mention_colors_.initials_fg;
                const tk::cg::RealLineMetrics lm = tk::cg::real_line_metrics(tk::FontRole::Body);
                const CGFloat scale = view_.window.backingScaleFactor ?: 2.0;
                tk::ImageRef pinned =
                    tk::render_pill_bitmap_cached(*pill_factory_, pill_cache_, spec, lm.ascent,
                                                  lm.descent, static_cast<float>(scale));
                if (pinned)
                {
                    const CGFloat img_w = pinned->width() / scale;
                    const CGFloat img_h = pinned->height() / scale;
                    CGImageRef cg = tk::cg::to_native_image(*pinned);
                    TKImagePillCell* cell = (TKImagePillCell*)m.attachmentCell;
                    cell.image = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(img_w, img_h)];
                    cell.pillDescent = lm.descent;
                    m->pillPin_ = pinned;
                    changed = true;
                }
            }
        }
        i = eff.location + eff.length;
    }
    if (changed)
    {
        [view_ setNeedsDisplay:YES];
    }
}

namespace
{
// Defined below, in the "Host — drag-and-drop helpers" anonymous namespace
// (same translation-unit anonymous namespace — these declarations and
// those definitions refer to the same entities). Forward-declared here so
// maybe_handle_paste() below can reuse the same pasteboard-file-URL reading
// logic the drag-drop path uses, without duplicating it or reordering the
// file's drag-drop section.
NSArray<NSURL*>* all_file_urls(NSPasteboard* pb);
std::string mime_for_url(NSURL* url);
} // namespace

bool NSTextViewNative::maybe_handle_paste()
{
    if (!on_image_paste_ && !on_file_paste_)
    {
        return false;
    }
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    if (!pb)
    {
        return false;
    }

    // Files copied in Finder ("Copy", not a drag) advertise file URLs on
    // the general pasteboard rather than an image type — same read this
    // widget's Host::ingest_native_file_drop uses for a real drag, minus
    // the position-based dispatch (paste has no drop point). Checked before
    // the image types: Finder also puts the file's icon on the pasteboard.
    if (on_file_paste_)
    {
        NSArray<NSURL*>* urls = all_file_urls(pb);
        std::vector<tk::FileDropPayload> files;
        for (NSURL* url in urls)
        {
            if (!url.isFileURL)
            {
                continue;
            }
            NSString* path = url.path;
            NSDictionary<NSFileAttributeKey, id>* attrs =
                [NSFileManager.defaultManager attributesOfItemAtPath:path error:nil];
            if (!attrs)
            {
                continue;
            }
            unsigned long long sz = [attrs[NSFileSize] unsignedLongLongValue];
            if (sz == 0 || sz > kMaxDroppedFileBytes)
            {
                continue;
            }
            NSData* data = [NSData dataWithContentsOfFile:path options:0 error:nil];
            if (!data || data.length == 0)
            {
                continue;
            }
            std::string mime = mime_for_url(url);
            std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(data.bytes),
                                            static_cast<const std::uint8_t*>(data.bytes) +
                                                data.length);
            std::string filename = path.lastPathComponent.UTF8String
                                       ? std::string(path.lastPathComponent.UTF8String)
                                       : std::string{};
            files.push_back({std::move(bytes), std::move(mime), std::move(filename)});
        }
        if (!files.empty())
        {
            on_file_paste_(std::move(files));
            return true;
        }
    }
    if (on_image_paste_)
    {
        // Prefer pre-encoded payloads to avoid a TIFF → PNG re-encode.
        NSDictionary<NSPasteboardType, NSString*>* type_to_mime = @{
            NSPasteboardTypePNG : @"image/png",
            (NSPasteboardType) @"public.jpeg" : @"image/jpeg",
            (NSPasteboardType) @"public.webp" : @"image/webp",
        };
        for (NSPasteboardType pt in type_to_mime)
        {
            NSData* d = [pb dataForType:pt];
            if (d.length > 0)
            {
                std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(d.bytes),
                                                static_cast<const std::uint8_t*>(d.bytes) +
                                                    d.length);
                std::string mime = [type_to_mime[pt] UTF8String];
                on_image_paste_(std::move(bytes), std::move(mime));
                return true;
            }
        }

        // Fallback: TIFF (default screenshot format) → PNG re-encode.
        NSData* tiff = [pb dataForType:NSPasteboardTypeTIFF];
        if (tiff.length > 0)
        {
            NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithData:tiff];
            if (rep)
            {
                NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
                if (png.length > 0)
                {
                    std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(png.bytes),
                                                    static_cast<const std::uint8_t*>(png.bytes) +
                                                        png.length);
                    on_image_paste_(std::move(bytes), "image/png");
                    return true;
                }
            }
        }
    }

    return false;
}

NSDragOperation NSTextViewNative::dragging_entered(id<NSDraggingInfo> sender) const
{
    if (!superview_.hostPtr)
    {
        return NSDragOperationNone;
    }
    return superview_.hostPtr->pasteboard_has_dropable(sender.draggingPasteboard)
               ? NSDragOperationCopy
               : NSDragOperationNone;
}

NSDragOperation NSTextViewNative::dragging_updated(id<NSDraggingInfo> sender) const
{
    NSDragOperation op = dragging_entered(sender);
    if (op != NSDragOperationNone && superview_.hostPtr)
    {
        NSPoint loc = [superview_ convertPoint:sender.draggingLocation fromView:nil];
        superview_.hostPtr->on_native_drag_hover(
            {static_cast<float>(loc.x), static_cast<float>(loc.y)});
    }
    return op;
}

void NSTextViewNative::dragging_exited(id<NSDraggingInfo> sender) const
{
    (void)sender;
    if (superview_.hostPtr)
    {
        superview_.hostPtr->on_native_drag_leave();
    }
}

BOOL NSTextViewNative::prepare_for_drag_operation(id<NSDraggingInfo> sender) const
{
    return superview_.hostPtr &&
           superview_.hostPtr->pasteboard_has_dropable(sender.draggingPasteboard);
}

BOOL NSTextViewNative::perform_drag_operation(id<NSDraggingInfo> sender) const
{
    if (!superview_.hostPtr)
    {
        return NO;
    }
    NSPoint loc = [superview_ convertPoint:sender.draggingLocation fromView:nil];
    tk::Point pos{static_cast<float>(loc.x), static_cast<float>(loc.y)};
    BOOL ok =
        superview_.hostPtr->ingest_native_file_drop(sender.draggingPasteboard, pos) ? YES : NO;
    superview_.hostPtr->on_native_drag_leave();
    return ok;
}

// ─────────────────────────────────────────────────────────────────────────
//  Host implementation
// ─────────────────────────────────────────────────────────────────────────

void Host::request_repaint()
{
    if (view_)
    {
        // Dispatch asynchronously so setNeedsDisplay:YES always runs after the
        // current drawRect: completes. Calling it synchronously from within
        // drawRect: is unreliable on macOS — the dirty flag can be swallowed
        // by the active display cycle, breaking continuous-repaint animation
        // loops (e.g. CameraWidget countdown). dispatch_async to the main
        // queue matches how ParticipantTile drives repaints: EventHandlerBase
        // posts via dispatch_get_main_queue() before calling request_repaint_.
        NSView* v = view_;
        dispatch_async(dispatch_get_main_queue(), ^{
            [v setNeedsDisplay:YES];
        });
    }
}

void Host::request_repaint_rect(Rect world)
{
    if (!view_)
    {
        return;
    }
    // Same dispatch_async rationale as request_repaint() above — never call
    // setNeedsDisplayInRect: synchronously from inside drawRect:.
    NSView* v = view_;
    NSRect r = NSMakeRect(world.x - 1.0, world.y - 1.0, world.w + 2.0, world.h + 2.0);
    dispatch_async(dispatch_get_main_queue(), ^{
        [v setNeedsDisplayInRect:r];
    });
}

void Host::invalidate_anim_damage()
{
    if (!view_)
    {
        return;
    }
    if (anim_damage_.empty())
    {
        [view_ setNeedsDisplay:YES];
        return;
    }
    for (const auto& r : anim_damage_)
    {
        // view_ is isFlipped (top-left origin), matching canvas coords.
        // Pad by 1px so anti-aliased edges are not clipped.
        [view_ setNeedsDisplayInRect:NSMakeRect(r.x - 1.0, r.y - 1.0, r.w + 2.0, r.h + 2.0)];
    }
}

void Host::post_to_ui(std::function<void()> task)
{
    __block std::function<void()> captured = std::move(task);
    dispatch_async(dispatch_get_main_queue(), ^{
        if (captured)
        {
            captured();
        }
    });
}

void Host::post_delayed(int ms, std::function<void()> fn)
{
    __block std::function<void()> captured = std::move(fn);
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(ms < 0 ? 0 : ms) * NSEC_PER_MSEC),
        dispatch_get_main_queue(), ^{
            if (captured)
            {
                captured();
            }
        });
}

bool Host::is_network_available() const
{
    // One process-wide nw_path_monitor, started on the first call and kept
    // running so later calls read its latest path. Its handlers run on a
    // private queue, so the UI thread can block (briefly) for the first path,
    // which the cold-start pre-flight needs; on timeout we report available,
    // matching the always-attempt default. The default path (no interface
    // restriction) also covers a homeserver on a LAN or VPN without internet.
    static std::atomic<bool> available{true};
    static nw_path_monitor_t monitor = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dispatch_semaphore_t first_path = dispatch_semaphore_create(0);
        __block bool signalled = false;
        dispatch_queue_t queue =
            dispatch_queue_create("tesseract.network-path", DISPATCH_QUEUE_SERIAL);
        monitor = nw_path_monitor_create();
        nw_path_monitor_set_queue(monitor, queue);
        nw_path_monitor_set_update_handler(monitor, ^(nw_path_t path) {
            const nw_path_status_t status = nw_path_get_status(path);
            available.store(status == nw_path_status_satisfied ||
                                status == nw_path_status_satisfiable,
                            std::memory_order_relaxed);
            if (!signalled)
            {
                signalled = true;
                dispatch_semaphore_signal(first_path);
            }
        });
        nw_path_monitor_start(monitor);
        dispatch_semaphore_wait(first_path, dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC));
    });
    return available.load(std::memory_order_relaxed);
}

// ─────────────────────────────────────────────────────────────────────────
//  MacosPopupSurfaceHandle — a standalone native popup surface: a
//  non-activating, borderless NSPanel hosting its own tk::macos::Surface,
//  never a descendant of the anchor Surface's own NSView. Generalizes the
//  hand-rolled NSPanel-per-popup pattern that MentionPopup/SlashCommandPopup/
//  ShortcodePopup/the Gif popup each built by hand in RoomWindowController.mm
//  / MainWindow.mm.
// ─────────────────────────────────────────────────────────────────────────

class MacosPopupSurfaceHandle : public tk::PopupSurfaceHandle
{
public:
    MacosPopupSurfaceHandle(TKSurfaceView* anchor_view, const Theme& theme)
        : anchor_view_(anchor_view)
    {
        NSRect frame = NSMakeRect(0, 0, 10, 10);
        panel_ = [[NSPanel alloc]
            initWithContentRect:frame
                      styleMask:NSWindowStyleMaskNonactivatingPanel | NSWindowStyleMaskBorderless
                        backing:NSBackingStoreBuffered
                          defer:NO];
        panel_.floatingPanel = YES;
        panel_.hidesOnDeactivate = NO;
        panel_.becomesKeyOnlyIfNeeded = YES;
        surface_ = std::make_unique<Surface>(theme);
        [panel_ setContentView:(__bridge NSView*)surface_->view_handle()];
    }

    ~MacosPopupSurfaceHandle() override
    {
        unwatch_clicks_();
        [panel_.parentWindow removeChildWindow:panel_];
        [panel_ orderOut:nil];
        surface_.reset();
        panel_ = nil;
    }

    void set_root(std::unique_ptr<Widget> root) override
    {
        surface_->set_root(std::move(root));
    }

    // Round the panel's content and let the area behind the corners show
    // through, for content that paints its own rounded card.
    void set_corner_radius(float radius_dip) override
    {
        if (radius_dip <= 0.f || !panel_)
        {
            return;
        }
        panel_.opaque = NO;
        panel_.backgroundColor = [NSColor clearColor];
        panel_.hasShadow = YES;
        NSView* view = (__bridge NSView*)surface_->view_handle();
        view.wantsLayer = YES;
        view.layer.cornerRadius = radius_dip;
        view.layer.masksToBounds = YES;
    }

    void set_rect(Rect anchor_world_rect, Size size, tk::PopupPlacement placement) override
    {
        if (!anchor_view_ || !panel_)
        {
            return;
        }
        NSSize ns_size = NSMakeSize(size.w, size.h);
        [panel_ setContentSize:ns_size];
        surface_->relayout();

        // Map anchor_world_rect (TKSurfaceView y-down local coords) → screen
        // coords (y-up), mirroring the show_*_popup_ positioning math every
        // hand-rolled NSPanel popup used before this primitive existed.
        NSPoint local_pt = NSMakePoint(anchor_world_rect.x, anchor_world_rect.y);
        NSPoint window_pt = [anchor_view_ convertPoint:local_pt toView:nil];
        NSPoint screen_pt = [anchor_view_.window convertPointToScreen:window_pt];

        NSRect sf = panel_.screen ? panel_.screen.visibleFrame : [NSScreen mainScreen].visibleFrame;
        CGFloat panel_h = ns_size.height;
        CGFloat x = screen_pt.x;
        CGFloat y;
        if (placement == tk::PopupPlacement::PreferAbove)
        {
            // Composer-autocomplete convention: prefer opening above the
            // caret so the popup doesn't cover text below it, falling back
            // below only when it would be clipped at the screen's top edge.
            CGFloat y_above = screen_pt.y + 4;
            CGFloat y_below = screen_pt.y - (CGFloat)anchor_world_rect.h - 4 - panel_h;
            y = (y_above + panel_h <= sf.origin.y + sf.size.height) ? y_above : y_below;
        }
        else
        {
            // Dropdown convention: prefer opening below the anchor, falling
            // back above only when it would be clipped at the bottom edge.
            CGFloat y_below = screen_pt.y - (CGFloat)anchor_world_rect.h - panel_h;
            CGFloat y_above = screen_pt.y + 4;
            y = (y_below >= sf.origin.y) ? y_below : y_above;
        }
        x = std::clamp(x, sf.origin.x, sf.origin.x + sf.size.width - ns_size.width);
        y = std::clamp(y, sf.origin.y, sf.origin.y + sf.size.height - ns_size.height);
        [panel_ setFrameOrigin:NSMakePoint(x, y)];
    }

    void set_visible(bool visible) override
    {
        visible_ = visible;
        if (visible)
        {
            // A child window moves and minimises with the one it belongs to.
            NSWindow* parent = anchor_view_.window;
            if (parent && panel_.parentWindow != parent)
            {
                [parent addChildWindow:panel_ ordered:NSWindowAbove];
            }
            [panel_ orderFront:nil];
            watch_clicks_();
        }
        else
        {
            [panel_.parentWindow removeChildWindow:panel_];
            [panel_ orderOut:nil];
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
    // Observe every native mouse-button-down across the app (before it
    // reaches its target view's own handler, returning the event unchanged
    // so normal dispatch proceeds) and fire on_dismiss_requested() when it
    // landed in some window other than this popup's own panel_ — mirrors
    // the Qt backend's app-wide QEvent filter (host_qt.cpp's
    // QtPopupSurfaceHandle). Only installed while a caller actually wants
    // to know (on_dismiss_requested set) and the popup is visible, same
    // guard as Qt's filter_installed_. Local monitors are the standard
    // idiom here — see MainWindow.mm's escape_monitor_ for the
    // same technique with a different event mask.
    void watch_clicks_()
    {
        if (!on_dismiss_requested || monitor_)
        {
            return;
        }
        MacosPopupSurfaceHandle* self = this;
        monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:(NSEventMaskLeftMouseDown |
                                                                  NSEventMaskRightMouseDown)
                                                         handler:^NSEvent*(NSEvent* event) {
                                                             if (event.window != self->panel_ &&
                                                                 self->on_dismiss_requested)
                                                             {
                                                                 self->on_dismiss_requested();
                                                             }
                                                             return event;
                                                         }];
        // Switching to another app dismisses it too: it floats above theirs.
        resign_observer_ = [NSNotificationCenter.defaultCenter
            addObserverForName:NSApplicationDidResignActiveNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification*) {
                        if (self->on_dismiss_requested)
                        {
                            self->on_dismiss_requested();
                        }
                    }];
    }

    void unwatch_clicks_()
    {
        if (resign_observer_)
        {
            [NSNotificationCenter.defaultCenter removeObserver:resign_observer_];
            resign_observer_ = nil;
        }
        if (monitor_)
        {
            [NSEvent removeMonitor:monitor_];
            monitor_ = nil;
        }
    }

    TKSurfaceView* anchor_view_ = nil;
    NSPanel* panel_ = nil;
    std::unique_ptr<Surface> surface_;
    bool visible_ = false;
    id monitor_ = nil;
    id resign_observer_ = nil;
};

std::unique_ptr<tk::PopupSurfaceHandle> Host::make_popup_surface()
{
    if (!view_)
    {
        return nullptr;
    }
    return std::make_unique<MacosPopupSurfaceHandle>(view_, *theme_);
}

std::unique_ptr<NativeTextField> Host::make_text_field()
{
    if (!view_)
    {
        return nullptr;
    }
    return std::make_unique<NSTextFieldNative>(view_);
}

std::unique_ptr<NativeTextArea> Host::make_text_area()
{
    if (!view_)
    {
        return nullptr;
    }
    return std::make_unique<NSTextViewNative>(view_);
}

// Defined in audio_macos.mm.
std::unique_ptr<tk::AudioPlayer> make_audio_player_macos();

std::unique_ptr<tk::AudioPlayer> Host::make_audio_player()
{
    return make_audio_player_macos();
}

std::unique_ptr<tk::AudioCapture> Host::make_audio_capture()
{
    return tk::make_audio_capture_macos(
        [this](std::function<void()> fn)
        {
            post_to_ui(std::move(fn));
        });
}

// Defined in video_macos.mm.
std::unique_ptr<tk::VideoPlayer> make_video_player_macos();

std::unique_ptr<tk::VideoPlayer> Host::make_video_player()
{
    return make_video_player_macos();
}

std::unique_ptr<tk::AudioPlayback> Host::make_audio_playback()
{
    return ::tk::make_audio_playback_macos();
}

namespace
{

EncodedImage encode_image(const std::uint8_t* data, std::size_t len, bool compress)
{
    EncodedImage out{};
    // Huge dimensions would allocate gigabytes on decode.
    if (!data || len == 0 || !tk::decode_size_allowed({data, len}, /*animated=*/false))
    {
        return out;
    }

    NSData* src = [NSData dataWithBytes:data length:len];
    CGImageSourceRef src_ref = CGImageSourceCreateWithData((__bridge CFDataRef)src, nullptr);
    if (!src_ref)
    {
        return out;
    }

    CGImageRef cg = CGImageSourceCreateImageAtIndex(src_ref, 0, nullptr);
    CFStringRef src_type = CGImageSourceGetType(src_ref);
    if (!cg)
    {
        CFRelease(src_ref);
        return out;
    }

    // ImageIO returns raw pixels; bake in the EXIF orientation because the
    // JPEG re-encode below drops the tag.
    const std::size_t raw_w = CGImageGetWidth(cg);
    const std::size_t raw_h = CGImageGetHeight(cg);
    int orientation = 1;
    if (CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src_ref, 0, nullptr))
    {
        CFNumberRef n = (CFNumberRef)CFDictionaryGetValue(props, kCGImagePropertyOrientation);
        if (n)
        {
            CFNumberGetValue(n, kCFNumberIntType, &orientation);
        }
        CFRelease(props);
    }
    const double fw = static_cast<double>(raw_w);
    const double fh = static_cast<double>(raw_h);
    // Maps the stored image (y-up, fw x fh) to its displayed orientation.
    CGAffineTransform orient_xf = CGAffineTransformIdentity;
    switch (orientation)
    {
    case 2:
        orient_xf = CGAffineTransformMake(-1, 0, 0, 1, fw, 0);
        break;
    case 3:
        orient_xf = CGAffineTransformMake(-1, 0, 0, -1, fw, fh);
        break;
    case 4:
        orient_xf = CGAffineTransformMake(1, 0, 0, -1, 0, fh);
        break;
    case 5:
        orient_xf = CGAffineTransformMake(0, -1, -1, 0, fh, fw);
        break;
    case 6:
        orient_xf = CGAffineTransformMake(0, -1, 1, 0, 0, fw);
        break;
    case 7:
        orient_xf = CGAffineTransformMake(0, 1, 1, 0, 0, 0);
        break;
    case 8:
        orient_xf = CGAffineTransformMake(0, 1, -1, 0, fh, 0);
        break;
    default:
        break;
    }
    const bool swap_wh = orientation >= 5 && orientation <= 8;
    const std::size_t src_w = swap_wh ? raw_h : raw_w;
    const std::size_t src_h = swap_wh ? raw_w : raw_h;

    if (!compress)
    {
        out.bytes.assign(data, data + len);
        NSString* srcTypeStr = src_type ? (__bridge NSString*)src_type : nil;
        if ([srcTypeStr isEqualToString:UTTypePNG.identifier])
        {
            out.mime = "image/png";
        }
        else if ([srcTypeStr isEqualToString:UTTypeJPEG.identifier])
        {
            out.mime = "image/jpeg";
        }
        else if ([srcTypeStr isEqualToString:UTTypeGIF.identifier])
        {
            out.mime = "image/gif";
        }
        else
        {
            out.mime = "image/png";
        }
        out.width = static_cast<std::uint32_t>(src_w);
        out.height = static_cast<std::uint32_t>(src_h);
        CGImageRelease(cg);
        CFRelease(src_ref);
        return out;
    }

    constexpr std::size_t kMaxW = 1600;
    constexpr std::size_t kMaxH = 1200;
    std::size_t dst_w = src_w, dst_h = src_h;
    if (src_w > kMaxW || src_h > kMaxH)
    {
        double s =
            std::min({1.0, static_cast<double>(kMaxW) / src_w, static_cast<double>(kMaxH) / src_h});
        dst_w = std::max<std::size_t>(1, static_cast<std::size_t>(std::round(src_w * s)));
        dst_h = std::max<std::size_t>(1, static_cast<std::size_t>(std::round(src_h * s)));
    }

    // Draw into a fresh BGRA bitmap context at the target size; CG handles
    // the downscale via the context's interpolation quality.
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-anon-enum-enum-conversion"
    CGContextRef bm =
        CGBitmapContextCreate(nullptr, dst_w, dst_h, 8, 0, cs,
                              kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
#pragma clang diagnostic pop
    CGColorSpaceRelease(cs);
    if (!bm)
    {
        CGImageRelease(cg);
        CFRelease(src_ref);
        return EncodedImage{};
    }
    CGContextSetInterpolationQuality(bm, kCGInterpolationHigh);
    CGContextScaleCTM(bm, static_cast<CGFloat>(dst_w) / src_w, static_cast<CGFloat>(dst_h) / src_h);
    CGContextConcatCTM(bm, orient_xf);
    CGContextDrawImage(bm, CGRectMake(0, 0, raw_w, raw_h), cg);
    CGImageRef scaled = CGBitmapContextCreateImage(bm);
    CGContextRelease(bm);
    CGImageRelease(cg);
    CFRelease(src_ref);
    if (!scaled)
    {
        return EncodedImage{};
    }

    CFMutableDataRef out_data = CFDataCreateMutable(nullptr, 0);
    CGImageDestinationRef dst = CGImageDestinationCreateWithData(
        out_data, (__bridge CFStringRef)UTTypeJPEG.identifier, 1, nullptr);
    if (!dst)
    {
        CGImageRelease(scaled);
        CFRelease(out_data);
        return EncodedImage{};
    }
    NSDictionary* opts = @{
        (NSString*)kCGImageDestinationLossyCompressionQuality : @0.75,
    };
    CGImageDestinationAddImage(dst, scaled, (__bridge CFDictionaryRef)opts);
    bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    CGImageRelease(scaled);
    if (!ok)
    {
        CFRelease(out_data);
        return EncodedImage{};
    }

    const std::uint8_t* b = CFDataGetBytePtr(out_data);
    CFIndex n = CFDataGetLength(out_data);
    out.bytes.assign(b, b + n);
    out.mime = "image/jpeg";
    out.width = static_cast<std::uint32_t>(dst_w);
    out.height = static_cast<std::uint32_t>(dst_h);
    CFRelease(out_data);
    return out;
}

} // namespace

EncodedImage Host::encode_for_send(const std::uint8_t* data, std::size_t len, bool compress)
{
    return encode_image(data, len, compress);
}

Host::ImageEncoder Host::image_encoder()
{
    // Worker threads have no autorelease pool of their own.
    return [](const std::uint8_t* data, std::size_t len, bool compress)
    {
        @autoreleasepool
        {
            return encode_image(data, len, compress);
        }
    };
}

void Host::set_clipboard_text(std::string_view text)
{
    NSString* str = [NSString stringWithUTF8String:std::string(text).c_str()];
    if (!str)
    {
        return;
    }
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:str forType:NSPasteboardTypeString];
}

void Host::set_clipboard_secret(std::string_view text)
{
    NSString* str = [NSString stringWithUTF8String:std::string(text).c_str()];
    if (!str)
    {
        return;
    }
    // Clipboard managers leave out what carries the "concealed" type.
    NSPasteboardType concealed = @"org.nspasteboard.ConcealedType";
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb declareTypes:@[ NSPasteboardTypeString, concealed ] owner:nil];
    [pb setString:str forType:NSPasteboardTypeString];
    [pb setString:@"" forType:concealed];
}

bool Host::set_clipboard_image(std::span<const std::uint8_t> encoded_bytes)
{
    if (encoded_bytes.empty())
    {
        return false;
    }
    NSData* data = [NSData dataWithBytes:encoded_bytes.data() length:encoded_bytes.size()];
    NSImage* img = [[NSImage alloc] initWithData:data];
    if (!img)
    {
        return false;
    }
    // writeObjects: uses NSPasteboardItem promises internally, which some apps
    // can't paste. Convert to TIFF explicitly and use the classic API instead.
    NSData* tiff = [img TIFFRepresentation];
    if (!tiff || tiff.length == 0)
    {
        return false;
    }
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    // An animated GIF/WebP also goes out as its original bytes so apps that
    // understand it keep the animation; the TIFF still stays the fallback.
    NSString* anim_type = nil;
    if (tk::bytes_may_be_animated(encoded_bytes))
    {
        const std::string_view m = tk::sniff_image_mime(encoded_bytes);
        if (m == "image/gif")
        {
            anim_type = @"com.compuserve.gif";
        }
        else if (m == "image/webp")
        {
            anim_type = @"org.webmproject.webp";
        }
    }
    [pb declareTypes:(anim_type ? @[ NSPasteboardTypeTIFF, anim_type ] : @[ NSPasteboardTypeTIFF ])
               owner:nil];
    if (anim_type)
    {
        [pb setData:data forType:anim_type];
    }
    return [pb setData:tiff forType:NSPasteboardTypeTIFF];
}

// ── Device enumeration ────────────────────────────────────────────────────

std::vector<tk::DeviceListing> Host::enumerate_cameras() const
{
    std::vector<tk::DeviceListing> result;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSArray<AVCaptureDeviceType>* types =
        @[ AVCaptureDeviceTypeBuiltInWideAngleCamera, AVCaptureDeviceTypeExternalUnknown ];
    AVCaptureDeviceDiscoverySession* session = [AVCaptureDeviceDiscoverySession
        discoverySessionWithDeviceTypes:types
                              mediaType:AVMediaTypeVideo
                               position:AVCaptureDevicePositionUnspecified];
#pragma clang diagnostic pop
    for (AVCaptureDevice* dev in session.devices)
    {
        tk::DeviceListing entry;
        entry.id = dev.uniqueID.UTF8String ? std::string(dev.uniqueID.UTF8String) : "";
        entry.display_name =
            dev.localizedName.UTF8String ? std::string(dev.localizedName.UTF8String) : entry.id;
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<tk::DeviceListing> Host::enumerate_audio_inputs() const
{
    std::vector<tk::DeviceListing> result;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSArray<AVCaptureDeviceType>* types =
        @[ AVCaptureDeviceTypeBuiltInMicrophone, AVCaptureDeviceTypeExternalUnknown ];
    AVCaptureDeviceDiscoverySession* session = [AVCaptureDeviceDiscoverySession
        discoverySessionWithDeviceTypes:types
                              mediaType:AVMediaTypeAudio
                               position:AVCaptureDevicePositionUnspecified];
#pragma clang diagnostic pop
    for (AVCaptureDevice* dev in session.devices)
    {
        tk::DeviceListing entry;
        entry.id = dev.uniqueID.UTF8String ? std::string(dev.uniqueID.UTF8String) : "";
        entry.display_name =
            dev.localizedName.UTF8String ? std::string(dev.localizedName.UTF8String) : entry.id;
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<tk::DeviceListing> Host::enumerate_audio_outputs() const
{
    std::vector<tk::DeviceListing> result;

    AudioObjectPropertyAddress addr{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    UInt32 data_size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, nullptr, &data_size) !=
        noErr)
    {
        return result;
    }

    std::vector<AudioDeviceID> device_ids(data_size / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &data_size,
                                   device_ids.data()) != noErr)
    {
        return result;
    }

    for (AudioDeviceID dev_id : device_ids)
    {
        // Skip devices that have no output streams.
        AudioObjectPropertyAddress streams_addr{kAudioDevicePropertyStreams,
                                                kAudioDevicePropertyScopeOutput,
                                                kAudioObjectPropertyElementMain};
        UInt32 streams_size = 0;
        if (AudioObjectGetPropertyDataSize(dev_id, &streams_addr, 0, nullptr, &streams_size) !=
                noErr ||
            streams_size == 0)
        {
            continue;
        }

        // Retrieve the device name as a CFStringRef.
        AudioObjectPropertyAddress name_addr{kAudioDevicePropertyDeviceNameCFString,
                                             kAudioObjectPropertyScopeGlobal,
                                             kAudioObjectPropertyElementMain};
        CFStringRef name_ref = nullptr;
        UInt32 name_size = sizeof(name_ref);
        if (AudioObjectGetPropertyData(dev_id, &name_addr, 0, nullptr, &name_size, &name_ref) !=
            noErr)
        {
            continue;
        }

        // The UID, not the AudioDeviceID: the number changes across reboots
        // and replugs, and this is what gets saved.
        AudioObjectPropertyAddress uid_addr{kAudioDevicePropertyDeviceUID,
                                            kAudioObjectPropertyScopeGlobal,
                                            kAudioObjectPropertyElementMain};
        CFStringRef uid_ref = nullptr;
        UInt32 uid_size = sizeof(uid_ref);
        char uid_buf[512] = {};
        if (AudioObjectGetPropertyData(dev_id, &uid_addr, 0, nullptr, &uid_size, &uid_ref) ==
                noErr &&
            uid_ref)
        {
            CFStringGetCString(uid_ref, uid_buf, sizeof(uid_buf), kCFStringEncodingUTF8);
            CFRelease(uid_ref);
        }

        tk::DeviceListing entry;
        entry.id = uid_buf[0] ? uid_buf : std::to_string(dev_id);
        char name_buf[256] = {};
        if (name_ref)
        {
            CFStringGetCString(name_ref, name_buf, sizeof(name_buf), kCFStringEncodingUTF8);
            CFRelease(name_ref);
        }
        entry.display_name = name_buf[0] ? name_buf : entry.id;
        result.push_back(std::move(entry));
    }
    return result;
}

void Host::relayout()
{
    if (!root_ || !view_)
    {
        return;
    }
    NSRect b = view_.bounds;
    LayoutCtx ctx{*factory_, *theme_};
    Rect bounds{0, 0, static_cast<float>(b.size.width), static_cast<float>(b.size.height)};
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

void Host::request_relayout()
{
    // relayout() above already ends with request_repaint(), so no separate
    // call is needed here.
    relayout();
}

void Host::on_draw(CGContextRef ctx)
{
    if (!root_ || !ctx)
    {
        return;
    }
    // Explicit scale, not read back from ctx's own CTM: MainWindow
    // sets content.wantsLayer = YES on this view's ancestor for other chrome,
    // which forces this view into inherited layer-backing even though it
    // sets its own wantsLayer = NO — and the CGContext -drawRect: receives in
    // that case has an unscaled, unflipped CTM regardless of the real
    // backing scale (confirmed live: ctm.a read 1.0 with
    // window.backingScaleFactor at 2.0). Harmless for ordinary vector/text
    // drawing (CoreAnimation's actual backing store is still the real 2x
    // surface), but tk::render_pill_bitmap()'s offscreen bake trusts
    // Canvas::scale_factor() to size *its own* bitmap, so it was quietly
    // baking mention pills at 1x and stretching them onto the 2x screen —
    // see make_canvas()'s doc comment.
    const float scale = view_ ? static_cast<float>(view_.window.backingScaleFactor) : 0.0f;
    auto canvas = cg::make_canvas(ctx, scale);
    canvas->clear(transparent_ ? Color{0, 0, 0, 0} : theme_->palette.bg);
    anim_damage_.clear();
    pending_popup_.reset();
    pending_popup_trigger_.reset();
    run_pre_paint_hook_();
    PaintCtx pc{*canvas, *factory_, *theme_, this, this};
    root_->paint(pc);
    popup_ = pending_popup_;
    popup_trigger_ = pending_popup_trigger_;
    root_->paint_overlay(pc);
    if (view_)
    {
        NSRect b = view_.bounds;
        const Rect surface_bounds{0, 0, static_cast<float>(b.size.width),
                                  static_cast<float>(b.size.height)};
        paint_tooltip_overlay(pc, surface_bounds);
        paint_focus_overlay(pc);
        paint_toast_overlay(pc, surface_bounds);
        paint_drag_overlay(pc, surface_bounds);
    }
    else
    {
        paint_focus_overlay(pc);
    }
}

void Host::on_layout_changed()
{
    relayout();
}

void Host::claim_native_focus_container_()
{
    [view_.window makeFirstResponder:view_];
}

void Host::on_pointer_down(NSPoint p)
{
    // A widget that removes itself from the tree inside its own
    // on_pointer_down (e.g. CameraWidget dismissing on click) no longer
    // needs special-casing here: subtree removal now defers the actual
    // free to Host::queue_for_deletion() (see set_root() above), and
    // pressed_widget_ is a weak_ptr, so either way this stays safe without
    // the extra bookkeeping this used to require.
    dispatch_pointer_down({static_cast<float>(p.x), static_cast<float>(p.y)});
}

void Host::on_pointer_up(NSPoint p)
{
    dispatch_pointer_up({static_cast<float>(p.x), static_cast<float>(p.y)});
}

void Host::on_pointer_move(NSPoint p)
{
    dispatch_pointer_move({static_cast<float>(p.x), static_cast<float>(p.y)});
}

void Host::on_pointer_leave()
{
    dispatch_pointer_leave();
}

void Host::on_wheel(NSPoint p, CGFloat dx, CGFloat dy, bool is_touchpad)
{
    fire_user_activity_();
    if (!root_)
    {
        return;
    }
    if (dispatch_wheel({static_cast<float>(p.x), static_cast<float>(p.y)}, static_cast<float>(dx),
                       static_cast<float>(dy), is_touchpad))
    {
        request_repaint();
        on_pointer_move(p);
    }
}

void Host::on_right_click(NSPoint p)
{
    tk::Point pt{static_cast<float>(p.x), static_cast<float>(p.y)};
    const bool in_popup = popup_contains(pt);
    dispatch_right_click(pt);
    if (!in_popup && on_right_click_)
    {
        on_right_click_(pt);
    }
}

bool Host::on_key_down(const KeyEvent& event)
{
    return dispatch_key_down(event);
}

bool Host::on_key_up(const KeyEvent& event)
{
    return dispatch_key_up(event);
}

void Host::on_keys_released()
{
    dispatch_keys_released();
}

// ─────────────────────────────────────────────────────────────────────────
//  Host — drag-and-drop helpers (pasteboard inspection + dispatch)
// ─────────────────────────────────────────────────────────────────────────

namespace
{

const char* mime_from_extension_lower(NSString* ext_lower)
{
    if ([ext_lower isEqualToString:@"png"])
    {
        return "image/png";
    }
    if ([ext_lower isEqualToString:@"jpg"] || [ext_lower isEqualToString:@"jpeg"])
    {
        return "image/jpeg";
    }
    if ([ext_lower isEqualToString:@"webp"])
    {
        return "image/webp";
    }
    if ([ext_lower isEqualToString:@"bmp"])
    {
        return "image/bmp";
    }
    if ([ext_lower isEqualToString:@"gif"])
    {
        return "image/gif";
    }
    return nullptr;
}

NSArray<NSURL*>* all_file_urls(NSPasteboard* pb)
{
    return [pb readObjectsForClasses:@[ NSURL.class ]
                             options:@{
                                 NSPasteboardURLReadingFileURLsOnlyKey : @YES
                             }];
}

// Best-effort MIME from a file extension via macOS UTType (10.15+). Falls
// back to the local image table, then application/octet-stream.
std::string mime_for_url(NSURL* url)
{
    NSString* ext = url.pathExtension.lowercaseString;
    if (ext.length > 0)
    {
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
        if (@available(macOS 11.0, *))
        {
            UTType* type = [UTType typeWithFilenameExtension:ext];
            if (type)
            {
                NSString* mime = type.preferredMIMEType;
                if (mime.length > 0)
                {
                    return mime.UTF8String;
                }
            }
        }
#endif
        if (const char* m = mime_from_extension_lower(ext))
        {
            return m;
        }
    }
    return "application/octet-stream";
}

} // namespace

bool Host::pasteboard_has_dropable(NSPasteboard* pb) const
{
    if (!pb)
    {
        return false;
    }
    NSArray<NSURL*>* urls = all_file_urls(pb);
    if (urls.count > 0)
    {
        return true;
    }
    if ([pb dataForType:NSPasteboardTypePNG] != nil)
    {
        return true;
    }
    if ([pb dataForType:@"public.jpeg"] != nil)
    {
        return true;
    }
    return false;
}

bool Host::ingest_native_file_drop(NSPasteboard* pb, tk::Point pos)
{
    // A surface that isn't currently shown (e.g. the Settings window while a
    // different top-level has focus) shouldn't process a drop even if its
    // NSView is still registered as a dragging destination.
    if (!pb || !view_ || view_.hidden)
    {
        return false;
    }
    bool any = false;

    // 1) File URLs — one handler call per file. The shell branches on mime.
    NSArray<NSURL*>* urls = all_file_urls(pb);
    for (NSURL* url in urls)
    {
        if (!url.isFileURL)
        {
            continue;
        }
        NSString* path = url.path;
        NSError* err = nil;
        NSDictionary<NSFileAttributeKey, id>* attrs =
            [NSFileManager.defaultManager attributesOfItemAtPath:path error:&err];
        if (!attrs)
        {
            if (on_file_drop_error_)
            {
                std::string reason = err.localizedDescription.UTF8String
                                         ? std::string(err.localizedDescription.UTF8String)
                                         : tk::tr("Could not read file");
                on_file_drop_error_(std::move(reason));
            }
            continue;
        }
        unsigned long long sz = [attrs[NSFileSize] unsignedLongLongValue];
        if (sz == 0 || sz > kMaxDroppedFileBytes)
        {
            continue;
        }

        NSData* data = [NSData dataWithContentsOfFile:path options:0 error:&err];
        if (!data || data.length == 0)
        {
            if (on_file_drop_error_)
            {
                std::string reason = err.localizedDescription.UTF8String
                                         ? std::string(err.localizedDescription.UTF8String)
                                         : tk::tr("Could not read file");
                on_file_drop_error_(std::move(reason));
            }
            continue;
        }

        std::string mime = mime_for_url(url);
        std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(data.bytes),
                                        static_cast<const std::uint8_t*>(data.bytes) + data.length);
        std::string filename = path.lastPathComponent.UTF8String
                                   ? std::string(path.lastPathComponent.UTF8String)
                                   : std::string{};
        tk::FileDropPayload payload{std::move(bytes), std::move(mime), std::move(filename)};
        if (dispatch_file_drop(pos, payload))
        {
            any = true;
        }
    }
    if (any)
    {
        return true;
    }

    // 2) In-app image data — try PNG then JPEG. Drop is unnamed.
    NSData* png = [pb dataForType:NSPasteboardTypePNG];
    if (png && png.length > 0 && png.length <= kMaxDroppedImageBytes)
    {
        std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(png.bytes),
                                        static_cast<const std::uint8_t*>(png.bytes) + png.length);
        tk::FileDropPayload payload{std::move(bytes), "image/png", {}};
        return dispatch_file_drop(pos, payload) != nullptr;
    }
    NSData* jpg = [pb dataForType:@"public.jpeg"];
    if (jpg && jpg.length > 0 && jpg.length <= kMaxDroppedImageBytes)
    {
        std::vector<std::uint8_t> bytes(static_cast<const std::uint8_t*>(jpg.bytes),
                                        static_cast<const std::uint8_t*>(jpg.bytes) + jpg.length);
        tk::FileDropPayload payload{std::move(bytes), "image/jpeg", {}};
        return dispatch_file_drop(pos, payload) != nullptr;
    }

    return false;
}

// ─────────────────────────────────────────────────────────────────────────
//  Surface — public glue
// ─────────────────────────────────────────────────────────────────────────

Surface::Surface(const Theme& theme, bool transparent)
{
    TKSurfaceView* view = [[TKSurfaceView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
    host_ = std::make_unique<Host>(view, theme, transparent);
    view.hostPtr = host_.get();
    view.transparent = transparent ? YES : NO;
    attach_accessible_bridge(*this);
}

Surface::~Surface()
{
    if (host_)
    {
        // Before Host::detach(): disconnects every still-live cached
        // accessibility element so VoiceOver holding a reference across
        // this Surface's teardown degrades gracefully instead of touching
        // freed state — see macos_accessible.h's doc comment.
        detach_accessible_bridge(*this);
        TKSurfaceView* view = host_->view();
        host_->detach();
        view.hostPtr = nullptr;
    }
}

void* Surface::view_handle() const
{
    return host_ ? (__bridge void*)host_->view() : nullptr;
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

void Surface::set_anim_cache(const AnimImageCache* cache)
{
    host_->set_anim_cache(cache);
}

void Surface::update_anim_regions()
{
    host_->invalidate_anim_damage();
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

void Surface::add_layout_listener(std::function<void()> cb)
{
    host_->add_layout_listener(std::move(cb));
}

void Surface::set_on_file_drop_error(FileDropErrorHandler cb)
{
    host_->set_on_file_drop_error(std::move(cb));
}

void Surface::set_on_right_click(std::function<void(tk::Point)> cb)
{
    host_->set_on_right_click(std::move(cb));
}

} // namespace tk::macos
