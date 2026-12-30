// macOS audio capture backend for tk::AudioCapture.
// Uses AVAudioEngine + AVAudioInputNode. Installs a tap on the input node
// to receive PCM buffers at 48kHz/16-bit/mono.
// Requests microphone permission synchronously before starting.

#include "audio_capture.h"
#include "weak_self.h"

#include <tesseract/settings.h>

#import <AVFoundation/AVFoundation.h>
#import <AudioUnit/AudioUnit.h>
#import <CoreAudio/CoreAudio.h>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

namespace
{

using PostFn = tk::AudioCapturePostFn;

class AudioCaptureMacOS : public tk::AudioCapture, public tk::EnableWeakSelf<AudioCaptureMacOS>
{
public:
    explicit AudioCaptureMacOS(PostFn post) : post_(std::move(post))
    {
    }

    ~AudioCaptureMacOS() override
    {
        invalidate_weak_self();
        cancel();
    }

    void start() override
    {
        if (recording_)
        {
            return;
        }

        // Mark recording early to block re-entry during the async permission
        // dialog. start_tp_ is set in start_engine_() so duration reflects
        // actual recording time, not the permission wait.
        pcm_.clear();
        waveform_.clear();
        window_buf_.clear();
        window_byte_count_ = 0;
        start_tp_ = std::chrono::steady_clock::now();
        recording_ = true;

        // Request mic permission asynchronously. Blocking the main thread
        // here with a semaphore prevents the system permission sheet from
        // being presented (it also needs the run loop).
        //
        // guarded() is called HERE, synchronously (this is a normal,
        // directly-invoked member function — `this` is definitely alive) —
        // NOT from inside the completion block below, which fires later, on
        // whatever thread AVFoundation uses, possibly after this object is
        // gone (the permission dialog can take many seconds). on_auth
        // already carries its own weak token; the block just calls it.
        // __block (not a plain local): guarded()'s returned closure has a
        // non-const operator() (it's declared mutable), and an ObjC block
        // captures by-value locals as const unless marked __block.
        __block auto on_auth = guarded(
            [this](BOOL auth) mutable
            {
                if (!auth)
                {
                    post_(guarded(
                        [this]()
                        {
                            recording_ = false;
                            fire_error_();
                        }));
                    return;
                }
                post_(guarded(
                    [this]()
                    {
                        if (recording_)
                        {
                            start_engine_();
                        }
                    }));
            });
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                                 completionHandler:^(BOOL auth) {
                                     on_auth(auth);
                                 }];
    }

    void stop() override
    {
        if (!recording_)
        {
            return;
        }
        finish_(/*send=*/true);
    }

    void cancel() override
    {
        if (!recording_)
        {
            return;
        }
        finish_(/*send=*/false);
    }

    bool is_recording() const override
    {
        return recording_;
    }

    void set_frame_callback(std::function<void(const std::int16_t*, std::size_t)> cb) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        frame_callback_ = std::move(cb);
    }
    void clear_frame_callback() override
    {
        std::lock_guard<std::mutex> lk(mu_);
        frame_callback_ = nullptr;
    }

    std::uint64_t duration_ms() const override
    {
        if (!recording_)
        {
            return 0;
        }
        using namespace std::chrono;
        return static_cast<uint64_t>(
            duration_cast<milliseconds>(steady_clock::now() - start_tp_).count());
    }

private:
    void handle_buffer_(AVAudioPCMBuffer* buf)
    {
        const std::uint32_t frame_count = buf.frameLength;
        const auto* s16 = reinterpret_cast<const int16_t*>(buf.int16ChannelData[0]);
        const std::size_t bytes = frame_count * 2;

        std::function<void(const std::int16_t*, std::size_t)> frame_cb;
        {
            std::lock_guard<std::mutex> lk(mu_);
            pcm_.insert(pcm_.end(), reinterpret_cast<const uint8_t*>(s16),
                        reinterpret_cast<const uint8_t*>(s16) + bytes);
            window_buf_.insert(window_buf_.end(), s16, s16 + frame_count);
            window_byte_count_ += bytes;
            frame_cb = frame_callback_;

            if (window_byte_count_ >= 9600)
            {
                int16_t peak = 0;
                for (int16_t v : window_buf_)
                {
                    peak = std::max(peak, static_cast<int16_t>(std::abs(v)));
                }
                std::uint16_t amp =
                    static_cast<uint16_t>(static_cast<uint32_t>(peak) * 1000 / 32767);
                waveform_.push_back(amp);
                window_buf_.clear();
                window_byte_count_ = 0;

                if (on_amplitude)
                {
                    auto cb = on_amplitude;
                    post_(
                        [cb, amp]()
                        {
                            cb(amp);
                        });
                }
            }
        }
        if (frame_cb)
        {
            frame_cb(s16, frame_count);
        }
    }

    void start_engine_()
    {
        // Called on the UI thread after mic permission is granted.
        start_tp_ = std::chrono::steady_clock::now();
        open_engine_();
    }

    // AVAudioEngine stops itself when the input hardware changes (a headset
    // connects, say); the recording carries on with a fresh engine and tap.
    void watch_engine_()
    {
        config_observer_ = [NSNotificationCenter.defaultCenter
            addObserverForName:AVAudioEngineConfigurationChangeNotification
                        object:engine_
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification*) {
                        if (recording_ && engine_ && !engine_.isRunning)
                        {
                            close_engine_();
                            open_engine_();
                        }
                    }];
    }

    void close_engine_()
    {
        if (config_observer_)
        {
            [NSNotificationCenter.defaultCenter removeObserver:config_observer_];
            config_observer_ = nil;
        }
        if (engine_)
        {
            [engine_.inputNode removeTapOnBus:0];
            [engine_ stop];
            engine_ = nil;
        }
        converter_ = nil;
    }

    void open_engine_()
    {
        engine_ = [[AVAudioEngine alloc] init];
        AVAudioInputNode* input = engine_.inputNode;

        // Select the preferred input device if one is configured.
        // The stored ID is an AVFoundation UUID string (e.g. "AppleHDAEngineInput:1B,0,1,1:0"),
        // NOT a decimal integer. Enumerate CoreAudio devices, find the one whose
        // kAudioDevicePropertyDeviceUID matches, then set it on the audio unit.
        const std::string& pref = tesseract::Settings::instance().audio_input_device_id;
        if (!pref.empty())
        {
            AudioDeviceID dev_id = kAudioObjectUnknown;

            // Get the list of all audio devices.
            AudioObjectPropertyAddress addr{kAudioHardwarePropertyDevices,
                                            kAudioObjectPropertyScopeGlobal,
                                            kAudioObjectPropertyElementMain};
            UInt32 data_size = 0;
            if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, nullptr,
                                               &data_size) == noErr &&
                data_size > 0)
            {
                const UInt32 count = data_size / sizeof(AudioDeviceID);
                std::vector<AudioDeviceID> devices(count);
                if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr,
                                               &data_size, devices.data()) == noErr)
                {
                    NSString* target_uid = [NSString stringWithUTF8String:pref.c_str()];
                    for (AudioDeviceID candidate : devices)
                    {
                        AudioObjectPropertyAddress uid_addr{kAudioDevicePropertyDeviceUID,
                                                            kAudioObjectPropertyScopeGlobal,
                                                            kAudioObjectPropertyElementMain};
                        CFStringRef uid_cf = nullptr;
                        UInt32 uid_size = sizeof(uid_cf);
                        if (AudioObjectGetPropertyData(candidate, &uid_addr, 0, nullptr, &uid_size,
                                                       &uid_cf) == noErr &&
                            uid_cf != nullptr)
                        {
                            bool match = [(__bridge NSString*)uid_cf isEqualToString:target_uid];
                            CFRelease(uid_cf);
                            if (match)
                            {
                                dev_id = candidate;
                                break;
                            }
                        }
                    }
                }
            }

            if (dev_id != kAudioObjectUnknown)
            {
                AudioUnit au = input.audioUnit;
                AudioUnitSetProperty(au, kAudioOutputUnitProperty_CurrentDevice,
                                     kAudioUnitScope_Global, 0, &dev_id, sizeof(dev_id));
            }
            // If not found, fall back to the default input device (no action needed).
        }

        // A tap must use the input node's own format: a 48 kHz tap on a 44.1 kHz
        // or 16 kHz microphone raises an uncaught NSException. The tap runs in
        // the hardware format and an AVAudioConverter brings each buffer to the
        // 48 kHz mono Int16 the rest of the recorder expects.
        // Ask for the input side: after switching devices above, the output
        // format can still be the previous default's.
        AVAudioFormat* hw_fmt = [input inputFormatForBus:0];
        AVAudioFormat* fmt = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatInt16
                                                              sampleRate:48000
                                                                channels:1
                                                             interleaved:YES];
        converter_ = [[AVAudioConverter alloc] initFromFormat:hw_fmt toFormat:fmt];
        if (!converter_ || hw_fmt.sampleRate <= 0 || hw_fmt.channelCount == 0)
        {
            // No usable input (no microphone, or a format the converter cannot
            // read): a tap on that format would raise, so report the failure.
            converter_ = nil;
            engine_ = nil;
            recording_ = false;
            fire_error_();
            return;
        }
        AVAudioConverter* converter = converter_;

        [input
            installTapOnBus:0
                 bufferSize:4800
                     format:hw_fmt
                      block:^(AVAudioPCMBuffer* buf, AVAudioTime*) {
                          if (!converter || buf.frameLength == 0)
                          {
                              return;
                          }
                          const double ratio = 48000.0 / hw_fmt.sampleRate;
                          const AVAudioFrameCount cap =
                              static_cast<AVAudioFrameCount>(buf.frameLength * ratio) + 64;
                          AVAudioPCMBuffer* out = [[AVAudioPCMBuffer alloc] initWithPCMFormat:fmt
                                                                                frameCapacity:cap];
                          __block bool supplied = false;
                          NSError* conv_err = nil;
                          AVAudioConverterOutputStatus status = [converter
                                 convertToBuffer:out
                                           error:&conv_err
                              withInputFromBlock:^AVAudioBuffer*(
                                  AVAudioPacketCount, AVAudioConverterInputStatus* in_status) {
                                  if (supplied)
                                  {
                                      *in_status = AVAudioConverterInputStatus_NoDataNow;
                                      return nil;
                                  }
                                  supplied = true;
                                  *in_status = AVAudioConverterInputStatus_HaveData;
                                  return buf;
                              }];
                          if (status == AVAudioConverterOutputStatus_Error || out.frameLength == 0)
                          {
                              return;
                          }
                          handle_buffer_(out);
                      }];

        NSError* err = nil;
        [engine_ startAndReturnError:&err];
        if (err)
        {
            [input removeTapOnBus:0];
            engine_ = nil;
            recording_ = false;
            fire_error_();
            return;
        }
        watch_engine_();
    }

    void finish_(bool send)
    {
        close_engine_();
        recording_ = false;

        using namespace std::chrono;
        const std::uint64_t dur = static_cast<uint64_t>(
            duration_cast<milliseconds>(steady_clock::now() - start_tp_).count());

        if (send && on_stopped)
        {
            std::vector<uint8_t> pcm;
            std::vector<uint16_t> wf;
            {
                std::lock_guard<std::mutex> lk(mu_);
                pcm = std::move(pcm_);
                wf = std::move(waveform_);
            }
            auto cb = on_stopped;
            post_(
                [cb, pcm = std::move(pcm), wf = std::move(wf), dur]() mutable
                {
                    cb(std::move(pcm), std::move(wf), dur);
                });
        }
    }

    void fire_error_()
    {
        if (on_stopped)
        {
            auto cb = on_stopped;
            post_(
                [cb]() mutable
                {
                    cb({}, {}, 0);
                });
        }
    }

    PostFn post_;
    bool recording_ = false;
    AVAudioEngine* __strong engine_ = nil;
    AVAudioConverter* __strong converter_ = nil;
    id config_observer_ = nil;
    std::chrono::steady_clock::time_point start_tp_;

    std::mutex mu_;
    std::vector<std::uint8_t> pcm_;
    std::vector<std::uint16_t> waveform_;
    std::vector<int16_t> window_buf_;
    std::size_t window_byte_count_ = 0;
    std::function<void(const std::int16_t*, std::size_t)> frame_callback_;
};

} // namespace

namespace tk
{

std::unique_ptr<AudioCapture> make_audio_capture_macos(AudioCapturePostFn post)
{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    AVCaptureDeviceDiscoverySession* session = [AVCaptureDeviceDiscoverySession
        discoverySessionWithDeviceTypes:@[
            AVCaptureDeviceTypeBuiltInMicrophone, AVCaptureDeviceTypeExternalUnknown
        ]
                              mediaType:AVMediaTypeAudio
                               position:AVCaptureDevicePositionUnspecified];
#pragma clang diagnostic pop
    if (session.devices.count == 0)
    {
        return nullptr;
    }
    return std::make_unique<AudioCaptureMacOS>(std::move(post));
}

} // namespace tk
