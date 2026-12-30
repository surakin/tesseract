// GTK4 audio backend for tk::AudioPlayer. A giostreamsrc ! decodebin pipeline
// over a GMemoryInputStream, so the voice payload is never spilled to disk.
// Progress callbacks fire on a g_timeout
// (~60 ms) and on EOS / error. Both timers run on the GTK main loop, so
// the on_progress handler is already on the UI thread.

#include "platform/linux/gst_autoplug_guard.h"
#include "audio.h"
#include "platform/linux/gst_hw_probe.h"

#include <gio/gio.h>
#include <glib.h>
#include <gst/gst.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace tk::gtk4
{

class GtkAudioPlayer : public tk::AudioPlayer
{
public:
    GtkAudioPlayer()
    {
        gst::ensure_gst_init();
    }

    ~GtkAudioPlayer() override
    {
        stop_timer();
        teardown_pipeline_();
    }

    void play(const std::uint8_t* data, std::size_t size, std::string_view /*mime*/) override
    {
        reached_end_ = false;
        // The old pipeline reads bytes_ through its memory stream, so it must
        // be gone before the buffer is replaced.
        teardown_pipeline_();
        bytes_.assign(data, data + size);
        // giostreamsrc ! decodebin ! audioconvert ! autoaudiosink, reading the
        // clip from memory.
        GstElement* pipe = gst_pipeline_new("tk_voice_pipeline");
        GstElement* src = gst_element_factory_make("giostreamsrc", nullptr);
        GstElement* dec = gst_element_factory_make("decodebin", nullptr);
        if (dec)
        {
            tk::gst::guard_autoplug(dec);
        }
        GstElement* conv = gst_element_factory_make("audioconvert", nullptr);
        GstElement* sink = gst_element_factory_make("autoaudiosink", nullptr);
        if (!pipe || !src || !dec || !conv || !sink)
        {
            if (pipe)
            {
                gst_object_unref(pipe);
            }
            if (src)
            {
                gst_object_unref(src);
            }
            if (dec)
            {
                gst_object_unref(dec);
            }
            if (conv)
            {
                gst_object_unref(conv);
            }
            if (sink)
            {
                gst_object_unref(sink);
            }
            // A missing plugin is a playback failure the owner should show.
            playing_ = false;
            if (on_error)
            {
                on_error();
            }
            return;
        }

        GInputStream* stream =
            g_memory_input_stream_new_from_data(bytes_.data(), bytes_.size(), nullptr);
        g_object_set(src, "stream", stream, nullptr);
        g_object_unref(stream);

        gst_bin_add_many(GST_BIN(pipe), src, dec, conv, sink, nullptr);
        gst_element_link(src, dec);
        gst_element_link(conv, sink);
        // decodebin's audio pad shows up dynamically; wire it to audioconvert.
        g_signal_connect(dec, "pad-added", G_CALLBACK(&GtkAudioPlayer::on_pad_added), conv);

        current_pipeline_ = pipe;
        prerolled_ = false;
        pending_seek_ns_ = -1;

        GstBus* bus = gst_element_get_bus(pipe);
        bus_watch_id_ = gst_bus_add_watch(bus, &GtkAudioPlayer::on_bus_message, this);
        gst_object_unref(bus);

        gst_element_set_state(pipe, GST_STATE_PLAYING);
        playing_ = true;
        start_timer();
    }

    void pause() override
    {
        if (current_pipeline_)
        {
            gst_element_set_state(current_pipeline_, GST_STATE_PAUSED);
            playing_ = false;
        }
        stop_timer();
        fire_progress();
    }
    void resume() override
    {
        reached_end_ = false;
        if (current_pipeline_)
        {
            gst_element_set_state(current_pipeline_, GST_STATE_PLAYING);
            playing_ = true;
            start_timer();
        }
    }
    void stop() override
    {
        stop_timer();
        if (current_pipeline_)
        {
            gst_element_set_state(current_pipeline_, GST_STATE_NULL);
        }
        prerolled_ = false;
        pending_seek_ns_ = -1;
        playing_ = false;
        position_ns_ = 0;
        duration_ns_ = 0;
        fire_progress();
    }

    std::uint64_t position_ms() const override
    {
        if (!current_pipeline_)
        {
            return 0;
        }
        gint64 pos = 0;
        if (gst_element_query_position(current_pipeline_, GST_FORMAT_TIME, &pos))
        {
            return static_cast<std::uint64_t>(pos / GST_MSECOND);
        }
        return position_ns_ / GST_MSECOND;
    }
    std::uint64_t duration_ms() const override
    {
        if (!current_pipeline_)
        {
            return 0;
        }
        gint64 dur = 0;
        if (gst_element_query_duration(current_pipeline_, GST_FORMAT_TIME, &dur))
        {
            return static_cast<std::uint64_t>(dur / GST_MSECOND);
        }
        return duration_ns_ / GST_MSECOND;
    }
    bool is_playing() const override
    {
        return playing_;
    }
    bool reached_end() const override
    {
        return reached_end_;
    }

    void seek(std::uint64_t ms) override
    {
        reached_end_ = false;
        if (!current_pipeline_)
        {
            return;
        }
        if (!prerolled_)
        {
            // A seek before preroll is dropped; apply it on ASYNC_DONE.
            pending_seek_ns_ = static_cast<gint64>(ms) * GST_MSECOND;
            return;
        }
        send_seek_(static_cast<gint64>(ms) * GST_MSECOND);
        fire_progress();
    }

    void set_playback_rate(float rate) override
    {
        rate = std::max(rate, 0.5f);
        rate = std::min(rate, 3.0f);
        rate_ = rate;
        if (!current_pipeline_ || !prerolled_)
        {
            return; // applied on ASYNC_DONE
        }
        gint64 pos = 0;
        if (!gst_element_query_position(current_pipeline_, GST_FORMAT_TIME, &pos))
        {
            pos = 0;
        }
        send_seek_(pos);
    }
    float playback_rate() const override
    {
        return rate_;
    }

private:
    void send_seek_(gint64 position_ns)
    {
        if (!current_pipeline_)
        {
            return;
        }
        gst_element_seek(current_pipeline_, static_cast<gdouble>(rate_), GST_FORMAT_TIME,
                         static_cast<GstSeekFlags>(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
                         GST_SEEK_TYPE_SET, position_ns, GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE);
    }

private:
    void start_timer()
    {
        if (tick_source_id_)
        {
            return;
        }
        tick_source_id_ = g_timeout_add(60, &GtkAudioPlayer::on_tick, this);
    }
    void stop_timer()
    {
        if (tick_source_id_)
        {
            g_source_remove(tick_source_id_);
            tick_source_id_ = 0;
        }
    }
    void fire_progress()
    {
        if (on_progress)
        {
            on_progress();
        }
    }

    static gboolean on_tick(gpointer user_data)
    {
        auto* self = static_cast<GtkAudioPlayer*>(user_data);
        self->fire_progress();
        return self->playing_ ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
    }

    static void on_pad_added(GstElement* /*src*/, GstPad* new_pad, gpointer user_data)
    {
        auto* conv = static_cast<GstElement*>(user_data);
        GstPad* sink_pad = gst_element_get_static_pad(conv, "sink");
        if (!gst_pad_is_linked(sink_pad))
        {
            gst_pad_link(new_pad, sink_pad);
        }
        gst_object_unref(sink_pad);
    }

    static gboolean on_bus_message(GstBus* /*bus*/, GstMessage* msg, gpointer user_data)
    {
        auto* self = static_cast<GtkAudioPlayer*>(user_data);
        switch (GST_MESSAGE_TYPE(msg))
        {
        case GST_MESSAGE_EOS:
            self->reached_end_ = true;
            if (self->current_pipeline_)
            {
                // Kept for the finished row: a stopped pipeline knows neither.
                if (gint64 length = 0;
                    gst_element_query_duration(self->current_pipeline_, GST_FORMAT_TIME, &length))
                {
                    self->duration_ns_ = self->position_ns_ = static_cast<std::uint64_t>(length);
                }
                gst_element_set_state(self->current_pipeline_, GST_STATE_NULL);
            }
            self->prerolled_ = false; // a resume prerolls again
            self->playing_ = false;
            self->stop_timer();
            self->fire_progress();
            break;
        case GST_MESSAGE_ERROR:
            if (self->current_pipeline_)
            {
                gst_element_set_state(self->current_pipeline_, GST_STATE_NULL);
            }
            self->prerolled_ = false; // a resume prerolls again
            self->playing_ = false;
            self->stop_timer();
            self->fire_progress();
            if (self->on_error)
            {
                self->on_error();
            }
            break;
        case GST_MESSAGE_ASYNC_DONE:
            if (!self->prerolled_)
            {
                self->prerolled_ = true;
                if (self->pending_seek_ns_ >= 0 || self->rate_ != 1.0f)
                {
                    const gint64 to = std::max<gint64>(self->pending_seek_ns_, 0);
                    self->pending_seek_ns_ = -1;
                    self->send_seek_(to);
                }
                self->fire_progress();
            }
            break;
        case GST_MESSAGE_DURATION_CHANGED:
            self->fire_progress();
            break;
        default:
            break;
        }
        return TRUE;
    }

    GstElement* current_pipeline_ = nullptr;

    // Stops and releases the current pipeline and its bus watch, if any. The
    // watch goes first so no bus callback runs against a half-torn-down player.
    void teardown_pipeline_()
    {
        if (bus_watch_id_)
        {
            g_source_remove(bus_watch_id_);
            bus_watch_id_ = 0;
        }
        if (current_pipeline_)
        {
            gst_element_set_state(current_pipeline_, GST_STATE_NULL);
            gst_object_unref(current_pipeline_);
            current_pipeline_ = nullptr;
        }
    }
    std::vector<std::uint8_t> bytes_;
    bool playing_ = false;
    bool reached_end_ = false;
    bool prerolled_ = false;
    gint64 pending_seek_ns_ = -1;
    guint tick_source_id_ = 0;
    guint bus_watch_id_ = 0;
    std::uint64_t position_ns_ = 0;
    std::uint64_t duration_ns_ = 0;
    float rate_ = 1.0f;
};

std::unique_ptr<tk::AudioPlayer> make_audio_player_gtk()
{
    return std::make_unique<GtkAudioPlayer>();
}

} // namespace tk::gtk4
