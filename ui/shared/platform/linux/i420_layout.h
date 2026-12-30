#pragma once

#include <cstddef>

namespace tk
{

// GStreamer's default plane layout for I420: rows are padded to 4 bytes, so
// the stride is not the width.
struct I420Layout
{
    std::size_t stride_y, stride_uv, offset_u, offset_v;
};

inline I420Layout i420_default_layout(std::size_t width, std::size_t height)
{
    const auto round_up = [](std::size_t v, std::size_t to)
    {
        return (v + to - 1) / to * to;
    };
    const std::size_t stride_y = round_up(width, 4);
    const std::size_t stride_uv = round_up(round_up(width, 2) / 2, 4);
    const std::size_t rows = round_up(height, 2);
    const std::size_t offset_u = stride_y * rows;
    return {stride_y, stride_uv, offset_u, offset_u + stride_uv * (rows / 2)};
}

} // namespace tk
