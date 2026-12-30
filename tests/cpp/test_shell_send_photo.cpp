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
