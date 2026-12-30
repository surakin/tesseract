#include <tesseract/waveform_cache.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

TEST_CASE("clearing the voice waveform cache leaves it usable", "[waveform]")
{
    const auto dir = std::filesystem::temp_directory_path() / "tess-waveform-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    tesseract::init_waveform_cache((dir / "waveforms.db").string());

    tesseract::store_voice_waveform("mxc://hs/a", {1, 2, 3});
    REQUIRE(tesseract::load_voice_waveform("mxc://hs/a").size() == 3);
    tesseract::clear_voice_waveforms();
    CHECK(tesseract::load_voice_waveform("mxc://hs/a").empty());
    tesseract::store_voice_waveform("mxc://hs/a", {4});
    CHECK(tesseract::load_voice_waveform("mxc://hs/a").size() == 1);
}
