// ShellBase_accounts.cpp pieces that need no network: the sync-error state
// machine, delayed sync restarts, the account picker routing and the
// dedicated-window bookkeeping.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "app/ShellBase.h"
#include "settings_guard.h"
#include "shell_test_double.h"
#include "tk_test_surface.h"
#include "views/ConfirmDialog.h"
#include "views/MainAppWidget.h"

#include <tesseract/account_session.h>
#include <tesseract/client.h>
#include <tesseract/session_store.h>

#include <chrono>
#include <fstream>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using tesseract::ShellBase;

namespace
{

struct AccountsShell : tesseract::test::TestShellBase
{
    AccountsShell() = default;
    explicit AccountsShell(tesseract::AccountManager& am) : TestShellBase(am)
    {
    }
    ~AccountsShell() override
    {
        pool_.drain();
        mut_pool_.drain();
        media_prefetch_pool_.drain();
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
    void post_to_ui_after_(int ms, std::function<void()> fn) override
    {
        delayed.emplace_back(ms, std::move(fn));
    }
    std::vector<std::pair<int, std::function<void()>>> delayed;
    // The status line also schedules its own auto-clear timer; count only
    // posts with the given delay.
    int restarts_scheduled(int ms) const
    {
        int n = 0;
        for (const auto& d : delayed)
        {
            n += d.first == ms ? 1 : 0;
        }
        return n;
    }

    void on_show_status_message_ui_(const std::string& m) override
    {
        status.push_back(m);
    }
    std::vector<std::string> status;

    void request_relogin_(const std::string& uid) override
    {
        relogins.push_back(uid);
        if (real_relogin)
        {
            ShellBase::request_relogin_(uid);
        }
    }
    bool real_relogin = false;
    using ShellBase::main_app_;
    using ShellBase::notify_unreadable_accounts_;
    using ShellBase::RestoreResult;
    void logout_active_account_ui_() override
    {
        logout_active_account_impl_();
    }
    std::vector<std::string> relogins;

    void switch_active_account_(const std::string& uid) override
    {
        switched.push_back(uid);
    }
    std::vector<std::string> switched;

    void spawn_main_window_(std::shared_ptr<tesseract::AccountSession> s) override
    {
        spawned.push_back(s->user_id);
        spawned_ids.push_back(spawn_entry_id_);
    }
    std::vector<std::string> spawned;
    std::vector<int> spawned_ids;

    bool is_ctrl_held_() const override
    {
        return ctrl;
    }
    bool ctrl = false;

    void raise_and_activate_() override
    {
        ++raised;
    }
    int raised = 0;

    using ShellBase::account_manager_;
    using ShellBase::active_account_;
    using ShellBase::claim_dedicated_for_active_;
    using ShellBase::client_;
    using ShellBase::handle_sync_error_impl_;
    using ShellBase::mut_pool_;
    using ShellBase::is_pinned_window_;
    using ShellBase::is_secondary_window_startup_;
    using ShellBase::forget_window_;
    using ShellBase::my_user_id_;
    using ShellBase::restore_open_windows_;
    using ShellBase::saved_startup_account_;
    using ShellBase::spawn_entry_id_;
    using ShellBase::window_id_;
    using ShellBase::save_window_geometry_;
    using ShellBase::saved_window_geometry_;
    using ShellBase::on_account_picker_select_;
    using ShellBase::release_dedicated_for_active_;
    using ShellBase::restart_account_sync_;
    using ShellBase::schedule_sync_restart_;
    using ShellBase::set_initial_account;
};

std::shared_ptr<tesseract::AccountSession> acct(const std::string& uid, bool with_client)
{
    auto s = std::make_shared<tesseract::AccountSession>();
    s->user_id = uid;
    if (with_client)
    {
        s->client = std::make_unique<tesseract::Client>();
    }
    return s;
}

} // namespace

TEST_CASE("a terminal sync error stops sync and schedules a delayed restart",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    auto a = acct("@a:x", true);
    a->sync_started = true;
    s.account_manager_.add_account(a);

    s.handle_sync_error_impl_("sync_error", "@a:x", "", false);
    REQUIRE(s.status.size() == 1);
    CHECK_FALSE(a->sync_started);
    CHECK(s.restarts_scheduled(5000) == 1);
    CHECK(s.relogins.empty());
}

TEST_CASE("a sync that failed to start is retried and the reason stays up",
          "[shell][accounts][sync_error]")
{
    for (const char* context : {"sync_init", "event_cache_init"})
    {
        AccountsShell s;
        auto a = acct("@a:x", true);
        a->sync_started = true;
        s.account_manager_.add_account(a);

        s.handle_sync_error_impl_(context, "@a:x", "disk full", false);
        REQUIRE(s.status.size() == 1);
        CHECK(s.status[0].find("disk full") != std::string::npos);
        CHECK_FALSE(a->sync_started);
        CHECK(s.restarts_scheduled(5000) == 1);
        s.handle_sync_error_impl_(context, "@a:x", "disk full", false);
        CHECK(s.restarts_scheduled(10000) == 1);
        CHECK(s.relogins.empty());
    }
}

TEST_CASE("repeated terminal sync errors back off, capped at five minutes",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    auto a = acct("@a:x", true);
    s.account_manager_.add_account(a);

    s.handle_sync_error_impl_("sync_error", "@a:x", "", false);
    s.handle_sync_error_impl_("sync_error", "@a:x", "", false);
    CHECK(s.restarts_scheduled(10000) == 1);
    for (int i = 0; i < 10; ++i)
    {
        s.handle_sync_error_impl_("sync_error", "@a:x", "", false);
    }
    CHECK(s.restarts_scheduled(300000) == 6); // attempts 7 through 12
}

TEST_CASE("a terminal sync error for an unknown account only shows the status",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    s.handle_sync_error_impl_("sync_error", "@ghost:x", "", false);
    CHECK(s.status.size() == 1);
    CHECK(s.restarts_scheduled(5000) == 0);
}

TEST_CASE("an unrecoverable auth error stops the account and asks to log in again",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    auto a = acct("@a:x", true);
    a->sync_started = true;
    s.account_manager_.add_account(a);

    // Not a soft logout: no restore attempt.
    s.handle_sync_error_impl_("sync_auth_error", "@a:x", "", false);
    CHECK_FALSE(a->sync_started);
    CHECK(s.relogins == std::vector<std::string>{"@a:x"});
    REQUIRE(s.status.size() == 1);
    CHECK(s.status[0].find("log in again") != std::string::npos);
}

TEST_CASE("a soft logout with no stored session falls through to relogin",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    auto a = acct("@nostored:x", true);
    s.account_manager_.add_account(a);
    s.handle_sync_error_impl_("sync_auth_error", "@nostored:x", "", true);
    CHECK(s.relogins == std::vector<std::string>{"@nostored:x"});
}

TEST_CASE("a soft logout whose restore fails keeps the account and its stored keys",
          "[shell][accounts][sync_error][keychain]")
{
    // A store-key account (the wrapper form). restore_session fails here (no
    // network, bogus session), which used to wipe the account's crypto store
    // and force a fresh login; now it must leave everything in place.
    const std::string uid = "@softlogout:x";
    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, R"({"bogus":true})", {1, 2, 3, 4}));
    {
        AccountsShell s;
        auto a = acct(uid, true);
        a->sync_started = true;
        s.account_manager_.add_account(a);

        s.handle_sync_error_impl_("sync_auth_error", uid, "", true);
        s.drain_workers();

        CHECK(s.relogins.empty());
        CHECK_FALSE(a->sync_started);
        REQUIRE_FALSE(s.status.empty());
        CHECK(s.status.back().find("Couldn't reconnect") != std::string::npos);
        // Credentials and the store key are untouched.
        auto kept = tesseract::SessionStore::load_account_with_key(uid);
        REQUIRE(kept.has_value());
        CHECK(kept->store_key == std::vector<uint8_t>{1, 2, 3, 4});
    }
    tesseract::SessionStore::clear_account(uid);
}

TEST_CASE("a soft logout with an unreadable session keeps the account",
          "[shell][accounts][sync_error][keychain]")
{
    // The marker says the session is in the keyring, which has nothing to give
    // (locked, or the prompt was dismissed). Neither path that deletes the
    // account's store may run.
    const std::string uid = "@unreadable:x";
    const auto dir = tesseract::SessionStore::account_dir(uid);
    const auto store_file = tesseract::SessionStore::sdk_store_dir(uid) / "db.sqlite";
    std::filesystem::create_directories(store_file.parent_path());
    std::ofstream(dir / "session.json") << R"({"v":2})";
    std::ofstream(store_file) << "x";
    {
        AccountsShell s;
        auto a = acct(uid, true);
        a->sync_started = true;
        s.account_manager_.add_account(a);

        s.handle_sync_error_impl_("sync_auth_error", uid, "", true);
        s.drain_workers();

        CHECK(s.relogins.empty());
        CHECK_FALSE(a->sync_started);
        REQUIRE_FALSE(s.status.empty());
        CHECK(s.status.back().find("Unlock your keyring") != std::string::npos);
        CHECK(std::filesystem::exists(store_file));
    }
    tesseract::SessionStore::clear_account(uid);
}

TEST_CASE("an expired session signs the account out but keeps its data",
          "[shell][accounts][sync_error][keychain]")
{
    // The store may hold the only copy of the message keys: the server ending
    // the session must not delete it.
    const bool active = GENERATE(false, true);
    CAPTURE(active);
    const std::string uid = "@expired:x";
    const auto store_file = tesseract::SessionStore::sdk_store_dir(uid) / "db.sqlite";
    std::filesystem::create_directories(store_file.parent_path());
    std::ofstream(store_file) << "x";
    tesseract::SessionStore::AccountIndex index;
    index.user_ids = {uid};
    index.active_user_id = uid;
    REQUIRE(tesseract::SessionStore::save_index(index));
    {
        AccountsShell s;
        s.real_relogin = true;
        auto a = acct(uid, true);
        a->client->set_data_dir(tesseract::SessionStore::sdk_store_dir(uid).string());
        s.account_manager_.add_account(a);
        if (active)
        {
            s.active_account_ = a;
        }
        a.reset();

        s.handle_sync_error_impl_("sync_auth_error", uid, "", false);
        s.drain_workers();

        CHECK(s.relogins == std::vector<std::string>{uid});
        CHECK_FALSE(s.account_manager_.find(uid));
        CHECK(std::filesystem::exists(store_file));
        CHECK(tesseract::SessionStore::load_index().user_ids == std::vector<std::string>{uid});
    }
    tesseract::SessionStore::clear_account(uid);
    tesseract::SessionStore::save_index({});
}

TEST_CASE("an unreadable account is reported even when others restored",
          "[shell][accounts][restore]")
{
    AccountsShell s;
    AccountsShell::RestoreResult result;
    result.any_accounts = true;
    s.notify_unreadable_accounts_(result);
    CHECK(s.status.empty());

    result.unreadable_session_user_ids = {"@locked:x"};
    s.notify_unreadable_accounts_(result);
    REQUIRE(s.status.size() == 1);
    CHECK(s.status[0].find("@locked:x") != std::string::npos);
}

TEST_CASE("an auth error for an unknown account still requests relogin",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    s.handle_sync_error_impl_("sync_auth_error", "@ghost:x", "", true);
    CHECK(s.relogins == std::vector<std::string>{"@ghost:x"});
}

TEST_CASE("other sync errors surface their description", "[shell][accounts][sync_error]")
{
    AccountsShell s;
    s.handle_sync_error_impl_("something_else", "@a:x", "server on fire", false);
    CHECK(s.status == std::vector<std::string>{"server on fire"});
    CHECK(s.relogins.empty());
}

TEST_CASE("restart_account_sync_ only restarts an idle account with a client",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    auto already = acct("@running:x", true);
    already->sync_started = true;
    auto no_client = acct("@noclient:x", false);
    s.account_manager_.add_account(already);
    s.account_manager_.add_account(no_client);

    s.restart_account_sync_("@running:x");
    s.restart_account_sync_("@noclient:x");
    s.restart_account_sync_("@ghost:x");
    CHECK(already->sync_started);
    CHECK_FALSE(no_client->sync_started);
}

TEST_CASE("schedule_sync_restart_ posts the restart after the given delay",
          "[shell][accounts][sync_error]")
{
    AccountsShell s;
    s.schedule_sync_restart_("@a:x", 1234);
    REQUIRE(s.delayed.size() == 1);
    CHECK(s.delayed[0].first == 1234);
    // Running it for an unknown account is harmless.
    CHECK_NOTHROW(s.delayed[0].second());
}

TEST_CASE("the account picker raises a window that already shows the account",
          "[shell][accounts][picker]")
{
    AccountsShell owner;
    AccountsShell s;
    // Same AccountManager would be needed for a shared registry; each double
    // owns its own, so register the owner window in s's manager.
    s.account_manager_.add_account(acct("@a:x", false));
    s.account_manager_.set_dedicated("@a:x", &owner);
    s.on_account_picker_select_("@a:x");
    CHECK(owner.raised == 1);
    CHECK(s.switched.empty());
    s.account_manager_.clear_dedicated("@a:x");
}

TEST_CASE("the account picker raises a window showing the account, else switches",
          "[shell][accounts][picker]")
{
    tesseract::AccountManager am;
    AccountsShell s(am), other(am);
    am.register_window(&s);
    am.register_window(&other);
    auto a = acct("@a:x", false);
    auto b = acct("@b:x", false);
    am.add_account(a);
    am.add_account(b);
    other.active_account_ = a; // shown there, no dedicated mapping

    s.on_account_picker_select_("@a:x");
    CHECK(other.raised == 1);
    CHECK(s.switched.empty());

    // Signed in but shown nowhere: this window takes it.
    s.on_account_picker_select_("@b:x");
    CHECK(other.raised == 1);
    CHECK(s.switched == std::vector<std::string>{"@b:x"});
    am.unregister_window(&s);
    am.unregister_window(&other);
}

TEST_CASE("the account picker does not raise itself", "[shell][accounts][picker]")
{
    AccountsShell s;
    s.account_manager_.add_account(acct("@a:x", false));
    s.account_manager_.set_dedicated("@a:x", &s);
    s.on_account_picker_select_("@a:x");
    CHECK(s.raised == 0);
    CHECK(s.switched.empty());
    s.account_manager_.clear_dedicated("@a:x");
}

TEST_CASE("Ctrl-click opens the account in a new window", "[shell][accounts][picker]")
{
    AccountsShell s;
    s.account_manager_.add_account(acct("@a:x", false));
    s.ctrl = true;
    s.on_account_picker_select_("@a:x");
    CHECK(s.spawned == std::vector<std::string>{"@a:x"});
    CHECK(s.switched.empty());
    // Unknown account under Ctrl: nothing.
    s.on_account_picker_select_("@ghost:x");
    CHECK(s.spawned.size() == 1);
}

TEST_CASE("a pinned window opens the chosen account elsewhere", "[shell][accounts][picker]")
{
    AccountsShell s;
    s.account_manager_.add_account(acct("@a:x", false));
    s.is_pinned_window_ = true;
    s.on_account_picker_select_("@a:x");
    CHECK(s.spawned == std::vector<std::string>{"@a:x"});
    CHECK(s.switched.empty());
}

TEST_CASE("a normal window switches to the chosen account", "[shell][accounts][picker]")
{
    AccountsShell s;
    s.account_manager_.add_account(acct("@a:x", false));
    s.on_account_picker_select_("@a:x");
    CHECK(s.switched == std::vector<std::string>{"@a:x"});
}

TEST_CASE("secondary-window startup reuses restored accounts", "[shell][accounts]")
{
    AccountsShell s;
    CHECK_FALSE(s.is_secondary_window_startup_()); // empty manager
    auto a = acct("@a:x", false);
    s.account_manager_.add_account(a);
    CHECK_FALSE(s.is_secondary_window_startup_()); // nothing pinned yet
    s.set_initial_account(a);
    CHECK(s.is_secondary_window_startup_());
    tesseract::Client c;
    s.client_ = &c;
    CHECK_FALSE(s.is_secondary_window_startup_()); // already bound
}

TEST_CASE("dedicated-window claim never steals another live window's account", "[shell][accounts]")
{
    AccountsShell mine;
    AccountsShell other;
    mine.account_manager_.add_account(acct("@a:x", false));
    mine.set_initial_account(mine.account_manager_.find("@a:x"));

    mine.claim_dedicated_for_active_();
    CHECK(mine.account_manager_.dedicated_window("@a:x") == &mine);

    // Someone else owns it: a claim is a no-op.
    mine.account_manager_.set_dedicated("@a:x", &other);
    mine.claim_dedicated_for_active_();
    CHECK(mine.account_manager_.dedicated_window("@a:x") == &other);

    // Releasing something we don't own leaves it alone.
    mine.release_dedicated_for_active_();
    CHECK(mine.account_manager_.dedicated_window("@a:x") == &other);

    mine.account_manager_.set_dedicated("@a:x", &mine);
    mine.release_dedicated_for_active_();
    CHECK(mine.account_manager_.dedicated_window("@a:x") == nullptr);
}

TEST_CASE("startup takes the first saved window and reopens the others",
          "[shell][accounts][windows]")
{
    tesseract::test::SettingsGuard guard;
    auto& wins = tesseract::Settings::instance().open_windows;
    wins = {{1, "@a:x", {1, 2, 300, 400, 0, true}},
            {2, "@b:x", {10, 20, 800, 600, 0, true}},
            {3, "@gone:x", {}},
            {4, "@a:x", {}}}; // @a is already open in the startup window

    AccountsShell s;
    s.account_manager_.add_account(acct("@a:x", false));
    s.account_manager_.add_account(acct("@b:x", false));
    CHECK(s.saved_startup_account_() == "@a:x");
    s.set_initial_account(s.account_manager_.find("@a:x"));

    s.restore_open_windows_();
    CHECK(s.window_id_ == 1);
    CHECK(s.spawned == std::vector<std::string>{"@b:x"});
    CHECK(s.spawned_ids == std::vector<int>{2});
    REQUIRE(wins.size() == 2);
    CHECK(wins[0].id == 1);
    CHECK(wins[1].id == 2);

    // One-shot.
    s.restore_open_windows_();
    CHECK(s.spawned.size() == 1);
}

TEST_CASE("startup with no saved windows adopts the legacy main geometry",
          "[shell][accounts][windows]")
{
    tesseract::test::SettingsGuard guard;
    auto& cfg = tesseract::Settings::instance();
    cfg.open_windows.clear();
    cfg.main_window_geometry = {5, 6, 700, 500, 0, true};

    AccountsShell s;
    s.account_manager_.add_account(acct("@a:x", false));
    s.set_initial_account(s.account_manager_.find("@a:x"));
    CHECK(s.saved_startup_account_().empty());
    s.restore_open_windows_();
    REQUIRE(cfg.open_windows.size() == 1);
    CHECK(cfg.open_windows[0].user_id == "@a:x");
    CHECK(cfg.open_windows[0].geometry.w == 700);
}

TEST_CASE("each window saves its own geometry", "[shell][accounts][windows]")
{
    tesseract::test::SettingsGuard guard;
    auto& cfg = tesseract::Settings::instance();
    cfg.open_windows = {{1, "@a:x", {}}, {2, "@b:x", {}}};

    AccountsShell first;
    first.window_id_ = 1;
    AccountsShell second;
    second.window_id_ = 2;
    first.save_window_geometry_(1, 2, 300, 400);
    second.save_window_geometry_(5, 6, 700, 500, 96);
    CHECK(cfg.open_windows[0].geometry.w == 300);
    CHECK(cfg.open_windows[1].geometry.w == 700);
    CHECK(cfg.open_windows[1].geometry.dpi == 96);
    CHECK(second.saved_window_geometry_().x == 5);
}

TEST_CASE("closing a window forgets it unless the app quits or it is the last",
          "[shell][accounts][windows]")
{
    tesseract::test::SettingsGuard guard;
    auto& cfg = tesseract::Settings::instance();
    cfg.open_windows = {{1, "@a:x", {}}, {2, "@b:x", {}}};

    AccountsShell first;
    AccountsShell second(first.account_manager_);
    first.account_manager_.register_window(&first);
    first.account_manager_.register_window(&second);
    second.window_id_ = 2;

    // Last open window: closing it is quitting, so the list stays.
    first.window_id_ = 1;
    first.account_manager_.unregister_window(&first);
    first.forget_window_();
    CHECK(cfg.open_windows.size() == 2);

    // A window closed while another stays open is forgotten, and a late
    // resize does not bring it back.
    first.account_manager_.register_window(&first);
    second.forget_window_();
    REQUIRE(cfg.open_windows.size() == 1);
    CHECK(cfg.open_windows[0].id == 1);
    second.save_window_geometry_(5, 6, 700, 500);
    CHECK(cfg.open_windows.size() == 1);

    // Quitting keeps everything.
    cfg.open_windows.push_back({3, "@c:x", {}});
    second.window_id_ = 3;
    second.account_manager_.set_app_quitting();
    second.forget_window_();
    CHECK(cfg.open_windows.size() == 2);

    first.account_manager_.unregister_window(&first);
    first.account_manager_.unregister_window(&second);
}

TEST_CASE("callbacks kept on an account find a window that is still open",
          "[shell][accounts][windows]")
{
    AccountsShell first;
    AccountsShell second(first.account_manager_);
    first.account_manager_.register_window(&first);
    first.account_manager_.register_window(&second);
    CHECK(AccountsShell::live_window_(first.account_manager_) == &first);

    first.account_manager_.unregister_window(&second);
    CHECK(AccountsShell::live_window_(first.account_manager_) == &first);

    first.account_manager_.unregister_window(&first);
    CHECK(AccountsShell::live_window_(first.account_manager_) == nullptr);
}

TEST_CASE("destroying a window takes its media controls with it", "[shell][accounts][windows]")
{
    AccountsShell first;
    auto& hub = first.account_manager_.media_playback_hub();
    int presses = 0;
    {
        AccountsShell second(first.account_manager_);
        tesseract::NowPlaying np;
        np.kind = tesseract::NowPlaying::Kind::Voice;
        tesseract::MediaPlaybackHub::Controls controls;
        controls.play = [&presses]
        {
            ++presses;
        };
        hub.report(np, controls, &second);
    }
    hub.play();
    CHECK(presses == 0);
    CHECK(hub.current().kind == tesseract::NowPlaying::Kind::None);
}

TEST_CASE("a repeated expiry keeps the account's prompt answerable",
          "[shell][accounts][sync_error][keychain]")
{
    const std::string uid = "@twice:x";
    tesseract::SessionStore::AccountIndex index;
    index.user_ids = {uid};
    index.active_user_id = uid;
    REQUIRE(tesseract::SessionStore::save_index(index));
    {
        auto surface = TestSurface::create(1000, 700);
        auto app = tk::create_root_widget<tesseract::views::MainAppWidget>(nullptr);
        AccountsShell s;
        s.real_relogin = true;
        s.main_app_ = app.get();
        s.account_manager_.add_account(acct(uid, true));

        s.handle_sync_error_impl_("sync_auth_error", uid, "", false);
        REQUIRE(app->confirm_dialog()->is_open());
        s.handle_sync_error_impl_("sync_auth_error", uid, "", false);
        CHECK(app->confirm_dialog()->is_open());
        CHECK(s.account_manager_.find(uid));

        app->confirm_dialog()->confirm(); // "Remove account"
        s.drain_workers();
        CHECK_FALSE(s.account_manager_.find(uid));
        CHECK(tesseract::SessionStore::load_index().user_ids.empty());
        s.main_app_ = nullptr;
    }
    tesseract::SessionStore::clear_account(uid);
    tesseract::SessionStore::save_index({});
}
