#include "app/shell_helpers.h"
#include "tk/pill.h"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

namespace
{
struct PillImage : tk::Image
{
    int width() const override
    {
        return 1;
    }
    int height() const override
    {
        return 1;
    }
    std::size_t memory_bytes() const override
    {
        return 4;
    }
};

std::vector<std::uint8_t> bytes_of(std::string_view s)
{
    return {s.begin(), s.end()};
}
} // namespace

TEST_CASE("a new avatar never reuses another's pill bitmap", "[pill]")
{
    alignas(PillImage) unsigned char slot[sizeof(PillImage)];
    tk::PillSpec spec;
    spec.text = "Sam";
    auto* first = new (slot) PillImage;
    spec.image = first;
    const auto key = tk::pill_cache_key(spec, 10.f, 3.f, 1.f);
    first->~PillImage();
    spec.image = new (slot) PillImage; // same address, different picture
    CHECK_FALSE(tk::pill_cache_key(spec, 10.f, 3.f, 1.f) == key);

    const auto with_image = tk::pill_cache_key(spec, 10.f, 3.f, 1.f);
    spec.initials_from_text = !spec.initials_from_text;
    CHECK_FALSE(tk::pill_cache_key(spec, 10.f, 3.f, 1.f) == with_image);
}

TEST_CASE("media_file_extension reads the container from the bytes", "[drop]")
{
    using tesseract::shell_helpers::media_file_extension;
    using namespace std::string_view_literals;
    CHECK(media_file_extension(bytes_of("\0\0\0\x18"
                                        "ftypqt  "sv),
                               ".mp4") == ".mov");
    CHECK(media_file_extension(bytes_of("ID3\x04"), ".m4a") == ".mp3");
    CHECK(media_file_extension(bytes_of("OggS"), ".m4a") == ".ogg");
    CHECK(media_file_extension(bytes_of("??"), ".m4a") == ".m4a");
}
