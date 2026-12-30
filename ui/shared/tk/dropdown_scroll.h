#pragma once

#include <algorithm>

namespace tk
{

// A long dropdown stops growing here and scrolls instead.
inline constexpr float kMaxDropdownH = 320.0f;

// Scroll position of a dropdown's row list (rows of one height).
struct DropdownScroll
{
    float offset = 0.0f;

    void clamp(float content_h, float view_h)
    {
        offset = std::clamp(offset, 0.0f, std::max(0.0f, content_h - view_h));
    }

    void reveal(int row, float row_h, float content_h, float view_h)
    {
        if (row < 0 || view_h <= 0.0f)
        {
            return;
        }
        const float top = row_h * static_cast<float>(row);
        offset = std::clamp(offset, top + row_h - view_h, std::max(top, top + row_h - view_h));
        clamp(content_h, view_h);
    }
};

} // namespace tk
