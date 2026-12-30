#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Capture of single X11 windows, over XCB: its errors are returned per request,
// so a window closing under us can't reach Xlib's process-wide error handler.
// Every object here has its own connection to $DISPLAY.
namespace tk::x11
{

struct Window
{
    std::uint32_t id = 0;
    std::string title;
};

// The titled application windows the window manager lists. Empty without an X
// server, the composite extension or a running compositing manager, which is
// what keeps one window's pixels apart from another's.
std::vector<Window> list_windows();

enum class Grab
{
    Ok,
    Hidden, // minimised or on another desktop: there is nothing to read
    Gone,   // closed, or the server connection was lost
};

// Reads one window out of the compositor's buffer for it, so that windows on top
// are not in the picture. After a resize or restore it reports Hidden for a
// moment, while the application repaints the new buffer.
class WindowGrabber
{
public:
    // Window id 0 is the whole screen. Null when the window can't be captured.
    static std::unique_ptr<WindowGrabber> open(std::uint32_t id);
    ~WindowGrabber();

    // Reports Hidden for a moment, giving the application time to repaint. For
    // the start of a share: the window may only just have appeared.
    void hold();

    // Fills `bgra` with width * height * 4 bytes, the pointer drawn in. Sides
    // are rounded down to even numbers.
    Grab grab(std::vector<std::uint8_t>& bgra, int& width, int& height);

private:
    struct Impl;
    explicit WindowGrabber(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace tk::x11
