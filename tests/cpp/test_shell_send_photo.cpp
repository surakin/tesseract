// Photo preparation (decode, scale, re-encode, metadata strip) must not run on
// the UI thread, and attachments must leave in the order they were sent.

#include <catch2/catch_test_macros.hpp>

#include "app/RoomPane.h"
#include "app/ShellBase.h"
#include "room_pane_test_access.h"
#include "shell_test_double.h"
#include "tk_test_host.h"
#include "views/RoomView.h"
#include "views/PopoutRoomWidget.h"

#include <tesseract/client.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using tesseract::RoomPane;

namespace
{

struct PhotoShell : tesseract::test::TestShellBase
{
    using tesseract::ShellBase::active_account_;
    int status_messages = 0;
    void on_show_status_message_ui_(const std::string&) override
    {
        ++status_messages;
    }

    void apply_thread_messages_(const std::string&, std::vector<tesseract::views::MessageRowData>,
                                bool) override
    {
    }
    void apply_thread_message_insert_(const std::string&, std::size_t,
                                      tesseract::views::MessageRowData) override
    {
    }
    void apply_thread_message_remove_(const std::string&, std::size_t) override
    {
    }
    using ShellBase::client_;
    using ShellBase::send_pipeline_;
    using ShellBase::upload_drafts_;
};

struct EncodingHost : TestHost
{
    EncodingHost() : TestHost(nullptr)
    {
    }
    tk::EncodedImage encode_for_send(const std::uint8_t*, std::size_t, bool) override
    {
        ++calls;
        if (std::this_thread::get_id() == ui_thread)
        {
            ++calls_on_ui_thread;
        }
        if (undecodable)
        {
            return {};
        }
        return {{1}, "image/jpeg", 1, 1};
    }
    const std::thread::id ui_thread = std::this_thread::get_id();
    std::atomic<int> calls{0};
    std::atomic<int> calls_on_ui_thread{0};
    bool undecodable = false;
};

struct Fixture
{
    tesseract::Client client;
    EncodingHost host;
    PhotoShell shell;
    std::unique_ptr<tesseract::views::RoomView> view =
        tk::create_root_widget<tesseract::views::RoomView>(nullptr);
    std::unique_ptr<RoomPane> pane;

    Fixture()
    {
        shell.client_ = &client;
        pane = std::make_unique<RoomPane>(
            RoomPane::Deps{.shell = &shell, .host = &host, .repaint = [] {}, .relayout = [] {}},
            "!r:x");
        tesseract::RoomPaneGalleryTestAccess::attach(*pane, view.get(), /*has_owner=*/false);
    }
    ~Fixture()
    {
        shell.drain_workers();
    }

    void send_photo()
    {
        view->on_send_image({1, 2, 3, 4}, "image/png", "p.png", "", 4, 4, false, "");
    }
};

} // namespace

TEST_CASE("a photo is prepared off the UI thread", "[shell][send]")
{
    Fixture f;
    f.send_photo();
    f.shell.drain_workers();

    CHECK(f.host.calls > 0);
    CHECK(f.host.calls_on_ui_thread == 0);
}

TEST_CASE("a gallery's photos are prepared off the UI thread", "[shell][send]")
{
    Fixture f;
    std::vector<tesseract::views::ComposeBar::PendingAttachment> items(2);
    for (auto& pa : items)
    {
        pa.kind = tesseract::views::ComposeBar::PendingAttachment::Kind::Image;
        pa.bytes = {1, 2, 3, 4};
        pa.mime = "image/png";
        pa.filename = "p.png";
    }
    f.view->on_send_gallery(std::move(items), "", "");
    f.shell.drain_workers();

    CHECK(f.host.calls > 0);
    CHECK(f.host.calls_on_ui_thread == 0);
}

TEST_CASE("attachments queue behind a photo that is being prepared", "[shell][send]")
{
    Fixture f;
    f.send_photo();
    f.view->on_send_video({1}, "video/mp4", "v.mp4", "", 1, 1, {}, 0, 0, 1, "");
    f.view->on_send_audio({1}, "audio/ogg", "a.ogg", "", 1, "");
    f.view->on_send_file({1}, "text/plain", "f.txt", "", "");

    // Completions are queued until drain_workers(), so all four are still out.
    CHECK(f.shell.send_pipeline_.outstanding("!r:x") == 4);
}

TEST_CASE("a photo that can't be sent leaves no upload pending", "[shell][send]")
{
    Fixture f;
    f.host.undecodable = true; // and the bytes are not strippable either
    f.send_photo();
    f.shell.drain_workers();

    CHECK(f.shell.upload_drafts_.empty());
}

TEST_CASE("saving a sticker from an encrypted room asks first", "[shell][sticker]")
{
    Fixture f;
    int asked = 0;
    f.view->set_confirm_provider(
        [&](tesseract::views::ConfirmDialog::Options, std::function<void()>)
        {
            ++asked;
        });
    f.view->on_save_sticker_requested("mxc://x/plain", "wave", "");
    CHECK(asked == 0);
    f.view->on_save_sticker_requested(R"({"file":"key"})", "wave", "");
    CHECK(asked == 1);
}

TEST_CASE("a confirmed sticker save never moves to another account", "[shell][sticker]")
{
    Fixture f;
    auto account = []
    {
        auto a = std::make_shared<tesseract::AccountSession>();
        a->client = std::make_unique<tesseract::Client>();
        return a;
    };
    std::function<void()> confirm;
    f.view->set_confirm_provider(
        [&](tesseract::views::ConfirmDialog::Options, std::function<void()> fn)
        {
            confirm = std::move(fn);
        });

    // Unchanged account: the save runs, and fails for want of a login.
    f.shell.active_account_ = account();
    f.view->on_save_sticker_requested(R"({"file":"key"})", "wave", "");
    confirm();
    f.shell.drain_workers();
    CHECK(f.shell.status_messages == 1);

    // The account asked about is gone by the time of the answer.
    f.view->on_save_sticker_requested(R"({"file":"key"})", "wave", "");
    f.shell.active_account_ = account();
    confirm();
    f.shell.drain_workers();
    CHECK(f.shell.status_messages == 1);
}

TEST_CASE("a file still loading is tied to the room and thread on screen", "[views][file_drop]")
{
    EncodingHost host;
    auto view = tk::create_root_widget<tesseract::views::RoomView>(&host);
    view->media_upload_limit_provider = []
    {
        return std::uint64_t{1234};
    };

    tesseract::RoomInfo a;
    a.id = "!a:x";
    view->set_room(a);
    const tk::FileTarget in_a = host.file_target();
    CHECK(in_a.upload_limit == 1234);
    view->set_room(a); // a refresh of the same room
    CHECK(host.file_target().key == in_a.key);

    view->set_thread_panel(tesseract::views::RoomView::ThreadPanelState::Open, "$root");
    CHECK(host.file_target().key != in_a.key);
    view->set_thread_panel(tesseract::views::RoomView::ThreadPanelState::Closed, "");
    CHECK(host.file_target().key == in_a.key);

    tesseract::RoomInfo b;
    b.id = "!b:x";
    view->set_room(b);
    CHECK(host.file_target().key != in_a.key);

    view.reset();
    CHECK(host.file_target().key.empty());
}

TEST_CASE("a file still loading is tied to the account on screen", "[shell][file_drop]")
{
    Fixture f;
    auto view = tk::create_root_widget<tesseract::views::RoomView>(&f.host);
    RoomPane pane(
        RoomPane::Deps{.shell = &f.shell, .host = &f.host, .repaint = [] {}, .relayout = [] {}},
        "!r:x");
    tesseract::RoomPaneGalleryTestAccess::attach(pane, view.get(), /*has_owner=*/false);
    tesseract::RoomInfo room;
    room.id = "!r:x";
    view->set_room(room);

    auto account = [&](const char* id)
    {
        auto a = std::make_shared<tesseract::AccountSession>();
        a->user_id = id;
        f.shell.active_account_ = std::move(a);
    };
    account("@a:x");
    const std::string as_a = f.host.file_target().key;
    account("@b:x"); // the same room, another account
    CHECK(f.host.file_target().key != as_a);
}

TEST_CASE("minimising a pop-out closes its camera", "[views][camera]")
{
    EncodingHost host;
    auto popout = tk::create_root_widget<tesseract::views::PopoutRoomWidget>(&host);
    const tk::KeyEvent escape{.key = tk::Key::Escape};

    popout->open_camera_overlay(
        []
        {
            return false;
        },
        {});
    popout->set_window_minimized(false);
    CHECK(popout->on_key_down(escape)); // still open: Escape closes it

    popout->open_camera_overlay(
        []
        {
            return false;
        },
        {});
    popout->set_window_minimized(true);
    CHECK_FALSE(popout->on_key_down(escape));
}

TEST_CASE("Escape closes a pop-out's room panels", "[views][popout]")
{
    EncodingHost host;
    auto popout = tk::create_root_widget<tesseract::views::PopoutRoomWidget>(&host);
    tesseract::RoomInfo room;
    room.id = "!r:x";
    popout->room_view()->set_room(room);
    auto* info = popout->room_view()->room_info_panel();
    info->open(room);
    REQUIRE(info->is_open());

    const tk::KeyEvent escape{.key = tk::Key::Escape};
    CHECK(popout->on_key_down(escape));
    CHECK_FALSE(info->is_open());
}

TEST_CASE("Export history is offered only where it can be done", "[views][popout]")
{
    EncodingHost host;
    auto view = tk::create_root_widget<tesseract::views::RoomView>(&host);
    auto* info = view->room_info_panel();
    CHECK_FALSE(info->export_available());
    view->set_export_history_provider([](std::string, std::string) {});
    CHECK(info->export_available());
}
