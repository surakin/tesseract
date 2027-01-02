#include <catch2/catch_test_macros.hpp>

#include "platform/linux/linux_autostart.h"

#include <tesseract/paths.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <unistd.h>

namespace fs = std::filesystem;

namespace
{

// Points XDG_CONFIG_HOME at a scratch dir for one test, then restores it.
struct ScopedConfigHome
{
    ScopedConfigHome()
    {
        if (const char* old = std::getenv("XDG_CONFIG_HOME"))
        {
            had_old_ = true;
            old_ = old;
        }
        // One folder per process: ctest runs these tests side by side, and
        // each one deletes its folder.
        root_ =
            fs::temp_directory_path() / ("tesseract-autostart-test-" + std::to_string(::getpid()));
        std::error_code ec;
        fs::remove_all(root_, ec);
        fs::create_directories(root_, ec);
        ::setenv("XDG_CONFIG_HOME", root_.c_str(), 1);
    }
    ~ScopedConfigHome()
    {
        if (had_old_)
        {
            ::setenv("XDG_CONFIG_HOME", old_.c_str(), 1);
        }
        else
        {
            ::unsetenv("XDG_CONFIG_HOME");
        }
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    fs::path root_;
    std::string old_;
    bool had_old_ = false;
};

} // namespace

TEST_CASE("LinuxAutostart writes and removes the .desktop file", "[linux_autostart]")
{
    ScopedConfigHome home;
    LinuxAutostart autostart("tesseract-matrix-test");
    const fs::path file = tesseract::config_dir().parent_path() / "autostart" /
                          ("tesseract-matrix-test" + tesseract::profile_suffix() + ".desktop");

    CHECK_FALSE(autostart.is_enabled());

    REQUIRE(autostart.set_enabled(true));
    CHECK(autostart.is_enabled());
    REQUIRE(fs::exists(file));

    std::ifstream in(file);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string contents = ss.str();
    CHECK(contents.find("[Desktop Entry]") != std::string::npos);
    CHECK(contents.find("Exec=") != std::string::npos);
    CHECK(contents.find("--autostart") != std::string::npos);

    CHECK(autostart.set_enabled(false));
    CHECK_FALSE(autostart.is_enabled());
    CHECK_FALSE(fs::exists(file));

    // Idempotent: removing an already-absent entry still succeeds.
    CHECK(autostart.set_enabled(false));
}

TEST_CASE("LinuxAutostart starts an AppImage by its own path, quoted", "[linux_autostart]")
{
    ScopedConfigHome home;
    // APPDIR is the mount the running binary lives in.
    const auto appdir = fs::read_symlink("/proc/self/exe").parent_path();
    ::setenv("APPIMAGE", "/home/x/My Apps/Tess.AppImage", 1);
    ::setenv("APPDIR", appdir.c_str(), 1);
    LinuxAutostart autostart("tesseract-matrix-test");
    REQUIRE(autostart.set_enabled(true));
    ::unsetenv("APPIMAGE");
    ::unsetenv("APPDIR");

    std::ifstream in(tesseract::config_dir().parent_path() / "autostart" /
                     ("tesseract-matrix-test" + tesseract::profile_suffix() + ".desktop"));
    std::stringstream ss;
    ss << in.rdbuf();
    CHECK(ss.str().find("Exec=\"/home/x/My Apps/Tess.AppImage\" --autostart") != std::string::npos);
}

TEST_CASE("LinuxAutostart ignores the AppImage that merely launched it", "[linux_autostart]")
{
    ScopedConfigHome home;
    // Inherited from a parent process that is itself an AppImage.
    ::setenv("APPIMAGE", "/home/x/Other.AppImage", 1);
    ::setenv("APPDIR", "/tmp/.mount_OtherXyz", 1);
    LinuxAutostart autostart("tesseract-matrix-test");
    REQUIRE(autostart.set_enabled(true));
    ::unsetenv("APPIMAGE");
    ::unsetenv("APPDIR");

    std::ifstream in(tesseract::config_dir().parent_path() / "autostart" /
                     ("tesseract-matrix-test" + tesseract::profile_suffix() + ".desktop"));
    std::stringstream ss;
    ss << in.rdbuf();
    CHECK(ss.str().find("Other.AppImage") == std::string::npos);
}
