#include "platform/linux/gst_autoplug_guard.h"
#include "platform/video_decode.h"

#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>

#include <catch2/catch_test_macros.hpp>

#include "platform/linux/gst_device_listing.h"

using tk::clean_device_display_name;

TEST_CASE("clean_device_display_name strips the (V4L2) suffix", "[tk][gst_device_listing]")
{
    // GstV4l2Device appends " (V4L2)" to the kernel's card name.
    CHECK(clean_device_display_name("Integrated Camera (V4L2)") == "Integrated Camera");
    CHECK(clean_device_display_name("Integrated C (V4L2)") == "Integrated C");
}

TEST_CASE("clean_device_display_name trims the space a truncated name carries",
          "[tk][gst_device_listing]")
{
    // The kernel truncates card names to 31 characters, which often leaves a
    // trailing space, so the real-world name is "Name  (V4L2)" with two
    // spaces before the parenthesis. Both the space and the suffix must go.
    CHECK(clean_device_display_name("Lenovo 50 Monitor Camera  (V4L2)") ==
          "Lenovo 50 Monitor Camera");
    CHECK(clean_device_display_name("Webcam   (V4L2)") == "Webcam");
}

TEST_CASE("clean_device_display_name leaves other providers alone", "[tk][gst_device_listing]")
{
    // Non-v4l2 display names have no suffix to strip and must survive intact.
    CHECK(clean_device_display_name("Built-in Microphone") == "Built-in Microphone");
    CHECK(clean_device_display_name("").empty());

    // A name that legitimately ends in the word V4L2 is not mangled.
    CHECK(clean_device_display_name("V4L2") == "V4L2");
}

TEST_CASE("GStreamer: only known container demuxers are plugged for received media", "[gst]")
{
    using tk::gst::is_plug_allowed;
    for (const char* name : {"qtdemux", "matroskademux", "oggdemux", "avidemux", "id3demux"})
    {
        CHECK(is_plug_allowed(name, "Codec/Demuxer"));
    }
    CHECK(is_plug_allowed("vp9dec", "Codec/Decoder/Video"));
    CHECK(is_plug_allowed("h264parse", "Codec/Parser/Converter/Video"));
    CHECK_FALSE(is_plug_allowed("hlsdemux2", "Codec/Demuxer/Adaptive"));
    CHECK_FALSE(is_plug_allowed("sdpdemux", "Codec/Demuxer/Network/RTP"));
    CHECK_FALSE(is_plug_allowed("gesdemux", "Codec/Demux/Editing"));
    CHECK_FALSE(is_plug_allowed("avdemux_concat", "Codec/Demuxer"));
    CHECK_FALSE(is_plug_allowed("rtspsrc", "Source/Network"));
}

TEST_CASE("GStreamer: a manifest posing as a video fetches nothing", "[gst]")
{
    const int server = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(server >= 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    REQUIRE(::bind(server, reinterpret_cast<sockaddr*>(&addr), len) == 0);
    REQUIRE(::listen(server, 4) == 0);
    REQUIRE(::getsockname(server, reinterpret_cast<sockaddr*>(&addr), &len) == 0);

    const std::string manifest = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXTINF:1,\nhttp://127.0.0.1:" +
                                 std::to_string(ntohs(addr.sin_port)) +
                                 "/segment.ts\n#EXT-X-ENDLIST\n";
    const auto frames = tk::decode_video_frames(
        reinterpret_cast<const std::uint8_t*>(manifest.data()), manifest.size(), 0, 0, 1);
    CHECK(frames.frames.empty());

    pollfd waiting{server, POLLIN, 0};
    CHECK(::poll(&waiting, 1, 200) == 0); // no connection attempt
    ::close(server);
}

TEST_CASE("bgra_to_rgb drops alpha and restores the channel order", "[video]")
{
    const std::vector<std::uint8_t> bgra = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(tk::bgra_to_rgb(bgra.data(), 2, 1) == std::vector<std::uint8_t>{3, 2, 1, 7, 6, 5});
}
