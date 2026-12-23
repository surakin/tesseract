#include "platform/video_capture.h"

#include <condition_variable>
#include <deque>
#include <future>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include "tesseract/win32.h"
#include "tesseract/win32/windows_enable.h"
#include <mfapi.h>
#include <objbase.h>
#include "tesseract/win32/windows_disable.h"
#endif

namespace tk
{

namespace
{

// Never destroyed: a release still queued at exit is left to the OS rather
// than joined, which could hang on a stuck driver.
class CameraThread
{
public:
    static CameraThread& instance()
    {
        static CameraThread* thread = new CameraThread;
        return *thread;
    }

    void post(std::function<void()> task)
    {
        {
            std::lock_guard lock(mutex_);
            tasks_.push_back(std::move(task));
        }
        wake_.notify_one();
    }

private:
    CameraThread()
    {
        std::thread(
            [this]
            {
                run_();
            })
            .detach();
    }

    void run_()
    {
#if defined(_WIN32)
        // Media Foundation needs COM on the thread that opens a device.
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        MFStartup(MF_VERSION);
#endif
        for (;;)
        {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock,
                           [this]
                           {
                               return !tasks_.empty();
                           });
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            task();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> tasks_;
};

// Shared with the callbacks handed to the backend, which can still be running
// after the wrapper is gone.
struct Gate
{
    // Recursive: a callback may stop the capture.
    std::recursive_mutex mutex;
    bool open = false;
};

class AsyncVideoCapture : public VideoCapture
{
public:
    explicit AsyncVideoCapture(std::unique_ptr<VideoCapture> inner) : inner_(std::move(inner))
    {
        inner_->set_error_callback(
            [gate = gate_, this](Error e)
            {
                std::lock_guard lock(gate->mutex);
                if (gate->open)
                {
                    report_error_(e);
                }
            });
    }

    ~AsyncVideoCapture() override
    {
        stop();
        CameraThread::instance().post([inner = std::move(inner_)] {});
    }

    void start() override
    {
        {
            std::lock_guard lock(gate_->mutex);
            if (gate_->open)
            {
                return;
            }
            gate_->open = true;
        }
        clear_error_();
        CameraThread::instance().post(
            [inner = inner_]
            {
                inner->start();
            });
    }

    void stop() override
    {
        {
            std::lock_guard lock(gate_->mutex);
            if (!gate_->open)
            {
                return;
            }
            gate_->open = false;
        }
        CameraThread::instance().post(
            [inner = inner_]
            {
                inner->stop();
            });
    }

    void set_callback(FrameCallback cb) override
    {
        inner_->set_callback(
            [gate = gate_, cb = std::move(cb)](const Frame& f)
            {
                std::lock_guard lock(gate->mutex);
                if (gate->open && cb)
                {
                    cb(f);
                }
            });
    }

    void set_bgra_callback(BgraCallback cb) override
    {
        inner_->set_bgra_callback(
            [gate = gate_, cb = std::move(cb)](const std::uint8_t* bgra, std::uint32_t w,
                                               std::uint32_t h)
            {
                std::lock_guard lock(gate->mutex);
                if (gate->open && cb)
                {
                    cb(bgra, w, h);
                }
            });
    }

private:
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    // Shared with the queued tasks, the last of which releases it.
    std::shared_ptr<VideoCapture> inner_;
};

} // namespace

std::unique_ptr<VideoCapture> make_async_video_capture(std::unique_ptr<VideoCapture> inner)
{
    return std::make_unique<AsyncVideoCapture>(std::move(inner));
}

void probe_camera_capabilities_async(std::string device_id,
                                     std::function<void(CameraCapabilities)> done)
{
    CameraThread::instance().post(
        [id = std::move(device_id), done = std::move(done)]
        {
            done(VideoCapture::probe_capabilities(id));
        });
}

void drain_camera_tasks_for_testing()
{
    std::promise<void> reached;
    CameraThread::instance().post(
        [&reached]
        {
            reached.set_value();
        });
    reached.get_future().wait();
}

} // namespace tk
