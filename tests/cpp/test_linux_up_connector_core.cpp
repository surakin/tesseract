#include <vector>
#include <functional>
#include <tesseract/client.h>
#include <tesseract/session_store.h>
#include <filesystem>
#include <catch2/catch_test_macros.hpp>

#include "platform/linux/linux_up_connector_core.h"

using tesseract::up::extract_push_room_id;
using tesseract::up::normalize_gateway_url;
using tesseract::up::sanitize_token;

TEST_CASE("sanitize_token keeps alphanumerics and replaces the rest", "[linux_up]")
{
    CHECK(sanitize_token("@alice:example.org") == "_alice_example_org");
    CHECK(sanitize_token("abc123") == "abc123");
    CHECK(sanitize_token("").empty());
}

TEST_CASE("normalize_gateway_url accepts https endpoints", "[linux_up]")
{
    CHECK(normalize_gateway_url("https://push.example.org") ==
          "https://push.example.org/_matrix/push/v1/notify");
    CHECK(normalize_gateway_url("https://push.example.org/") ==
          "https://push.example.org/_matrix/push/v1/notify");
}

TEST_CASE("normalize_gateway_url keeps the port and drops path/query/fragment", "[linux_up]")
{
    CHECK(normalize_gateway_url("https://push.example.org:8443/up?x=1#f") ==
          "https://push.example.org:8443/_matrix/push/v1/notify");
    CHECK(normalize_gateway_url("https://push.example.org?x=1") ==
          "https://push.example.org/_matrix/push/v1/notify");
}

TEST_CASE("normalize_gateway_url accepts boundary ports and IPv6 literals", "[linux_up]")
{
    CHECK(normalize_gateway_url("https://push.example.org:65535/up") ==
          "https://push.example.org:65535/_matrix/push/v1/notify");
    CHECK(normalize_gateway_url("https://[::1]:8443/up") ==
          "https://[::1]:8443/_matrix/push/v1/notify");
}

TEST_CASE("normalize_gateway_url accepts an uppercase scheme", "[linux_up]")
{
    CHECK(normalize_gateway_url("HTTPS://push.example.org/up") ==
          "https://push.example.org/_matrix/push/v1/notify");
}

TEST_CASE("normalize_gateway_url accepts underscores in reg-name hosts", "[linux_up]")
{
    CHECK(normalize_gateway_url("https://my_host.lan/up") ==
          "https://my_host.lan/_matrix/push/v1/notify");
}

TEST_CASE("normalize_gateway_url rejects untrusted endpoints", "[linux_up]")
{
    CHECK_FALSE(normalize_gateway_url("http://push.example.org/up"));
    CHECK_FALSE(normalize_gateway_url("https:///up"));
    CHECK_FALSE(normalize_gateway_url("https://"));
    CHECK_FALSE(normalize_gateway_url("https://:8443/up"));
    CHECK_FALSE(normalize_gateway_url("https://user:pw@push.example.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.example.org/u p"));
    CHECK_FALSE(normalize_gateway_url("https://push.exa\nmple.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.example.org:80x/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.example.org:0/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.example.org:65536/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.example.org:99999/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.exa%mple.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.exa<mple.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://push.exa\"mple.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://push..example.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://-push.example.org/up"));
    CHECK_FALSE(normalize_gateway_url("https://[::1/up"));
    CHECK_FALSE(normalize_gateway_url("https://[zz::1]/up"));
    CHECK_FALSE(normalize_gateway_url("https://[abcd]/up"));
    CHECK_FALSE(normalize_gateway_url("javascript:alert(1)"));
    CHECK_FALSE(normalize_gateway_url(""));
}

TEST_CASE("extract_push_room_id reads notification.room_id", "[linux_up]")
{
    CHECK(extract_push_room_id(R"({"notification":{"room_id":"!abc:example.org","counts":{}}})") ==
          "!abc:example.org");
}

TEST_CASE("extract_push_room_id rejects malformed payloads", "[linux_up]")
{
    CHECK_FALSE(extract_push_room_id(R"({"other":1})"));
    CHECK_FALSE(extract_push_room_id(R"({"notification":{}})"));
    CHECK_FALSE(extract_push_room_id(R"({"notification":"x"})"));
    CHECK_FALSE(extract_push_room_id(R"({"notification":{"room_id":42}})"));
    CHECK_FALSE(extract_push_room_id(R"({"notification":{"room_id":""}})"));
    CHECK_FALSE(extract_push_room_id("not json"));
    CHECK_FALSE(extract_push_room_id(""));
}

TEST_CASE("the pusher is registered under the full endpoint", "[linux_up]")
{
    tesseract::Client client;
    tesseract::up::PusherCore core;
    REQUIRE(core.begin(&client, "@alice:example.org"));
    core.on_new_endpoint("https://ntfy.example.org/upAbC123?up=1");
    CHECK(core.pushkey() == "https://ntfy.example.org/upAbC123?up=1");
}

TEST_CASE("pusher requests run on the given executor, one at a time", "[linux_up]")
{
    tesseract::Client client;
    tesseract::up::PusherCore core;
    std::vector<std::function<void()>> jobs;
    core.set_runner(
        [&jobs](std::function<void()> fn)
        {
            jobs.push_back(std::move(fn));
        });
    REQUIRE(core.begin(&client, "@alice:example.org"));
    core.on_new_endpoint("https://ntfy.example.org/upAbC123?up=1");
    core.remove_pusher();

    // Nothing ran inline, and the second request waits behind the first.
    REQUIRE(jobs.size() == 1);
    jobs.front()();
    CHECK(jobs.size() == 1);
}

TEST_CASE("sign-out can wait for the pusher requests still queued", "[linux_up]")
{
    tesseract::Client client;
    tesseract::up::PusherCore core;
    std::vector<std::function<void()>> jobs;
    core.set_runner(
        [&jobs](std::function<void()> fn)
        {
            jobs.push_back(std::move(fn));
        });
    REQUIRE(core.begin(&client, "@alice:example.org"));
    core.on_new_endpoint("https://ntfy.example.org/upAbC123?up=1");

    CHECK_FALSE(core.wait_idle(std::chrono::milliseconds(0)));
    REQUIRE(jobs.size() == 1);
    jobs.front()();
    CHECK(core.wait_idle(std::chrono::milliseconds(0)));
}

TEST_CASE("a pusher job dropped by its pool does not stall later requests", "[linux_up]")
{
    tesseract::Client client;
    tesseract::up::PusherCore core;
    std::vector<std::function<void()>> jobs;
    core.set_runner(
        [&jobs](std::function<void()> fn)
        {
            jobs.push_back(std::move(fn));
        });
    REQUIRE(core.begin(&client, "@alice:example.org"));
    core.on_new_endpoint("https://ntfy.example.org/upAbC123?up=1");
    jobs.clear(); // as a pool does with what is still queued when it drains

    CHECK(core.wait_idle(std::chrono::milliseconds(0)));
    core.remove_pusher();
    CHECK(jobs.size() == 1);
}

TEST_CASE("the distributor token is random, private and kept per account", "[linux_up]")
{
    namespace fs = std::filesystem;
    tesseract::Client client;
    const std::string user = "@token:example.org";
    fs::remove(tesseract::SessionStore::account_dir(user) / "up_token");

    tesseract::up::PusherCore first;
    REQUIRE(first.begin(&client, user));
    const std::string token = first.token();
    CHECK(token.size() == 32);
    CHECK(token.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(first.retired_token() == sanitize_token(user));

    tesseract::up::PusherCore second;
    REQUIRE(second.begin(&client, user));
    CHECK(second.token() == token);
    CHECK(second.retired_token().empty());

    const auto perms =
        fs::status(tesseract::SessionStore::account_dir(user) / "up_token").permissions();
    CHECK((perms & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
}

TEST_CASE("each profile owns its own connector bus name", "[linux_up]")
{
    using tesseract::up::connector_bus_name;
    CHECK(connector_bus_name("") == "im.gnomos.Tesseract");
    CHECK(connector_bus_name("-work") == "im.gnomos.Tesseract._work");
    CHECK(connector_bus_name("-a b.c") == "im.gnomos.Tesseract._a_b_c");
}

TEST_CASE("only names with the distributor prefix are distributors", "[linux_up]")
{
    using tesseract::up::is_distributor_name;
    CHECK(is_distributor_name("org.unifiedpush.Distributor.ntfy"));
    CHECK_FALSE(is_distributor_name("org.freedesktop.Notifications"));
    CHECK_FALSE(is_distributor_name(":1.42"));
}

TEST_CASE("an endpoint arriving while notifications are off is unregistered", "[linux_up]")
{
    tesseract::Client client;
    tesseract::up::PusherCore core;
    std::vector<std::function<void()>> jobs;
    core.set_runner(
        [&jobs](std::function<void()> fn)
        {
            jobs.push_back(std::move(fn));
        });
    core.set_enabled(false);
    REQUIRE(core.begin(&client, "@alice:example.org"));
    // An earlier run may have registered it.
    core.on_new_endpoint("https://ntfy.example.org/upAbC123?up=1");
    CHECK(jobs.size() == 1);
}

TEST_CASE("replacing the guessable token removes its pusher from the homeserver, once",
          "[linux_up]")
{
    tesseract::Client client;
    const std::string user = "@retired:example.org";
    std::filesystem::remove(tesseract::SessionStore::account_dir(user) / "up_token");

    int requests = 0;
    const auto start = [&](tesseract::up::PusherCore& core)
    {
        core.set_runner(
            [&requests](std::function<void()> fn)
            {
                ++requests;
                fn();
            });
        REQUIRE(core.begin(&client, user));
    };

    tesseract::up::PusherCore first;
    start(first);
    CHECK(requests == 1);

    tesseract::up::PusherCore second;
    start(second);
    CHECK(requests == 1);
}
