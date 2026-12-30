#pragma once

#include "app/RoomPane.h"
#include "views/RoomView.h"

namespace tesseract
{

// Friend of RoomPane (see RoomPane.h): installs a RoomView and wires its
// send callbacks, and flips the pane into pop-out (owned-account) mode.
struct RoomPaneGalleryTestAccess
{
    static void attach(RoomPane& p, views::RoomView* rv, bool has_owner)
    {
        p.room_view_ = rv;
        p.has_owner_ = has_owner;
        p.wire_room_view_();
    }
};

} // namespace tesseract
