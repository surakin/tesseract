#include <catch2/catch_test_macros.hpp>
#include "views/RoomPreviewView.h"
#include "tesseract/types.h"
#include "tk/theme.h"
#include "tk_test_host.h"
#include "tk_test_surface.h"

#include <string>

using namespace tesseract::views;

namespace
{
tesseract::RoomSummary make_summary(const std::string& id = "!room:s",
                                    const std::string& name = "Test Room")
{
    tesseract::RoomSummary s;
    s.room_id = id;
    s.name = name;
    s.topic = "A test topic";
    s.num_joined_members = 42;
    s.join_rule = "public";
    return s;
}
} // namespace

TEST_CASE("RoomPreviewView: starts invisible", "[roompreview]")
{
    RoomPreviewView v;
    CHECK(!v.visible());
}

TEST_CASE("RoomPreviewView: visible after set_summary", "[roompreview]")
{
    RoomPreviewView v;
    v.set_summary(make_summary());
    CHECK(v.visible());
}

TEST_CASE("RoomPreviewView: on_join fires with room_id", "[roompreview]")
{
    RoomPreviewView v;
    v.set_summary(make_summary("!abc:s", "Alpha"));

    std::string fired_id;
    v.on_join = [&](const std::string& id)
    {
        fired_id = id;
    };
    v.trigger_join_for_test();

    CHECK(fired_id == "!abc:s");
}

TEST_CASE("RoomPreviewView: clear hides widget", "[roompreview]")
{
    RoomPreviewView v;
    v.set_summary(make_summary());
    v.clear();
    CHECK(!v.visible());
}

TEST_CASE("RoomPreviewView: set_state Joining disables join button", "[roompreview]")
{
    RoomPreviewView v;
    v.set_summary(make_summary());
    CHECK(v.join_button_enabled());
    v.set_state(RoomPreviewView::State::Joining);
    CHECK(!v.join_button_enabled());
    v.set_state(RoomPreviewView::State::Idle);
    CHECK(v.join_button_enabled());
}

TEST_CASE("RoomPreviewView: text width follows the panel", "[roompreview]")
{
    // Wide panel: a share of it.
    CHECK(RoomPreviewView::text_width_for(1000.0f) == 800.0f);
    // Medium panel: never narrower than the button row.
    CHECK(RoomPreviewView::text_width_for(360.0f) == 300.0f);
    // Narrow panel: fits inside the side margins instead of overflowing.
    CHECK(RoomPreviewView::text_width_for(280.0f) == 248.0f);
    CHECK(RoomPreviewView::text_width_for(0.0f) == 0.0f);
}

TEST_CASE("RoomPreviewView: a long name wraps, up to three lines", "[roompreview]")
{
    auto surface = TestSurface::create(500, 600);
    StubHost host;
    auto view = tk::create_root_widget<RoomPreviewView>(&host);

    auto lines_for = [&](const std::string& name)
    {
        view->set_summary(make_summary("!a:s", name));
        tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
        view->arrange(lc, {0, 0, 500, 600});
        tk::PaintCtx pc{surface->canvas(), surface->factory(), tk::Theme::light()};
        view->paint(pc);
        return view->name_line_count_for_test();
    };

    CHECK(lines_for("Short") == 1);

    const int wrapped = lines_for("A room name long enough that it cannot fit on a single line "
                                  "of the preview column");
    CHECK(wrapped >= 2);
    CHECK(wrapped <= 3);

    std::string huge;
    for (int i = 0; i < 400; ++i)
    {
        huge += "w\xc3\xb6rd ";
    }
    CHECK(lines_for(huge) == 3);
}

TEST_CASE("RoomPreviewView: a room you are banned from cannot be joined", "[roompreview]")
{
    RoomPreviewView v;
    auto s = make_summary();
    s.membership = "ban";
    v.set_summary(s);
    CHECK_FALSE(v.join_button_enabled());
    v.set_state(RoomPreviewView::State::Joining);
    v.set_state(RoomPreviewView::State::Idle);
    CHECK_FALSE(v.join_button_enabled());
}
