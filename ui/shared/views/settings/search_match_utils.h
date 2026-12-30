#pragma once

// Small case-insensitive string-matching helpers shared by LanguagePicker
// and TimezonePicker's match_rank_() implementations. Plain `inline`
// functions (not an anonymous namespace) since Unity builds can combine
// multiple .cpp files using these into one translation unit, where two
// identically-named anonymous-namespace definitions would collide.

#include <cctype>
#include "tk/text_util.h"

#include <string_view>

namespace tesseract::views
{

inline bool icontains(std::string_view hay, std::string_view needle)
{
    return tk::ci_contains(hay, needle);
}

inline bool istarts_with(std::string_view hay, std::string_view prefix)
{
    return tk::fold_utf8(hay).starts_with(tk::fold_utf8(prefix));
}

inline bool iequals(std::string_view a, std::string_view b)
{
    return tk::fold_utf8(a) == tk::fold_utf8(b);
}

} // namespace tesseract::views
