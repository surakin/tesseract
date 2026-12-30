#pragma once

#include <cstddef>
#include <cstdint>

namespace tk
{

// The three pointer shapes DXGI desktop duplication reports.
enum class PointerShapeKind
{
    Monochrome, // 1 bpp: an AND mask stacked on an XOR mask
    Color,      // BGRA with alpha
    MaskedColor // BGRA; alpha says replace (0) or XOR
};

struct PointerShape
{
    PointerShapeKind kind = PointerShapeKind::Color;
    int width = 0;
    int height = 0; // Monochrome: both masks, twice the pointer's height
    std::size_t pitch = 0;
    const std::uint8_t* data = nullptr;
};

// Draws the pointer onto a tightly packed BGRA picture at (x, y), clipped.
// A captured desktop image does not contain the pointer.
inline void composite_pointer(std::uint8_t* frame, int frame_w, int frame_h,
                              const PointerShape& shape, int x, int y)
{
    const bool mono = shape.kind == PointerShapeKind::Monochrome;
    const int rows = mono ? shape.height / 2 : shape.height;
    for (int row = 0; row < rows; ++row)
    {
        const int fy = y + row;
        if (fy < 0 || fy >= frame_h)
        {
            continue;
        }
        const std::uint8_t* src = shape.data + static_cast<std::size_t>(row) * shape.pitch;
        for (int col = 0; col < shape.width; ++col)
        {
            const int fx = x + col;
            if (fx < 0 || fx >= frame_w)
            {
                continue;
            }
            std::uint8_t* dst = frame + (static_cast<std::size_t>(fy) * frame_w + fx) * 4;
            if (mono)
            {
                const auto mask = static_cast<std::uint8_t>(0x80 >> (col % 8));
                const bool keep = (src[col / 8] & mask) != 0;
                const bool flip =
                    (src[static_cast<std::size_t>(rows) * shape.pitch + col / 8] & mask) != 0;
                for (int c = 0; c < 3; ++c)
                {
                    dst[c] = static_cast<std::uint8_t>((keep ? dst[c] : 0) ^ (flip ? 0xFF : 0));
                }
                continue;
            }
            const std::uint8_t* px = src + static_cast<std::size_t>(col) * 4;
            const int alpha = px[3];
            for (int c = 0; c < 3; ++c)
            {
                if (shape.kind == PointerShapeKind::MaskedColor)
                {
                    dst[c] = alpha ? static_cast<std::uint8_t>(dst[c] ^ px[c]) : px[c];
                }
                else
                {
                    dst[c] = static_cast<std::uint8_t>(
                        (px[c] * alpha + dst[c] * (255 - alpha) + 127) / 255);
                }
            }
        }
    }
}

} // namespace tk
