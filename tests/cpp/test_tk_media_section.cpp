#include <catch2/catch_test_macros.hpp>

#include "views/settings/MediaSection.h"
#include "views/settings/SettingBinder.h"
#include "tk_test_surface.h"

#include <string>
#include <vector>

using tesseract::views::MediaSection;
using tesseract::views::SettingBinder;
using tesseract::views::SettingKey;

namespace
{

struct TkMediaSectionStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(640, 800);
    void run(tk::Widget& root) const
    {
        tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
        root.measure(lc, {640.0f, 800.0f});
        root.arrange(lc, {0.0f, 0.0f, 640.0f, 800.0f});
        tk::PaintCtx pc{surface->canvas(), surface->factory(), tk::Theme::light()};
        root.paint(pc);
    }
};

// Section + binder + a record of what was reported. Restores the three
// device-id Settings fields the tests touch.
struct MediaFixture
{
    tesseract::Settings& s = tesseract::Settings::instance();
    std::string in = s.audio_input_device_id, out = s.audio_output_device_id,
                cam = s.camera_device_id, res = s.camera_resolution, fmt = s.camera_pixel_format;
    SettingBinder binder;
    int fires = 0;
    SettingKey last{};
    MediaSection sec{binder};
    MediaFixture()
    {
        binder.on_changed = [this](SettingKey k)
        {
            ++fires;
            last = k;
        };
    }
    ~MediaFixture()
    {
        s.audio_input_device_id = in;
        s.audio_output_device_id = out;
        s.camera_device_id = cam;
        s.camera_resolution = res;
        s.camera_pixel_format = fmt;
    }
};

} // namespace

TEST_CASE("MediaSection: paints without crash with no devices set", "[media_section]")
{
    TkMediaSectionStage st;
    MediaFixture f;
    st.run(f.sec);
}

TEST_CASE("MediaSection: set_audio_input_devices does not report a change", "[media_section]")
{
    MediaFixture f;
    f.sec.set_audio_input_devices({{"hw:0", "Built-in Mic"}, {"hw:1", "USB Mic"}});
    REQUIRE(f.fires == 0);
}

TEST_CASE("MediaSection: set_selected_audio_input does not report a change", "[media_section]")
{
    MediaFixture f;
    f.sec.set_audio_input_devices({{"hw:0", "Built-in Mic"}});
    f.sec.set_selected_audio_input("hw:0");
    REQUIRE(f.fires == 0);
}

TEST_CASE("MediaSection: picking a microphone stores the id and reports AudioInput",
          "[media_section]")
{
    MediaFixture f;
    f.s.audio_input_device_id.clear();
    f.sec.set_audio_input_devices({{"hw:0", "Built-in Mic"}, {"hw:1", "USB Mic"}});
    f.sec.audio_input_combo()->on_changed("hw:1");
    REQUIRE(f.s.audio_input_device_id == "hw:1");
    REQUIRE(f.last == SettingKey::AudioInput);
}

TEST_CASE("MediaSection: picking a speaker stores the id and reports AudioOutput",
          "[media_section]")
{
    MediaFixture f;
    f.s.audio_output_device_id.clear();
    f.sec.set_audio_output_devices({{"spkr:0", "Built-in Speaker"}});
    f.sec.audio_output_combo()->on_changed("spkr:0");
    REQUIRE(f.s.audio_output_device_id == "spkr:0");
    REQUIRE(f.last == SettingKey::AudioOutput);
}

TEST_CASE("MediaSection: picking a camera stores the id and reports Camera", "[media_section]")
{
    MediaFixture f;
    f.s.camera_device_id.clear();
    f.sec.set_camera_devices({{"/dev/video0", "Integrated Camera"}});
    f.sec.camera_combo()->on_changed("/dev/video0");
    REQUIRE(f.s.camera_device_id == "/dev/video0");
    REQUIRE(f.last == SettingKey::Camera);
}

TEST_CASE("MediaSection: empty-string selection means system default", "[media_section]")
{
    MediaFixture f;
    f.s.audio_input_device_id = "hw:0";
    f.sec.set_audio_input_devices({{"hw:0", "Built-in Mic"}});
    f.sec.audio_input_combo()->on_changed("");
    REQUIRE(f.s.audio_input_device_id.empty());
    REQUIRE(f.fires == 1);
}

TEST_CASE("MediaSection: camera capabilities enable resolution and pixel format combos",
          "[media_section]")
{
    MediaFixture f;
    REQUIRE_FALSE(f.sec.camera_resolution_combo()->enabled());
    REQUIRE_FALSE(f.sec.camera_pixel_format_combo()->enabled());

    tk::CameraCapabilities caps;
    caps.resolutions = {"640x480", "1280x720"};
    caps.pixel_formats = {"YUYV", "MJPG"};
    f.sec.set_camera_capabilities(caps);
    REQUIRE(f.fires == 0);
    REQUIRE(f.sec.camera_resolution_combo()->enabled());
    REQUIRE(f.sec.camera_pixel_format_combo()->enabled());

    f.sec.camera_resolution_combo()->on_changed("1280x720");
    REQUIRE(f.s.camera_resolution == "1280x720");
    REQUIRE(f.last == SettingKey::CameraResolution);

    f.sec.camera_pixel_format_combo()->on_changed("MJPG");
    REQUIRE(f.s.camera_pixel_format == "MJPG");
    REQUIRE(f.last == SettingKey::CameraPixelFormat);
}

TEST_CASE("MediaSection: preview button starts and stops VideoCapture", "[media_section]")
{
    int starts = 0;
    int stops = 0;
    class FakeCapture : public tk::VideoCapture
    {
    public:
        FakeCapture(int& st, int& sp) : starts_(st), stops_(sp)
        {
        }
        void start() override
        {
            ++starts_;
        }
        void stop() override
        {
            ++stops_;
        }
        void set_callback(FrameCallback) override
        {
        }

    private:
        int& starts_;
        int& stops_;
    };

    tk::VideoCapture::set_factory_for_testing(
        [&starts, &stops]() -> std::unique_ptr<tk::VideoCapture>
        {
            return std::make_unique<FakeCapture>(starts, stops);
        });

    {
        TkMediaSectionStage st;
        MediaFixture f;
        f.sec.camera_preview_button()->click();
        REQUIRE(starts == 1);
        st.run(f.sec);

        f.sec.restart_camera_preview_if_active();
        REQUIRE(starts == 2);
        REQUIRE(stops == 1);

        f.sec.stop_camera_preview();
        REQUIRE(stops == 2);
    }

    tk::VideoCapture::set_factory_for_testing({});
}
