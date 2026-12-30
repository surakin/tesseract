// Camera open and close run off the UI thread.
#include <catch2/catch_test_macros.hpp>

#include "platform/video_capture.h"

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>

namespace
{

struct SlowState
{
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    std::atomic<bool> started{false};
    std::atomic<bool> stopped{false};
    std::atomic<bool> destroyed{false};
    std::thread::id start_thread;
    tk::VideoCapture::FrameCallback frame;
};

class SlowCapture : public tk::VideoCapture
{
public:
    explicit SlowCapture(std::shared_ptr<SlowState> s) : s_(std::move(s))
    {
    }
    ~SlowCapture() override
    {
        s_->destroyed = true;
    }
    void start() override
    {
        s_->start_thread = std::this_thread::get_id();
        s_->opened.wait(); // a device that takes its time
        s_->started = true;
        report_error_(Error::Busy);
    }
    void stop() override
    {
        s_->stopped = true;
    }
    void set_callback(FrameCallback cb) override
    {
        s_->frame = std::move(cb);
    }

private:
    std::shared_ptr<SlowState> s_;
};

} // namespace

TEST_CASE("starting and stopping a camera doesn't wait for the device", "[camera][async]")
{
    auto state = std::make_shared<SlowState>();
    auto cap = tk::make_async_video_capture(std::make_unique<SlowCapture>(state));
    std::atomic<int> frames{0};
    std::atomic<int> errors{0};
    cap->set_callback(
        [&](const tk::VideoCapture::Frame&)
        {
            ++frames;
        });
    cap->set_error_callback(
        [&](tk::VideoCapture::Error)
        {
            ++errors;
        });

    cap->start(); // returns although the device hasn't opened
    CHECK_FALSE(state->started);
    state->gate.set_value();
    tk::drain_camera_tasks_for_testing();
    CHECK(state->started);
    CHECK(state->start_thread != std::this_thread::get_id());
    CHECK(cap->error() == tk::VideoCapture::Error::Busy);
    CHECK(errors == 1);

    state->frame({});
    CHECK(frames == 1);
    cap->stop();
    state->frame({}); // still arriving while the device closes
    CHECK(frames == 1);
    cap.reset();
    tk::drain_camera_tasks_for_testing();
    CHECK(state->stopped);
    CHECK(state->destroyed);
}

TEST_CASE("a camera probe answers from the camera thread", "[camera][async]")
{
    std::promise<std::thread::id> answered;
    tk::probe_camera_capabilities_async("no-such-camera",
                                        [&](tk::CameraCapabilities)
                                        {
                                            answered.set_value(std::this_thread::get_id());
                                        });
    auto f = answered.get_future();
    REQUIRE(f.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
    CHECK(f.get() != std::this_thread::get_id());
}
