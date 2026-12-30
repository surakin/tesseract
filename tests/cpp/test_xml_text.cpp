#include <catch2/catch_test_macros.hpp>

#include "platform/xml_text.h"

TEST_CASE("characters XML cannot carry are dropped from toast text", "[xml_text]")
{
    using tesseract::strip_invalid_xml_chars;
    CHECK(strip_invalid_xml_chars(L"a\x1b[0mb\x01") == L"a[0mb");
    CHECK(strip_invalid_xml_chars(L"one\ttwo\r\n<&>") == L"one\ttwo\r\n<&>");
}
