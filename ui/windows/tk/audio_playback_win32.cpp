// Win32 audio output backend for tk::AudioPlayback.
// Uses WASAPI IAudioRenderClient in shared mode with AUTOCONVERTPCM so Windows
// handles resampling from our 48kHz S16LE mono to the device's native mix
// format. A background thread drains the pending sample queue and writes to the
// render endpoint at the hardware buffer period (~10ms).

#include "audio_playback.h"

#include <tesseract/settings.h>

#include "tesseract/win32/windows_enable.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include "tesseract/win32/windows_disable.h"
#include "tesseract/win32.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{

// Target hardware buffer duration in 100ns units (200ms for jitter tolerance).
constexpr REFERENCE_TIME kPlaybackBufferDuration = 2'000'000;

// One started output stream on the saved device, or the default one when that is
// unset or gone.
struct Endpoint
{
    IAudioClient* client = nullptr;
    IAudioRenderClient* renderer = nullptr;
    UINT32 buffer_frames = 0;

    bool open();

    void close()
    {
        if (client)
        {
            client->Stop();
        }
        if (renderer)
        {
            renderer->Release();
            renderer = nullptr;
        }
        if (client)
        {
            client->Release();
            client = nullptr;
        }
    }
};

bool Endpoint::open()
{
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator))))
    {
        return false;
    }

    IMMDevice* device = nullptr;
    {
        const std::string& pref = tesseract::Settings::instance().audio_output_device_id;
        HRESULT hr2;
        if (pref.empty())
        {
            hr2 = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }
        else
        {
            int n = MultiByteToWideChar(CP_UTF8, 0, pref.c_str(), -1, nullptr, 0);
            std::wstring wid(static_cast<std::size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, pref.c_str(), -1, wid.data(), n);
            hr2 = enumerator->GetDevice(wid.c_str(), &device);
            if (FAILED(hr2))
            {
                hr2 = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            }
        }
        enumerator->Release();
        if (FAILED(hr2))
        {
            return false;
        }
    }

    HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(&client));
    device->Release();
    if (FAILED(hr))
    {
        client = nullptr;
        return false;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = 96000;

    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                            kPlaybackBufferDuration, 0, &wfx, nullptr);
    if (FAILED(hr))
    {
        close();
        return false;
    }

    client->GetBufferSize(&buffer_frames);

    hr = client->GetService(IID_PPV_ARGS(&renderer));
    if (FAILED(hr))
    {
        close();
        return false;
    }

    if (FAILED(client->Start()))
    {
        close();
        return false;
    }
    return true;
}

class AudioPlaybackWin32 : public tk::AudioPlayback
{
public:
    explicit AudioPlaybackWin32(Endpoint endpoint) : endpoint_(endpoint)
    {
        render_thread_ = std::thread(
            [this]()
            {
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                render_loop_();
                endpoint_.close();
                if (SUCCEEDED(com))
                {
                    CoUninitialize();
                }
            });
    }

    ~AudioPlaybackWin32() override
    {
        stop_.store(true, std::memory_order_release);
        if (render_thread_.joinable())
        {
            render_thread_.join();
        }
    }

    void push_frame(const std::int16_t* samples, std::size_t sample_count,
                    std::uint32_t /*sample_rate*/, std::uint32_t /*num_channels*/) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        // Cap to ~500ms to prevent unbounded growth if the render thread lags.
        if (pending_.size() + sample_count > 48000 / 2)
        {
            return;
        }
        pending_.insert(pending_.end(), samples, samples + sample_count);
    }

private:
    void render_loop_()
    {
        int wait_ticks = 0;
        while (!stop_.load(std::memory_order_acquire))
        {
            Sleep(10);

            if (!endpoint_.client)
            {
                // The device went away: try again twice a second.
                if (++wait_ticks >= 50)
                {
                    wait_ticks = 0;
                    endpoint_.open();
                }
                continue;
            }

            UINT32 padding = 0;
            HRESULT hr = endpoint_.client->GetCurrentPadding(&padding);
            if (FAILED(hr))
            {
                endpoint_.close(); // unplugged, disabled or reformatted
                continue;
            }
            const UINT32 available = endpoint_.buffer_frames - padding;

            std::vector<std::int16_t> local;
            {
                std::lock_guard<std::mutex> lk(mu_);
                const std::size_t n =
                    std::min(static_cast<std::size_t>(available), pending_.size());
                local.assign(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(n));
                pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(n));
            }
            // Nothing to play: an underrun is already silent, and writing silence
            // would delay everything that arrives after it.
            if (local.empty())
            {
                continue;
            }

            BYTE* buf = nullptr;
            const auto frames = static_cast<UINT32>(local.size());
            hr = endpoint_.renderer->GetBuffer(frames, &buf);
            if (FAILED(hr))
            {
                endpoint_.close();
                continue;
            }
            std::memcpy(buf, local.data(), local.size() * sizeof(std::int16_t));
            endpoint_.renderer->ReleaseBuffer(frames, 0);
        }
    }

    Endpoint endpoint_;
    std::atomic<bool> stop_{false};
    std::thread render_thread_;
    std::mutex mu_;
    std::vector<std::int16_t> pending_;
};

} // namespace

namespace tk
{

std::unique_ptr<tk::AudioPlayback> make_audio_playback_win32()
{
    Endpoint endpoint;
    if (!endpoint.open())
    {
        return nullptr;
    }
    return std::make_unique<AudioPlaybackWin32>(endpoint);
}

} // namespace tk
