#pragma once

// Small, dependency-free text helpers shared across views/shell code.

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace tk
{

// Lower-cases one code point for matching: Latin, Greek, Cyrillic and Armenian,
// whose capitals sit at fixed offsets from the small letters.
inline char32_t fold_case(char32_t c)
{
    const auto in = [c](char32_t lo, char32_t hi)
    {
        return c >= lo && c <= hi;
    };
    if (in('A', 'Z') || (in(0xC0, 0xDE) && c != 0xD7) || (in(0x391, 0x3AB) && c != 0x3A2) ||
        in(0x410, 0x42F))
    {
        return c + 32;
    }
    if (in(0x400, 0x40F))
    {
        return c + 80;
    }
    if (in(0x531, 0x556))
    {
        return c + 48;
    }
    // Alternating capital/small pairs.
    if (in(0x100, 0x137) || in(0x14A, 0x177) || in(0x460, 0x481) || in(0x48A, 0x4BF) ||
        in(0x4D0, 0x52F) || in(0x1E00, 0x1E95) || in(0x1EA0, 0x1EFF))
    {
        return c | 1;
    }
    if (in(0x139, 0x148) || in(0x179, 0x17E) || in(0x4C1, 0x4CE))
    {
        return (c & 1) ? c + 1 : c;
    }
    return c;
}

// `s` as folded code points; a malformed byte stands for itself.
inline std::u32string fold_utf8(std::string_view s)
{
    std::u32string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();)
    {
        const auto lead = static_cast<unsigned char>(s[i]);
        std::size_t len = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        char32_t cp = len == 1 ? lead : lead & (0x7F >> len);
        for (std::size_t k = 1; k < len; ++k)
        {
            if (i + k >= s.size() || (static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
            {
                len = 1;
                cp = lead;
                break;
            }
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        }
        out.push_back(fold_case(cp));
        i += len;
    }
    return out;
}

// Case-insensitive substring test: true iff `needle` occurs in `haystack`
// ignoring case (empty needle matches).
inline bool ci_contains(std::string_view haystack, std::string_view needle)
{
    return needle.empty() || fold_utf8(haystack).find(fold_utf8(needle)) != std::u32string::npos;
}

// `text` cut to at most `max_bytes` on a character boundary, with an ellipsis
// appended when anything was cut.
inline std::string utf8_preview(std::string_view text, std::size_t max_bytes)
{
    if (text.size() <= max_bytes)
    {
        return std::string(text);
    }
    std::size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
    {
        --cut;
    }
    return std::string(text.substr(0, cut)) + "\xe2\x80\xa6";
}

} // namespace tk
