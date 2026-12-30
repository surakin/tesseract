#include <catch2/catch_test_macros.hpp>

#include "views/MentionEngine.h"

using tesseract::RoomMember;
using tesseract::views::MentionEngine;

namespace
{
std::vector<RoomMember> sample_members()
{
    return {
        {"@alice:example.org", "Alice", ""},
        {"@bob:example.org", "Bob Smith", ""},
        {"@carol:example.org", "Carol", ""},
        {"@al:example.org", "", ""}, // no display name -> localpart
    };
}
} // namespace

// --- find_prefix --------------------------------------------------------

TEST_CASE("mention engine: finds @prefix at end of text", "[mention][engine]")
{
    MentionEngine e;
    std::string t = "hey @al";
    auto m = e.find_prefix(t, static_cast<int>(t.size()));
    REQUIRE(m.has_value());
    CHECK(m->start == 4);
    CHECK(m->end == 7);
    CHECK(m->prefix == "al");
}

TEST_CASE("mention engine: bare @ matches with empty prefix", "[mention][engine]")
{
    MentionEngine e;
    auto m = e.find_prefix("@", 1);
    REQUIRE(m.has_value());
    CHECK(m->start == 0);
    CHECK(m->prefix.empty());

    auto m2 = e.find_prefix("hi @", 4);
    REQUIRE(m2.has_value());
    CHECK(m2->start == 3);
}

TEST_CASE("mention engine: email addresses do not trigger", "[mention][engine]")
{
    MentionEngine e;
    CHECK_FALSE(e.find_prefix("mail foo@bar", 12).has_value());
    CHECK_FALSE(e.find_prefix("foo@bar", 7).has_value());
}

TEST_CASE("mention engine: cursor outside a mention returns nullopt", "[mention][engine]")
{
    MentionEngine e;
    CHECK_FALSE(e.find_prefix("just text", 4).has_value());
    CHECK_FALSE(e.find_prefix("@alice here", 11).has_value()); // after a space
}

// --- lookup -------------------------------------------------------------

TEST_CASE("mention engine: lookup filters by display name and localpart", "[mention][engine]")
{
    MentionEngine e;
    auto r = e.lookup("al", sample_members(), 8, /*include_room=*/false);
    // Alice (name "Alice") and @al (localpart "al") match; Bob/Carol do not.
    bool has_alice = false, has_al = false, has_bob = false;
    for (const auto& c : r)
    {
        if (c.user_id == "@alice:example.org")
        {
            has_alice = true;
        }
        if (c.user_id == "@al:example.org")
        {
            has_al = true;
        }
        if (c.user_id == "@bob:example.org")
        {
            has_bob = true;
        }
    }
    CHECK(has_alice);
    CHECK(has_al);
    CHECK_FALSE(has_bob);
}

TEST_CASE("mention engine: empty prefix lists all members", "[mention][engine]")
{
    MentionEngine e;
    auto r = e.lookup("", sample_members(), 8, /*include_room=*/false);
    CHECK(r.size() == 4);
}

TEST_CASE("mention engine: @room is first when included", "[mention][engine]")
{
    MentionEngine e;
    auto r = e.lookup("", sample_members(), 8, /*include_room=*/true);
    REQUIRE_FALSE(r.empty());
    CHECK(r.front().is_room);
    CHECK(r.front().display_name == "@room");
}

TEST_CASE("mention engine: @room appears when prefix matches 'room'", "[mention][engine]")
{
    MentionEngine e;
    auto with = e.lookup("ro", sample_members(), 8, true);
    bool has_room = false;
    for (const auto& c : with)
    {
        if (c.is_room)
        {
            has_room = true;
        }
    }
    CHECK(has_room);

    auto without = e.lookup("xyz", sample_members(), 8, true);
    for (const auto& c : without)
    {
        CHECK_FALSE(c.is_room);
    }
}

TEST_CASE("mention engine: starts-with ranks above substring", "[mention][engine]")
{
    MentionEngine e;
    std::vector<RoomMember> members = {
        {"@x:e.org", "Pascal", ""}, // contains "cal" as substring
        {"@y:e.org", "Calvin", ""}, // starts with "cal"
    };
    auto r = e.lookup("cal", members, 8, false);
    REQUIRE(r.size() == 2);
    CHECK(r.front().display_name == "Calvin");
}

TEST_CASE("mention engine: empty display name falls back to user id", "[mention][engine]")
{
    MentionEngine e;
    auto r = e.lookup("al", sample_members(), 8, false);
    for (const auto& c : r)
    {
        if (c.user_id == "@al:example.org")
        {
            CHECK(c.display_name == "@al:example.org");
        }
    }
}

TEST_CASE("mention engine: max_results is honoured", "[mention][engine]")
{
    MentionEngine e;
    auto r = e.lookup("", sample_members(), 2, false);
    CHECK(r.size() == 2);
}

TEST_CASE("mention engine: a name in another script keeps the @ token going", "[mention][engine]")
{
    // "Иван" is UTF-8 bytes D0 98 D0 B2 D0 B0 D0 BD.
    const std::string ivan = "\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD";
    MentionEngine e;
    const std::string text = "hey @" + ivan;
    auto m = e.find_prefix(text, static_cast<int>(text.size()));
    REQUIRE(m.has_value());
    CHECK(m->prefix == ivan);

    const std::vector<RoomMember> members = {
        {"@ivan:example.org", ivan + " Petrov", ""},
        {"@bob:example.org", "Bob", ""},
    };
    auto r = e.lookup(ivan, members, 8, /*include_room=*/false);
    REQUIRE(r.size() == 1);
    CHECK(r[0].user_id == "@ivan:example.org");
}

TEST_CASE("mention engine: @room only for a prefix of \"room\", after matching names",
          "[mention][engine]")
{
    MentionEngine e;
    std::vector<RoomMember> members = {
        {"@marco:e.org", "Marco", ""},
        {"@rosa:e.org", "Rosa", ""},
    };
    for (const auto& c : e.lookup("om", members, 8, true))
    {
        CHECK_FALSE(c.is_room);
    }
    auto m = e.lookup("m", members, 8, true);
    REQUIRE_FALSE(m.empty());
    CHECK(m.front().display_name == "Marco");
    for (const auto& c : m)
    {
        CHECK_FALSE(c.is_room);
    }
    auto r = e.lookup("R", members, 8, true);
    REQUIRE(r.size() >= 2);
    CHECK(r[0].display_name == "Rosa");
    CHECK(r[1].is_room);
    CHECK(e.lookup("", members, 8, true).front().is_room);
}

TEST_CASE("mention engine: non-ASCII names match whatever their case", "[mention][engine]")
{
    std::vector<tesseract::RoomMember> members(2);
    members[0].user_id = "@a:example.org";
    members[0].display_name = "\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD"; // Иван
    members[1].user_id = "@b:example.org";
    members[1].display_name = "\xC3\x84rger"; // Ärger

    const auto cyrillic = MentionEngine::lookup("\xD0\xB8\xD0\xB2", members, 8, false); // ив
    REQUIRE(cyrillic.size() == 1);
    CHECK(cyrillic[0].user_id == "@a:example.org");
    const auto umlaut = MentionEngine::lookup("\xC3\xA4r", members, 8, false); // är
    REQUIRE(umlaut.size() == 1);
    CHECK(umlaut[0].user_id == "@b:example.org");
}
