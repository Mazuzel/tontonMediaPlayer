#include "VideoAudio.h"

// OF only defines OF_VIDEO_PLAYER_GSTREAMER inside ofVideoPlayer.cpp: mirror its default choice
#if defined(OF_VIDEO_PLAYER_GSTREAMER) || (defined(TARGET_LINUX) && !defined(TARGET_ANDROID))
#define GST_VIDEO_BACKEND
#include "ofGstVideoPlayer.h"
#endif

void disableAudio(ofVideoPlayer& player)
{
#ifdef GST_VIDEO_BACKEND
    auto gstPlayer = std::dynamic_pointer_cast<ofGstVideoPlayer>(player.getPlayer());
    if (!gstPlayer) return;
    GstElement* pipeline = gstPlayer->getGstVideoUtils()->getPipeline();
    if (pipeline == nullptr || g_object_class_find_property(G_OBJECT_GET_CLASS(pipeline), "flags") == nullptr) return;

    // playbin(3) flags: drop "audio" (GST_PLAY_FLAG_AUDIO): no audio decoding, no audio sink
    const guint kPlayFlagAudio = 1 << 1;
    guint flags = 0;
    g_object_get(G_OBJECT(pipeline), "flags", &flags, nullptr);
    g_object_set(G_OBJECT(pipeline), "flags", flags & ~kPlayFlagAudio, nullptr);
#else
    // other backends (AVFoundation) keep the volume set before the end of loading and apply it when ready
    player.setVolume(0);
#endif
}
