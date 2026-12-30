#include "views/sdk_text.h"

#include <catch2/catch_test_macros.hpp>

using tesseract::views::sdk_text::localize;

TEST_CASE("sdk_text passes ordinary text through unchanged", "[sdk_text]")
{
    CHECK(localize("").empty());
    CHECK(localize("hello") == "hello");
    CHECK(localize("(image)") == "(image)"); // a preview cached before codes existed
}

TEST_CASE("sdk_text decodes preview, decryption and pin codes", "[sdk_text]")
{
    CHECK(localize("\x01image") == "(image)");
    CHECK(localize("\x01poll") == "(poll)");
    CHECK(localize("\x01poll\x01Lunch?") == "(poll) Lunch?");
    CHECK(localize("\x01utd_unknown") == "🔒 Unable to decrypt");
    CHECK(localize("\x01pin_added") == "pinned a message");
    CHECK(localize("\x01pin_added_n\x01"
                   "3") == "pinned 3 messages");
    CHECK(localize("\x01pin_removed_n\x01"
                   "2") == "unpinned 2 messages");
}

TEST_CASE("sdk_text shows an unknown code by its name", "[sdk_text]")
{
    CHECK(localize("\x01"
                   "from_the_future") == "from_the_future");
}

TEST_CASE("SDK error codes become sentences", "[sdk_text]")
{
    using tesseract::views::sdk_text::localize;
    CHECK(localize("\x01room_not_found") == "Room not found");
    CHECK(localize("\x01network_error\x01timed out") == "Network error: timed out");
    CHECK(localize("\x01qr_failed\x01internal detail") == "Signing in the other device failed");
    CHECK(localize("plain server text") == "plain server text");
}

TEST_CASE("a switched-off personal sticker pack is reported in words", "[sdk_text]")
{
    const std::string text = tesseract::views::sdk_text::localize("\x01"
                                                                  "personal_pack_disabled");
    CHECK(text.find("sticker pack is turned off") != std::string::npos);
}
