// Qt6 audio output backend for tk::AudioPlayback.
// Uses QAudioSink (Qt Multimedia) to play 48kHz/16-bit/mono S16LE PCM received
// from remote MatrixRTC participants.  Frames arrive on a worker thread at
// ~100 Hz (10 ms / 480 samples at 48kHz).

#include "audio_playback.h"
#include "audio_sink_policy.h"

#include <tesseract/settings.h>

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QBuffer>
#include <QIODevice>
#include <QMediaDevices>
#include <QPointer>
#include <QThread>

#include <cstring>
#include <memory>
#include <vector>

namespace
{

// Returns the preferred audio output device. Falls back to the system default
// if the user preference is empty or the named device is not found.
QAudioDevice preferred_audio_output()
{
    QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    const std::string& pref = tesseract::Settings::instance().audio_output_device_id;
    if (!pref.empty())
    {
        const QByteArray want = QByteArray::fromStdString(pref);
        for (const QAudioDevice& d : QMediaDevices::audioOutputs())
        {
            if (d.id() == want)
            {
                dev = d;
                break;
            }
        }
    }
    return dev;
}

class AudioPlaybackQt : public tk::AudioPlayback
{
public:
    AudioPlaybackQt()
    {
        fmt_.setSampleRate(48000);
        fmt_.setChannelCount(1);
        fmt_.setSampleFormat(QAudioFormat::Int16);
        // The sink lives on a thread of its own: Qt objects may only be used
        // on their own thread, and frames arrive on an SDK worker.
        context_.moveToThread(&thread_);
        thread_.start();
    }

    ~AudioPlaybackQt() override
    {
        QMetaObject::invokeMethod(
            &context_,
            [this]
            {
                io_.clear();
                sink_.reset();
                context_.moveToThread(nullptr);
            },
            Qt::BlockingQueuedConnection);
        thread_.quit();
        thread_.wait();
    }

    void push_frame(const std::int16_t* samples, std::size_t sample_count,
                    std::uint32_t sample_rate, std::uint32_t num_channels) override
    {
        QMetaObject::invokeMethod(
            &context_,
            [this, frame = std::vector<std::int16_t>(samples, samples + sample_count), sample_rate,
             num_channels]
            {
                write_(frame.data(), frame.size(), sample_rate, num_channels);
            },
            Qt::QueuedConnection);
    }

private:
    // On thread_.
    void write_(const std::int16_t* samples, std::size_t sample_count, std::uint32_t sample_rate,
                std::uint32_t num_channels)
    {
        // Re-open with new format if the stream parameters change mid-call.
        if (static_cast<int>(sample_rate) != fmt_.sampleRate() ||
            static_cast<int>(num_channels) != fmt_.channelCount())
        {
            fmt_.setSampleRate(static_cast<int>(sample_rate));
            fmt_.setChannelCount(static_cast<int>(num_channels));
            build_sink_();
        }
        else if (rebuild_.should_rebuild(healthy_(), tk::SinkRebuildPolicy::Clock::now()))
        {
            // The system dropped the stream (output device removed, audio server restarted):
            // Qt deletes the sink's device without telling us.
            build_sink_();
        }

        // `io_` is a QPointer: a device Qt deleted reads as null here instead of dangling.
        QIODevice* io = io_.data();
        if (!io || !healthy_())
        {
            return;
        }
        const auto* bytes = reinterpret_cast<const char*>(samples);
        const qsizetype len =
            static_cast<qsizetype>(sample_count) * static_cast<qsizetype>(sizeof(std::int16_t));
        io->write(bytes, len);
    }

    // A started sink is Active or Idle (nothing queued yet); Stopped or an error means it is gone.
    bool healthy_() const
    {
        return sink_ && !io_.isNull() && sink_->state() != QAudio::StoppedState &&
               sink_->error() == QAudio::NoError;
    }

    // (Re)creates the sink for fmt_ on the preferred device; leaves no device on failure.
    void build_sink_()
    {
        io_.clear();
        if (sink_)
        {
            sink_->stop();
            sink_.reset();
        }
        const QAudioDevice dev = preferred_audio_output();
        if (!dev.isFormatSupported(fmt_))
        {
            return;
        }
        sink_ = std::make_unique<QAudioSink>(dev, fmt_);
        // Generous buffer (200 ms) to absorb jitter without underruns.
        sink_->setBufferSize(static_cast<qsizetype>(fmt_.sampleRate() * fmt_.channelCount() *
                                                    sizeof(std::int16_t) / 5));
        io_ = sink_->start();
    }

    QAudioFormat fmt_;
    std::unique_ptr<QAudioSink> sink_;
    QPointer<QIODevice> io_; // owned by sink_; Qt may delete it behind our back
    tk::SinkRebuildPolicy rebuild_;
    QThread thread_;
    QObject context_; // moved to thread_; queued frames target it
};

} // namespace

namespace tk::qt6
{

std::unique_ptr<tk::AudioPlayback> make_audio_playback_qt()
{
    if (QMediaDevices::audioOutputs().isEmpty())
    {
        return nullptr;
    }
    return std::make_unique<AudioPlaybackQt>();
}

} // namespace tk::qt6
