#include <catch2/catch_test_macros.hpp>

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/image_view.h"
#include "tk/layout.h"
#include "tk/theme.h"
#include "tk/widget.h"
#include "views/ForwardRoomPicker.h"
#include "views/LoginView.h"
#include "views/MainAppWidget.h"
#include "views/MediaViewerOverlay.h"
#include "media_viewer_test_items.h"
#include "views/shortcut_registry.h"
#include "views/MessageSearchView.h"
#include "tk_test_host.h"
#include "tk_test_surface.h"
#include <tesseract/settings.h>

#include <memory>
#include <span>
#include <string_view>

using namespace tk;
using tesseract::views::ForwardRoomPicker;
using tesseract::views::LoginView;
using tesseract::views::MainAppWidget;
using tesseract::views::MessageSearchView;

namespace
{

// One-shot helper to run measure → arrange → paint against a TestSurface.
struct TkWidgetsStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(400, 600);

    LayoutCtx layout_ctx() const
    {
        return LayoutCtx{surface->factory(), Theme::light()};
    }
    PaintCtx paint_ctx() const
    {
        return PaintCtx{surface->canvas(), surface->factory(), Theme::light()};
    }

    void run(Widget& root, Rect bounds) const
    {
        auto lc = layout_ctx();
        root.measure(lc, {bounds.w, bounds.h});
        root.arrange(lc, bounds);
        auto pc = paint_ctx();
        root.paint(pc);
    }
};

bool nearly(Color a, Color b, int tol = 12)
{
    auto delta = [](int x, int y)
    {
        return x > y ? x - y : y - x;
    };
    return delta(a.r, b.r) <= tol && delta(a.g, b.g) <= tol && delta(a.b, b.b) <= tol;
}

class PaintProbe : public Widget
{
public:
    explicit PaintProbe(int& count) : count_(count)
    {
    }

    Size measure(LayoutCtx&, Size constraints) override
    {
        return constraints;
    }

    void paint(PaintCtx&) override
    {
        ++count_;
    }

private:
    int& count_;
};

class ThemeProbe : public Widget
{
public:
    explicit ThemeProbe(int& count) : count_(count)
    {
    }

    Size measure(LayoutCtx&, Size constraints) override
    {
        return constraints;
    }

    void on_theme_changed(const Theme& theme) override
    {
        ++count_;
        last_mode = theme.mode;
    }

    ThemeMode last_mode = ThemeMode::Light;

private:
    int& count_;
};

class KeyProbe : public FixedBox
{
public:
    KeyProbe(int& count, bool consume) : FixedBox({10, 10}), count_(count), consume_(consume)
    {
    }

    bool on_key_down(const KeyEvent& event) override
    {
        if (event.key == Key::Escape)
        {
            ++count_;
        }
        return consume_;
    }

private:
    int& count_;
    bool consume_ = false;
};

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  Layout: VBox
// ─────────────────────────────────────────────────────────────────────────

TEST_CASE("VBox stacks children with spacing", "[tk][widget][layout]")
{
    TkWidgetsStage st;
    auto box_owner = tk::create_root_widget<VBox>(nullptr);
    VBox& box = *box_owner;
    box.set_spacing(8).set_padding(Edges::all(10)).set_cross(Cross::Stretch);

    auto* a = box.add_child(
        tk::create_root_widget<Separator>(nullptr, Separator::Orientation::Horizontal));
    a->set_thickness(20);
    auto* b = box.add_child(
        tk::create_root_widget<Separator>(nullptr, Separator::Orientation::Horizontal));
    b->set_thickness(30);

    auto lc = st.layout_ctx();
    box.arrange(lc, {0, 0, 200, 100});

    Rect ra = a->bounds();
    Rect rb = b->bounds();

    // padding.left=10 → cross-axis origin
    CHECK(ra.x == 10.0f);
    CHECK(rb.x == 10.0f);
    // padding.top=10 → main-axis origin for first child
    CHECK(ra.y == 10.0f);
    CHECK(ra.h == 20.0f);
    // spacing=8 + previous height=20 → second child y = 10 + 20 + 8
    CHECK(rb.y == 38.0f);
    CHECK(rb.h == 30.0f);
    // cross stretch means children fill width - padding (10 each side).
    CHECK(ra.w == 180.0f);
    CHECK(rb.w == 180.0f);
}

TEST_CASE("VBox Main::Center centres children with leftover space", "[tk][widget][layout]")
{
    TkWidgetsStage st;
    auto box_owner = tk::create_root_widget<VBox>(nullptr);
    VBox& box = *box_owner;
    box.set_main(Main::Center).set_cross(Cross::Stretch);

    auto* a = box.add_child(tk::create_root_widget<Separator>(nullptr));
    a->set_thickness(40);

    auto lc = st.layout_ctx();
    box.arrange(lc, {0, 0, 100, 100});
    Rect ra = a->bounds();
    // 100 - 40 = 60 leftover, halved = 30 above.
    CHECK(ra.y == 30.0f);
    CHECK(ra.h == 40.0f);
}

TEST_CASE("HBox lays children horizontally", "[tk][widget][layout]")
{
    TkWidgetsStage st;
    auto row_owner = tk::create_root_widget<HBox>(nullptr);
    HBox& row = *row_owner;
    row.set_spacing(4).set_cross(Cross::Stretch);
    auto* a =
        row.add_child(tk::create_root_widget<Separator>(nullptr, Separator::Orientation::Vertical));
    a->set_thickness(10);
    auto* b =
        row.add_child(tk::create_root_widget<Separator>(nullptr, Separator::Orientation::Vertical));
    b->set_thickness(20);

    auto lc = st.layout_ctx();
    row.arrange(lc, {0, 0, 100, 50});

    CHECK(a->bounds().x == 0.0f);
    CHECK(a->bounds().w == 10.0f);
    CHECK(b->bounds().x == 14.0f); // 0 + 10 + 4 spacing
    CHECK(b->bounds().w == 20.0f);
    // Cross stretch on row's cross axis (height) → both fill 50.
    CHECK(a->bounds().h == 50.0f);
    CHECK(b->bounds().h == 50.0f);
}

TEST_CASE("Widget default paint traverses visible children", "[tk][widget][layout]")
{
    TkWidgetsStage st;
    auto root_owner = tk::create_root_widget<FixedBox>(nullptr, Size{100, 100});
    FixedBox& root = *root_owner;
    int painted_a = 0;
    int painted_b = 0;
    root.add_child(std::make_unique<PaintProbe>(painted_a));
    auto* hidden = root.add_child(std::make_unique<PaintProbe>(painted_b));
    hidden->set_visible(false);

    auto pc = st.paint_ctx();
    root.paint(pc);

    CHECK(painted_a == 1);
    CHECK(painted_b == 0);
}

TEST_CASE("Widget::apply_theme visits every descendant, including hidden ones",
          "[tk][widget][theme]")
{
    auto root_owner = tk::create_root_widget<FixedBox>(nullptr, Size{100, 100});
    FixedBox& root = *root_owner;
    int themed_visible_child = 0;
    int themed_hidden_child = 0;
    int themed_grandchild = 0;

    auto* visible_child = root.add_child(std::make_unique<ThemeProbe>(themed_visible_child));
    auto* hidden_child = root.add_child(std::make_unique<ThemeProbe>(themed_hidden_child));
    hidden_child->set_visible(false);
    auto* grandchild = visible_child->add_child(std::make_unique<ThemeProbe>(themed_grandchild));

    root.apply_theme(Theme::dark());

    // Unlike paint_overlay()/paint(), which skip invisible children, a
    // hidden native field still needs correct colors queued for the moment
    // it becomes visible again — so apply_theme() must not gate on
    // visible().
    CHECK(themed_visible_child == 1);
    CHECK(themed_hidden_child == 1);
    CHECK(themed_grandchild == 1);
    CHECK(static_cast<ThemeProbe*>(visible_child)->last_mode == ThemeMode::Dark);
    CHECK(static_cast<ThemeProbe*>(hidden_child)->last_mode == ThemeMode::Dark);
    CHECK(static_cast<ThemeProbe*>(grandchild)->last_mode == ThemeMode::Dark);
}

TEST_CASE("Stack arranges visible children to the same bounds", "[tk][widget][layout]")
{
    TkWidgetsStage st;
    auto stack_owner = tk::create_root_widget<Stack>(nullptr);
    Stack& stack = *stack_owner;
    auto* a = stack.add_child(tk::create_root_widget<FixedBox>(nullptr, Size{20, 30}));
    auto* b = stack.add_child(tk::create_root_widget<FixedBox>(nullptr, Size{40, 10}));

    auto lc = st.layout_ctx();
    Size measured = stack.measure(lc, {100, 80});
    stack.arrange(lc, {5, 6, 100, 80});

    CHECK(measured.w == 40.0f);
    CHECK(measured.h == 30.0f);
    CHECK(a->bounds().x == 5.0f);
    CHECK(a->bounds().y == 6.0f);
    CHECK(a->bounds().w == 100.0f);
    CHECK(a->bounds().h == 80.0f);
    CHECK(b->bounds().x == 5.0f);
    CHECK(b->bounds().y == 6.0f);
    CHECK(b->bounds().w == 100.0f);
    CHECK(b->bounds().h == 80.0f);
}

TEST_CASE("Keyboard dispatch routes to topmost visible child first", "[tk][widget][key]")
{
    auto root_owner = tk::create_root_widget<FixedBox>(nullptr, Size{100, 100});
    FixedBox& root = *root_owner;
    int lower = 0;
    int upper = 0;
    int hidden = 0;
    root.add_child(std::make_unique<KeyProbe>(lower, true));
    auto* h = root.add_child(std::make_unique<KeyProbe>(hidden, true));
    h->set_visible(false);
    root.add_child(std::make_unique<KeyProbe>(upper, true));

    CHECK(root.dispatch_key_down({Key::Escape}) == true);
    CHECK(lower == 0);
    CHECK(hidden == 0);
    CHECK(upper == 1);
}

TEST_CASE("Keyboard dispatch bubbles to parent when children ignore it", "[tk][widget][key]")
{
    class ParentProbe : public FixedBox
    {
    public:
        explicit ParentProbe(int& count) : FixedBox({100, 100}), count_(count)
        {
        }
        bool on_key_down(const KeyEvent& event) override
        {
            if (event.key == Key::Escape)
            {
                ++count_;
                return true;
            }
            return false;
        }

    private:
        int& count_;
    };

    int child = 0;
    int parent = 0;
    ParentProbe root(parent);
    root.add_child(std::make_unique<KeyProbe>(child, false));

    CHECK(root.dispatch_key_down({Key::Escape}) == true);
    CHECK(child == 1);
    CHECK(parent == 1);
}

TEST_CASE("MainAppWidget Escape closes the topmost transient overlay first", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.media_viewer()->open(
        tesseract::views::test::image_item("mxc://image", "image-key", "image", 100, 100));
    app.show_media_viewer(true);
    app.show_quick_switch(true);

    CHECK(app.dispatch_key_down({Key::Escape}) == true);

    CHECK(app.quick_switcher()->is_open() == false);
    CHECK(app.media_viewer()->is_open() == true);
    CHECK(app.media_viewer()->visible() == true);
}

TEST_CASE("MainAppWidget Escape closes and hides media lightboxes", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.media_viewer()->open(
        tesseract::views::test::image_item("mxc://image", "image-key", "image", 100, 100));
    app.show_media_viewer(true);

    CHECK(app.dispatch_key_down({Key::Escape}) == true);

    CHECK(app.media_viewer()->is_open() == false);
    CHECK(app.media_viewer()->visible() == false);
}

TEST_CASE("MainAppWidget hides the compose text area while the export dialog is open",
          "[tk][widget][export_dialog]")
{
    // The surface outlives the widget tree, as in the shortcut-overlay tests.
    auto surface = TestSurface::create(1100, 700);
    StubHost host;
    auto app = tk::create_root_widget<MainAppWidget>(&host);
    host.set_root(app.get());
    app->room_view()->set_room({.id = "!room:example.org", .name = "Room"});
    auto lc = LayoutCtx{surface->factory(), Theme::light()};
    app->measure(lc, {1100.0f, 700.0f});
    app->arrange(lc, {0, 0, 1100, 700});
    REQUIRE_FALSE(app->compose_text_area_rect().empty());

    app->export_history_dialog()->open("!room:example.org", "Room");
    CHECK(app->compose_text_area_rect().empty());
}

TEST_CASE("MainAppWidget show_room closes and hides an open video lightbox", "[tk][widget]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.media_viewer()->open(
        tesseract::views::test::video_item("mxc://example.org/v", "", "video/mp4", 0u, 640, 360));
    app.show_media_viewer(true);
    REQUIRE(app.media_viewer()->is_open());

    app.show_room();

    CHECK(app.media_viewer()->is_open() == false);
    CHECK(app.media_viewer()->visible() == false);
}

TEST_CASE("MainAppWidget show_room closes and hides an open image lightbox", "[tk][widget]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.media_viewer()->open(
        tesseract::views::test::image_item("mxc://image", "image-key", "image", 100, 100));
    app.show_media_viewer(true);
    REQUIRE(app.media_viewer()->is_open());

    app.show_room();

    CHECK(app.media_viewer()->is_open() == false);
    CHECK(app.media_viewer()->visible() == false);
}

TEST_CASE("MainAppWidget Escape closes in-room search", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.room_view()->set_room({.id = "!room:example.org", .name = "Room"});
    app.room_view()->open_room_search();

    CHECK(app.room_view()->room_search_open() == true);
    CHECK(app.dispatch_key_down({Key::Escape}) == true);
    CHECK(app.room_view()->room_search_open() == false);
}

TEST_CASE("MainAppWidget routes primary shortcut callbacks", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    int quick_switch = 0;
    int message_search = 0;
    int find_in_room = 0;
    app.on_quick_switch_shortcut = [&]
    {
        ++quick_switch;
    };
    app.on_message_search_shortcut = [&]
    {
        ++message_search;
    };
    app.on_find_in_room_shortcut = [&]
    {
        ++find_in_room;
    };

    KeyEvent quick{};
    quick.key = Key::Character;
    quick.text = "k";
    quick.ctrl = true;
    CHECK(app.dispatch_key_down(quick) == true);

    KeyEvent find{};
    find.key = Key::Character;
    find.text = "f";
    find.ctrl = true;
    CHECK(app.dispatch_key_down(find) == true);

    KeyEvent search{};
    search.key = Key::Character;
    search.text = "F";
    search.ctrl = true;
    search.shift = true;
    CHECK(app.dispatch_key_down(search) == true);

    CHECK(quick_switch == 1);
    CHECK(find_in_room == 1);
    CHECK(message_search == 1);
}

TEST_CASE("MainAppWidget accepts Command as the primary shortcut modifier", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    int quick_switch = 0;
    app.on_quick_switch_shortcut = [&]
    {
        ++quick_switch;
    };

    KeyEvent quick{};
    quick.key = Key::Character;
    quick.text = "k";
    quick.meta = true;

    CHECK(app.dispatch_key_down(quick) == true);
    CHECK(quick_switch == 1);
}

TEST_CASE("MainAppWidget routes history navigation shortcuts", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    int back = 0;
    int forward = 0;
    app.on_history_back_shortcut = [&]
    {
        ++back;
    };
    app.on_history_forward_shortcut = [&]
    {
        ++forward;
    };

    // The platform's chords (Alt+Left/Right; ⌘[ / ⌘] on macOS), as the
    // shell's native accelerator forwards them.
    using tesseract::views::ShortcutId;
    for (const auto& c : tesseract::views::shortcut(ShortcutId::HistoryBack).chords)
    {
        CHECK(app.dispatch_key_down(tk::to_key_event(c)) == true);
    }
    for (const auto& c : tesseract::views::shortcut(ShortcutId::HistoryForward).chords)
    {
        CHECK(app.dispatch_key_down(tk::to_key_event(c)) == true);
    }
#if !defined(__APPLE__)
    // Only the platform's own chords: ⌘[ isn't "back" off macOS.
    KeyEvent cmd_bracket{};
    cmd_bracket.key = Key::Character;
    cmd_bracket.text = "[";
    cmd_bracket.meta = true;
    CHECK(app.dispatch_key_down(cmd_bracket) == false);
#endif

    CHECK(back == 1);
    CHECK(forward == 1);
}

TEST_CASE("MainAppWidget space nav routes header and back clicks", "[tk][widget][pointer]")
{
    // TkWidgetsStage must be declared (and so destroyed last) before the
    // widget tree below: arrange() rasterizes icon bitmaps/text layouts
    // through the stage's D2D/WIC backend, and releasing them after that
    // backend's own COM apartment has been torn down (~Backend()'s
    // CoUninitialize(), reached if locals were destroyed in the opposite
    // order) segfaults.
    TkWidgetsStage st;
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    int back = 0;
    int header = 0;
    app.on_space_back = [&]
    {
        ++back;
    };
    app.on_space_header = [&]
    {
        ++header;
    };
    app.set_space_nav(true, "Space", "");

    auto lc = st.layout_ctx();
    app.arrange(lc, {0, 0, 400, 600});

    Widget* header_hit = app.dispatch_pointer_down({80, 12});
    REQUIRE(header_hit != nullptr);
    header_hit->on_pointer_up(header_hit->world_to_local({80, 12}), true);

    Widget* back_hit = app.dispatch_pointer_down({12, 12});
    REQUIRE(back_hit != nullptr);
    back_hit->on_pointer_up(back_hit->world_to_local({12, 12}), true);

    CHECK(header == 1);
    CHECK(back == 1);
}

TEST_CASE("MainAppWidget hides the encryption reminder behind the encryption dialog",
          "[tk][widget]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;

    app.show_encryption_reminder(true);
    REQUIRE(app.encryption_reminder()->visible() == true);
    app.show_encryption_setup(true);
    CHECK(app.encryption_reminder()->visible() == false);
    app.show_encryption_setup(false);
    CHECK(app.encryption_reminder()->visible() == true);

    app.show_encryption_reminder(false);
    app.show_encryption_setup(true);
    app.show_encryption_reminder(true);
    CHECK(app.encryption_reminder()->visible() == false);
}

TEST_CASE("MainAppWidget offline banner shifts chat content", "[tk][widget][layout]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.room_view()->set_room({.id = "!room:example.org", .name = "Room"});

    TkWidgetsStage st;
    auto lc = st.layout_ctx();
    app.arrange(lc, {0, 0, 400, 600});
    const auto online_bounds = app.room_view()->bounds();

    app.set_offline(true);
    app.arrange(lc, {0, 0, 400, 600});
    const auto offline_bounds = app.room_view()->bounds();

    CHECK(online_bounds.h > 0.0f);
    CHECK(offline_bounds.y == online_bounds.y + 32.0f);
    CHECK(offline_bounds.h == online_bounds.h - 32.0f);
}

// ─────────────────────────────────────────────────────────────────────────
//  Atomic widgets
// ─────────────────────────────────────────────────────────────────────────

TEST_CASE("Label::measure returns a non-zero size for non-empty text", "[tk][widget][label]")
{
    TkWidgetsStage st;
    auto lbl_owner = tk::create_root_widget<Label>(nullptr, "Hello, world", FontRole::Body);
    Label& lbl = *lbl_owner;
    auto lc = st.layout_ctx();
    Size s = lbl.measure(lc, {-1, -1});
    CHECK(s.w > 0.0f);
    CHECK(s.h > 0.0f);
}

TEST_CASE("Button::click invokes the on-click callback", "[tk][widget][button]")
{
    int n_calls = 0;
    auto btn_owner = tk::create_root_widget<Button>(nullptr, "OK",
                                                    [&]
                                                    {
                                                        ++n_calls;
                                                    });
    Button& btn = *btn_owner;
    btn.click();
    CHECK(n_calls == 1);

    btn.set_enabled(false);
    btn.click();
    CHECK(n_calls == 1); // disabled buttons swallow clicks
}

TEST_CASE("Widget::set_enabled requests a repaint when the flag actually "
          "changes",
          "[tk][widget]")
{
    // Regression test: a compose-bar Send button toggled enabled/disabled
    // from a text-changed event (which on Qt6 only issues a *scoped*
    // repaint of the text field's own rect — see NativeTextArea::
    // set_on_repaint_needed) stayed visually stale until an unrelated
    // full repaint (e.g. mouse-hover-driven) happened to touch its pixels.
    // set_enabled() must invalidate its own screen area whenever the flag
    // actually flips.
    TestHost host(nullptr);
    auto btn_owner = tk::create_root_widget<Button>(&host, "Send");
    Button& btn = *btn_owner;

    host.repaint_count = 0;
    btn.set_enabled(false);
    CHECK(host.repaint_count > 0);

    host.repaint_count = 0;
    btn.set_enabled(true);
    CHECK(host.repaint_count > 0);

    // Setting to the same value is a no-op — no repaint needed.
    host.repaint_count = 0;
    btn.set_enabled(true);
    CHECK(host.repaint_count == 0);
}

TEST_CASE("Button paints a coloured rect at its bounds", "[tk][widget][button]")
{
    TkWidgetsStage st;
    auto btn = tk::create_root_widget<Button>(nullptr, "Sign in");

    st.run(*btn, {10, 10, 120, 36});

    // A pixel inside the rounded rect but clear of the centred glyph
    // should be the accent fill (default Primary). Sample near the
    // right edge, vertically centred — well past the end of "Sign in".
    auto accent = Theme::light().palette.accent;
    auto px = st.surface->read_pixel(120, 28);
    CHECK(nearly(px, accent, /*tol=*/20));
}

namespace
{
// Solid square filling the whole viewBox — every rasterized pixel is opaque,
// so a sampled pixel inside the icon box reads back as the tint exactly.
constexpr std::string_view kSolidSquareSvg =
    R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24">)"
    R"(<rect x="0" y="0" width="24" height="24" fill="#000"/></svg>)";

std::span<const std::uint8_t> solid_square_svg()
{
    return {reinterpret_cast<const std::uint8_t*>(kSolidSquareSvg.data()), kSolidSquareSvg.size()};
}
} // namespace

TEST_CASE("Button leading icon widens the measure by icon + gap", "[tk][widget][button]")
{
    TkWidgetsStage st;
    auto lc = st.layout_ctx();
    auto plain = tk::create_root_widget<Button>(nullptr, "Export History", std::function<void()>{},
                                                Button::Variant::Subtle);
    auto with_icon = tk::create_root_widget<Button>(
        nullptr, "Export History", std::function<void()>{}, Button::Variant::Subtle);
    with_icon->set_leading_icon(solid_square_svg(), 16.0f);

    Size a = plain->measure(lc, {-1, -1});
    Size b = with_icon->measure(lc, {-1, -1});
    CHECK(b.w == a.w + 16.0f + 8.0f);
    CHECK(b.h == a.h);
    // The label is still the accessible name — the icon is decoration.
    CHECK(with_icon->access_name() == "Export History");
}

TEST_CASE("Button::set_icon after set_leading_icon reverts to icon-only", "[tk][widget][button]")
{
    TkWidgetsStage st;
    auto lc = st.layout_ctx();
    auto plain = tk::create_root_widget<Button>(nullptr, "Leave Room");
    auto btn = tk::create_root_widget<Button>(nullptr, "Leave Room");
    btn->set_leading_icon(solid_square_svg(), 16.0f);
    btn->set_icon(solid_square_svg(), 16.0f);

    CHECK(btn->measure(lc, {-1, -1}).w == plain->measure(lc, {-1, -1}).w);
    st.run(*btn, {10, 10, 160, 36}); // paints the icon-only path cleanly
}

TEST_CASE("Button leading icon paints left of the label in the text colour", "[tk][widget][button]")
{
    TkWidgetsStage st;
    auto btn = tk::create_root_widget<Button>(nullptr, "Export", std::function<void()>{},
                                              Button::Variant::Subtle);
    btn->set_leading_icon(solid_square_svg(), 16.0f);

    auto lc = st.layout_ctx();
    const float content_w = btn->measure(lc, {-1, -1}).w - 2 * 16.0f;
    st.run(*btn, {0, 0, 300, 36});

    // Group (icon + gap + label) is centred; the icon's centre sits 8 px in.
    const int icon_cx = static_cast<int>((300.0f - content_w) * 0.5f + 8.0f);
    auto px = st.surface->read_pixel(icon_cx, 18);
    CHECK(nearly(px, Theme::light().palette.text_primary, /*tol=*/20));
}

TEST_CASE("SwitchButton toggles checked state and fires on_change", "[tk][widget][switch]")
{
    int calls = 0;
    bool last = false;
    auto sw_owner = tk::create_root_widget<SwitchButton>(nullptr, "Favourite");
    SwitchButton& sw = *sw_owner;
    sw.on_change = [&](bool c)
    {
        ++calls;
        last = c;
    };

    CHECK(sw.checked() == false);

    sw.on_pointer_down({1, 1});
    sw.on_pointer_up({1, 1}, /*inside_self=*/true);
    CHECK(sw.checked() == true);
    CHECK(calls == 1);
    CHECK(last == true);

    // Release outside does not toggle.
    sw.on_pointer_down({1, 1});
    sw.on_pointer_up({999, 999}, /*inside_self=*/false);
    CHECK(sw.checked() == true);
    CHECK(calls == 1);

    // Disabled swallows the interaction.
    sw.set_enabled(false);
    sw.on_pointer_down({1, 1});
    sw.on_pointer_up({1, 1}, /*inside_self=*/true);
    CHECK(sw.checked() == true);
    CHECK(calls == 1);

    // set_checked() is silent.
    sw.set_enabled(true);
    sw.set_checked(false);
    CHECK(sw.checked() == false);
    CHECK(calls == 1);
}

TEST_CASE("SwitchButton paints an accent track when on", "[tk][widget][switch]")
{
    TkWidgetsStage st;
    auto sw = tk::create_root_widget<SwitchButton>(nullptr, "Favourite", /*checked=*/true);
    st.run(*sw, {10, 10, 200, 32});
    auto accent = Theme::light().palette.accent;
    // Track sits at the right edge (width 36 → x 174..210); sample its left
    // half, where the knob (parked right when on) does not cover it.
    auto px = st.surface->read_pixel(180, 26);
    CHECK(nearly(px, accent, /*tol=*/20));
}

TEST_CASE("ProgressBar defaults to indeterminate", "[tk][widget][progressbar]")
{
    auto pb = tk::create_root_widget<ProgressBar>(nullptr);
    CHECK(pb->indeterminate());
}

TEST_CASE("ProgressBar set_progress switches to determinate and clamps",
          "[tk][widget][progressbar]")
{
    auto pb = tk::create_root_widget<ProgressBar>(nullptr);
    pb->set_progress(0.5f);
    CHECK_FALSE(pb->indeterminate());
    CHECK(pb->progress() == 0.5f);

    pb->set_progress(1.5f);
    CHECK(pb->progress() == 1.0f);

    pb->set_progress(-0.5f);
    CHECK(pb->progress() == 0.0f);
}

TEST_CASE("ProgressBar set_indeterminate switches back", "[tk][widget][progressbar]")
{
    auto pb = tk::create_root_widget<ProgressBar>(nullptr);
    pb->set_progress(0.7f);
    CHECK_FALSE(pb->indeterminate());
    pb->set_indeterminate();
    CHECK(pb->indeterminate());
}

TEST_CASE("ProgressBar measure grows for a label row", "[tk][widget][progressbar]")
{
    TkWidgetsStage st;
    auto lc = st.layout_ctx();

    auto bare = tk::create_root_widget<ProgressBar>(nullptr);
    Size bare_size = bare->measure(lc, {200, 0});

    auto labeled = tk::create_root_widget<ProgressBar>(nullptr);
    labeled->set_label("12,431 messages");
    Size labeled_size = labeled->measure(lc, {200, 0});

    CHECK(labeled_size.h > bare_size.h);
}

TEST_CASE("ProgressBar in determinate mode fills the track proportionally",
          "[tk][widget][progressbar]")
{
    TkWidgetsStage st;
    auto pb = tk::create_root_widget<ProgressBar>(nullptr);
    pb->set_progress(1.0f);
    st.run(*pb, {10, 10, 200, 6});
    auto accent = Theme::light().palette.accent;
    // Fully filled: sample near the right edge of the track.
    auto px = st.surface->read_pixel(200, 13);
    CHECK(nearly(px, accent, /*tol=*/20));
}

TEST_CASE("Separator paints a 1 px line by default", "[tk][widget][separator]")
{
    TkWidgetsStage st;
    auto sep_owner = tk::create_root_widget<Separator>(nullptr);
    Separator& sep = *sep_owner;
    sep.set_thickness(1);
    st.surface->canvas().clear(Color::rgb(0xffffff));
    st.run(sep, {0, 50, 200, 1});
    // Sample inside the line — should be the theme separator colour.
    auto px = st.surface->read_pixel(50, 50);
    CHECK(nearly(px, Theme::light().palette.separator, /*tol=*/30));
}

TEST_CASE("Avatar paints initials disc when no image is set", "[tk][widget][avatar]")
{
    TkWidgetsStage st;
    auto a_owner = tk::create_root_widget<Avatar>(nullptr, "Alice Anders");
    Avatar& a = *a_owner;
    a.set_diameter(48);
    st.surface->canvas().clear(Color::rgb(0xffffff));
    st.run(a, {100, 100, 48, 48});
    // Sample to the right of the centred glyph — still well inside the
    // 24 px-radius disc but far enough out to avoid letter strokes.
    auto bg = Theme::light().palette.avatar_initials_bg;
    auto px = st.surface->read_pixel(142, 124);
    CHECK(nearly(px, bg, /*tol=*/30));
}

TEST_CASE("Widget::hit_test descends into children", "[tk][widget][hittest]")
{
    TkWidgetsStage st;
    auto box_owner = tk::create_root_widget<VBox>(nullptr);
    VBox& box = *box_owner;
    box.set_cross(Cross::Stretch);
    auto* a = box.add_child(tk::create_root_widget<Separator>(nullptr));
    a->set_thickness(20);
    auto* b = box.add_child(tk::create_root_widget<Separator>(nullptr));
    b->set_thickness(20);

    auto lc = st.layout_ctx();
    box.arrange(lc, {0, 0, 100, 100});

    // hit_test takes world coords. (5, 5) is inside child a.
    Widget* hit = box.hit_test({5, 5});
    CHECK(hit == a);
    // (5, 25) is inside child b (b->y == 20).
    hit = box.hit_test({5, 25});
    CHECK(hit == b);
    // Below all children → no child hit, falls back to the box itself.
    hit = box.hit_test({5, 60});
    CHECK(hit == &box);
    // Outside box entirely.
    hit = box.hit_test({5, -1});
    CHECK(hit == nullptr);
}

TEST_CASE("Widget pointer dispatch routes clicks to a button in an offset "
          "container",
          "[tk][widget][dispatch]")
{
    // Regression: previously the recursive subtraction of bounds_.x in
    // dispatch_pointer_down over-corrected once it descended past a
    // parent that was itself laid out at a non-zero world origin — which
    // is what LoginView does when it centres its card. Build that exact
    // shape (VBox padded inside a non-zero-origin frame, button inside)
    // and assert the dispatch reaches the button and fires on_click.
    TkWidgetsStage st;

    auto card_owner = tk::create_root_widget<VBox>(nullptr);
    VBox& card = *card_owner;
    card.set_padding(Edges::all(24)).set_cross(Cross::Stretch);

    bool clicked = false;
    auto* btn = card.add_child(tk::create_root_widget<Button>(
        nullptr, "Sign in",
        [&]
        {
            clicked = true;
        },
        Button::Variant::Primary));
    btn->set_min_size({0, 36});

    auto lc = st.layout_ctx();
    // Place the card well away from (0, 0) so the bug would manifest.
    Rect card_bounds{20, 250, 360, 100};
    card.measure(lc, {card_bounds.w, card_bounds.h});
    card.arrange(lc, card_bounds);

    Rect bb = btn->bounds();
    REQUIRE(bb.w > 0);
    REQUIRE(bb.h > 0);

    // Click in the geometric centre of the button (world coords).
    Point centre{bb.x + bb.w * 0.5f, bb.y + bb.h * 0.5f};

    Widget* hit = card.hit_test(centre);
    CHECK(hit == btn);

    Widget* claimer = card.dispatch_pointer_down(centre);
    REQUIRE(claimer == btn);

    // Release on the same spot — the Button should treat it as inside
    // and fire its on_click.
    Point local = btn->world_to_local(centre);
    CHECK(local.x >= 0);
    CHECK(local.y >= 0);
    CHECK(local.x < bb.w);
    CHECK(local.y < bb.h);
    btn->on_pointer_up(local,
                       /*inside_self=*/local.x >= 0 && local.y >= 0 && local.x < bb.w &&
                           local.y < bb.h);
    CHECK(clicked);

    // And a click clearly outside the button should miss it.
    clicked = false;
    Widget* miss = card.dispatch_pointer_down({card_bounds.x + 2, card_bounds.y + 2});
    CHECK(miss != btn);
}

// ─────────────────────────────────────────────────────────────────────────
//  Shared LoginView smoke test
// ─────────────────────────────────────────────────────────────────────────

TEST_CASE("LoginView lays out + paints onto the offscreen surface", "[tk][view][login]")
{
    TkWidgetsStage st;
    TestHost host(nullptr);
    auto view_owner = tk::create_root_widget<LoginView>(&host);
    LoginView& view = *view_owner;

    st.run(view, {0, 0, 400, 600});

    // The card should have positioned the homeserver field somewhere
    // inside the view bounds.
    auto& top_children = view.children();
    REQUIRE_FALSE(top_children.empty());
    Widget* card_for_field = top_children[0].get();
    REQUIRE(card_for_field);
    // Recursive + visibility-gated: hs_field_ now lives one level deeper,
    // inside a row with the discovery icon and help button, and a naive
    // depth-1 search would otherwise match the hidden legacy username_field_
    // (a direct card_ child) instead.
    std::function<TextField*(Widget*)> find_visible_text_field = [&](Widget* w) -> TextField*
    {
        for (auto& ch : w->children())
        {
            if (auto* tf = dynamic_cast<TextField*>(ch.get()); tf && tf->visible())
            {
                return tf;
            }
            if (auto* found = find_visible_text_field(ch.get()))
            {
                return found;
            }
        }
        return nullptr;
    };
    TextField* hs_field = find_visible_text_field(card_for_field);
    REQUIRE(hs_field);
    Rect hr = hs_field->bounds();
    CHECK(hr.w > 0.0f);
    CHECK(hr.h >= 30.0f);

    // Verify the Sign In button exists and is clickable (no-ops without a
    // client, but must not crash). Controller logic lives in LoginView itself
    // now so there is no external callback to hook at this layer.
    auto& children = view.children();
    REQUIRE_FALSE(children.empty());
    // The card is the first (and only) direct child of LoginView.
    Widget* card = children[0].get();
    REQUIRE(card);
    Button* signin = nullptr;
    for (auto& ch : card->children())
    {
        if (auto* b = dynamic_cast<Button*>(ch.get()))
        {
            if (b->visible())
            {
                signin = b;
                break;
            }
        }
    }
    REQUIRE(signin);
    signin->click(); // no-op: client_ is null, sign_in_() returns immediately

    // Switching to Waiting hides Sign in. Cancel shows during Waiting
    // regardless of Mode (so a stuck first-time login can be aborted), and
    // is otherwise only shown in AddAccount mode.
    view.set_state(LoginView::State::Waiting);
    auto count_visible_buttons = [&]()
    {
        int n = 0;
        for (auto& ch : card->children())
        {
            if (auto* b = dynamic_cast<Button*>(ch.get()))
            {
                if (b->visible())
                {
                    ++n;
                }
            }
        }
        return n;
    };
    CHECK(count_visible_buttons() == 1); // Initial + Waiting → Cancel only
    CHECK(view.cancel_visible());

    view.set_mode(LoginView::Mode::AddAccount);
    CHECK(count_visible_buttons() == 1); // AddAccount + Waiting → Cancel only
    CHECK(view.cancel_visible());
}

TEST_CASE("Settings has expected defaults", "[settings]")
{
    const auto& s = tesseract::Settings::instance();

    // Reaction chip.
    CHECK(s.reaction_chip_height == 24);
    CHECK(s.reaction_chip_gap == 6);
    CHECK(s.reaction_chip_pad_x == 6);
}

TEST_CASE("MainAppWidget Tab order from the composer reaches the room list, "
          "not just the compose bar's own buttons",
          "[tk][widget][focus]")
{
    // Regression coverage for next_focusable()/collect_focus_order()'s
    // whole-tree DFS actually spanning the full app (sidebar + chat panel),
    // not just RoomView's own subtree — the composer's Tab order should
    // eventually reach the room list's search field, not cycle among only
    // the compose bar's own buttons.
    //
    // `surface` (and the D2D/WIC backend it owns) must be declared — and so
    // destroyed last — before the widget tree below: paint() rasterizes icon
    // bitmaps/text layouts through surface's factory, and releasing them
    // after surface's own COM apartment has been torn down (~Backend()'s
    // CoUninitialize()) segfaults.
    auto surface = TestSurface::create(1100, 768);
    StubHost host;
    auto app_owner = tk::create_root_widget<MainAppWidget>(&host);
    MainAppWidget& app = *app_owner;
    host.set_root(&app);

    std::vector<tesseract::RoomInfo> rooms;
    rooms.push_back({.id = "!a:example.org", .name = "Room A"});
    rooms.push_back({.id = "!b:example.org", .name = "Room B"});
    app.room_list_view()->set_rooms(rooms);
    // set_room() focuses the composer directly, which needs the room view
    // shown and the composer laid out at least once (its native text area is
    // created on first arrange) - as in the shell. So lay out first, then
    // select the room.
    app.show_room();

    // A realistic window width — a too-narrow canvas leaves no room for the
    // compose text area once the sidebar and icon buttons are subtracted,
    // collapsing it to a zero-width rect that never becomes visible.
    LayoutCtx lc{surface->factory(), Theme::light()};
    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    PaintCtx pc{surface->canvas(), surface->factory(), Theme::light()};
    pc.host = &host;
    app.paint(pc);
    app.room_view()->set_room({.id = "!a:example.org", .name = "Room A"});
    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    app.paint(pc);

    REQUIRE(host.focused_widget() == app.room_view()->compose_bar()->text_area());

    Widget* start = host.focused_widget();
    bool saw_room_list_search = false;
    int stops = 0;
    for (; stops < 12; ++stops)
    {
        host.advance_focus(true);
        Widget* w = host.focused_widget();
        if (w == app.room_list_view()->search_field())
        {
            saw_room_list_search = true;
        }
        if (w == start)
        {
            break;
        }
    }
    CHECK(saw_room_list_search);
    CHECK(stops > 2);
}

TEST_CASE("MainAppWidget::show_quick_switch(true) focuses the search field "
          "once the next paint() settles its layout",
          "[tk][widget][focus]")
{
    // `surface` (and the D2D/WIC backend it owns) must be declared — and so
    // destroyed last — before the widget tree below: paint() rasterizes icon
    // bitmaps/text layouts through surface's factory, and releasing them
    // after surface's own COM apartment has been torn down (~Backend()'s
    // CoUninitialize()) segfaults.
    auto surface = TestSurface::create(1100, 768);
    StubHost host;
    auto app_owner = tk::create_root_widget<MainAppWidget>(&host);
    MainAppWidget& app = *app_owner;
    host.set_root(&app);

    // Give it something to focus away FROM first — mirrors the live app's
    // default-focus policy having already put focus on the composer.
    std::vector<tesseract::RoomInfo> rooms;
    rooms.push_back({.id = "!a:example.org", .name = "Room A"});
    app.room_list_view()->set_rooms(rooms);
    // set_room() focuses the composer directly, which needs the room view
    // shown and the composer laid out at least once (its native text area is
    // created on first arrange) - as in the shell. So lay out first, then
    // select the room.
    app.show_room();

    LayoutCtx lc{surface->factory(), Theme::light()};
    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    PaintCtx pc{surface->canvas(), surface->factory(), Theme::light()};
    pc.host = &host;
    app.paint(pc);
    app.room_view()->set_room({.id = "!a:example.org", .name = "Room A"});
    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    app.paint(pc);
    REQUIRE(host.focused_widget() == app.room_view()->compose_bar()->text_area());

    app.show_quick_switch(true);
    REQUIRE(app.quick_switcher() != nullptr);
    REQUIRE(app.quick_switcher()->search_field() != nullptr);
    // Not yet — QuickSwitcher::open() defers to the next paint(), once
    // arrange() has positioned the search field's native overlay.
    CHECK(host.focused_widget() != app.quick_switcher()->search_field());

    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    app.paint(pc);
    CHECK(host.focused_widget() == app.quick_switcher()->search_field());
}

TEST_CASE("MainAppWidget scopes Tab traversal to the open image viewer, "
          "excluding RoomView's header behind it",
          "[tk][widget][focus]")
{
    // Regression test: media_viewer_ (and every other
    // MainAppWidget-level transient overlay — confirm dialog, quick
    // switcher, message search, forward-room picker, encryption setup, QR
    // grant) sit in overlay_stack_, a sibling of root_layout_ (which holds
    // RoomView) — not a modal owned by RoomView itself. MainAppWidget never
    // synced the host's focus scope to them, so Tab/Shift-Tab fell through
    // to next_focusable()'s whole-window walk and kept cycling through
    // RoomHeader's own buttons underneath the lightbox. RoomHeader isn't
    // hidden by any_modal_open_() gating (only the compose textarea and the
    // room-list search field are), so its search button is a reliable
    // "still in the tree, must not be reachable" probe.
    //
    // `surface` (and the D2D/WIC backend it owns) must be declared — and so
    // destroyed last — before the widget tree below: paint() rasterizes icon
    // bitmaps/text layouts through surface's factory, and releasing them
    // after surface's own COM apartment has been torn down (~Backend()'s
    // CoUninitialize()) segfaults.
    auto surface = TestSurface::create(1100, 768);
    StubHost host;
    auto app_owner = tk::create_root_widget<MainAppWidget>(&host);
    MainAppWidget& app = *app_owner;
    host.set_root(&app);

    tesseract::RoomInfo room{.id = "!a:example.org", .name = "Room A"};
    app.room_view()->set_room(room);
    app.show_room();
    REQUIRE(app.room_view()->header() != nullptr);
    app.room_view()->header()->set_show_search_btn(true);

    LayoutCtx lc{surface->factory(), Theme::light()};
    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    PaintCtx pc{surface->canvas(), surface->factory(), Theme::light()};
    pc.host = &host;
    app.paint(pc);
    REQUIRE(app.room_view()->header()->search_btn_rect_for_test().empty() == false);

    Widget* header_search = app.room_view()->header()->search_btn_for_test();
    REQUIRE(header_search != nullptr);

    app.media_viewer()->open(
        tesseract::views::test::image_item("mxc://image", "image-key", "image", 100, 100));
    app.show_media_viewer(true);

    app.measure(lc, {1100.0f, 768.0f});
    app.arrange(lc, {0, 0, 1100, 768});
    app.paint(pc);
    REQUIRE(app.media_viewer()->is_open());

    for (int i = 0; i < 10; ++i)
    {
        host.advance_focus(/*forward=*/true);
        CHECK(host.focused_widget() != header_search);
    }
}

TEST_CASE("MessageSearchView::open() defers focusing the search field to "
          "the next paint(), and set_query() requests a repaint",
          "[tk][widget][focus]")
{
    // Same bug class as QuickSwitcher (see its own identical test): open()
    // precedes arrange(), so focusing the native field synchronously there
    // raced its own not-yet-positioned overlay; and set_query() is reached
    // from the native field's own on_changed callback, which the host
    // never otherwise sees.
    // open() only focuses the field (and arms pending_focus_) when the
    // local search index is on — a disabled field can't be typed into.
    struct IndexGuard
    {
        bool prev = tesseract::Settings::instance().index_messages_for_search;
        IndexGuard()
        {
            tesseract::Settings::instance().index_messages_for_search = true;
        }
        ~IndexGuard()
        {
            tesseract::Settings::instance().index_messages_for_search = prev;
        }
    } index_guard;

    StubHost host;
    auto view_owner = tk::create_root_widget<MessageSearchView>(&host);
    MessageSearchView& view = *view_owner;
    host.set_root(&view);

    view.open();
    CHECK(host.focused_widget() == nullptr); // not yet — deferred to paint()

    auto surface = TestSurface::create(640, 600);
    LayoutCtx lc{surface->factory(), Theme::light()};
    view.measure(lc, {640.0f, 600.0f});
    view.arrange(lc, {0, 0, 640, 600});
    PaintCtx pc{surface->canvas(), surface->factory(), Theme::light()};
    view.paint(pc);
    CHECK(host.focused_widget() == view.search_field());

    // The relayout set_query() ultimately reaches (via
    // ListView::invalidate_data(container_may_resize=true) ->
    // Host::mark_needs_relayout()) is coalesced/deferred to the next
    // UI-thread turn rather than run synchronously — fire_all_ui_tasks()
    // simulates that turn actually happening.
    const int before = host.repaint_count;
    view.set_query("hello");
    host.fire_all_ui_tasks();
    CHECK(host.repaint_count > before);
}

TEST_CASE("ForwardRoomPicker::open() defers focusing the search field to "
          "the next paint(), and set_query() requests a repaint",
          "[tk][widget][focus]")
{
    // Same bug class as QuickSwitcher — see its own identical test.
    StubHost host;
    auto picker_owner = tk::create_root_widget<ForwardRoomPicker>(&host);
    ForwardRoomPicker& picker = *picker_owner;
    host.set_root(&picker);

    picker.open("!exclude:example.org");
    CHECK(host.focused_widget() == nullptr); // not yet — deferred to paint()

    auto surface = TestSurface::create(640, 600);
    LayoutCtx lc{surface->factory(), Theme::light()};
    picker.measure(lc, {640.0f, 600.0f});
    picker.arrange(lc, {0, 0, 640, 600});
    PaintCtx pc{surface->canvas(), surface->factory(), Theme::light()};
    picker.paint(pc);
    CHECK(host.focused_widget() == picker.search_field());

    // The relayout set_query() ultimately reaches (via
    // ListView::invalidate_data(container_may_resize=true) ->
    // Host::mark_needs_relayout()) is coalesced/deferred to the next
    // UI-thread turn rather than run synchronously — fire_all_ui_tasks()
    // simulates that turn actually happening.
    const int before = host.repaint_count;
    picker.set_query("hello");
    host.fire_all_ui_tasks();
    CHECK(host.repaint_count > before);
}

TEST_CASE("font_role_pt scales relative to body base", "[font_role]")
{
    // At body=12pt the computed sizes must reproduce the legacy hardcoded values.
    CHECK(tk::font_role_pt(tk::FontRole::Small, 12) == 8);
    CHECK(tk::font_role_pt(tk::FontRole::Body, 12) == 12);
    CHECK(tk::font_role_pt(tk::FontRole::SenderName, 12) == 11);
    CHECK(tk::font_role_pt(tk::FontRole::Timestamp, 12) == 9);
    CHECK(tk::font_role_pt(tk::FontRole::SidebarName, 12) == 12);
    CHECK(tk::font_role_pt(tk::FontRole::SidebarPreview, 12) == 10);
    CHECK(tk::font_role_pt(tk::FontRole::UnreadBadge, 12) == 10);
    CHECK(tk::font_role_pt(tk::FontRole::Title, 12) == 14);
    CHECK(tk::font_role_pt(tk::FontRole::UiSemibold, 12) == 10);
    CHECK(tk::font_role_pt(tk::FontRole::BigEmoji, 12) == 24);
    CHECK(tk::font_role_pt(tk::FontRole::EmojiPickerCell, 12) == 21);

    // At body=11pt (typical KDE Noto Sans) every role scales down by 1,
    // except BigEmoji which is 2×body.
    CHECK(tk::font_role_pt(tk::FontRole::Small, 11) == 7);
    CHECK(tk::font_role_pt(tk::FontRole::Body, 11) == 11);
    CHECK(tk::font_role_pt(tk::FontRole::Title, 11) == 13);
    CHECK(tk::font_role_pt(tk::FontRole::BigEmoji, 11) == 22);

    // Sizes are clamped to at least 6pt.
    CHECK(tk::font_role_pt(tk::FontRole::Small, 6) == 6); // 6-4=2, clamped

    // InlineEmoji currently == Body (emoji-vs-text sizing is tuned via the
    // Linux backend comp constants + kEmojiSizeAdjust, not this offset).
    CHECK(tk::font_role_pt(tk::FontRole::InlineEmoji, 12) == 12);
    CHECK(tk::font_role_pt(tk::FontRole::InlineEmoji, 11) == 11);
    CHECK(tk::font_role_pt(tk::FontRole::InlineEmoji, 3) == 6); // clamped
}

TEST_CASE("MainAppWidget: a modal dialog blocks window shortcuts", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    int fired = 0;
    app.on_quick_switch_shortcut = app.on_message_search_shortcut = app.on_find_in_room_shortcut =
        app.on_history_back_shortcut = [&]
    {
        ++fired;
    };
    app.confirm_dialog()->open({.title = "Sure?"}, [] {});

    KeyEvent quick{};
    quick.key = Key::Character;
    quick.text = "k";
    quick.ctrl = true;
    app.dispatch_key_down(quick);
    KeyEvent find = quick;
    find.text = "f";
    app.dispatch_key_down(find);
    for (const auto& c :
         tesseract::views::shortcut(tesseract::views::ShortcutId::HistoryBack).chords)
    {
        app.dispatch_key_down(tk::to_key_event(c));
    }
    CHECK(fired == 0);
}

TEST_CASE("MainAppWidget: Escape cancels the screen-share picker", "[tk][widget][key]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    int cancelled = 0;
    app.mount_screen_picker(
        {{"screen-0", "Display", false}}, [](std::string) {},
        [&]
        {
            ++cancelled;
            app.unmount_screen_picker();
        });
    CHECK(app.dispatch_key_down({Key::Escape}));
    CHECK(cancelled == 1);
    CHECK_FALSE(app.screen_picker_open());
}

TEST_CASE("open modal cards keep the wheel to themselves", "[tk][widget]")
{
    auto app_owner = tk::create_root_widget<MainAppWidget>(nullptr);
    MainAppWidget& app = *app_owner;
    app.confirm_dialog()->open({.title = "Sure?"}, [] {});
    CHECK(app.confirm_dialog()->on_wheel({1, 1}, 0, 40, false));
}

TEST_CASE("SwitchButton keeps a long label trimmed after it changes", "[tk][widget][switch]")
{
    TkWidgetsStage st;
    st.surface->canvas().fill_rect({0, 0, 400, 600}, Theme::light().palette.bg);
    auto sw = tk::create_root_widget<SwitchButton>(nullptr, "Short");
    st.run(*sw, {10, 10, 120, 32});
    sw->set_label("A label far too long to fit beside the switch in this row at all");
    st.run(*sw, {10, 10, 120, 32});

    // Nothing is drawn past the row's right edge.
    int inked = 0;
    for (int x = 134; x < 300; ++x)
    {
        for (int y = 14; y < 38; ++y)
        {
            inked += nearly(st.surface->read_pixel(x, y), Theme::light().palette.bg) ? 0 : 1;
        }
    }
    CHECK(inked == 0);
}

TEST_CASE("SwitchButton measures its whole label after being trimmed", "[tk][widget][switch]")
{
    TkWidgetsStage st;
    auto lc = st.layout_ctx();
    auto sw = tk::create_root_widget<SwitchButton>(
        nullptr, "A label far too long to fit beside the switch in this row at all");
    const float natural = sw->measure(lc, {0, 0}).w;
    st.run(*sw, {10, 10, 120, 32});
    CHECK(sw->measure(lc, {0, 0}).w == natural);
}
