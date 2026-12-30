#include <catch2/catch_test_macros.hpp>

#include "app/RoomPane.h"
#include "app/ShellBase.h"
#include "shell_test_double.h"
#include "views/RoomView.h"

#include <memory>
#include <string>
#include <vector>

using tesseract::RoomPane;
using tesseract::ShellBase;

namespace
{

struct ShellThreadPanelTestShell : tesseract::test::TestShellBase
{
    void apply_thread_messages_(const std::string& root,
                                std::vector<tesseract::views::MessageRowData> rows,
                                bool switch_) override
    {
        last_reset_root = root;
        last_reset_rows = std::move(rows);
        last_reset_switch = switch_;
    }
    void apply_thread_message_insert_(const std::string& root, std::size_t idx,
                                      tesseract::views::MessageRowData row) override
    {
        ++insert_calls;
        last_insert_root = root;
        last_insert_idx = idx;
        last_insert_row = std::move(row);
    }
    void apply_thread_message_remove_(const std::string& root, std::size_t idx) override
    {
        ++remove_calls;
        last_remove_root = root;
        last_remove_idx = idx;
    }

    using ShellBase::current_room_id_;
    using ShellBase::handle_thread_reset_ui_;
    using ShellBase::handle_thread_inserted_ui_;
    using ShellBase::handle_thread_removed_ui_;
    using ShellBase::compute_thread_transition_;
    using ShellBase::main_room_pane_;
    using ShellBase::thread_search_matches_;
    using ShellBase::thread_search_current_;
    using ShellBase::thread_search_pending_;
    using ShellBase::thread_search_pane_;
    using ShellBase::handle_thread_search_query_;

    std::string last_reset_root;
    std::vector<tesseract::views::MessageRowData> last_reset_rows;
    bool last_reset_switch = false;
    int insert_calls = 0;
    std::string last_insert_root;
    std::size_t last_insert_idx = 0;
    tesseract::views::MessageRowData last_insert_row;
    int remove_calls = 0;
    std::string last_remove_root;
    std::size_t last_remove_idx = 0;
};

std::unique_ptr<tesseract::Event> text_event(const std::string& id)
{
    auto ev = std::make_unique<tesseract::Event>();
    ev->type = tesseract::EventType::Text;
    ev->event_id = id;
    return ev;
}

// Attaches a real RoomPane (as main_room_pane_) to a real RoomView, mirroring
// what ShellBase's production shells do via main_room_pane_->attach() — this
// is the thing whose absence let ShellBase's now-deleted duplicate
// thread-panel implementation drift out of sync with RoomPane's. Tests below
// drive the panel through the same public entry points production code uses
// (compute_thread_transition_ + main_room_pane_->apply_thread_transition_)
// so they exercise the real integration, not a re-implementation of it.
struct AttachedPane
{
    std::unique_ptr<tesseract::views::RoomView> view_owner =
        tk::create_root_widget<tesseract::views::RoomView>(nullptr);

    explicit AttachedPane(ShellThreadPanelTestShell& s, const std::string& room_id = "!r:x")
    {
        s.main_room_pane_ = std::make_unique<RoomPane>(
            RoomPane::Deps{.shell = &s, .repaint = [] {}, .relayout = [] {}}, room_id);
        s.main_room_pane_->attach({.room_view = view_owner.get()});
    }
};

} // namespace

TEST_CASE("handle_thread_reset_ui_ dispatches when room+root match", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    auto t = s.compute_thread_transition_(
        tesseract::ThreadPanelController::ThreadPanel::Closed,
        tesseract::ThreadPanelController::ThreadPanel::Closed, {},
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root");
    s.main_room_pane_->apply_thread_transition_(t);

    tesseract::EventList snap;
    snap.push_back(text_event("$reply1"));
    snap.push_back(text_event("$reply2"));
    s.handle_thread_reset_ui_("!r:x", "$root", std::move(snap));

    CHECK(s.last_reset_root == "$root");
    CHECK(s.last_reset_rows.size() == 2);
    CHECK(s.last_reset_switch);
}

TEST_CASE("handle_thread_reset_ui_ drops mismatched room", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    s.handle_thread_reset_ui_("!other:x", "$root", {});
    CHECK(s.last_reset_root.empty());
}

TEST_CASE("handle_thread_reset_ui_ drops mismatched root", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    s.handle_thread_reset_ui_("!r:x", "$other_root", {});
    CHECK(s.last_reset_root.empty());
}

TEST_CASE("handle_thread_inserted_ui_ skips Unhandled events", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    auto ev = std::make_unique<tesseract::Event>();
    ev->type = tesseract::EventType::Unhandled;
    s.handle_thread_inserted_ui_("!r:x", "$root", 0, std::move(ev));
    CHECK(s.insert_calls == 0);
}

TEST_CASE("handle_thread_inserted_ui_ dispatches when room+root match", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    auto t = s.compute_thread_transition_(
        tesseract::ThreadPanelController::ThreadPanel::Closed,
        tesseract::ThreadPanelController::ThreadPanel::Closed, {},
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root");
    s.main_room_pane_->apply_thread_transition_(t);

    s.handle_thread_inserted_ui_("!r:x", "$root", 3, text_event("$r"));
    CHECK(s.insert_calls == 1);
    CHECK(s.last_insert_root == "$root");
    CHECK(s.last_insert_idx == 3);
}

TEST_CASE("handle_thread_removed_ui_ dispatches when room+root match", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    auto t = s.compute_thread_transition_(
        tesseract::ThreadPanelController::ThreadPanel::Closed,
        tesseract::ThreadPanelController::ThreadPanel::Closed, {},
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root");
    s.main_room_pane_->apply_thread_transition_(t);

    s.handle_thread_removed_ui_("!r:x", "$root", 2);
    CHECK(s.remove_calls == 1);
    CHECK(s.last_remove_idx == 2);
}

TEST_CASE("Closing the thread panel clears pending find-in-thread search state",
          "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    auto open = s.compute_thread_transition_(
        tesseract::ThreadPanelController::ThreadPanel::Closed,
        tesseract::ThreadPanelController::ThreadPanel::Closed, {},
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root");
    s.main_room_pane_->apply_thread_transition_(open);
    s.thread_search_matches_.push_back({});
    s.thread_search_current_ = 0;
    s.thread_search_pending_[1] = "query";

    auto close = s.compute_thread_transition_(
        s.main_room_pane_->thread_panel(), s.main_room_pane_->thread_panel_prev(),
        s.main_room_pane_->thread_root(),
        tesseract::ThreadPanelController::ThreadTrigger::CloseThread, {});
    s.main_room_pane_->apply_thread_transition_(close);

    CHECK(s.thread_search_matches_.empty());
    CHECK(s.thread_search_current_ == -1);
    CHECK(s.thread_search_pending_.empty());
}

TEST_CASE("Opening a different thread clears pending find-in-thread search state",
          "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    auto open1 = s.compute_thread_transition_(
        tesseract::ThreadPanelController::ThreadPanel::Closed,
        tesseract::ThreadPanelController::ThreadPanel::Closed, {},
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root1");
    s.main_room_pane_->apply_thread_transition_(open1);
    s.thread_search_matches_.push_back({});
    s.thread_search_current_ = 0;

    auto open2 = s.compute_thread_transition_(
        s.main_room_pane_->thread_panel(), s.main_room_pane_->thread_panel_prev(),
        s.main_room_pane_->thread_root(),
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root2");
    s.main_room_pane_->apply_thread_transition_(open2);

    CHECK(s.thread_search_matches_.empty());
    CHECK(s.thread_search_current_ == -1);
}

TEST_CASE("Toggling the threads button is callable with null client", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane pane(s);
    // No client_ wired → the applier short-circuits the SDK calls but still
    // updates local thread_panel_ state. Smoke-validates the public API.
    auto open = s.compute_thread_transition_(
        s.main_room_pane_->thread_panel(), s.main_room_pane_->thread_panel_prev(),
        s.main_room_pane_->thread_root(),
        tesseract::ThreadPanelController::ThreadTrigger::ToggleList, {});
    s.main_room_pane_->apply_thread_transition_(open);
    CHECK(s.main_room_pane_->thread_panel() == tesseract::ThreadPanelController::ThreadPanel::List);

    auto close = s.compute_thread_transition_(
        s.main_room_pane_->thread_panel(), s.main_room_pane_->thread_panel_prev(),
        s.main_room_pane_->thread_root(),
        tesseract::ThreadPanelController::ThreadTrigger::ToggleList, {});
    s.main_room_pane_->apply_thread_transition_(close);
    CHECK(s.main_room_pane_->thread_panel() ==
          tesseract::ThreadPanelController::ThreadPanel::Closed);
}

TEST_CASE("find-in-thread belongs to the window that asked for it", "[shell][thread_panel]")
{
    ShellThreadPanelTestShell s;
    s.current_room_id_ = "!r:x";
    AttachedPane main_pane(s);

    auto pop_view = tk::create_root_widget<tesseract::views::RoomView>(nullptr);
    RoomPane pop(RoomPane::Deps{.shell = &s, .repaint = [] {}, .relayout = [] {}}, "!p:x");
    pop.attach({.room_view = pop_view.get()});

    REQUIRE(pop_view->on_thread_search_query);
    pop_view->on_thread_search_query("needle");
    CHECK(s.thread_search_pane_ == &pop);

    // The main window's thread panel changing leaves the pop-out's search alone.
    s.thread_search_matches_.push_back({});
    auto open = s.compute_thread_transition_(
        tesseract::ThreadPanelController::ThreadPanel::Closed,
        tesseract::ThreadPanelController::ThreadPanel::Closed, {},
        tesseract::ThreadPanelController::ThreadTrigger::OpenFromMain, "$root");
    s.main_room_pane_->apply_thread_transition_(open);
    CHECK(s.thread_search_matches_.size() == 1);
}
