#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace tk
{

// The linear part of a video track's display transform, limited to quarter
// turns and mirrors: a source pixel (x, y), y down, is shown at
// (a*x + c*y, b*x + d*y), shifted back into the frame.
struct QuarterTransform
{
    int a = 1;
    int b = 0;
    int c = 0;
    int d = 1;

    bool identity() const
    {
        return a == 1 && b == 0 && c == 0 && d == 1;
    }
};

inline std::pair<int, int> oriented_size(int w, int h, const QuarterTransform& t)
{
    return t.a == 0 ? std::pair{h, w} : std::pair{w, h};
}

// Copies a w x h image of 4-byte pixels into `dst` as it should be displayed;
// `dst` holds oriented_size() pixels.
inline void orient_pixels(const std::uint8_t* src, int w, int h, std::size_t src_stride,
                          const QuarterTransform& t, std::uint8_t* dst, std::size_t dst_stride)
{
    const auto size = oriented_size(w, h, t);
    const int shift_x = (t.a < 0 || t.c < 0) ? size.first - 1 : 0;
    const int shift_y = (t.b < 0 || t.d < 0) ? size.second - 1 : 0;
    for (int y = 0; y < h; ++y)
    {
        const std::uint8_t* row = src + static_cast<std::size_t>(y) * src_stride;
        for (int x = 0; x < w; ++x)
        {
            const int dx = t.a * x + t.c * y + shift_x;
            const int dy = t.b * x + t.d * y + shift_y;
            std::memcpy(dst + static_cast<std::size_t>(dy) * dst_stride +
                            static_cast<std::size_t>(dx) * 4,
                        row + static_cast<std::size_t>(x) * 4, 4);
        }
    }
}

} // namespace tk
