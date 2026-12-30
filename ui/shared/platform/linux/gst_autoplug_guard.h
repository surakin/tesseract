#pragma once

// Received media is untrusted, and decodebin plugs whatever the bytes look
// like. A playlist or manifest demuxer would then download the URLs written
// inside the "video", so only known elements are plugged.

#include <gst/gst.h>

#include <cstring>
#include <initializer_list>

namespace tk::gst
{

// Decoders and parsers only transform the bytes. Demuxers can follow links
// (playlists, manifests, edit lists, SDP), so only plain containers are allowed.
inline bool is_plug_allowed(const char* factory_name, const char* klass)
{
    if (!factory_name || !klass || std::strstr(klass, "Source"))
    {
        return false;
    }
    if (!std::strstr(klass, "Demux"))
    {
        return true;
    }
    for (const char* allowed : {"qtdemux", "matroskademux", "oggdemux", "avidemux", "flvdemux",
                                "wavparse", "aiffparse", "id3demux", "apedemux", "icydemux",
                                "tsdemux", "mpegpsdemux", "asfdemux", "multipartdemux", "dvdemux"})
    {
        if (std::strcmp(factory_name, allowed) == 0)
        {
            return true;
        }
    }
    return false;
}

// Connect right after creating any decodebin that will see received bytes.
inline void guard_autoplug(GstElement* decodebin)
{
    // GstAutoplugSelectResult is not in a public header: 0 tries, 2 skips.
    g_signal_connect(
        decodebin, "autoplug-select",
        G_CALLBACK(+[](GstElement*, GstPad*, GstCaps*, GstElementFactory* factory, gpointer) -> int
                   {
                       const bool allowed = is_plug_allowed(
                           gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)),
                           gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_KLASS));
                       return allowed ? 0 : 2;
                   }),
        nullptr);
}

} // namespace tk::gst
