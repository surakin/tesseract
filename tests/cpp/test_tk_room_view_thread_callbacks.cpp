#include <catch2/catch_test_macros.hpp>

#include "tk/canvas.h"
#include "tk/theme.h"
#include "views/RoomView.h"
#include "tk_test_surface.h"

#include <tesseract/types.h>

#include <memory>
#include <string>

using namespace tk;
using tesseract::views::RoomView;

namespace
{

struct TkRoomViewThreadCallbacksStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(800, 600);
    LayoutCtx layout_ctx() const
    {
        return LayoutCtx{surface->factory(), Theme::light()};
    }
    void run(Widget& root, Rect bounds) const
    {
        auto lc = layout_ctx();
        root.measure(lc, {bounds.w, bounds.h});
        root.arrange(lc, bounds);
    }
};

void open_room_and_thread(RoomView& view)
{
    tesseract::RoomInfo info;
    info.id = "!room:example.org";
    info.name = "Test Room";
    view.set_room(info);
    view.set_thread_panel(RoomView::ThreadPanelState::Open, "$root:example.org");
}

} // namespace

TEST_CASE("Opening the thread panel wires reply/edit/delete on its message list",
          "[tk][view][room][thread]")
{
    TkRoomViewThreadCallbacksStage st;
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;
    open_room_and_thread(view);
    st.run(view, {0, 0, 800, 600});

    auto* tv = view.thread_view();
    REQUIRE(tv != nullptr);
    auto* ml = tv->message_list();
    REQUIRE(ml != nullptr);

    // The thread panel's MessageListView shares the same hover-action set as
    // the main timeline; without these the reply/edit/redact buttons would
    // render but silently no-op.
    CHECK(static_cast<bool>(ml->on_reply_requested));
    CHECK(static_cast<bool>(ml->on_edit_requested));
    CHECK(static_cast<bool>(ml->on_actions_menu_requested));
    CHECK(static_cast<bool>(ml->on_reaction_toggled));
    CHECK(static_cast<bool>(ml->on_add_reaction_requested));
    CHECK(static_cast<bool>(ml->on_image_clicked));
    CHECK(static_cast<bool>(ml->on_link_clicked));
    CHECK(static_cast<bool>(ml->on_sender_clicked));
}

TEST_CASE("Thread panel poll cards are read-only; the main timeline's are not",
          "[tk][view][room][thread][poll]")
{
    TkRoomViewThreadCallbacksStage st;
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;
    open_room_and_thread(view);
    st.run(view, {0, 0, 800, 600});

    auto* tml = view.thread_view()->message_list();
    REQUIRE(tml != nullptr);
    CHECK_FALSE(static_cast<bool>(tml->on_poll_vote));
    CHECK_FALSE(static_cast<bool>(tml->on_poll_end_requested));

    auto* mml = view.message_list();
    REQUIRE(mml != nullptr);
    CHECK(static_cast<bool>(mml->on_poll_vote));
    CHECK(static_cast<bool>(mml->on_poll_end_requested));
}

TEST_CASE("Thread message-list more-button fires RoomView::on_delete_requested",
          "[tk][view][room][thread]")
{
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;
    std::string captured;
    view.on_delete_requested = [&](std::string id)
    {
        captured = std::move(id);
    };

    open_room_and_thread(view);

    auto* ml = view.thread_view()->message_list();
    REQUIRE(static_cast<bool>(ml->on_actions_menu_requested));

    // Fire the menu request; the anchor is in world coords.
    tesseract::views::MessageListView::MessageMenuRequest req;
    req.event_id = "$evt:example.org";
    req.anchor = {10.f, 10.f, 24.f, 24.f};
    req.actions.push_back(
        {tesseract::views::MessageActionId::Delete, "Delete message", {}, true, false});
    ml->on_actions_menu_requested(req);

    auto* pm = view.overflow_menu();
    REQUIRE(pm != nullptr);
    REQUIRE(pm->is_open());

    // PopupMenu renders in its own native popup surface now (see
    // PopupMenu.h), so row hit-testing no longer lives in this widget tree;
    // exercise the item's callback directly, same as the room-list context
    // menu tests do.
    const auto& items = pm->items_for_test();
    REQUIRE(items.size() == 1);
    REQUIRE(static_cast<bool>(items[0].on_selected));
    items[0].on_selected();
    CHECK(captured == "$evt:example.org");
}

TEST_CASE("Compose-bar reply send routes through on_thread_send_reply while the "
          "thread panel is open",
          "[tk][view][room][thread]")
{
    TkRoomViewThreadCallbacksStage st;
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;

    std::string room_reply_id, room_reply_body;
    view.on_send_reply = [&](std::string id, std::string body)
    {
        room_reply_id = std::move(id);
        room_reply_body = std::move(body);
    };

    std::string thread_reply_id, thread_reply_body, thread_reply_formatted;
    view.on_thread_send_reply =
        [&](const std::string& id, const std::string& body, const std::string& formatted)
    {
        thread_reply_id = id;
        thread_reply_body = body;
        thread_reply_formatted = formatted;
    };

    open_room_and_thread(view);
    st.run(view, {0, 0, 800, 600});

    REQUIRE(view.compose_bar() != nullptr);
    REQUIRE(static_cast<bool>(view.compose_bar()->on_send_reply));
    view.compose_bar()->on_send_reply("$thread_msg:example.org", "in-thread reply");

    CHECK(thread_reply_id == "$thread_msg:example.org");
    CHECK(thread_reply_body == "in-thread reply");
    CHECK(thread_reply_formatted.empty());
    // Must NOT escape the thread to the top-level room reply path.
    CHECK(room_reply_id.empty());
    CHECK(room_reply_body.empty());
}

TEST_CASE("Opening the thread panel wires its search bar to RoomView's "
          "on_thread_search_* callbacks",
          "[tk][view][room][thread]")
{
    TkRoomViewThreadCallbacksStage st;
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;

    std::string queried;
    int navigated = 0;
    view.on_thread_search_query = [&](const std::string& q)
    {
        queried = q;
    };
    view.on_thread_search_navigate = [&](int delta)
    {
        navigated = delta;
    };

    open_room_and_thread(view);
    st.run(view, {0, 0, 800, 600});

    auto* bar = view.thread_view()->search_bar();
    REQUIRE(bar != nullptr);
    // Embedded directly in the header and always visible — no toggle.
    CHECK(bar->is_open());

    bar->set_query("hello");
    CHECK(queried == "hello");

    if (bar->on_navigate)
    {
        bar->on_navigate(-1);
    }
    CHECK(navigated == -1);
}

TEST_CASE("Compose-bar reply send still routes to on_send_reply with the "
          "thread panel closed",
          "[tk][view][room][thread]")
{
    TkRoomViewThreadCallbacksStage st;
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;

    std::string room_reply_id, room_reply_body;
    view.on_send_reply = [&](std::string id, std::string body)
    {
        room_reply_id = std::move(id);
        room_reply_body = std::move(body);
    };
    std::string thread_reply_id;
    view.on_thread_send_reply = [&](const std::string& id, const std::string&, const std::string&)
    {
        thread_reply_id = id;
    };

    tesseract::RoomInfo info;
    info.id = "!room:example.org";
    info.name = "Test Room";
    view.set_room(info);
    st.run(view, {0, 0, 800, 600});

    view.compose_bar()->on_send_reply("$msg:example.org", "regular reply");

    CHECK(room_reply_id == "$msg:example.org");
    CHECK(room_reply_body == "regular reply");
    CHECK(thread_reply_id.empty());
}

TEST_CASE("a reaction picker opened from the thread locks the thread list",
          "[tk][view][room][thread]")
{
    auto view_owner = tk::create_root_widget<RoomView>(nullptr);
    RoomView& view = *view_owner;
    open_room_and_thread(view);
    TkRoomViewThreadCallbacksStage st;
    st.run(view, {0, 0, 800, 600});

    auto* thread_list = view.thread_view()->message_list();
    REQUIRE(thread_list->on_add_reaction_requested);
    thread_list->on_add_reaction_requested("$evt:example.org", {10, 10, 24, 24});

    CHECK(thread_list->hover_locked_for_test());
    CHECK_FALSE(view.message_list()->hover_locked_for_test());
}
