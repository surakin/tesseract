#pragma once

namespace tesseract::views
{

// The user's mic/camera choice, shared by the call lobby and the call overlay
// so it carries from one to the other. In memory only: a restart resets it.
struct CallDeviceState
{
    bool mic_on = true;
    bool camera_on = true;
};

} // namespace tesseract::views
