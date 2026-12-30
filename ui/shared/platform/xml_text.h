#pragma once
#include <string>

namespace tesseract
{

// Drop the characters XML 1.0 does not allow at all, even escaped. One of
// them makes a whole document fail to load.
inline std::wstring strip_invalid_xml_chars(const std::wstring& s)
{
    std::wstring out;
    out.reserve(s.size());
    for (const wchar_t c : s)
    {
        const bool control =
            static_cast<unsigned>(c) < 0x20 && c != L'\t' && c != L'\n' && c != L'\r';
        if (!control && static_cast<unsigned>(c) != 0xFFFE && static_cast<unsigned>(c) != 0xFFFF)
        {
            out += c;
        }
    }
    return out;
}

} // namespace tesseract
