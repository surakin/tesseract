#include <catch2/catch_test_macros.hpp>

#include "shell_test_double.h"
#include "tk_test_surface.h"
#include "views/ConfirmDialog.h"
#include "views/MainAppWidget.h"

#include <tesseract/session_store.h>
#include <tesseract/settings.h>

#include <filesystem>
#include <fstream>

namespace
{
struct WarnShell : tesseract::test::TestShellBase
{
    using tesseract::ShellBase::active_account_;
    using tesseract::ShellBase::main_app_;
    using tesseract::ShellBase::warn_plaintext_secrets_;
};

void write_session_file(const std::string& user_id, const std::string& content)
{
    const auto dir = tesseract::SessionStore::account_dir(user_id);
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "session.json", std::ios::binary) << content;
}
} // namespace

TEST_CASE("a session saved to a file counts as unprotected", "[session][keyring]")
{
    using tesseract::SessionStore;
    CHECK_FALSE(SessionStore::secrets_unprotected("@nobody:x"));
    write_session_file("@plain:x", R"({"access_token":"t"})");
    CHECK(SessionStore::secrets_unprotected("@plain:x"));
}

TEST_CASE("the unencrypted sign-in notice is shown until acknowledged", "[shell][keyring]")
{
    auto& shown = tesseract::Settings::instance().plaintext_secrets_notice_shown;
    shown = false;
    write_session_file("@warn:x", R"({"access_token":"t"})");

    auto surface = TestSurface::create(1000, 700);
    auto app = tk::create_root_widget<tesseract::views::MainAppWidget>(nullptr);
    WarnShell s;
    s.main_app_ = app.get();
    s.active_account_ = std::make_shared<tesseract::AccountSession>();
    s.active_account_->user_id = "@warn:x";

    s.warn_plaintext_secrets_();
    REQUIRE(app->confirm_dialog()->is_open());
    CHECK_FALSE(shown);

    // Closed without an answer, it comes back.
    app->confirm_dialog()->cancel();
    REQUIRE_FALSE(app->confirm_dialog()->is_open());
    s.warn_plaintext_secrets_();
    REQUIRE(app->confirm_dialog()->is_open());

    // Acknowledged, it does not.
    app->confirm_dialog()->confirm();
    CHECK(shown);
    s.warn_plaintext_secrets_();
    CHECK_FALSE(app->confirm_dialog()->is_open());
    s.drain_workers();
}
