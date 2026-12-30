#include <catch2/catch_test_macros.hpp>

#include "tk/pixel_orientation.h"

#include <array>
#include <cstdint>

using tk::orient_pixels;
using tk::QuarterTransform;

namespace
{
// A B
// C D
constexpr std::array<std::uint32_t, 4> kSource{'A', 'B', 'C', 'D'};

std::array<std::uint32_t, 4> oriented(const QuarterTransform& t)
{
    std::array<std::uint32_t, 4> out{};
    orient_pixels(reinterpret_cast<const std::uint8_t*>(kSource.data()), 2, 2, 8, t,
                  reinterpret_cast<std::uint8_t*>(out.data()), 8);
    return out;
}
} // namespace

TEST_CASE("a portrait video's transform turns the picture clockwise", "[tk][orientation]")
{
    CHECK(oriented({0, 1, -1, 0}) == std::array<std::uint32_t, 4>{'C', 'A', 'D', 'B'});
}

TEST_CASE("half and anticlockwise turns", "[tk][orientation]")
{
    CHECK(oriented({-1, 0, 0, -1}) == std::array<std::uint32_t, 4>{'D', 'C', 'B', 'A'});
    CHECK(oriented({0, -1, 1, 0}) == std::array<std::uint32_t, 4>{'B', 'D', 'A', 'C'});
}

TEST_CASE("a quarter turn swaps the dimensions", "[tk][orientation]")
{
    CHECK(tk::oriented_size(1920, 1080, {0, 1, -1, 0}) == std::pair{1080, 1920});
    CHECK(tk::oriented_size(1920, 1080, {}) == std::pair{1920, 1080});
}
