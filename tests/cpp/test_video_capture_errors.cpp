#include <catch2/catch_test_macros.hpp>

#include "tk/controls.h"
#include "tk/theme.h"
#include "platform/video_capture.h"
#include "tk_test_surface.h"
#include "views/CallLobbyView.h"
#include "views/CameraWidget.h"

#include <memory>
#include <vector>

using tesseract::views::CallLobbyView;
using tesseract::views::CallType;
using tesseract::views::CameraWidget;
using Error = tk::VideoCapture::Error;

namespace
{

// Scriptable capture: fails synchronously in start() when start_error is
// set, or later (as a backend thread would) via fail().
class FakeVideoCapture : public tk::VideoCapture
{
public:
    Error start_error = Error::None;
    bool running = false;
    // The factory's count of running captures; outlives this capture, so a
    // test can check it after the view has destroyed the capture.
    int* running_count = nullptr;

    ~FakeVideoCapture() override
    {
        stop();
    }
    void start() override
    {
        clear_error_();
        if (start_error != Error::None)
        {
            report_error_(start_error);
            return;
        }
        if (!running && running_count)
        {
            ++*running_count;
        }
        running = true;
    }
    void stop() override
    {
        if (running && running_count)
        {
            --*running_count;
        }
        running = false;
    }
    void set_callback(FrameCallback) override
    {
    }
    void fail(Error e)
    {
        report_error_(e);
    }
};

// Installs a factory handing out FakeVideoCaptures (or nullptr when
// no_device is set) and records every one created; restores the real
// factory on scope exit.
struct FakeFactory
{
    // Raw pointers: only valid while their owner still holds the capture.
    std::vector<FakeVideoCapture*> created;
    int running = 0;
    Error next_start_error = Error::None;
    bool no_device = false;

    FakeFactory()
    {
        tk::VideoCapture::set_factory_for_testing(
            [this]() -> std::unique_ptr<tk::VideoCapture>
            {
                if (no_device)
                {
                    return nullptr;
                }
                auto c = std::make_unique<FakeVideoCapture>();
                c->start_error = next_start_error;
                c->running_count = &running;
                created.push_back(c.get());
                return c;
            });
    }
    ~FakeFactory()
    {
        tk::VideoCapture::set_factory_for_testing({});
    }
};

struct Stage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(640, 480);

    void layout_and_paint(tk::Widget& w) const
    {
        tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
        w.measure(lc, {640, 480});
        w.arrange(lc, {0, 0, 640, 480});
        tk::PaintCtx pc{surface->canvas(), surface->factory(), tk::Theme::light()};
        w.paint(pc);
    }
};

TEST_CASE("call lobby joins a video call with the camera switched off as video, muted",
          "[call_lobby]")
{
    FakeFactory factory;
    CallLobbyView lobby;
    CallType type = CallType::Audio;
    bool video_muted = false;
    lobby.on_join = [&](const std::string&, const std::string&, CallType t, bool, bool vm)
    {
        type = t;
        video_muted = vm;
    };

    lobby.open("!room:x", "call#default", CallType::Video);
    REQUIRE(lobby.camera_enabled());

    // Buttons in order: mic toggle, camera toggle, Join.
    std::vector<tk::Button*> buttons;
    for (const auto& ch : lobby.children())
    {
        if (auto* b = dynamic_cast<tk::Button*>(ch.get()))
        {
            buttons.push_back(b);
        }
    }
    REQUIRE(buttons.size() >= 3);
    buttons[1]->click();
    REQUIRE_FALSE(lobby.camera_enabled());
    buttons[2]->click();

    // Still a video call, so the camera toggle stays in the call view.
    REQUIRE(type == CallType::Video);
    REQUIRE(video_muted);
}

} // namespace

TEST_CASE("VideoCapture reports only the first error after start", "[video_capture]")
{
    FakeVideoCapture cap;
    std::vector<Error> seen;
    cap.set_error_callback(
        [&](Error e)
        {
            seen.push_back(e);
        });

    cap.start();
    REQUIRE(cap.error() == Error::None);

    cap.fail(Error::Busy);
    cap.fail(Error::Failed); // e.g. the state-change failure after a bus error
    REQUIRE(cap.error() == Error::Busy);
    REQUIRE(seen == std::vector<Error>{Error::Busy});

    // A restart clears the latch so the next failure is reported again.
    cap.start();
    REQUIRE(cap.error() == Error::None);
    cap.fail(Error::NoDevice);
    REQUIRE(seen == std::vector<Error>{Error::Busy, Error::NoDevice});
}

TEST_CASE("VideoCapture::describe has a message for every failure", "[video_capture]")
{
    REQUIRE(tk::VideoCapture::describe(Error::None).empty());
    for (Error e : {Error::NoDevice, Error::Busy, Error::PermissionDenied, Error::Failed})
    {
        REQUIRE_FALSE(tk::VideoCapture::describe(e).empty());
    }
    REQUIRE(tk::VideoCapture::describe(Error::Busy) != tk::VideoCapture::describe(Error::NoDevice));
}

TEST_CASE("call lobby turns the camera off and explains a busy camera", "[call_lobby]")
{
    FakeFactory factory;
    Stage stage;
    CallLobbyView lobby;

    lobby.open("!room:x", "call#default", CallType::Video);
    REQUIRE(lobby.camera_enabled());
    REQUIRE(factory.created.size() == 1);

    // Failure arrives later from the capture thread; the next paint sees it.
    factory.created[0]->fail(Error::Busy);
    stage.layout_and_paint(lobby);

    REQUIRE_FALSE(lobby.camera_enabled());
    REQUIRE(lobby.camera_error() == Error::Busy);
}

TEST_CASE("call lobby retries with a fresh capture when the camera is re-enabled", "[call_lobby]")
{
    FakeFactory factory;
    factory.next_start_error = Error::Busy;
    Stage stage;
    CallLobbyView lobby;

    lobby.open("!room:x", "call#default", CallType::Video);
    // Synchronous start() failure is picked up without waiting for a paint.
    REQUIRE(lobby.camera_error() == Error::Busy);
    REQUIRE_FALSE(lobby.camera_enabled());

    // The other app let go; toggling the camera on tries again.
    factory.next_start_error = Error::None;
    stage.layout_and_paint(lobby);
    // Mic is the first Button child, camera the second.
    tk::Button* cam_btn = nullptr;
    int buttons = 0;
    for (const auto& ch : lobby.children())
    {
        if (auto* b = dynamic_cast<tk::Button*>(ch.get()); b && ++buttons == 2)
        {
            cam_btn = b;
        }
    }
    REQUIRE(cam_btn);
    cam_btn->click();

    REQUIRE(factory.created.size() == 2);
    REQUIRE(factory.created[1]->running);
    REQUIRE(lobby.camera_enabled());
    REQUIRE(lobby.camera_error() == Error::None);
}

TEST_CASE("call lobby with a failed camera joins with video muted, not audio-only", "[call_lobby]")
{
    FakeFactory factory;
    factory.no_device = true;
    CallLobbyView lobby;
    CallType type = CallType::Audio;
    bool video_muted = false;
    lobby.on_join = [&](const std::string&, const std::string&, CallType t, bool, bool vm)
    {
        type = t;
        video_muted = vm;
    };

    lobby.open("!room:x", "call#default", CallType::Video);
    REQUIRE(lobby.camera_error() == Error::NoDevice);
    REQUIRE_FALSE(lobby.camera_enabled());

    // Join button is the third Button child.
    int buttons = 0;
    for (const auto& ch : lobby.children())
    {
        if (auto* b = dynamic_cast<tk::Button*>(ch.get()); b && ++buttons == 3)
        {
            b->click();
        }
    }
    // Video stays available so the user can retry once the camera is free.
    REQUIRE(type == CallType::Video);
    REQUIRE(video_muted);
}

TEST_CASE("call lobby releases the camera before the call starts", "[call_lobby]")
{
    // The call's own capture opens the same device inside on_join; if the
    // lobby still held it then, the call would find the camera busy.
    FakeFactory factory;
    CallLobbyView lobby;
    bool camera_running_during_join = true;
    bool joined = false;
    lobby.on_join = [&](const std::string&, const std::string&, CallType, bool, bool)
    {
        joined = true;
        // The lobby has already destroyed its capture here, so ask the
        // factory rather than reading the freed object.
        camera_running_during_join = factory.running != 0;
    };

    lobby.open("!room:x", "call#default", CallType::Video);
    REQUIRE(factory.created.size() == 1);
    REQUIRE(factory.created.front()->running);

    int buttons = 0;
    for (const auto& ch : lobby.children())
    {
        if (auto* b = dynamic_cast<tk::Button*>(ch.get()); b && ++buttons == 3)
        {
            b->click();
        }
    }

    REQUIRE(joined);
    REQUIRE_FALSE(camera_running_during_join);
}

TEST_CASE("call lobby keeps the mic and camera choice for the next call", "[call_lobby]")
{
    FakeFactory factory;
    tesseract::views::CallDeviceState devices;
    CallLobbyView lobby;
    lobby.set_device_state(&devices);

    lobby.open("!a:x", "slot", CallType::Video);
    devices.mic_on = false;
    lobby.set_camera_enabled(false);
    devices.camera_on = false;
    lobby.close();

    lobby.open("!b:x", "slot", CallType::Video);
    REQUIRE_FALSE(lobby.mic_enabled());
    REQUIRE_FALSE(lobby.camera_enabled());
}

TEST_CASE("an audio call lobby leaves the saved camera choice alone", "[call_lobby]")
{
    FakeFactory factory;
    tesseract::views::CallDeviceState devices;
    CallLobbyView lobby;
    lobby.set_device_state(&devices);

    lobby.open("!a:x", "slot", CallType::Audio);
    REQUIRE_FALSE(lobby.camera_enabled());
    REQUIRE(devices.camera_on);
}

TEST_CASE("call lobby releases the camera while the window is hidden", "[call_lobby]")
{
    FakeFactory factory;
    CallLobbyView lobby;
    lobby.open("!a:x", "slot", CallType::Video);
    REQUIRE(factory.running == 1);

    lobby.set_camera_suspended(true);
    REQUIRE(factory.running == 0);
    lobby.set_camera_suspended(false);
    REQUIRE(factory.running == 1);
}

TEST_CASE("call lobby swaps to the camera settings with one capture at a time", "[call_lobby]")
{
    FakeFactory factory;
    Stage stage;
    CallLobbyView lobby;
    lobby.open("!a:x", "slot", CallType::Video);
    stage.layout_and_paint(lobby);

    lobby.camera_settings_button()->click();
    REQUIRE(lobby.camera_settings()->is_open());
    REQUIRE(factory.running == 1);
    stage.layout_and_paint(lobby);

    lobby.set_camera_suspended(true);
    REQUIRE(factory.running == 0);
    lobby.set_camera_suspended(false);
    REQUIRE(factory.running == 1);

    lobby.camera_settings()->close();
    REQUIRE_FALSE(lobby.camera_settings()->is_open());
    REQUIRE(factory.running == 1);

    lobby.close();
    REQUIRE(factory.running == 0);
}

TEST_CASE("call lobby can drop its Cancel button", "[call_lobby]")
{
    FakeFactory factory;
    Stage stage;
    CallLobbyView lobby;
    lobby.set_cancellable(false);
    lobby.open("!a:x", "slot", CallType::Video);
    stage.layout_and_paint(lobby);
    REQUIRE_FALSE(lobby.cancel_button()->visible());

    // Leaving the camera settings must not bring it back.
    lobby.camera_settings_button()->click();
    lobby.camera_settings()->close();
    REQUIRE_FALSE(lobby.cancel_button()->visible());
}

TEST_CASE("selfie overlay shows camera errors instead of vanishing", "[camera_widget]")
{
    FakeFactory factory;
    Stage stage;

    SECTION("no camera")
    {
        factory.no_device = true;
        CameraWidget w;
        int dismissed = 0;
        w.on_dismissed = [&]
        {
            ++dismissed;
        };
        w.open();
        stage.layout_and_paint(w);
        REQUIRE(w.error() == Error::NoDevice);
        REQUIRE(dismissed == 0); // stays up so the reason is readable
        w.on_pointer_down({10, 10});
        REQUIRE(dismissed == 1);
    }

    SECTION("camera fails after starting")
    {
        CameraWidget w;
        w.open();
        REQUIRE(factory.created.size() == 1);
        REQUIRE(factory.created[0]->running);
        factory.created[0]->fail(Error::PermissionDenied);
        stage.layout_and_paint(w);
        REQUIRE(w.error() == Error::PermissionDenied);
    }
}

TEST_CASE("reopening the lobby for an audio call stops the camera", "[call_lobby]")
{
    FakeFactory factory;
    CallLobbyView lobby;
    lobby.open("!room:x", "call#default", CallType::Video);
    REQUIRE(factory.running == 1);
    lobby.open("!room:x", "call#default", CallType::Audio);
    CHECK_FALSE(lobby.camera_enabled());
    CHECK(factory.running == 0);
}
