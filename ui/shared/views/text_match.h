#pragma once
#include "tk/text_util.h"

#include <string_view>

namespace tesseract::views
{

/// Case-insensitive substring test. An empty needle always matches.
inline bool contains_ci(std::string_view haystack, std::string_view needle)
{
    return tk::ci_contains(haystack, needle);
}

} // namespace tesseract::views
