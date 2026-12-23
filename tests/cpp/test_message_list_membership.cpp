#include <catch2/catch_test_macros.hpp>

#include "tk/access_tree.h"
#include "tk/canvas.h"
#include "tk/theme.h"
#include "tk/widget.h"
#include "tk_test_surface.h"
#include "views/MessageListView.h"
#include "views/MembershipGroupExpander.h"
#include "views/StateEventPhrases.h"
#include "tesseract/types.h"

#include <tesseract/settings.h>

#include <algorithm>
#include <cstdint>
#include <utility>

using tesseract::MembershipAction;
using tesseract::Settings;
using tesseract::views::is_membership_group_member;
using tesseract::views::is_membership_group_start;
using tesseract::views::is_moderation_action;
using tesseract::views::MembershipGroupExpander;
using tesseract::views::membership_avatar_hit;
using tesseract::views::membership_group_actions;
using tesseract::views::membership_group_end;
using tesseract::views::membership_group_expandable;
using tesseract::views::membership_group_start_of;
using tesseract::views::MessageListView;
using tesseract::views::MessageRowData;
using tesseract::views::make_row_data;
using tesseract::views::with_membership_reason;

namespace
{

MessageRowData membership_row(const std::string& event_id, MembershipAction action)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::Membership;
    r.event_id = event_id;
    r.membership_action = action;
    return r;
}

MessageRowData text_row(const std::string& event_id)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::Text;
    r.event_id = event_id;
    return r;
}

MessageRowData acl_row(const std::string& event_id, const std::string& sender)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::StateEvent;
    r.state_type = "m.room.server_acl";
    r.event_id = event_id;
    r.sender = sender;
    return r;
}

MessageRowData state_type_row(const std::string& event_id, const std::string& state_type)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::StateEvent;
    r.state_type = state_type;
    r.event_id = event_id;
    r.sender = "@a:x";
    return r;
}

MessageRowData name_row(const std::string& event_id)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::RoomName;
    r.event_id = event_id;
    r.sender = "@a:x";
    r.room_name_new = "Lounge";
    return r;
}

MessageRowData topic_row(const std::string& event_id)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::RoomTopic;
    r.event_id = event_id;
    r.sender = "@a:x";
    r.body = "Welcome";
    return r;
}

MessageRowData day_separator_row()
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::DaySeparator;
    return r;
}

std::vector<std::uint32_t> render_system_row(Settings::MessageLayout layout,
                                             MessageRowData::Kind kind, bool repeated = false)
{
    Settings::instance().message_layout = layout;
    auto surface = TestSurface::create(320, 64);
    if (!surface)
    {
        return {};
    }

    MessageRowData row;
    if (kind == MessageRowData::Kind::Membership)
    {
        row = membership_row("$system", MembershipAction::Left);
        row.membership_target_name = "Alice";
        row.membership_target_user_id = "@alice:example.org";
    }
    else
    {
        row.kind = kind;
        row.sender_name = "Alice";
        row.body = "left the room";
        row.room_name_new = "New room name";
        row.room_name_old = "Old room name";
        row.replacement_room_id = "!new:example.org";
    }

    std::vector<MessageRowData> rows{row};
    if (kind == MessageRowData::Kind::Membership && repeated)
    {
        row.event_id = "$system-2";
        rows.push_back(row);
    }

    MessageListView view;
    view.set_messages(std::move(rows), true);
    surface->canvas().clear(tk::Color::rgb(0xffffff));
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    view.measure(lc, {320.0f, 64.0f});
    view.arrange(lc, {0.0f, 0.0f, 320.0f, 64.0f});
    tk::PaintCtx pc{surface->canvas(), surface->factory(), tk::Theme::light()};
    view.paint(pc);

    std::vector<std::uint32_t> pixels;
    pixels.reserve(320 * 64);
    for (int y = 0; y < 64; ++y)
    {
        for (int x = 0; x < 320; ++x)
        {
            const tk::Color c = surface->read_pixel(x, y);
            pixels.push_back((static_cast<std::uint32_t>(c.r) << 24) |
                             (static_cast<std::uint32_t>(c.g) << 16) |
                             (static_cast<std::uint32_t>(c.b) << 8) | c.a);
        }
    }
    return pixels;
}

} // namespace

TEST_CASE("consecutive same-action membership rows form one group", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {
        membership_row("$a", MembershipAction::Joined),
        membership_row("$b", MembershipAction::Joined),
        membership_row("$c", MembershipAction::Joined),
    };
    CHECK(is_membership_group_start(msgs, 0));
    CHECK_FALSE(is_membership_group_start(msgs, 1));
    CHECK_FALSE(is_membership_group_start(msgs, 2));
    CHECK(membership_group_end(msgs, 0) == 3);
    CHECK(membership_group_start_of(msgs, 2) == 0);
}

TEST_CASE("mixed membership actions stay in one group", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {
        membership_row("$a", MembershipAction::Joined),
        membership_row("$b", MembershipAction::Joined),
        membership_row("$c", MembershipAction::Left),
        membership_row("$d", MembershipAction::Joined),
    };
    CHECK(is_membership_group_start(msgs, 0));
    CHECK_FALSE(is_membership_group_start(msgs, 1));
    CHECK_FALSE(is_membership_group_start(msgs, 2));
    CHECK_FALSE(is_membership_group_start(msgs, 3));
    CHECK(membership_group_end(msgs, 0) == 4);
    CHECK(membership_group_start_of(msgs, 3) == 0);
}

TEST_CASE("membership_group_actions lists actions in first-appearance order",
          "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {
        membership_row("$a", MembershipAction::Joined),
        membership_row("$b", MembershipAction::Left),
        membership_row("$c", MembershipAction::Joined),
        membership_row("$d", MembershipAction::Invited),
    };
    const auto runs = membership_group_actions(msgs, 0, 4);
    REQUIRE(runs.size() == 3);
    CHECK(runs[0].action == MembershipAction::Joined);
    CHECK(runs[0].rows == std::vector<std::size_t>{0, 2});
    CHECK(runs[1].action == MembershipAction::Left);
    CHECK(runs[1].rows == std::vector<std::size_t>{1});
    CHECK(runs[2].action == MembershipAction::Invited);
    CHECK(runs[2].rows == std::vector<std::size_t>{3});
}

TEST_CASE("a group is expandable only when an action repeats", "[message_list][membership]")
{
    std::vector<MessageRowData> distinct = {
        membership_row("$a", MembershipAction::Joined),
        membership_row("$b", MembershipAction::Left),
        membership_row("$c", MembershipAction::Invited),
    };
    CHECK_FALSE(membership_group_expandable(distinct, 0));

    std::vector<MessageRowData> repeated = {
        membership_row("$a", MembershipAction::Joined),
        membership_row("$b", MembershipAction::Left),
        membership_row("$c", MembershipAction::Joined),
    };
    CHECK(membership_group_expandable(repeated, 0));

    std::vector<MessageRowData> single = {
        membership_row("$a", MembershipAction::Joined),
    };
    CHECK_FALSE(membership_group_expandable(single, 0));
}

TEST_CASE("a non-membership row breaks a group", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {
        membership_row("$a", MembershipAction::Joined),
        text_row("$msg"),
        membership_row("$b", MembershipAction::Joined),
    };
    CHECK(is_membership_group_start(msgs, 0));
    CHECK(membership_group_end(msgs, 0) == 1); // {a} only — text row breaks it
    CHECK(is_membership_group_start(msgs, 2)); // $b starts its own new group
}

TEST_CASE("a day separator breaks a group even with the same action", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {
        membership_row("$a", MembershipAction::Joined),
        day_separator_row(),
        membership_row("$b", MembershipAction::Joined),
    };
    CHECK(is_membership_group_start(msgs, 0));
    CHECK(membership_group_end(msgs, 0) == 1);
    CHECK(is_membership_group_start(msgs, 2));
}

TEST_CASE("MembershipGroupExpander toggles independently per group key",
          "[message_list][membership]")
{
    MembershipGroupExpander e;
    CHECK_FALSE(e.is_expanded("$a"));
    e.toggle("$a");
    CHECK(e.is_expanded("$a"));
    CHECK_FALSE(e.is_expanded("$b"));
    e.toggle("$b");
    CHECK(e.is_expanded("$a"));
    CHECK(e.is_expanded("$b"));
    e.toggle("$a");
    CHECK_FALSE(e.is_expanded("$a"));
    CHECK(e.is_expanded("$b"));
    e.clear();
    CHECK_FALSE(e.is_expanded("$b"));
}

TEST_CASE("MembershipStateEvent produces Kind::Membership row with correct fields",
          "[message_list][membership]")
{
    tesseract::MembershipStateEvent ev;
    ev.event_id = "$mem:server";
    ev.sender = "@admin:server";
    ev.sender_name = "Admin";
    ev.timestamp = 1700000042000ULL;
    ev.action = MembershipAction::Kicked;
    ev.target_user_id = "@bob:server";
    ev.target_display_name = "Bob";
    ev.target_avatar_url = "mxc://server/bob";
    ev.reason = "spamming";

    MessageRowData row = make_row_data(ev, /*my_user_id=*/"@me:server");

    REQUIRE(row.kind == MessageRowData::Kind::Membership);
    CHECK(row.event_id == "$mem:server");
    CHECK(row.sender_name == "Admin");
    CHECK(row.timestamp_ms == 1700000042000ULL);
    CHECK(row.membership_action == MembershipAction::Kicked);
    CHECK(row.membership_target_user_id == "@bob:server");
    CHECK(row.membership_target_name == "Bob");
    CHECK(row.membership_target_avatar_url == "mxc://server/bob");
    CHECK(row.membership_reason == "spamming");
    // Gendered narration (MSC4247): defaults to the neutral pronoun,
    // unresolved, until MessageListView::update_member_pronoun() resolves it
    // — Rust never populates this field (see timeline_convert.rs), it's
    // filled in lazily on the C++ side only for the narrow set of actions
    // that actually use a pronoun.
    CHECK(row.target_pronoun == "their");
    CHECK_FALSE(row.pronoun_resolved);
}

TEST_CASE("MessageRowData pronoun fields default to unresolved/neutral",
          "[message_list][membership][pronoun]")
{
    MessageRowData row;
    CHECK(row.target_pronoun == "their");
    CHECK_FALSE(row.pronoun_resolved);
}

TEST_CASE("with_membership_reason appends the reason to removal phrases only",
          "[message_list][membership]")
{
    auto row = membership_row("$e", MembershipAction::Kicked);
    CHECK(with_membership_reason("Bob was removed", row) == "Bob was removed");

    row.membership_reason = "spamming";
    CHECK(with_membership_reason("Bob was removed", row) == "Bob was removed. Reason: spamming");
    row.membership_action = MembershipAction::Banned;
    CHECK(with_membership_reason("Bob was banned", row) == "Bob was banned. Reason: spamming");
    row.membership_action = MembershipAction::KickedAndBanned;
    CHECK(with_membership_reason("x", row) == "x. Reason: spamming");

    // Other transitions keep their phrase even when the event carries a reason.
    row.membership_action = MembershipAction::Left;
    CHECK(with_membership_reason("Bob left the room", row) == "Bob left the room");
}

TEST_CASE("make_row_data keeps a sender status only when its emoji is pure emoji",
          "[message_list][status]")
{
    auto row_for = [](const std::string& emoji)
    {
        tesseract::Event ev;
        ev.event_id = "$a";
        ev.sender = "@alice:server";
        ev.sender_name = "Alice";
        ev.body = "hi";
        ev.sender_status_emoji = emoji;
        ev.sender_status_text = "On holiday";
        return make_row_data(ev, "@me:server");
    };

    for (const char* ok : {"🌴", "👩‍💻", "🇫🇷", "❤️"})
    {
        const auto r = row_for(ok);
        CHECK(r.sender_status_emoji == ok);
        CHECK(r.sender_status_text == "On holiday");
    }
    // MSC4426 limits the emoji to 32 bytes: 8 x 4-byte emoji fit, 9 don't.
    const std::string at_limit = "🌴🌴🌴🌴🌴🌴🌴🌴";
    const std::string too_long = at_limit + "🌴";
    CHECK(row_for(at_limit).sender_status_emoji == at_limit);
    CHECK(row_for(too_long).sender_status_emoji.empty());
    CHECK(row_for(too_long).sender_status_text.empty());

    for (const char* bad : {"(admin)", "✔ mod", "🌴a", "", "1"})
    {
        const auto r = row_for(bad);
        CHECK(r.sender_status_emoji.empty());
        CHECK(r.sender_status_text.empty());
    }
}

TEST_CASE("update_member_profile patches only that sender's rows", "[message_list][membership]")
{
    using tesseract::views::MessageListView;
    MessageListView view;
    auto text = [](const std::string& id, const std::string& sender, const std::string& name,
                   const std::string& avatar)
    {
        MessageRowData r = text_row(id);
        r.sender = sender;
        r.sender_name = name;
        r.sender_avatar_url = avatar;
        return r;
    };
    view.set_messages({text("$1", "@me:x", "Me", "mxc://x/old"),
                       text("$2", "@bob:x", "Bob", "mxc://x/bob"),
                       text("$3", "@me:x", "Me", "mxc://x/old")});

    // Avatar only: name untouched, other senders untouched.
    view.update_member_profile("@me:x", std::nullopt, std::string("mxc://x/new"));
    CHECK(view.messages()[0].sender_avatar_url == "mxc://x/new");
    CHECK(view.messages()[2].sender_avatar_url == "mxc://x/new");
    CHECK(view.messages()[0].sender_name == "Me");
    CHECK(view.messages()[1].sender_avatar_url == "mxc://x/bob");

    // Name only.
    view.update_member_profile("@me:x", std::string("Me!"), std::nullopt);
    CHECK(view.messages()[0].sender_name == "Me!");
    CHECK(view.messages()[0].sender_avatar_url == "mxc://x/new");
    CHECK(view.messages()[1].sender_name == "Bob");

    // Removed avatar = empty url.
    view.update_member_profile("@me:x", std::nullopt, std::string());
    CHECK(view.messages()[2].sender_avatar_url.empty());

    // Unknown sender: no-op.
    view.update_member_profile("@nobody:x", std::string("X"), std::string("mxc://x/x"));
    CHECK(view.messages()[1].sender_name == "Bob");
}

TEST_CASE("membership_run_phrase counts each person once", "[message_list][membership]")
{
    using tesseract::views::MembershipActionRun;
    using tesseract::views::membership_run_phrase;

    auto row = [](const std::string& id, const std::string& user, const std::string& name)
    {
        MessageRowData r = membership_row(id, MembershipAction::AvatarChanged);
        r.membership_target_user_id = user;
        r.membership_target_name = name;
        return r;
    };

    SECTION("one person twice reads as one person")
    {
        std::vector<MessageRowData> msgs = {row("$1", "@john:x", "John"),
                                            row("$2", "@john:x", "John")};
        MembershipActionRun run{MembershipAction::AvatarChanged, {0, 1}};
        CHECK(membership_run_phrase(msgs, run) == "John updated their avatar");
    }
    SECTION("two people, one of them twice")
    {
        std::vector<MessageRowData> msgs = {
            row("$1", "@john:x", "John"), row("$2", "@bob:x", "Bob"), row("$3", "@john:x", "John")};
        MembershipActionRun run{MembershipAction::AvatarChanged, {0, 1, 2}};
        CHECK(membership_run_phrase(msgs, run) == "John and Bob updated their avatars");
    }
    SECTION("three distinct people keep first-appearance order")
    {
        std::vector<MessageRowData> msgs = {row("$1", "@a:x", "Ann"), row("$2", "@b:x", "Bob"),
                                            row("$3", "@c:x", "Cy"), row("$4", "@a:x", "Ann")};
        MembershipActionRun run{MembershipAction::AvatarChanged, {0, 1, 2, 3}};
        CHECK(membership_run_phrase(msgs, run) == "Ann, Bob and 1 other updated their avatars");
    }
    SECTION("a single row keeps its reason")
    {
        MessageRowData k = membership_row("$k", MembershipAction::Kicked);
        k.membership_target_user_id = "@bob:x";
        k.membership_target_name = "Bob";
        k.membership_reason = "spam";
        std::vector<MessageRowData> msgs = {k};
        MembershipActionRun run{MembershipAction::Kicked, {0}};
        CHECK(membership_run_phrase(msgs, run).find("Reason: spam") != std::string::npos);
    }
}

TEST_CASE("membership_avatar_hit tests the single-line target avatar", "[message_list][membership]")
{
    // Avatar centre: x = row.x + 12 (pad) + 9, y = row.y + 12 (half line).
    const tk::Rect rect{10.0f, 100.0f, 400.0f, 24.0f};
    const float cx = 10.0f + 12.0f + 9.0f;
    const float cy = 100.0f + 12.0f;

    CHECK(membership_avatar_hit(rect, {cx, cy}));
    CHECK(membership_avatar_hit(rect, {cx + 8.0f, cy}));
    CHECK_FALSE(membership_avatar_hit(rect, {cx + 12.0f, cy}));
    CHECK_FALSE(membership_avatar_hit(rect, {cx, cy + 30.0f}));
    CHECK_FALSE(membership_avatar_hit(rect, {cx + 150.0f, cy}));
}

TEST_CASE("update_member_profile leaves a per-message profile alone", "[message_list][profile]")
{
    using tesseract::views::MessageListView;
    MessageListView view;
    MessageRowData r = text_row("$1");
    r.sender = "@me:x";
    r.sender_name = "Me";
    r.sender_avatar_url = "mxc://x/old";
    r.profile_id = "cat-id";
    r.profile_name = "cat";
    r.profile_avatar_set = true;
    r.profile_avatar_key = "mxc://x/cat";
    view.set_messages({r});

    view.update_member_profile("@me:x", std::string("Me!"), std::string("mxc://x/new"));
    const auto& m = view.messages()[0];
    CHECK(m.sender_name == "Me!");
    CHECK(m.sender_avatar_url == "mxc://x/new");
    CHECK(m.profile_id == "cat-id");
    CHECK(m.profile_name == "cat");
    CHECK(m.profile_avatar_set);
    CHECK(m.profile_avatar_key == "mxc://x/cat");
    CHECK(m.display_name() == "cat");
    CHECK(m.display_avatar_key() == "mxc://x/cat");
    CHECK(m.member_label() == "Me!");
}

TEST_CASE("make_row_data carries whether the reply's original was deleted", "[message_list][reply]")
{
    tesseract::Event ev;
    ev.event_id = "$a";
    ev.sender = "@alice:server";
    ev.body = "hi";
    ev.in_reply_to_id = "$gone";
    CHECK_FALSE(make_row_data(ev, "@me:server").in_reply_to_deleted);
    ev.in_reply_to_deleted = true;
    CHECK(make_row_data(ev, "@me:server").in_reply_to_deleted);
}

TEST_CASE("make_row_data picks the per-message profile avatar key", "[message_list][profile]")
{
    auto row_for = [](bool set, const std::string& url, const std::string& enc)
    {
        tesseract::Event ev;
        ev.event_id = "$a";
        ev.sender = "@alice:server";
        ev.sender_name = "Alice";
        ev.sender_avatar_url = "mxc://x/alice";
        ev.body = "hi";
        ev.profile_id = "cat-id";
        ev.profile_name = "cat";
        ev.profile_avatar_set = set;
        ev.profile_avatar_url = url;
        ev.profile_avatar_encrypted_json = enc;
        return make_row_data(ev, "@me:server");
    };

    // Inherit: the member's avatar.
    CHECK(row_for(false, "", "").display_avatar_key() == "mxc://x/alice");
    // Plain url.
    CHECK(row_for(true, "mxc://x/cat", "").display_avatar_key() == "mxc://x/cat");
    // Encrypted source: the JSON token wins over the url.
    CHECK(row_for(true, "mxc://x/cat", "{\"url\":\"mxc://x/cat\"}").display_avatar_key() ==
          "{\"url\":\"mxc://x/cat\"}");
    // Set but empty: cleared (initials), not the member's avatar.
    CHECK(row_for(true, "", "").display_avatar_key().empty());
    // No profile: always the member's avatar.
    tesseract::Event plain;
    plain.sender_avatar_url = "mxc://x/alice";
    CHECK(make_row_data(plain, "@me:server").display_avatar_key() == "mxc://x/alice");
}

TEST_CASE("bubble system messages are centered without horizontal rules",
          "[message_list][system_messages][layout]")
{
    using A = Settings::SystemMessageTimelineAlignment;
    using ML = Settings::MessageLayout;
    using Kind = MessageRowData::Kind;
    struct RestoreSettings
    {
        Settings::MessageLayout previous_layout = Settings::instance().message_layout;
        A previous_alignment = Settings::instance().system_message_timeline_alignment;
        ~RestoreSettings()
        {
            Settings::instance().message_layout = previous_layout;
            Settings::instance().system_message_timeline_alignment = previous_alignment;
        }
    } restore;
    Settings::instance().system_message_timeline_alignment = A::Center;

    const auto system_messages = render_system_row(ML::Bubbles, Kind::Membership);
    const auto pinned = render_system_row(ML::Bubbles, Kind::PinnedEvent);
    REQUIRE_FALSE(system_messages.empty());
    REQUIRE_FALSE(pinned.empty());

    bool pinned_left_rule = false;
    bool pinned_right_rule = false;
    for (std::size_t y = 0; y < 64; ++y)
    {
        const std::size_t row = y * 320;
        const std::size_t left = row + 20;
        const std::size_t right = row + 300;
        CHECK(system_messages[left] == system_messages[row + 5]);
        CHECK(system_messages[right] == system_messages[row + 315]);
        pinned_left_rule |= pinned[left] != pinned[row + 5];
        pinned_right_rule |= pinned[right] != pinned[row + 315];
    }
    CHECK(pinned_left_rule);
    CHECK(pinned_right_rule);

    CHECK(render_system_row(ML::Bubbles, Kind::Membership, true) != system_messages);
    const auto classic = render_system_row(ML::Classic, Kind::Membership);
    const auto irc = render_system_row(ML::Irc, Kind::Membership);
    const auto room_name = render_system_row(ML::Bubbles, Kind::RoomName);
    const auto room_upgrade = render_system_row(ML::Bubbles, Kind::RoomTombstone);
    CHECK(classic != render_system_row(ML::Classic, Kind::PinnedEvent));
    CHECK(irc != render_system_row(ML::Irc, Kind::PinnedEvent));

    // Left (the default) restores the existing rows, including collapsed groups.
    Settings::instance().system_message_timeline_alignment = A::Left;
    const auto left = render_system_row(ML::Bubbles, Kind::Membership);
    CHECK(left != system_messages);
    CHECK(left == classic);
    CHECK(render_system_row(ML::Bubbles, Kind::Membership, true) != system_messages);
    CHECK(render_system_row(ML::Classic, Kind::Membership) == classic);
    CHECK(render_system_row(ML::Irc, Kind::Membership) == irc);
    CHECK(render_system_row(ML::Bubbles, Kind::PinnedEvent) == pinned);
    CHECK(render_system_row(ML::Bubbles, Kind::RoomName) == room_name);
    CHECK(render_system_row(ML::Bubbles, Kind::RoomTombstone) == room_upgrade);
}

TEST_CASE("member_label disambiguates a shared display name with the Matrix ID",
          "[message_list][profile]")
{
    MessageRowData r = text_row("$1");
    r.sender = "@mallory:evil.org";
    r.sender_name = "Alice";

    SECTION("not ambiguous")
    {
        CHECK(r.member_label() == "Alice");
        CHECK(r.display_label() == "Alice");
    }
    SECTION("ambiguous")
    {
        r.sender_name_ambiguous = true;
        CHECK(r.member_label() == "Alice (@mallory:evil.org)");
        CHECK(r.display_label() == "Alice (@mallory:evil.org)");
        // Avatar initials stay on the raw name.
        CHECK(r.display_name() == "Alice");
    }
    SECTION("ambiguous without a name falls back to the Matrix ID")
    {
        r.sender_name.clear();
        r.sender_name_ambiguous = true;
        CHECK(r.member_label() == "@mallory:evil.org");
    }
    SECTION("a per-message profile name heads the row, the member stays disambiguated")
    {
        r.sender_name_ambiguous = true;
        r.profile_id = "cat";
        r.profile_name = "cat";
        CHECK(r.display_label() == "cat");
        CHECK(r.member_label() == "Alice (@mallory:evil.org)");
    }
}

TEST_CASE("make_row_data copies the sender ambiguity flag", "[message_list][profile]")
{
    tesseract::Event ev;
    ev.event_id = "$a";
    ev.sender = "@alice:server";
    ev.sender_name = "Alice";
    CHECK_FALSE(make_row_data(ev, "@me:server").sender_name_ambiguous);
    ev.sender_name_ambiguous = true;
    CHECK(make_row_data(ev, "@me:server").sender_name_ambiguous);
}

TEST_CASE("update_member_profile keeps the ambiguity flag", "[message_list][profile]")
{
    using tesseract::views::MessageListView;
    MessageListView view;
    MessageRowData r = text_row("$1");
    r.sender = "@m:x";
    r.sender_name = "Alice";
    r.sender_name_ambiguous = true;
    view.set_messages({r});

    view.update_member_profile("@m:x", std::string("Bob"), std::nullopt);
    const auto& m = view.messages()[0];
    CHECK(m.sender_name == "Bob");
    CHECK(m.sender_name_ambiguous);
    CHECK(m.member_label() == "Bob (@m:x)");
}

TEST_CASE("paired bridge-information rows are grouped into one", "[message_list][bridge]")
{
    using tesseract::views::is_absorbed_bridge_info_row;
    auto dev = [](const char* body, const char* sender)
    {
        MessageRowData r;
        r.kind = MessageRowData::Kind::DevUnhandled;
        r.body = body;
        r.sender = sender;
        return r;
    };
    std::vector<MessageRowData> rows = {
        dev("m.bridge [net/room]", "@bot:hs"),
        dev("uk.half-shot.bridge [net/room]", "@bot:hs"),
        dev("uk.half-shot.bridge [other/room]", "@bot:hs"),
        dev("m.bridge [other/room]", "@bridge2:hs"),
        dev("com.example.ping", "@bridge2:hs"),
    };
    CHECK_FALSE(is_absorbed_bridge_info_row(rows, 0));
    CHECK(is_absorbed_bridge_info_row(rows, 1));
    CHECK_FALSE(is_absorbed_bridge_info_row(rows, 2)); // different state key
    CHECK_FALSE(is_absorbed_bridge_info_row(rows, 3)); // different sender
    CHECK_FALSE(is_absorbed_bridge_info_row(rows, 4)); // not a bridge row
}

TEST_CASE("lone ACL row is not a group member", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {text_row("$t1"), acl_row("$acl", "@a:x"), text_row("$t2")};
    CHECK_FALSE(is_membership_group_member(msgs, 1));
    CHECK_FALSE(is_membership_group_start(msgs, 1));
}

TEST_CASE("ACL rows and bans form one run", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {
        membership_row("$b1", MembershipAction::Banned), acl_row("$a1", "@a:x"),
        membership_row("$b2", MembershipAction::Banned), acl_row("$a2", "@a:x")};
    CHECK(is_membership_group_start(msgs, 0));
    CHECK_FALSE(is_membership_group_start(msgs, 1));
    CHECK_FALSE(is_membership_group_start(msgs, 2));
    CHECK_FALSE(is_membership_group_start(msgs, 3));
    CHECK(membership_group_end(msgs, 0) == 4);
    CHECK(membership_group_start_of(msgs, 3) == 0);
}

TEST_CASE("ACL-only run of two is a group and expandable", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {acl_row("$a1", "@a:x"), acl_row("$a2", "@a:x")};
    CHECK(is_membership_group_start(msgs, 0));
    CHECK(membership_group_end(msgs, 0) == 2);
    CHECK(membership_group_expandable(msgs, 0));
}

TEST_CASE("ACL run ends at a non-groupable row", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {membership_row("$b", MembershipAction::Banned),
                                        acl_row("$a1", "@a:x"), text_row("$t"),
                                        acl_row("$a2", "@a:x")};
    CHECK(membership_group_end(msgs, 0) == 2);
    CHECK_FALSE(is_membership_group_member(msgs, 3));
}

TEST_CASE("expandable summary runs list moderation before presence", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {membership_row("$j", MembershipAction::Joined),
                                        membership_row("$b", MembershipAction::Banned),
                                        acl_row("$a", "@a:x"),
                                        membership_row("$l", MembershipAction::Left),
                                        membership_row("$b2", MembershipAction::Banned)};
    REQUIRE(membership_group_expandable(msgs, 0));
    const auto runs = membership_group_actions(msgs, 0, 5);
    REQUIRE(runs.size() == 4);
    CHECK(runs[0].action == MembershipAction::Banned);
    CHECK(runs[0].state_type.empty());
    CHECK(runs[0].rows == std::vector<std::size_t>{1, 4});
    CHECK(runs[1].state_type == "m.room.server_acl");
    CHECK(runs[1].rows == std::vector<std::size_t>{2});
    CHECK(runs[2].action == MembershipAction::Joined);
    CHECK(runs[3].action == MembershipAction::Left);
}

TEST_CASE("non-expandable summary runs keep timeline order", "[message_list][membership]")
{
    SECTION("join then ban")
    {
        std::vector<MessageRowData> msgs = {membership_row("$j", MembershipAction::Joined),
                                            membership_row("$b", MembershipAction::Banned)};
        REQUIRE_FALSE(membership_group_expandable(msgs, 0));
        const auto runs = membership_group_actions(msgs, 0, 2);
        REQUIRE(runs.size() == 2);
        CHECK(runs[0].action == MembershipAction::Joined);
        CHECK(runs[1].action == MembershipAction::Banned);
    }
    SECTION("ban, acl, join")
    {
        std::vector<MessageRowData> msgs = {membership_row("$b", MembershipAction::Banned),
                                            acl_row("$a", "@a:x"),
                                            membership_row("$j", MembershipAction::Joined)};
        REQUIRE_FALSE(membership_group_expandable(msgs, 0));
        const auto runs = membership_group_actions(msgs, 0, 3);
        REQUIRE(runs.size() == 3);
        CHECK(runs[0].action == MembershipAction::Banned);
        CHECK(runs[1].state_type == "m.room.server_acl");
        CHECK(runs[2].action == MembershipAction::Joined);
    }
}

TEST_CASE("borderline actions are moderation", "[message_list][membership]")
{
    CHECK(is_moderation_action(MembershipAction::InvitationRevoked));
    CHECK(is_moderation_action(MembershipAction::KnockDenied));
    CHECK_FALSE(is_moderation_action(MembershipAction::Joined));
    CHECK_FALSE(is_moderation_action(MembershipAction::Invited));
    CHECK_FALSE(is_moderation_action(MembershipAction::DisplayNameChanged));
}

TEST_CASE("mixed run with one row per summary line is not expandable", "[message_list][membership]")
{
    std::vector<MessageRowData> msgs = {membership_row("$b", MembershipAction::Banned),
                                        acl_row("$a", "@a:x"),
                                        membership_row("$j", MembershipAction::Joined)};
    CHECK_FALSE(membership_group_expandable(msgs, 0));
}

TEST_CASE("ACL run phrase names a single sender", "[message_list][acl][moderation]")
{
    std::vector<MessageRowData> msgs = {acl_row("$a1", "@a:x"), acl_row("$a2", "@a:x"),
                                        acl_row("$a3", "@a:x")};
    for (auto& m : msgs)
    {
        m.sender_name = "Alice";
    }
    tesseract::views::MembershipActionRun run;
    run.state_type = "m.room.server_acl";
    run.rows = {0, 1, 2};
    const std::string p = tesseract::views::membership_run_phrase(msgs, run);
    CHECK(p.find("3 times") != std::string::npos);
    CHECK(p.find("Alice") != std::string::npos);
}

TEST_CASE("ACL run phrase with several senders omits names", "[message_list][acl][moderation]")
{
    std::vector<MessageRowData> msgs = {acl_row("$a1", "@a:x"), acl_row("$a2", "@b:x")};
    msgs[0].sender_name = "Alice";
    msgs[1].sender_name = "Bob";
    tesseract::views::MembershipActionRun run;
    run.state_type = "m.room.server_acl";
    run.rows = {0, 1};
    const std::string p = tesseract::views::membership_run_phrase(msgs, run);
    CHECK(p.find("2 times") != std::string::npos);
    CHECK(p.find("Alice") == std::string::npos);
    CHECK(p.find("Bob") == std::string::npos);
}

TEST_CASE("single ACL row in a run uses the per-event phrase", "[message_list][acl][moderation]")
{
    std::vector<MessageRowData> msgs = {acl_row("$a1", "@a:x")};
    msgs[0].sender_name = "Alice";
    msgs[0].state_params = {"deny+3"};
    tesseract::views::MembershipActionRun run;
    run.state_type = "m.room.server_acl";
    run.rows = {0};
    CHECK(tesseract::views::membership_run_phrase(msgs, run) ==
          tesseract::views::membership_expanded_phrase(msgs[0]));
    CHECK(tesseract::views::membership_run_phrase(msgs, run).find("3 servers now denied") !=
          std::string::npos);
}

TEST_CASE("expanded phrase of an ACL row is its ACL phrase", "[message_list][acl][moderation]")
{
    MessageRowData m = acl_row("$a1", "@a:x");
    m.sender_name = "Alice";
    m.state_params = {"ip-"};
    const std::string p = tesseract::views::membership_expanded_phrase(m);
    CHECK(p.find("IP literals no longer allowed") != std::string::npos);
}

TEST_CASE("display-name change is named by the old name", "[message_list][membership]")
{
    MessageRowData m = membership_row("$n1", MembershipAction::DisplayNameChanged);
    m.sender = "@alice:x";
    m.membership_target_user_id = "@alice:x";
    m.membership_target_name = "Ally";
    m.membership_target_old_name = "Alice";
    CHECK(tesseract::views::membership_expanded_phrase(m) ==
          "Alice changed their display name to Ally");

    // No previous name: the Matrix ID names who it was.
    m.membership_target_old_name.clear();
    CHECK(tesseract::views::membership_expanded_phrase(m) ==
          "@alice:x changed their display name to Ally");

    // Removing the name keeps the old one in the sentence.
    MessageRowData r = membership_row("$n2", MembershipAction::DisplayNameRemoved);
    r.sender = "@alice:x";
    r.membership_target_user_id = "@alice:x";
    r.membership_target_old_name = "Alice";
    CHECK(tesseract::views::membership_expanded_phrase(r) == "Alice removed their display name");
}

namespace
{
// Content height of `rows` laid out in a Classic-layout list, minus the
// height of an empty list (the always-present typing row).
float rows_height(std::vector<MessageRowData> rows, const std::string& expand_group = {})
{
    Settings::instance().message_layout = Settings::MessageLayout::Classic;
    auto surface = TestSurface::create(320, 400);
    REQUIRE(surface);
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    auto height_of = [&](std::vector<MessageRowData> r)
    {
        MessageListView view;
        view.set_messages(std::move(r), true);
        if (!expand_group.empty())
        {
            view.toggle_membership_group_for_test(expand_group);
        }
        view.measure(lc, {320.0f, 400.0f});
        view.arrange(lc, {0.0f, 0.0f, 320.0f, 400.0f});
        return view.content_height();
    };
    return height_of(std::move(rows)) - height_of({});
}

MessageRowData ban_row(const std::string& id)
{
    return membership_row(id, MembershipAction::Banned);
}

MessageRowData named_acl_row(const std::string& id)
{
    MessageRowData r = acl_row(id, "@a:x");
    r.sender_name = "Alice";
    r.state_params = {"deny+3"};
    return r;
}
} // namespace

TEST_CASE("a grouped ACL row measures as part of the run", "[message_list][acl][moderation]")
{
    constexpr float kLine = 24.0f; // kPinnedEventH
    std::vector<MessageRowData> rows = {ban_row("$b1"), named_acl_row("$a1"), ban_row("$b2")};

    // Collapsed: the ban line plus the ACL line; the later rows are absorbed.
    CHECK(rows_height(rows) == 2 * kLine);
    // Expanded: every row is one line.
    CHECK(rows_height(rows, "$b1") == 3 * kLine);
}

TEST_CASE("a lone ACL row keeps its one-line height", "[message_list][acl][moderation]")
{
    std::vector<MessageRowData> rows = {text_row("$t1"), named_acl_row("$a1")};
    std::vector<MessageRowData> texts = {text_row("$t1")};
    CHECK(rows_height(rows) - rows_height(texts) == 24.0f);
}

namespace
{
// Accessibility names of every node in a collapsed MessageListView over `rows`.
std::vector<std::string> a11y_names(std::vector<MessageRowData> rows)
{
    MessageListView v;
    v.set_messages(std::move(rows), false);
    auto surface = TestSurface::create(320, 400);
    REQUIRE(surface);
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    v.measure(lc, {320.0f, 400.0f});
    v.arrange(lc, {0.0f, 0.0f, 320.0f, 400.0f});
    tk::AccessNode tree = tk::build_access_tree(&v);
    std::vector<std::string> names;
    std::vector<const tk::AccessNode*> stack{&tree};
    while (!stack.empty())
    {
        const tk::AccessNode* n = stack.back();
        stack.pop_back();
        names.push_back(n->name);
        for (const auto& ch : n->children)
        {
            stack.push_back(&ch);
        }
    }
    return names;
}

bool any_name_contains(const std::vector<std::string>& names, const std::string& needle)
{
    return std::any_of(names.begin(), names.end(),
                       [&](const std::string& n)
                       {
                           return n.find(needle) != std::string::npos;
                       });
}
} // namespace

TEST_CASE("a collapsed run announces its ACL line", "[message_list][acl][moderation]")
{
    SECTION("ban, acl, ban reads as one combined sentence list")
    {
        std::vector<MessageRowData> rows = {ban_row("$b1"), named_acl_row("$a1"), ban_row("$b2")};
        tesseract::views::MembershipActionRun bans;
        bans.action = MembershipAction::Banned;
        bans.rows = {0, 2};
        tesseract::views::MembershipActionRun acl;
        acl.state_type = "m.room.server_acl";
        acl.rows = {1};
        const std::string expected = tesseract::views::membership_run_phrase(rows, bans) + "; " +
                                     tesseract::views::membership_run_phrase(rows, acl);
        CHECK(any_name_contains(a11y_names(std::move(rows)), expected));
    }
    SECTION("two ACL rows from one sender announce the count")
    {
        std::vector<MessageRowData> rows = {named_acl_row("$a1"), named_acl_row("$a2")};
        const auto names = a11y_names(std::move(rows));
        CHECK(any_name_contains(names, "2 times"));
    }
}

namespace
{
std::vector<std::size_t> avatar_rows_of(std::vector<MessageRowData> rows, std::size_t index)
{
    Settings::instance().message_layout = Settings::MessageLayout::Classic;
    auto surface = TestSurface::create(320, 400);
    REQUIRE(surface);
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    MessageListView v;
    v.set_messages(std::move(rows), true);
    v.measure(lc, {320.0f, 400.0f});
    v.arrange(lc, {0.0f, 0.0f, 320.0f, 400.0f});
    return v.membership_avatar_rows_for_test(index);
}
} // namespace

TEST_CASE("non-expandable {ban, acl} offers only the ban avatar", "[message_list][acl][moderation]")
{
    const auto rows = avatar_rows_of({ban_row("$b1"), named_acl_row("$a1")}, 0);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0] == 0);
}

TEST_CASE("non-expandable {acl, ban} keeps line alignment past the ACL start row",
          "[message_list][acl][moderation]")
{
    const auto rows = avatar_rows_of({named_acl_row("$a1"), ban_row("$b1")}, 0);
    // Line 0 is the ACL line (inert placeholder, userless row), line 1 the ban.
    REQUIRE(rows.size() == 2);
    CHECK(rows[0] == 0);
    CHECK(rows[1] == 1);
}

TEST_CASE("an expanded ACL row offers no avatar", "[message_list][acl][moderation]")
{
    Settings::instance().message_layout = Settings::MessageLayout::Classic;
    auto surface = TestSurface::create(320, 400);
    REQUIRE(surface);
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    MessageListView v;
    v.set_messages({ban_row("$b1"), named_acl_row("$a1"), ban_row("$b2")}, true);
    v.toggle_membership_group_for_test("$b1");
    v.measure(lc, {320.0f, 400.0f});
    v.arrange(lc, {0.0f, 0.0f, 320.0f, 400.0f});
    CHECK(v.membership_avatar_rows_for_test(1).empty());
    CHECK(v.membership_avatar_rows_for_test(0) == std::vector<std::size_t>{0});
}

namespace
{
// Full 320x96 render of `rows`, row-major packed RGBA.
std::vector<std::uint32_t> render_rows(Settings::MessageLayout layout,
                                       std::vector<MessageRowData> rows)
{
    Settings::instance().message_layout = layout;
    auto surface = TestSurface::create(320, 96);
    REQUIRE(surface);
    MessageListView view;
    view.set_messages(std::move(rows), true);
    surface->canvas().clear(tk::Color::rgb(0xffffff));
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    view.measure(lc, {320.0f, 96.0f});
    view.arrange(lc, {0.0f, 0.0f, 320.0f, 96.0f});
    tk::PaintCtx pc{surface->canvas(), surface->factory(), tk::Theme::light()};
    view.paint(pc);
    std::vector<std::uint32_t> px;
    for (int y = 0; y < 96; ++y)
    {
        for (int x = 0; x < 320; ++x)
        {
            const tk::Color c = surface->read_pixel(x, y);
            px.push_back((static_cast<std::uint32_t>(c.r) << 24) |
                         (static_cast<std::uint32_t>(c.g) << 16) |
                         (static_cast<std::uint32_t>(c.b) << 8) | c.a);
        }
    }
    return px;
}

// Whether the 24px band of `img` starting at row y0 equals `band` and has content.
bool band_matches(const std::vector<std::uint32_t>& img, const std::vector<std::uint32_t>& band,
                  int y0)
{
    return std::equal(band.begin(), band.end(),
                      img.begin() + static_cast<std::ptrdiff_t>(y0) * 320);
}
} // namespace

TEST_CASE("the collapsed ACL run line looks like a lone ACL row", "[message_list][acl][moderation]")
{
    using ML = Settings::MessageLayout;
    for (ML layout : {ML::Classic, ML::Irc})
    {
        const auto lone = render_rows(layout, {named_acl_row("$a1")});
        const auto run =
            render_rows(layout, {ban_row("$b1"), named_acl_row("$a1"), ban_row("$b2")});
        // The lone ACL band: the latest 24px band holding all its non-background pixels
        // (so it starts inside the row, never above it).
        const std::uint32_t bg = lone[0];
        int lone_y = -1;
        std::size_t best = 0;
        for (int y = 0; y + 24 <= 96; ++y)
        {
            std::size_t n = 0;
            for (int i = 0; i < 24 * 320; ++i)
            {
                n += lone[static_cast<std::size_t>(y) * 320 + static_cast<std::size_t>(i)] != bg;
            }
            if (n >= best)
            {
                best = n;
                lone_y = y;
            }
        }
        REQUIRE(lone_y >= 0);
        const std::vector<std::uint32_t> band(
            lone.begin() + static_cast<std::ptrdiff_t>(lone_y) * 320,
            lone.begin() + static_cast<std::ptrdiff_t>(lone_y + 24) * 320);
        // The same band (rule + centered phrase) appears in the run render.
        bool found = false;
        for (int y = 0; y + 24 <= 96 && !found; ++y)
        {
            found = band_matches(run, band, y);
        }
        CHECK(found);
    }
}

TEST_CASE("membership and several state types form one group",
          "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {membership_row("$j", MembershipAction::Joined),
                                        state_type_row("$p", "m.room.power_levels"),
                                        state_type_row("$r", "m.room.join_rules"),
                                        state_type_row("$h", "m.room.history_visibility"),
                                        state_type_row("$g", "m.room.guest_access"),
                                        name_row("$n")};
    CHECK(is_membership_group_start(msgs, 0));
    for (std::size_t i = 1; i < msgs.size(); ++i)
    {
        CHECK(is_membership_group_member(msgs, i));
        CHECK_FALSE(is_membership_group_start(msgs, i));
    }
    CHECK(membership_group_end(msgs, 0) == 6);
    const auto runs = membership_group_actions(msgs, 0, 6);
    REQUIRE(runs.size() == 2);
    // The state summary sorts with the moderation/state block, before presence.
    CHECK(runs[0].state_summary);
    CHECK_FALSE(runs[0].state_type.empty());
    CHECK(runs[0].rows == std::vector<std::size_t>{1, 2, 3, 4, 5});
    CHECK_FALSE(runs[1].state_summary);
    CHECK(runs[1].state_type.empty());
    CHECK(runs[1].action == MembershipAction::Joined);
    CHECK(membership_group_expandable(msgs, 0));
}

TEST_CASE("two state types in one group collapse into one summary run",
          "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {
        state_type_row("$p1", "m.room.power_levels"), state_type_row("$p2", "m.room.power_levels"),
        state_type_row("$r1", "m.room.join_rules"), state_type_row("$r2", "m.room.join_rules")};
    const auto runs = membership_group_actions(msgs, 0, 4);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].state_summary);
    CHECK(runs[0].rows.size() == 4);
    CHECK(membership_group_expandable(msgs, 0));
}

TEST_CASE("one state type keeps its per-type run", "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {state_type_row("$r1", "m.room.join_rules"),
                                        state_type_row("$r2", "m.room.join_rules"),
                                        state_type_row("$r3", "m.room.join_rules")};
    const auto runs = membership_group_actions(msgs, 0, 3);
    REQUIRE(runs.size() == 1);
    CHECK_FALSE(runs[0].state_summary);
    CHECK(runs[0].state_type == "m.room.join_rules");
    CHECK(runs[0].rows.size() == 3);
}

TEST_CASE("room name and topic rows join a group and summarise", "[message_list][state_event]")
{
    std::vector<MessageRowData> msgs = {name_row("$n"), topic_row("$t")};
    CHECK(is_membership_group_start(msgs, 0));
    CHECK(is_membership_group_member(msgs, 1));
    CHECK(membership_group_end(msgs, 0) == 2);
    const auto runs = membership_group_actions(msgs, 0, 2);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].state_summary);
    CHECK(runs[0].rows.size() == 2);
}

TEST_CASE("a lone room name row is not a group member but joins a membership row",
          "[message_list][state_event]")
{
    std::vector<MessageRowData> lone = {text_row("$a"), name_row("$n"), text_row("$b")};
    CHECK_FALSE(is_membership_group_member(lone, 1));

    std::vector<MessageRowData> joined = {membership_row("$j", MembershipAction::Joined),
                                          name_row("$n")};
    CHECK(is_membership_group_member(joined, 1));
    const auto runs = membership_group_actions(joined, 0, 2);
    REQUIRE(runs.size() == 2);
    CHECK_FALSE(runs[0].state_summary);
    CHECK_FALSE(runs[1].state_summary);
    CHECK(runs[1].state_type == "m.room.name");
}

TEST_CASE("a day separator splits groups with state summaries", "[message_list][state_event]")
{
    std::vector<MessageRowData> msgs = {state_type_row("$p", "m.room.power_levels"), name_row("$n"),
                                        day_separator_row(),
                                        state_type_row("$r", "m.room.join_rules"), topic_row("$t")};
    CHECK(membership_group_end(msgs, 0) == 2);
    CHECK(is_membership_group_start(msgs, 3));
    CHECK(membership_group_end(msgs, 3) == 5);
}

TEST_CASE("state summary phrase names one sender or none and counts changes",
          "[message_list][state_event]")
{
    auto one = state_type_row("$a", "m.room.join_rules");
    one.sender = "@a:x";
    one.sender_name = "Alice";
    auto two = state_type_row("$b", "m.room.power_levels");
    two.sender = "@a:x";
    two.sender_name = "Alice";
    auto other = two;
    other.sender = "@b:x";
    other.sender_name = "Bob";

    std::vector<MessageRowData> same = {one, two};
    std::vector<MessageRowData> mixed = {one, other};
    const auto same_phrase = tesseract::views::state_summary_run_phrase("Alice", 2);
    const auto five_phrase = tesseract::views::state_summary_run_phrase("Alice", 5);
    const auto many_phrase = tesseract::views::state_summary_run_phrase("", 2);
    CHECK(same_phrase.find("Alice") != std::string::npos);
    CHECK(same_phrase.find("2") != std::string::npos);
    CHECK(five_phrase.find("5") != std::string::npos);
    CHECK(same_phrase != five_phrase);
    CHECK(many_phrase.find("Alice") == std::string::npos);
    CHECK(many_phrase.find("2") != std::string::npos);
    CHECK(many_phrase != same_phrase);

    // membership_run_phrase picks the sender form from the rows.
    const auto run_same = membership_group_actions(same, 0, 2).front();
    const auto run_mixed = membership_group_actions(mixed, 0, 2).front();
    REQUIRE(run_same.state_summary);
    CHECK(tesseract::views::membership_run_phrase(same, run_same) == same_phrase);
    CHECK(tesseract::views::membership_run_phrase(mixed, run_mixed) == many_phrase);
}

TEST_CASE("an expandable group lists moderation and state runs before presence runs",
          "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {membership_row("$j1", MembershipAction::Joined),
                                        state_type_row("$r", "m.room.join_rules"),
                                        membership_row("$b", MembershipAction::Banned),
                                        state_type_row("$h", "m.room.history_visibility"),
                                        membership_row("$j2", MembershipAction::Joined)};
    const auto runs = membership_group_actions(msgs, 0, 5);
    REQUIRE(runs.size() == 3);
    // The state summary and moderation runs first, in first-appearance order.
    CHECK(runs[0].state_summary);
    CHECK(runs[0].rows == std::vector<std::size_t>{1, 3});
    CHECK(runs[1].state_type.empty());
    CHECK(runs[1].action == MembershipAction::Banned);
    CHECK(runs[2].state_type.empty());
    CHECK(runs[2].action == MembershipAction::Joined);
    CHECK(runs[2].rows == std::vector<std::size_t>{0, 4});
}

TEST_CASE("state rows of two types collapse into one summary run",
          "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {state_type_row("$r1", "m.room.join_rules"),
                                        state_type_row("$h", "m.room.history_visibility"),
                                        state_type_row("$r2", "m.room.join_rules")};
    CHECK(is_membership_group_start(msgs, 0));
    CHECK(membership_group_end(msgs, 0) == 3);
    const auto runs = membership_group_actions(msgs, 0, 3);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].state_summary);
    CHECK(runs[0].rows == std::vector<std::size_t>{0, 1, 2});
    CHECK(membership_group_expandable(msgs, 0));
}

TEST_CASE("a day separator splits two state rows into lone rows",
          "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {state_type_row("$r", "m.room.join_rules"),
                                        day_separator_row(),
                                        state_type_row("$h", "m.room.history_visibility")};
    CHECK_FALSE(is_membership_group_member(msgs, 0));
    CHECK_FALSE(is_membership_group_member(msgs, 2));
}

TEST_CASE("a lone state row is not a group member", "[message_list][membership][state_event]")
{
    std::vector<MessageRowData> msgs = {text_row("$t1"), state_type_row("$r", "m.room.join_rules"),
                                        text_row("$t2")};
    CHECK_FALSE(is_membership_group_member(msgs, 1));
}

namespace
{
MessageRowData space_row(const std::string& event_id, const std::string& type,
                         const std::string& change)
{
    MessageRowData r = state_type_row(event_id, type);
    r.state_change = change;
    r.sender_name = "Alice";
    return r;
}
} // namespace

TEST_CASE("space child adds and a removal form separate runs", "[message_list][state_event]")
{
    std::vector<MessageRowData> msgs;
    for (int i = 0; i < 4; ++i)
    {
        msgs.push_back(space_row("$a" + std::to_string(i), "m.space.child", "added"));
    }
    msgs.push_back(space_row("$r", "m.space.child", "removed"));
    const auto runs = membership_group_actions(msgs, 0, msgs.size());
    REQUIRE(runs.size() == 2);
    CHECK(runs[0].rows.size() == 4);
    CHECK(runs[0].state_change == "added");
    CHECK(runs[1].rows.size() == 1);
    CHECK(runs[1].state_change == "removed");
}

TEST_CASE("many space child adds collapse to one run reading added N rooms",
          "[message_list][state_event]")
{
    std::vector<MessageRowData> msgs;
    for (int i = 0; i < 5; ++i)
    {
        msgs.push_back(space_row("$a" + std::to_string(i), "m.space.child", "added"));
    }
    const auto runs = membership_group_actions(msgs, 0, msgs.size());
    REQUIRE(runs.size() == 1);
    const std::string p = tesseract::views::membership_run_phrase(msgs, runs[0]);
    CHECK(p.find("added 5 rooms") != std::string::npos);
}

TEST_CASE("other state types stay keyed by type alone", "[message_list][state_event]")
{
    std::vector<MessageRowData> msgs = {space_row("$a", "m.room.join_rules", "set"),
                                        space_row("$b", "m.room.join_rules", "changed")};
    CHECK(membership_group_actions(msgs, 0, 2).size() == 1);
}

TEST_CASE("day separators only move forward", "[message_list][day_separator]")
{
    using tesseract::views::is_day_separator_newer;
    using tesseract::views::latest_day_timestamp;
    using tesseract::views::MessageRowData;

    constexpr std::uint64_t kDay = 24ull * 60 * 60 * 1000;
    constexpr std::uint64_t kNoon = 1'700'000'000'000ull; // well in the past
    auto row = [](MessageRowData::Kind kind, std::uint64_t ts)
    {
        MessageRowData r;
        r.kind = kind;
        r.timestamp_ms = ts;
        return r;
    };
    const auto sep = [&](std::uint64_t ts)
    {
        return row(MessageRowData::Kind::DaySeparator, ts);
    };
    const auto msg = [&](std::uint64_t ts)
    {
        return row(MessageRowData::Kind::Text, ts);
    };

    // Day 3, then late events from day 0, then day 3 again, then day 4.
    const std::vector<MessageRowData> rows{
        sep(kNoon + 3 * kDay),
        msg(kNoon + 3 * kDay), // 0, 1
        sep(kNoon),
        msg(kNoon), // 2, 3
        sep(kNoon + 3 * kDay),
        msg(kNoon + 3 * kDay), // 4, 5
        sep(kNoon + 4 * kDay),
        msg(kNoon + 4 * kDay), // 6, 7
    };
    CHECK(is_day_separator_newer(rows, 0));
    CHECK_FALSE(is_day_separator_newer(rows, 2));
    CHECK_FALSE(is_day_separator_newer(rows, 4));
    CHECK(is_day_separator_newer(rows, 6));
    CHECK(latest_day_timestamp(rows, 3) == kNoon + 3 * kDay);

    // A sender clock far in the future suppresses nothing after it.
    const std::uint64_t future = kNoon + 100000 * kDay;
    const std::vector<MessageRowData> skewed{msg(future), sep(kNoon), msg(kNoon)};
    CHECK(is_day_separator_newer(skewed, 1));
    CHECK(latest_day_timestamp(skewed, 2) == kNoon);
}
