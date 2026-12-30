#include <catch2/catch_test_macros.hpp>

#include "view_test_util.h"
#include "views/QRGrantView.h"

#include <tesseract/client.h>

#include <functional>
#include <memory>
#include <vector>
#include <string>

using tesseract::views::QRGrantView;

namespace
{

struct QrStage : vt::Stage
{
    std::unique_ptr<QRGrantView> view = tk::create_root_widget<QRGrantView>(&host);
    // never logged in: every grant step fails
    std::shared_ptr<tesseract::Client> client = std::make_shared<tesseract::Client>();
    int relayouts = 0;
    QrStage()
    {
        view->set_post_to_ui(
            [](std::function<void()> f)
            {
                f();
            });
        view->set_run_async(
            [](std::function<void()> f)
            {
                f();
            });
        view->set_relayout(
            [this]
            {
                ++relayouts;
            });
        view->set_client(client);
        mount(*view, {0, 0, 600, 600});
    }
    void run()
    {
        relayout_paint(*view, {0, 0, 600, 600});
    }
};

} // namespace

TEST_CASE("QRGrantView starts in Loading and shows no action buttons", "[tk][view][qr_grant]")
{
    QrStage s;
    CHECK_FALSE(vt::has_name(*s.view, "Confirm"));
    CHECK_FALSE(vt::has_name(*s.view, "Try again"));
    CHECK_FALSE(vt::has_name(*s.view, "Close"));
    CHECK(s.view->visible());
}

TEST_CASE("QRGrantView start without a client is a no-op", "[tk][view][qr_grant]")
{
    auto view = tk::create_root_widget<QRGrantView>(nullptr);
    view->start();
    view->shutdown();
    SUCCEED();
}

TEST_CASE("QRGrantView a failed grant surfaces the error with retry/close", "[tk][view][qr_grant]")
{
    QrStage s;
    int cancelled = 0;
    s.view->set_on_cancel(
        [&]
        {
            ++cancelled;
        });
    s.view->start();
    s.run();
    CHECK(s.relayouts >= 2); // Loading, then Error
    REQUIRE(vt::has_name(*s.view, "Try again"));
    REQUIRE(vt::has_name(*s.view, "Close")); // Cancel relabelled to Close

    const int before = s.relayouts;
    REQUIRE(vt::press(*s.view, "Try again"));
    CHECK(s.relayouts > before);
    s.run();

    REQUIRE(vt::press(*s.view, "Close"));
    CHECK(cancelled == 1);
}

TEST_CASE("QRGrantView shutdown, theme change and visibility are safe", "[tk][view][qr_grant]")
{
    QrStage s;
    s.view->start();
    auto token = s.view->generation_token();
    s.view->on_theme_changed(tk::Theme::dark());
    s.view->set_visible(false);
    s.view->set_visible(true);
    s.view->shutdown();
    CHECK_FALSE(token.expired());
    s.run();
}

TEST_CASE("QRGrantView only opens https verification URIs", "[tk][view][qr_grant]")
{
    CHECK(QRGrantView::is_secure_auth_uri("https://auth.example.org/device?code=1"));
    CHECK(QRGrantView::is_secure_auth_uri("HTTPS://auth.example.org"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri(""));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri("https://"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri("https:///path"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri("http://auth.example.org"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri("file:///etc/passwd"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri("javascript:alert(1)"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri("com.example.app://callback"));
    CHECK_FALSE(QRGrantView::is_secure_auth_uri(" https://auth.example.org"));
}

TEST_CASE("a QR grant step that runs after its view is gone does nothing", "[tk][view][qr_grant]")
{
    vt::Stage stage;
    auto view = tk::create_root_widget<QRGrantView>(&stage.host);
    auto client = std::make_shared<tesseract::Client>();
    std::vector<std::function<void()>> tasks;
    int posts = 0;
    view->set_post_to_ui(
        [&posts](std::function<void()>)
        {
            ++posts;
        });
    view->set_run_async(
        [&tasks](std::function<void()> f)
        {
            tasks.push_back(std::move(f));
        });
    view->set_client(client);
    view->start();
    REQUIRE(tasks.size() == 1);
    // The queued task keeps the account's client alive.
    CHECK(client.use_count() > 1);

    view.reset();
    tasks.front()();
    CHECK(posts == 0);
}
