#include <catch2/catch_test_macros.hpp>

#include "platform/pointer_composite.h"

#include <cstdint>
#include <vector>

using tk::composite_pointer;
using tk::PointerShapeKind;

TEST_CASE("a colour pointer is alpha-blended and clipped to the picture", "[screen_capture]")
{
    std::vector<std::uint8_t> frame(2 * 2 * 4, 0);
    const std::vector<std::uint8_t> shape = {10, 20, 30, 255, 40, 50, 60, 255}; // 2x1
    composite_pointer(frame.data(), 2, 2, {PointerShapeKind::Color, 2, 1, 8, shape.data()}, 1, 1);
    CHECK(frame[3 * 4] == 10);
    CHECK(frame[3 * 4 + 2] == 30);
    CHECK(frame[0] == 0);
}

TEST_CASE("a monochrome pointer applies its AND and XOR masks", "[screen_capture]")
{
    std::vector<std::uint8_t> frame(2 * 4, 100);
    const std::vector<std::uint8_t> shape = {0x40, 0x80}; // AND 01, XOR 10
    composite_pointer(frame.data(), 2, 1, {PointerShapeKind::Monochrome, 2, 2, 1, shape.data()}, 0,
                      0);
    CHECK(frame[0] == 255); // AND 0, XOR 1: white
    CHECK(frame[4] == 100); // AND 1, XOR 0: unchanged
}
