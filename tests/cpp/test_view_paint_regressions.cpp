// Fixes that only show in what a view paints, or where it takes the pointer.

#include "view_test_util.h"
#include "views/KnockRequestsPanel.h"
#include "views/RoomHeader.h"
#include "views/RoomMediaView.h"
#include "views/ScreenPickerWidget.h"
#include "views/ServerBrowserOverlay.h"
#include "views/UserInfo.h"

#include <tesseract/types.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace
{

std::vector<std::uint32_t> vp_pixels(TestSurface& s)
{
    std::vector<std::uint32_t> out;
    for (int y = 0; y < s.height(); y += 5)
    {
        for (int x = 0; x < s.width(); x += 5)
        {
            const auto c = s.read_pixel(x, y);
            out.push_back((std::uint32_t{c.r} << 16) | (std::uint32_t{c.g} << 8) | c.b);
        }
    }
    return out;
}

// Lay out and paint onto a blank surface, so two states can be compared.
std::vector<std::uint32_t> vp_snapshot(vt::Stage& stage, tk::Widget& w, tk::Rect r)
{
    stage.surface = TestSurface::create(800, 600);
    stage.relayout_paint(w, r);
    return vp_pixels(*stage.surface);
}

void vp_put_be(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        out.push_back(static_cast<std::uint8_t>(v >> shift));
    }
}

void vp_chunk(std::vector<std::uint8_t>& out, const char* tag,
              const std::vector<std::uint8_t>& data)
{
    vp_put_be(out, static_cast<std::uint32_t>(data.size()));
    std::vector<std::uint8_t> body(tag, tag + 4);
    body.insert(body.end(), data.begin(), data.end());
    std::uint32_t crc = 0xffffffffu;
    for (const std::uint8_t b : body)
    {
        crc ^= b;
        for (int i = 0; i < 8; ++i)
        {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    out.insert(out.end(), body.begin(), body.end());
    vp_put_be(out, ~crc);
}

// A solid red RGB PNG, written with uncompressed deflate blocks.
std::vector<std::uint8_t> vp_red_png(std::uint32_t side)
{
    std::vector<std::uint8_t> raw;
    for (std::uint32_t y = 0; y < side; ++y)
    {
        raw.push_back(0);
        for (std::uint32_t x = 0; x < side; ++x)
        {
            raw.insert(raw.end(), {255, 0, 0});
        }
    }
    std::vector<std::uint8_t> z{0x78, 0x01};
    for (std::size_t at = 0; at < raw.size(); at += 65535)
    {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - at);
        z.push_back(at + n == raw.size() ? 1 : 0);
        z.push_back(static_cast<std::uint8_t>(n));
        z.push_back(static_cast<std::uint8_t>(n >> 8));
        z.push_back(static_cast<std::uint8_t>(~n));
        z.push_back(static_cast<std::uint8_t>(~n >> 8));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(at),
                 raw.begin() + static_cast<std::ptrdiff_t>(at + n));
    }
    std::uint32_t a = 1, b = 0;
    for (const std::uint8_t c : raw)
    {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    vp_put_be(z, (b << 16) | a);

    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<std::uint8_t> header;
    vp_put_be(header, side);
    vp_put_be(header, side);
    header.insert(header.end(), {8, 2, 0, 0, 0});
    vp_chunk(png, "IHDR", header);
    vp_chunk(png, "IDAT", z);
    vp_chunk(png, "IEND", {});
    return png;
}

bool vp_has_red(const std::vector<std::uint32_t>& px)
{
    for (const std::uint32_t p : px)
    {
        if (p == 0xff0000u)
        {
            return true;
        }
    }
    return false;
}

tesseract::KnockRequestInfo vp_knock(int i)
{
    tesseract::KnockRequestInfo k;
    k.room_id = "!r:x";
    k.user_id = "@u" + std::to_string(i) + ":x";
    return k;
}

tesseract::RoomInfo vp_room()
{
    tesseract::RoomInfo info;
    info.id = "!r:x";
    info.name = "Design";
    info.topic = "https://example.org/a/rather/long/topic/link";
    info.is_bridged = true;
    info.bridge_network_name = "WhatsApp";
    return info;
}

} // namespace

TEST_CASE("the gallery title is laid out again after a resize", "[views][paint]")
{
    using tesseract::views::RoomMediaView;
    const std::string name = "A room with a really very long name indeed, far too long";
    const tk::Rect narrow{0, 0, 300, 600};
    const tk::Rect wide{0, 0, 800, 600};

    vt::Stage stage;
    auto resized = tk::create_root_widget<RoomMediaView>(&stage.host);
    resized->open("!r:x", name);
    vp_snapshot(stage, *resized, narrow);
    const auto after = vp_snapshot(stage, *resized, wide);

    auto fresh = tk::create_root_widget<RoomMediaView>(&stage.host);
    fresh->open("!r:x", name);
    CHECK(after == vp_snapshot(stage, *fresh, wide));
}

TEST_CASE("the knock panel title follows the number of requests", "[views][paint]")
{
    using tesseract::views::KnockRequestsPanel;
    const tk::Rect r{0, 0, 800, 600};
    std::vector<tesseract::KnockRequestInfo> many;
    for (int i = 0; i < 12; ++i)
    {
        many.push_back(vp_knock(i));
    }

    vt::Stage stage;
    auto changed = tk::create_root_widget<KnockRequestsPanel>(&stage.host);
    changed->open("!r:x");
    changed->set_requests({vp_knock(0)});
    vp_snapshot(stage, *changed, r);
    changed->set_requests(many);
    const auto after = vp_snapshot(stage, *changed, r);

    auto fresh = tk::create_root_widget<KnockRequestsPanel>(&stage.host);
    fresh->open("!r:x");
    fresh->set_requests(many);
    CHECK(after == vp_snapshot(stage, *fresh, r));
}

TEST_CASE("a screen picker tile highlights under the pointer", "[views][paint]")
{
    using tesseract::views::ScreenPickerWidget;
    const tk::Rect r{0, 0, 800, 600};
    tk::ScreenSource src;
    src.id = "1";
    src.display_name = "Screen 1";

    vt::Stage stage;
    auto picker =
        tk::create_root_widget<ScreenPickerWidget>(&stage.host, std::vector<tk::ScreenSource>{src});
    const auto idle = vp_snapshot(stage, *picker, r);
    bool over_tile = false;
    for (float y = 20; y < 600 && !over_tile; y += 20)
    {
        for (float x = 20; x < 800 && !over_tile; x += 20)
        {
            over_tile = picker->on_pointer_move({x, y});
        }
    }
    REQUIRE(over_tile);
    CHECK(vp_snapshot(stage, *picker, r) != idle);
}

TEST_CASE("an oversized server favicon is not decoded", "[views][paint]")
{
    using tesseract::views::ServerBrowserOverlay;
    const tk::Rect r{0, 0, 800, 600};
    ServerBrowserOverlay::Entry entry;
    entry.name = "alpha";
    entry.client_domain = "alpha.example";
    entry.online = true;

    const auto shows_icon = [&](std::uint32_t side)
    {
        vt::Stage stage;
        auto ov = tk::create_root_widget<ServerBrowserOverlay>(&stage.host);
        ov->open();
        ov->set_servers({entry});
        stage.relayout_paint(*ov, r);
        ov->set_icon("alpha.example", vp_red_png(side));
        return vp_has_red(vp_snapshot(stage, *ov, r));
    };
    REQUIRE(shows_icon(64)); // the probe works: a small icon is shown
    CHECK_FALSE(shows_icon(600));
}

TEST_CASE("a condensed header opens its topic link", "[room_header]")
{
    vt::Stage stage(800, 60);
    auto h = tk::create_root_widget<tesseract::views::RoomHeader>(&stage.host);
    h->set_room(vp_room());
    h->set_condensed(true);
    std::string opened;
    h->on_link_clicked = [&](const std::string& url)
    {
        opened = url;
    };
    stage.mount(*h, {0, 0, 800, 40});

    for (float x = 8; x < 400 && opened.empty(); x += 8)
    {
        const tk::Point p{x, 20};
        if (tk::Widget* w = h->dispatch_pointer_down(p))
        {
            w->on_pointer_up(w->world_to_local(p), true);
        }
    }
    CHECK(opened == vp_room().topic);
}

TEST_CASE("a condensed header drops the bridge badge's tooltip area", "[room_header]")
{
    vt::Stage stage(800, 60);
    auto h = tk::create_root_widget<tesseract::views::RoomHeader>(&stage.host);
    h->set_room(vp_room());
    stage.mount(*h, {0, 0, 800, 60});
    const auto paint_with_host = [&] // the header takes its host from paint
    {
        auto pc = stage.pc();
        pc.host = &stage.host;
        h->paint(pc);
    };
    paint_with_host();
    const auto on_badge = [&]
    {
        return stage.host.tooltip_owner_ == h.get();
    };

    tk::Point badge{};
    bool found = false;
    for (float y = 2; y < 60 && !found; y += 4)
    {
        for (float x = 2; x < 600 && !found; x += 4)
        {
            h->on_pointer_move({x, y});
            found = on_badge();
            badge = {x, y};
        }
    }
    REQUIRE(found);

    h->on_pointer_move({790, 2});
    h->set_condensed(true);
    stage.layout(*h, {0, 0, 800, 60});
    paint_with_host();
    h->on_pointer_move(badge);
    CHECK_FALSE(on_badge());
}

TEST_CASE("an account strip with no display name shows the Matrix ID once", "[user-info]")
{
    vt::Stage stage;
    const tk::Rect r{0, 0, 300, 76};

    tesseract::views::UserInfo unnamed;
    unnamed.set_user_id("@sample:example.org");
    const auto got = vp_snapshot(stage, unnamed, r);

    // The same strip with the ID as its name and no second line.
    tesseract::views::UserInfo reference;
    reference.set_display_name("@sample:example.org");
    CHECK(got == vp_snapshot(stage, reference, r));
}
