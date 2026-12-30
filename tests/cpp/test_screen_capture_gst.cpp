#include "platform/linux/i420_layout.h"
#include "platform/linux/x11_window_capture.h"
#include <catch2/catch_test_macros.hpp>

#include "platform/screen_capture.h"

#include <gst/gst.h>
#include <xcb/composite.h>
#include <xcb/xcb.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <mutex>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace
{

// A private X server, so that nothing here sees or touches the user's desktop.
// DISPLAY points at it for as long as it lives.
class XServer
{
public:
    XServer()
    {
        if (const char* old = std::getenv("DISPLAY"))
        {
            old_display_ = old;
        }
        ::unsetenv("DISPLAY");
        int fds[2];
        REQUIRE(::pipe(fds) == 0);
        pid_ = ::fork();
        if (pid_ == 0)
        {
            ::close(fds[0]);
            const auto fd = std::to_string(fds[1]);
            ::execlp("Xvfb", "Xvfb", "-displayfd", fd.c_str(), "-screen", "0", "800x600x24",
                     "-nolisten", "tcp", nullptr);
            ::_exit(127);
        }
        ::close(fds[1]);
        std::string number;
        for (char c = 0; ::read(fds[0], &c, 1) == 1 && c != '\n';)
        {
            number += c;
        }
        ::close(fds[0]);
        if (number.empty())
        {
            return;
        }
        ::setenv("DISPLAY", (":" + number).c_str(), 1);
        conn_ = xcb_connect(nullptr, nullptr);
        screen_ = xcb_setup_roots_iterator(xcb_get_setup(conn_)).data;
    }

    ~XServer()
    {
        if (conn_)
        {
            xcb_disconnect(conn_);
        }
        if (pid_ > 0)
        {
            ::kill(pid_, SIGTERM);
            ::waitpid(pid_, nullptr, 0);
        }
        if (old_display_.empty())
        {
            ::unsetenv("DISPLAY");
        }
        else
        {
            ::setenv("DISPLAY", old_display_.c_str(), 1);
        }
    }

    bool running() const
    {
        return conn_ != nullptr;
    }

    // A mapped, single-colour window, listed as a window manager would.
    xcb_window_t window(const std::string& title, std::uint32_t rgb, int x, int y, int w, int h)
    {
        const xcb_window_t id = xcb_generate_id(conn_);
        const std::uint32_t values[] = {rgb};
        xcb_create_window(conn_, XCB_COPY_FROM_PARENT, id, screen_->root, x, y, w, h, 0,
                          XCB_WINDOW_CLASS_INPUT_OUTPUT, screen_->root_visual, XCB_CW_BACK_PIXEL,
                          values);
        xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, id, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
                            title.size(), title.data());
        xcb_map_window(conn_, id);
        clients_.push_back(id);
        xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, screen_->root, atom("_NET_CLIENT_LIST"),
                            XCB_ATOM_WINDOW, 32, clients_.size(), clients_.data());
        sync();
        return id;
    }

    // Stands in for a compositing manager: it gives every top-level window a
    // drawing area of its own and claims the screen's manager selection.
    void composite()
    {
        std::free(xcb_composite_query_version_reply(conn_, xcb_composite_query_version(conn_, 0, 4),
                                                    nullptr));
        xcb_composite_redirect_subwindows(conn_, screen_->root, XCB_COMPOSITE_REDIRECT_MANUAL);
        manager_ = xcb_generate_id(conn_);
        xcb_create_window(conn_, XCB_COPY_FROM_PARENT, manager_, screen_->root, 0, 0, 1, 1, 0,
                          XCB_WINDOW_CLASS_INPUT_OUTPUT, screen_->root_visual, 0, nullptr);
        xcb_set_selection_owner(conn_, manager_, atom("_NET_WM_CM_S0"), XCB_CURRENT_TIME);
        sync();
    }

    // Claims to composite while redirecting nothing, as picom does with
    // unredir-if-possible.
    void claim_compositing_only()
    {
        manager_ = xcb_generate_id(conn_);
        xcb_create_window(conn_, XCB_COPY_FROM_PARENT, manager_, screen_->root, 0, 0, 1, 1, 0,
                          XCB_WINDOW_CLASS_INPUT_OUTPUT, screen_->root_visual, 0, nullptr);
        xcb_set_selection_owner(conn_, manager_, atom("_NET_WM_CM_S0"), XCB_CURRENT_TIME);
        sync();
    }

    // What a compositor's output leaves in the screen's own picture.
    void paint_screen(std::uint32_t rgb)
    {
        const std::uint32_t values[] = {rgb, XCB_SUBWINDOW_MODE_INCLUDE_INFERIORS};
        const xcb_gcontext_t gc = xcb_generate_id(conn_);
        xcb_create_gc(conn_, gc, screen_->root, XCB_GC_FOREGROUND | XCB_GC_SUBWINDOW_MODE, values);
        const xcb_rectangle_t all{0, 0, 800, 600};
        xcb_poly_fill_rectangle(conn_, screen_->root, gc, 1, &all);
        xcb_free_gc(conn_, gc);
        sync();
    }

    void map(xcb_window_t id)
    {
        xcb_map_window(conn_, id);
        sync();
    }

    void stop_compositing()
    {
        xcb_destroy_window(conn_, manager_);
        sync();
    }

    // Like most applications' windows: the server paints no background, the
    // application draws what it wants shown.
    xcb_window_t unpainted(xcb_window_t parent, int x, int y, int w, int h)
    {
        const xcb_window_t id = xcb_generate_id(conn_);
        xcb_create_window(conn_, XCB_COPY_FROM_PARENT, id, parent ? parent : screen_->root, x, y, w,
                          h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen_->root_visual, 0, nullptr);
        xcb_map_window(conn_, id);
        sync();
        return id;
    }

    void paint(xcb_window_t id, std::uint32_t rgb, int w, int h)
    {
        const xcb_gcontext_t gc = xcb_generate_id(conn_);
        xcb_create_gc(conn_, gc, id, XCB_GC_FOREGROUND, &rgb);
        const xcb_rectangle_t all{0, 0, static_cast<std::uint16_t>(w),
                                  static_cast<std::uint16_t>(h)};
        xcb_poly_fill_rectangle(conn_, id, gc, 1, &all);
        xcb_free_gc(conn_, gc);
        sync();
    }

    void unmap(xcb_window_t id)
    {
        xcb_unmap_window(conn_, id);
        sync();
    }

    void destroy(xcb_window_t id)
    {
        xcb_destroy_window(conn_, id);
        sync();
    }

    void resize(xcb_window_t id, std::uint32_t w, std::uint32_t h)
    {
        const std::uint32_t values[] = {w, h};
        xcb_configure_window(conn_, id, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, values);
        sync();
    }

    // Keeps the pointer out of the pictures under test.
    void park_pointer()
    {
        xcb_warp_pointer(conn_, XCB_NONE, screen_->root, 0, 0, 0, 0, 799, 599);
        sync();
    }

private:
    xcb_atom_t atom(const std::string& name)
    {
        auto* reply = xcb_intern_atom_reply(
            conn_, xcb_intern_atom(conn_, 0, name.size(), name.data()), nullptr);
        const xcb_atom_t a = reply ? reply->atom : XCB_ATOM_NONE;
        std::free(reply);
        return a;
    }

    void sync()
    {
        std::free(xcb_get_input_focus_reply(conn_, xcb_get_input_focus(conn_), nullptr));
    }

    pid_t pid_ = -1;
    std::string old_display_;
    xcb_connection_t* conn_ = nullptr;
    xcb_screen_t* screen_ = nullptr;
    std::vector<xcb_window_t> clients_;
    xcb_window_t manager_ = XCB_NONE;
};

#define REQUIRE_XSERVER(x)                                                                         \
    XServer x;                                                                                     \
    if (!x.running())                                                                              \
    {                                                                                              \
        SKIP("Xvfb is not installed");                                                             \
    }                                                                                              \
    x.park_pointer()

// The colour at the middle of a BGRA picture, as 0xRRGGBB.
std::uint32_t middle(const std::vector<std::uint8_t>& bgra, int w, int h)
{
    const auto* p = bgra.data() + (static_cast<std::size_t>(h / 2) * w + w / 2) * 4;
    return static_cast<std::uint32_t>(p[2] << 16 | p[1] << 8 | p[0]);
}

// Longer than the hold after a resize or restore.
void settle()
{
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
}

template <typename Pred>
bool eventually(Pred pred)
{
    for (int i = 0; i < 200; ++i)
    {
        if (pred())
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

} // namespace

TEST_CASE("X11 windows are listed by title", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.composite();
    const auto a = x.window("Editor", 0xFF0000, 0, 0, 200, 100);
    x.window("", 0x00FF00, 0, 0, 50, 50);
    const auto windows = tk::x11::list_windows();
    REQUIRE(windows.size() == 1);
    CHECK(windows[0].id == a);
    CHECK(windows[0].title == "Editor");
}

TEST_CASE("an X11 window grab holds only that window's pixels", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.composite();
    const auto shared = x.window("Shared", 0xFF0000, 10, 10, 200, 100);
    auto grabber = tk::x11::WindowGrabber::open(shared);
    REQUIRE(grabber);
    // Opened before something covers it, as a real share is.
    x.window("Private", 0x0000FF, 0, 0, 400, 300);

    std::vector<std::uint8_t> bgra;
    int w = 0, h = 0;
    REQUIRE(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    CHECK(w == 200);
    CHECK(h == 100);
    REQUIRE(bgra.size() == 200u * 100u * 4u);
    CHECK(middle(bgra, w, h) == 0xFF0000);

    x.resize(shared, 301, 150);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden); // time to repaint
    settle();
    REQUIRE(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    CHECK(w == 300); // I420 needs even sides
    CHECK(h == 150);

    x.unmap(shared);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden);
    x.map(shared);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden); // just restored
    settle();
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    x.destroy(shared);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Gone);
    CHECK_FALSE(tk::x11::WindowGrabber::open(shared));
}

TEST_CASE("an X11 window covered before the share starts shows only itself",
          "[calls][screen_capture]")
{
    for (const bool framed : {false, true}) // as a window manager's frame does
    {
        CAPTURE(framed);
        REQUIRE_XSERVER(x);
        x.composite();
        const auto frame = x.window("Frame", 0x00FF00, 10, 10, 200, 100);
        const auto shared = framed ? x.unpainted(frame, 0, 0, 200, 100) : frame;
        x.paint(shared, 0xFF0000, 200, 100);
        x.window("Private", 0x0000FF, 0, 0, 400, 300);

        auto grabber = tk::x11::WindowGrabber::open(shared);
        REQUIRE(grabber);
        std::vector<std::uint8_t> bgra;
        int w = 0, h = 0;
        REQUIRE(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
        CHECK(middle(bgra, w, h) == 0xFF0000);
    }
}

// Without a compositor a covered window has no pixels of its own: reading it
// returns whatever is on top until the application repaints.
TEST_CASE("X11 windows are only shared while a compositor runs", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.window("Private", 0x0000FF, 0, 0, 400, 300);
    const auto shared = x.window("Shared", 0xFF0000, 10, 10, 200, 100);
    CHECK(tk::x11::list_windows().empty());
    CHECK_FALSE(tk::x11::WindowGrabber::open(shared));
    CHECK(tk::x11::WindowGrabber::open(0)); // the whole screen still works

    x.composite();
    CHECK(tk::x11::list_windows().size() == 2);
    auto grabber = tk::x11::WindowGrabber::open(shared);
    REQUIRE(grabber);
    x.stop_compositing();
    std::vector<std::uint8_t> bgra;
    int w = 0, h = 0;
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Gone);
}

TEST_CASE("an X11 window is read from the compositor's buffer", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.composite();
    const auto frame = x.window("Frame", 0x00FF00, 10, 10, 200, 100);
    const auto client = x.unpainted(frame, 0, 20, 200, 80); // under a title bar
    x.paint(client, 0xFF0000, 200, 80);
    x.window("Private", 0x0000FF, 0, 0, 400, 300);

    auto grabber = tk::x11::WindowGrabber::open(client);
    REQUIRE(grabber);
    std::vector<std::uint8_t> bgra;
    int w = 0, h = 0;
    REQUIRE(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    CHECK(w == 200);
    CHECK(h == 80); // the client alone, without the frame's title bar
    CHECK(middle(bgra, w, h) == 0xFF0000);

    // A buffer of the client's own would be filled from the screen here.
    x.paint_screen(0x0000FF);
    x.resize(frame, 300, 100);
    settle();
    grabber->grab(bgra, w, h);
    settle();
    REQUIRE(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    CHECK(middle(bgra, w, h) == 0xFF0000);
}

TEST_CASE("an X11 window with no compositor buffer is not shared", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.claim_compositing_only();
    const auto shared = x.window("Shared", 0xFF0000, 10, 10, 200, 100);
    CHECK_FALSE(tk::x11::WindowGrabber::open(shared));
}

TEST_CASE("an X11 window under a sibling in its frame is not read", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.composite();
    const auto frame = x.window("Frame", 0x00FF00, 10, 10, 200, 100);
    const auto client = x.unpainted(frame, 0, 20, 100, 80);
    x.paint(client, 0xFF0000, 100, 80);
    auto grabber = tk::x11::WindowGrabber::open(client);
    REQUIRE(grabber);
    std::vector<std::uint8_t> bgra;
    int w = 0, h = 0;

    // Another application's window in the same frame, as tabbing managers do.
    const auto beside = x.unpainted(frame, 100, 20, 100, 80);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    const auto over = x.unpainted(frame, 50, 40, 100, 40);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden);
    settle(); // still covered, long after it was first seen
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden);
    x.unmap(over);
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden); // time to repaint
    settle();
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
    x.destroy(beside);
}

TEST_CASE("a new X11 share waits before its first picture", "[calls][screen_capture]")
{
    REQUIRE_XSERVER(x);
    x.composite();
    const auto shared = x.window("Shared", 0xFF0000, 10, 10, 200, 100);
    auto grabber = tk::x11::WindowGrabber::open(shared);
    REQUIRE(grabber);
    std::vector<std::uint8_t> bgra;
    int w = 0, h = 0;
    grabber->hold();
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Hidden);
    settle();
    CHECK(grabber->grab(bgra, w, h) == tk::x11::Grab::Ok);
}

TEST_CASE("the X11 backend shares a window and ends when it closes", "[calls][screen_capture]")
{
    gst_init(nullptr, nullptr);
    REQUIRE_XSERVER(x);
    x.composite();
    const auto id = x.window("Editor", 0xFF0000, 0, 0, 200, 100);
    auto capture = tk::make_screen_capture_gst();
    if (!capture)
    {
        SKIP("ximagesrc is not installed");
    }
    // Nothing else asks the user before this backend starts capturing.
    CHECK(capture->confirm_single_source());
    const auto sources = capture->enumerate_sources();
    REQUIRE(sources.size() == 2);
    CHECK_FALSE(sources[0].is_window);
    CHECK(sources[1].is_window);
    CHECK(sources[1].display_name == "Editor");

    std::vector<std::uint8_t> rgba;
    std::uint32_t tw = 0, th = 0;
    for (const auto& source : sources)
    {
        REQUIRE(capture->capture_thumbnail(source.id, rgba, tw, th));
        CHECK(rgba.size() == static_cast<std::size_t>(tw) * th * 4);
        CHECK(tw <= 320);
    }
    CHECK(rgba[0] == 0xFF); // red first: RGBA
    CHECK(rgba[2] == 0x00);

    std::mutex mu;
    std::uint32_t fw = 0, fh = 0;
    int luma = 0;
    std::atomic<bool> ended{false};
    capture->set_source(sources[1].id);
    capture->set_callback(
        [&](const tk::ScreenCapture::Frame& f)
        {
            std::lock_guard<std::mutex> lk(mu);
            fw = f.width;
            fh = f.height;
            luma = f.y[static_cast<std::size_t>(f.height / 2) * f.stride_y + f.width / 2];
        });
    capture->set_failure_callback(
        [&]
        {
            ended = true;
        });
    capture->start();
    REQUIRE(eventually(
        [&]
        {
            std::lock_guard<std::mutex> lk(mu);
            return fw != 0;
        }));
    {
        std::lock_guard<std::mutex> lk(mu);
        CHECK(fw == 200);
        CHECK(fh == 100);
        CHECK(luma == 82); // red, BT.601 studio range
    }
    CHECK_FALSE(ended.load());
    x.destroy(id);
    CHECK(eventually(
        [&]
        {
            return ended.load();
        }));
    capture->stop();
}

TEST_CASE("I420 strides are padded to four bytes", "[screen_capture_gst]")
{
    const auto odd = tk::i420_default_layout(1366, 768);
    CHECK(odd.stride_y == 1368);
    CHECK(odd.stride_uv == 684);
    CHECK(odd.offset_u == 1368 * 768);
    CHECK(odd.offset_v == 1368 * 768 + 684 * 384);
    // The size a headless videotestsrc produces for this mode.
    CHECK(odd.offset_v + odd.stride_uv * 384 == 1575936);
}
