#include <catch2/catch_test_macros.hpp>

#include "tesseract/settings.h"
#include "tesseract/types.h"
#include "tk/canvas.h"
#include "tk/theme.h"
#include "tk/widget.h"
#include "views/RoomListView.h"
#include "tk_test_surface.h"

#include <memory>
#include <string>
#include <vector>

using tesseract::RoomInfo;
using tesseract::views::RoomListView;

namespace
{

constexpr tk::Rect kContextMenuBounds{0, 0, 280, 400};

struct RoomListContextMenuStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(280, 400);

    void layout(tk::Widget& w, tk::Rect bounds = kContextMenuBounds) const
    {
        tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
        w.measure(lc, {bounds.w, bounds.h});
        w.arrange(lc, bounds);
    }
};

RoomInfo plain_room(const std::string& id, const std::string& name)
{
    RoomInfo r;
    r.id = id;
    r.name = name;
    return r;
}

RoomInfo space_room(const std::string& id, const std::string& name)
{
    RoomInfo r = plain_room(id, name);
    r.is_space = true;
    return r;
}

} // namespace

TEST_CASE("on_right_click: resolves the room under the click and opens the menu",
          "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;

    view.set_rooms({plain_room("$r0", "Room Zero")});
    st.layout(view);

    tk::Rect row = view.room_row_rect_for_test("$r0");
    REQUIRE_FALSE(row.empty());

    tk::Point click{row.x + 5.0f, row.y + row.h * 0.5f};
    CHECK(view.on_right_click(click));

    const auto& items = view.context_menu_items_for_test();
    REQUIRE(items.size() == 6);
    CHECK(items[0].label == "Open in tab");
    CHECK(items[1].label == "Open in window");
    CHECK(items[2].is_separator);
    CHECK(items[3].label == "Mark as read");
    CHECK(items[4].is_separator);
    CHECK(items[5].label == "Leave room");
    CHECK(items[5].destructive);
}

TEST_CASE("on_right_click: open-in-tab/window items disable when providers say already open",
          "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;

    view.set_rooms({plain_room("$r0", "Room Zero")});
    st.layout(view);

    view.set_room_open_in_tab_provider(
        [](const std::string& id)
        {
            return id == "$r0";
        });
    view.set_room_open_in_window_provider(
        [](const std::string&)
        {
            return false;
        });

    tk::Rect row = view.room_row_rect_for_test("$r0");
    REQUIRE_FALSE(row.empty());
    view.on_right_click({row.x + 5.0f, row.y + row.h * 0.5f});

    const auto& items = view.context_menu_items_for_test();
    REQUIRE(items.size() == 6);
    CHECK_FALSE(items[0].enabled); // already open in a tab
    CHECK(items[1].enabled);       // not open in a window
}

TEST_CASE("on_right_click: firing the open-in-tab item's callback requests that room",
          "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;

    view.set_rooms({plain_room("$r0", "Room Zero")});
    st.layout(view);

    std::string requested;
    view.on_open_in_tab_requested = [&](const std::string& id)
    {
        requested = id;
    };

    tk::Rect row = view.room_row_rect_for_test("$r0");
    REQUIRE_FALSE(row.empty());
    view.on_right_click({row.x + 5.0f, row.y + row.h * 0.5f});

    const auto& items = view.context_menu_items_for_test();
    REQUIRE(items.size() == 6);
    REQUIRE(items[0].on_selected);
    items[0].on_selected();
    CHECK(requested == "$r0");
}

TEST_CASE("on_right_click: a space row offers pin and leave, not the room items",
          "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;

    view.set_rooms({space_room("$s0", "My Space")});
    st.layout(view);

    tk::Rect row = view.room_row_rect_for_test("$s0");
    REQUIRE_FALSE(row.empty());
    REQUIRE(view.on_right_click({row.x + 5.0f, row.y + row.h * 0.5f}));

    const auto& items = view.context_menu_items_for_test();
    REQUIRE(items.size() == 3);
    CHECK(items[0].label == "Pin to sidebar");
    CHECK(items[1].is_separator);
    CHECK(items[2].label == "Leave space");
    CHECK(items[2].destructive);

    std::string pinned, left;
    view.on_pin_space_requested = [&](const std::string& id)
    {
        pinned = id;
    };
    view.on_leave_room_requested = [&](const std::string& id)
    {
        left = id;
    };
    items[0].on_selected();
    items[2].on_selected();
    CHECK(pinned == "$s0");
    CHECK(left == "$s0");
}

TEST_CASE("on_right_click: a section header row produces no menu", "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;

    // Two rooms in different sections so a collapsible header row is emitted
    // above the Rooms section.
    view.set_rooms({plain_room("$r0", "Room Zero"), space_room("$s0", "Space")});
    st.layout(view);

    // The header sits at the very top of the list, above the first room row.
    tk::Rect first_row = view.room_row_rect_for_test("$r0");
    REQUIRE_FALSE(first_row.empty());
    tk::Point header_click{first_row.x + 5.0f, first_row.y - 4.0f};
    CHECK_FALSE(view.on_right_click(header_click));
    CHECK(view.context_menu_items_for_test().empty());
}

TEST_CASE("on_right_click: clicking empty space below the last row produces no menu",
          "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;

    view.set_rooms({plain_room("$r0", "Room Zero")});
    st.layout(view);

    CHECK_FALSE(view.on_right_click({10.0f, kContextMenuBounds.h - 2.0f}));
    CHECK(view.context_menu_items_for_test().empty());
}

TEST_CASE("on_right_click: the pinned section header covers the room under it",
          "[roomlist][context-menu]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;
    std::vector<RoomInfo> rooms{space_room("$s0", "Space")};
    for (int i = 0; i < 40; ++i)
    {
        rooms.push_back(plain_room("$r" + std::to_string(i), "Room " + std::to_string(i)));
    }
    view.set_rooms(rooms);
    st.layout(view);
    view.scroll_to_offset(500.0f);
    st.layout(view);
    const auto shown = view.visible_room_ids();
    REQUIRE_FALSE(shown.empty());
    REQUIRE(shown.front() != "$r0"); // the header is pinned, rows run under it
    // Just under the search bar, inside the pinned header band.
    CHECK_FALSE(view.on_right_click({10.0f, 50.0f}));
}

TEST_CASE("restoring collapsed sections keeps the same room selected", "[roomlist]")
{
    tesseract::Settings::instance().group_inactive_rooms = false;
    RoomListContextMenuStage st;
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;
    auto fav = plain_room("$fav", "Favourite");
    fav.is_favorite = true;
    view.set_rooms({fav, plain_room("$a", "A"), plain_room("$b", "B")});
    st.layout(view);
    view.set_selected_room("$a");
    view.set_section_collapsed(RoomListView::kSecFavorites, true);
    CHECK(view.selected_room_id() == "$a");
}

TEST_CASE("icon-only mode drops the search filter it cannot show", "[roomlist]")
{
    auto view_owner = tk::create_root_widget<RoomListView>(nullptr);
    RoomListView& view = *view_owner;
    view.set_search_text("zero");
    view.set_icon_only(true);
    CHECK(view.search_text().empty());
}
