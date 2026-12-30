#include <catch2/catch_test_macros.hpp>

#include <tesseract/child_env.h>

#if !defined(_WIN32)

#include "detached_launch.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

TEST_CASE("a launched program gets the proxy variables Tesseract was started with",
          "[launch][proxy]")
{
    namespace fs = std::filesystem;
    ::setenv("HTTPS_PROXY", "http://original:1", 1);
    ::unsetenv("HTTP_PROXY");
    tesseract::remember_launch_proxy_env();
    CHECK_FALSE(tesseract::proxy_env_overridden());
    ::setenv("HTTPS_PROXY", "http://user:secret@proxy:2", 1);
    ::setenv("HTTP_PROXY", "http://user:secret@proxy:2", 1);
    CHECK(tesseract::proxy_env_overridden());

    const fs::path dir = fs::temp_directory_path() / "tesseract-child-env-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path script = dir / "opener.sh";
    const fs::path out = dir / "out";
    std::ofstream(script) << "#!/bin/sh\nprintf '%s|%s' \"$HTTPS_PROXY\" "
                             "\"${HTTP_PROXY-unset}\" > \"$1.tmp\" && mv \"$1.tmp\" \"$1\"\n";
    fs::permissions(script, fs::perms::owner_all);

    REQUIRE(tesseract::detail::launch_detached(script.c_str(), out.string()));
    for (int i = 0; i < 500 && !fs::exists(out); ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::string seen;
    std::getline(std::ifstream(out), seen);
    CHECK(seen == "http://original:1|unset");
    fs::remove_all(dir);
}

#endif

TEST_CASE("an environment block replaces the proxy variables whatever their case",
          "[launch][proxy]")
{
    using tesseract::detail::environment_block;
    const std::wstring block =
        environment_block({L"=C:=C:\\", L"Https_Proxy=http://user:secret@x",
                           L"HTTP_PROXY=http://user:secret@x", L"PATH=p"},
                          {{L"HTTPS_PROXY", L"http://original"}, {L"HTTP_PROXY", std::nullopt}});
    std::wstring expected;
    for (const wchar_t* entry : {L"=C:=C:\\", L"PATH=p", L"HTTPS_PROXY=http://original"})
    {
        expected += entry;
        expected += L'\0';
    }
    expected += L'\0';
    CHECK(block == expected);
    CHECK(environment_block({}, {}) == std::wstring(2, L'\0'));
}
