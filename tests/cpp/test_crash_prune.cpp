#include "../../client/src/crash_prune.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

TEST_CASE("launching does not prune a real crash report", "[crash]")
{
    const fs::path dir = fs::temp_directory_path() / "tess-crash-prune-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto now = fs::file_time_type::clock::now();
    const auto write = [&](const std::string& name, const std::string& body, int age_s)
    {
        std::ofstream(dir / name, std::ios::binary) << body;
        fs::last_write_time(dir / name, now - std::chrono::seconds(age_s));
    };
    write("report", "Tesseract crash report\n---\nstack\n", 1000);
    for (int i = 0; i < 4; ++i)
    {
        write("empty" + std::to_string(i), "Tesseract crash report\n---\n", i);
    }

    const auto gone = tesseract::detail::crash_files_to_prune(dir, 2);
    REQUIRE(gone.size() == 2);
    CHECK(gone[0].filename() == "empty2");
    CHECK(gone[1].filename() == "empty3");
    fs::remove_all(dir);
}
