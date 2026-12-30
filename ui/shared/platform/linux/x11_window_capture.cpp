#include "platform/linux/x11_window_capture.h"

#include <xcb/composite.h>
#include <xcb/xcb.h>
#include <xcb/xfixes.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace tk::x11
{

namespace
{

struct Free
{
    void operator()(void* p) const
    {
        std::free(p);
    }
};
template <typename T>
using Reply = std::unique_ptr<T, Free>;

// How long an application gets to repaint after its window is resized or
// restored, before the new buffer is read.
constexpr auto kRepaintTime = std::chrono::milliseconds(500);

class Connection
{
public:
    Connection()
    {
        int number = 0;
        conn_ = xcb_connect(nullptr, &number);
        if (xcb_connection_has_error(conn_))
        {
            return;
        }
        auto screens = xcb_setup_roots_iterator(xcb_get_setup(conn_));
        for (int i = 0; i < number && screens.rem > 0; ++i)
        {
            xcb_screen_next(&screens);
        }
        screen_ = screens.data;
        manager_ = atom(("_NET_WM_CM_S" + std::to_string(number)).c_str());
        // Both extensions must be told which version the client speaks.
        const Reply<xcb_composite_query_version_reply_t> composite(
            xcb_composite_query_version_reply(conn_, xcb_composite_query_version(conn_, 0, 4),
                                              nullptr));
        composite_ = composite && (composite->major_version > 0 || composite->minor_version >= 2);
        const Reply<xcb_xfixes_query_version_reply_t> fixes(
            xcb_xfixes_query_version_reply(conn_, xcb_xfixes_query_version(conn_, 4, 0), nullptr));
        cursor_ = static_cast<bool>(fixes);
    }

    ~Connection()
    {
        xcb_disconnect(conn_);
    }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool ok() const
    {
        return screen_ && composite_ && !xcb_connection_has_error(conn_);
    }

    xcb_connection_t* get() const
    {
        return conn_;
    }

    // Only with a compositing manager does every window keep pixels of its
    // own. Without one, what another window covers is simply not there.
    bool composited() const
    {
        const Reply<xcb_get_selection_owner_reply_t> owner(xcb_get_selection_owner_reply(
            conn_, xcb_get_selection_owner(conn_, manager_), nullptr));
        return owner && owner->owner != XCB_NONE;
    }

    xcb_window_t root() const
    {
        return screen_->root;
    }

    bool cursor() const
    {
        return cursor_;
    }

    xcb_atom_t atom(const char* name) const
    {
        const Reply<xcb_intern_atom_reply_t> reply(xcb_intern_atom_reply(
            conn_, xcb_intern_atom(conn_, 0, std::strlen(name), name), nullptr));
        return reply ? reply->atom : XCB_ATOM_NONE;
    }

    Reply<xcb_get_property_reply_t> property(xcb_window_t w, xcb_atom_t name) const
    {
        return Reply<xcb_get_property_reply_t>(xcb_get_property_reply(
            conn_, xcb_get_property(conn_, 0, w, name, XCB_GET_PROPERTY_TYPE_ANY, 0, 4096),
            nullptr));
    }

private:
    xcb_connection_t* conn_ = nullptr;
    xcb_screen_t* screen_ = nullptr;
    bool composite_ = false;
    bool cursor_ = false;
    xcb_atom_t manager_ = XCB_ATOM_NONE;
};

std::string text_property(const Connection& c, xcb_window_t w, xcb_atom_t name)
{
    const auto reply = c.property(w, name);
    if (!reply || reply->format != 8)
    {
        return {};
    }
    return {static_cast<const char*>(xcb_get_property_value(reply.get())),
            static_cast<std::size_t>(xcb_get_property_value_length(reply.get()))};
}

// WM_NAME of type STRING is Latin-1.
std::string latin1_to_utf8(const std::string& in)
{
    std::string out;
    for (const unsigned char c : in)
    {
        if (c < 0x80)
        {
            out += static_cast<char>(c);
        }
        else
        {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

} // namespace

std::vector<Window> list_windows()
{
    std::vector<Window> out;
    const Connection c;
    if (!c.ok() || !c.composited())
    {
        return out;
    }
    const auto list = c.property(c.root(), c.atom("_NET_CLIENT_LIST"));
    if (!list || list->format != 32)
    {
        return out;
    }
    const auto* ids = static_cast<const xcb_window_t*>(xcb_get_property_value(list.get()));
    const int count = xcb_get_property_value_length(list.get()) / 4;
    const xcb_atom_t net_name = c.atom("_NET_WM_NAME");
    const xcb_atom_t type = c.atom("_NET_WM_WINDOW_TYPE");
    const xcb_atom_t dock = c.atom("_NET_WM_WINDOW_TYPE_DOCK");
    const xcb_atom_t desktop = c.atom("_NET_WM_WINDOW_TYPE_DESKTOP");
    for (int i = 0; i < count; ++i)
    {
        const auto kind = c.property(ids[i], type);
        if (kind && kind->format == 32 && xcb_get_property_value_length(kind.get()) >= 4)
        {
            const auto first = *static_cast<const xcb_atom_t*>(xcb_get_property_value(kind.get()));
            if (first == dock || first == desktop)
            {
                continue;
            }
        }
        std::string title = text_property(c, ids[i], net_name);
        if (title.empty())
        {
            title = latin1_to_utf8(text_property(c, ids[i], XCB_ATOM_WM_NAME));
        }
        if (!title.empty())
        {
            out.push_back({ids[i], std::move(title)});
        }
    }
    return out;
}

struct WindowGrabber::Impl
{
    Connection conn;
    xcb_window_t window = 0;
    bool screen = false;
    // What the buffer last read looked like; a change means a new buffer.
    std::uint64_t shape = 0;
    bool was_hidden = false;
    std::chrono::steady_clock::time_point hold_until{};

    // The child of the root that `window` lives in: a window manager's frame,
    // or the window itself. That is what the compositor keeps a buffer for.
    xcb_window_t top_level() const
    {
        xcb_window_t at = window;
        for (;;)
        {
            const Reply<xcb_query_tree_reply_t> tree(
                xcb_query_tree_reply(conn.get(), xcb_query_tree(conn.get(), at), nullptr));
            if (!tree)
            {
                return XCB_NONE;
            }
            if (tree->parent == tree->root || tree->parent == XCB_NONE)
            {
                return at;
            }
            at = tree->parent;
        }
    }

    // The compositor's buffer for `top`, or XCB_NONE when it has none. We
    // never redirect a window ourselves: a new buffer starts out as a copy of
    // the screen, with whatever is on top of the window in it.
    xcb_pixmap_t buffer_of(xcb_window_t top) const
    {
        const xcb_pixmap_t pixmap = xcb_generate_id(conn.get());
        const Reply<xcb_generic_error_t> error(xcb_request_check(
            conn.get(), xcb_composite_name_window_pixmap_checked(conn.get(), top, pixmap)));
        return error ? XCB_NONE : pixmap;
    }

    // Whether another window inside the same frame lies over the given part of
    // it, which the frame's buffer would then show instead of ours.
    bool covered(xcb_window_t frame, int x, int y, int w, int h) const
    {
        for (xcb_window_t at = window; at != frame;)
        {
            const Reply<xcb_query_tree_reply_t> self(
                xcb_query_tree_reply(conn.get(), xcb_query_tree(conn.get(), at), nullptr));
            if (!self)
            {
                return true;
            }
            const Reply<xcb_query_tree_reply_t> parent(xcb_query_tree_reply(
                conn.get(), xcb_query_tree(conn.get(), self->parent), nullptr));
            if (!parent)
            {
                return true;
            }
            // Listed bottom to top: only those after `at` are above it.
            const xcb_window_t* child = xcb_query_tree_children(parent.get());
            const int count = xcb_query_tree_children_length(parent.get());
            bool above = false;
            for (int i = 0; i < count; ++i)
            {
                if (!above)
                {
                    above = child[i] == at;
                    continue;
                }
                const Reply<xcb_get_window_attributes_reply_t> attrs(
                    xcb_get_window_attributes_reply(
                        conn.get(), xcb_get_window_attributes(conn.get(), child[i]), nullptr));
                const Reply<xcb_get_geometry_reply_t> geom(xcb_get_geometry_reply(
                    conn.get(), xcb_get_geometry(conn.get(), child[i]), nullptr));
                if (!attrs || !geom || attrs->map_state == XCB_MAP_STATE_UNMAPPED ||
                    attrs->_class == XCB_WINDOW_CLASS_INPUT_ONLY)
                {
                    continue;
                }
                const Reply<xcb_translate_coordinates_reply_t> pos(xcb_translate_coordinates_reply(
                    conn.get(),
                    xcb_translate_coordinates(conn.get(), self->parent, frame, geom->x, geom->y),
                    nullptr));
                if (!pos ||
                    (pos->dst_x < x + w && pos->dst_x + geom->width + 2 * geom->border_width > x &&
                     pos->dst_y < y + h && pos->dst_y + geom->height + 2 * geom->border_width > y))
                {
                    return true;
                }
            }
            at = self->parent;
        }
        return false;
    }

    // The window's and its frame's size, or 0 when the window isn't shown.
    std::uint64_t shape_of(xcb_window_t frame) const
    {
        const Reply<xcb_get_geometry_reply_t> inner(
            xcb_get_geometry_reply(conn.get(), xcb_get_geometry(conn.get(), window), nullptr));
        const Reply<xcb_get_geometry_reply_t> outer(
            xcb_get_geometry_reply(conn.get(), xcb_get_geometry(conn.get(), frame), nullptr));
        if (!inner || !outer || !viewable())
        {
            return 0;
        }
        return static_cast<std::uint64_t>(outer->width) << 48 |
               static_cast<std::uint64_t>(outer->height) << 32 |
               static_cast<std::uint64_t>(inner->width) << 16 |
               static_cast<std::uint64_t>(inner->height);
    }

    bool viewable() const
    {
        const Reply<xcb_get_window_attributes_reply_t> attrs(xcb_get_window_attributes_reply(
            conn.get(), xcb_get_window_attributes(conn.get(), window), nullptr));
        return attrs && attrs->map_state == XCB_MAP_STATE_VIEWABLE;
    }

    void draw_pointer(std::vector<std::uint8_t>& bgra, int width, int height, int left, int top)
    {
        if (!conn.cursor())
        {
            return;
        }
        const Reply<xcb_xfixes_get_cursor_image_reply_t> cursor(xcb_xfixes_get_cursor_image_reply(
            conn.get(), xcb_xfixes_get_cursor_image(conn.get()), nullptr));
        if (!cursor)
        {
            return;
        }
        const std::uint32_t* argb = xcb_xfixes_get_cursor_image_cursor_image(cursor.get());
        const int x0 = cursor->x - cursor->xhot - left;
        const int y0 = cursor->y - cursor->yhot - top;
        for (int row = std::max(0, -y0); row < cursor->height && y0 + row < height; ++row)
        {
            for (int col = std::max(0, -x0); col < cursor->width && x0 + col < width; ++col)
            {
                const std::uint32_t px = argb[row * cursor->width + col];
                const std::uint32_t keep = 255 - (px >> 24);
                auto* dst =
                    bgra.data() + (static_cast<std::size_t>(y0 + row) * width + x0 + col) * 4;
                // The cursor image has its colours already multiplied by alpha.
                for (int ch = 0; ch < 3; ++ch)
                {
                    const std::uint32_t src = (px >> (8 * ch)) & 0xFF;
                    dst[ch] = static_cast<std::uint8_t>(
                        std::min<std::uint32_t>(255, src + (dst[ch] * keep + 127) / 255));
                }
            }
        }
    }
};

WindowGrabber::WindowGrabber(std::unique_ptr<Impl> impl) : impl_(std::move(impl))
{
}

WindowGrabber::~WindowGrabber() = default;

std::unique_ptr<WindowGrabber> WindowGrabber::open(std::uint32_t id)
{
    auto impl = std::make_unique<Impl>();
    if (!impl->conn.ok())
    {
        return nullptr;
    }
    impl->screen = id == 0;
    impl->window = impl->screen ? impl->conn.root() : id;
    if (!impl->screen)
    {
        const Reply<xcb_get_geometry_reply_t> geom(xcb_get_geometry_reply(
            impl->conn.get(), xcb_get_geometry(impl->conn.get(), id), nullptr));
        if (!geom || !impl->conn.composited())
        {
            return nullptr;
        }
        // A minimised window has no buffer until it is shown again.
        if (impl->viewable())
        {
            const xcb_pixmap_t pixmap = impl->buffer_of(impl->top_level());
            if (pixmap == XCB_NONE)
            {
                return nullptr;
            }
            xcb_free_pixmap(impl->conn.get(), pixmap);
        }
    }
    return std::unique_ptr<WindowGrabber>(new WindowGrabber(std::move(impl)));
}

void WindowGrabber::hold()
{
    impl_->hold_until = std::chrono::steady_clock::now() + kRepaintTime;
}

Grab WindowGrabber::grab(std::vector<std::uint8_t>& bgra, int& width, int& height)
{
    xcb_connection_t* conn = impl_->conn.get();
    const Reply<xcb_get_window_attributes_reply_t> attrs(xcb_get_window_attributes_reply(
        conn, xcb_get_window_attributes(conn, impl_->window), nullptr));
    const Reply<xcb_get_geometry_reply_t> geom(
        xcb_get_geometry_reply(conn, xcb_get_geometry(conn, impl_->window), nullptr));
    // A compositor that has stopped took the windows' own pixels with it.
    if (!attrs || !geom || (!impl_->screen && !impl_->conn.composited()))
    {
        return Grab::Gone;
    }
    int w = geom->width;
    int h = geom->height;
    if (attrs->map_state != XCB_MAP_STATE_VIEWABLE)
    {
        impl_->was_hidden = true;
        return Grab::Hidden;
    }

    xcb_drawable_t source = impl_->window;
    xcb_pixmap_t pixmap = XCB_NONE;
    int left = 0;
    int top = 0;
    xcb_window_t frame_window = XCB_NONE;
    int frame_x = 0;
    int frame_y = 0;
    if (!impl_->screen)
    {
        const xcb_window_t frame = impl_->top_level();
        const Reply<xcb_get_geometry_reply_t> outer(
            xcb_get_geometry_reply(conn, xcb_get_geometry(conn, frame), nullptr));
        const Reply<xcb_translate_coordinates_reply_t> inset(xcb_translate_coordinates_reply(
            conn, xcb_translate_coordinates(conn, impl_->window, frame, 0, 0), nullptr));
        if (!outer || !inset)
        {
            return Grab::Gone;
        }
        // The buffer includes the frame's border; crop to the window itself.
        left = inset->dst_x + outer->border_width;
        top = inset->dst_y + outer->border_width;
        w = std::min<int>(w, outer->width - inset->dst_x);
        h = std::min<int>(h, outer->height - inset->dst_y);
        frame_window = frame;
        frame_x = inset->dst_x;
        frame_y = inset->dst_y;
        if (impl_->covered(frame, frame_x, frame_y, w, h))
        {
            impl_->was_hidden = true;
            return Grab::Hidden;
        }
        const std::uint64_t shape = impl_->shape_of(frame);
        const auto now = std::chrono::steady_clock::now();
        if (impl_->was_hidden || (impl_->shape != 0 && impl_->shape != shape))
        {
            impl_->hold_until = now + kRepaintTime;
        }
        impl_->was_hidden = false;
        impl_->shape = shape;
        if (now < impl_->hold_until)
        {
            return Grab::Hidden;
        }
        pixmap = impl_->buffer_of(frame);
        if (pixmap == XCB_NONE)
        {
            impl_->was_hidden = true;
            return Grab::Hidden;
        }
        source = pixmap;
    }
    w &= ~1;
    h &= ~1;
    xcb_get_image_reply_t* reply = nullptr;
    if (w >= 2 && h >= 2)
    {
        reply = xcb_get_image_reply(
            conn, xcb_get_image(conn, XCB_IMAGE_FORMAT_Z_PIXMAP, source, left, top, w, h, ~0u),
            nullptr);
    }
    const Reply<xcb_get_image_reply_t> image(reply);
    if (pixmap != XCB_NONE)
    {
        xcb_free_pixmap(conn, pixmap);
    }
    // The window may have changed while it was being read.
    if (!impl_->screen)
    {
        if (impl_->shape_of(frame_window) != impl_->shape)
        {
            impl_->was_hidden = true;
            return Grab::Hidden;
        }
        if (impl_->covered(frame_window, frame_x, frame_y, w, h))
        {
            impl_->was_hidden = true;
            return Grab::Hidden;
        }
    }
    const std::size_t bytes = static_cast<std::size_t>(w) * h * 4;
    // Anything but 32 bits a pixel (a 16-bit screen) is not supported.
    if (!image || static_cast<std::size_t>(xcb_get_image_data_length(image.get())) != bytes)
    {
        return Grab::Hidden;
    }
    const std::uint8_t* data = xcb_get_image_data(image.get());
    bgra.assign(data, data + bytes);
    width = w;
    height = h;

    const Reply<xcb_translate_coordinates_reply_t> origin(xcb_translate_coordinates_reply(
        conn, xcb_translate_coordinates(conn, impl_->window, impl_->conn.root(), 0, 0), nullptr));
    if (origin)
    {
        impl_->draw_pointer(bgra, w, h, origin->dst_x, origin->dst_y);
    }
    return Grab::Ok;
}

} // namespace tk::x11
