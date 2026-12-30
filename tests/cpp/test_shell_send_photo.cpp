#include "views/PopoutRoomWidget.h"

TEST_CASE("minimising a pop-out closes its camera", "[views][camera]")
{
    EncodingHost host;
    auto popout = tk::create_root_widget<tesseract::views::PopoutRoomWidget>(&host);
    const tk::KeyEvent escape{.key = tk::Key::Escape};

    popout->open_camera_overlay(
        []
        {
            return false;
        },
        {});
    popout->set_window_minimized(false);
    CHECK(popout->on_key_down(escape)); // still open: Escape closes it

    popout->open_camera_overlay(
        []
        {
            return false;
        },
        {});
    popout->set_window_minimized(true);
    CHECK_FALSE(popout->on_key_down(escape));
}

TEST_CASE("Escape closes a pop-out's room panels", "[views][popout]")
{
    EncodingHost host;
    auto popout = tk::create_root_widget<tesseract::views::PopoutRoomWidget>(&host);
    tesseract::RoomInfo room;
    room.id = "!r:x";
    popout->room_view()->set_room(room);
    auto* info = popout->room_view()->room_info_panel();
    info->open(room);
    REQUIRE(info->is_open());

    const tk::KeyEvent escape{.key = tk::Key::Escape};
    CHECK(popout->on_key_down(escape));
    CHECK_FALSE(info->is_open());
}

TEST_CASE("Export history is offered only where it can be done", "[views][popout]")
{
    EncodingHost host;
    auto view = tk::create_root_widget<tesseract::views::RoomView>(&host);
    auto* info = view->room_info_panel();
    CHECK_FALSE(info->export_available());
    view->set_export_history_provider([](std::string, std::string) {});
    CHECK(info->export_available());
}
