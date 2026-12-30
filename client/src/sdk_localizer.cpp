#include "tesseract/sdk_localizer.h"

#include <atomic>

namespace tesseract
{

namespace
{
std::atomic<SdkTextLocalizer> g_localizer{nullptr};
}

void set_sdk_text_localizer(SdkTextLocalizer localizer)
{
    g_localizer = localizer;
}

std::string localize_sdk_message(std::string_view message)
{
    const SdkTextLocalizer localizer = g_localizer;
    return localizer ? localizer(message) : std::string(message);
}

} // namespace tesseract
