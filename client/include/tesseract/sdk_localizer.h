#pragma once

#include <string>
#include <string_view>

namespace tesseract
{

// The SDK reports errors as language-neutral codes (sdk/src/client/
// text_code.rs). The UI registers its translator here, and every message the
// client layer hands up goes through it; text that is not a code is unchanged.
using SdkTextLocalizer = std::string (*)(std::string_view);
void set_sdk_text_localizer(SdkTextLocalizer localizer);
std::string localize_sdk_message(std::string_view message);

} // namespace tesseract
