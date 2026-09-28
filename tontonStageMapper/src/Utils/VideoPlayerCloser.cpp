#include "VideoPlayerCloser.h"

// OF only defines OF_VIDEO_PLAYER_GSTREAMER inside ofVideoPlayer.cpp: mirror its default choice
#if defined(OF_VIDEO_PLAYER_GSTREAMER) || (defined(TARGET_LINUX) && !defined(TARGET_ANDROID))
#define CLOSE_GST_PLAYERS_IN_BACKGROUND
#include "ofGstVideoPlayer.h"
#endif

#include <chrono>
#include <thread>

namespace
{
    // a video that never finishes prerolling (broken file) is closed anyway after this delay
    const auto kPrerollTimeout = std::chrono::seconds(10);
}

VideoPlayerCloser& VideoPlayerCloser::get()
{
    static VideoPlayerCloser instance;
    return instance;
}

void VideoPlayerCloser::close(ofVideoPlayer& player)
{
#ifdef CLOSE_GST_PLAYERS_IN_BACKGROUND
    std::shared_ptr<ofBaseVideoPlayer> backend = player.getPlayer();
    player.setPlayer(std::make_shared<ofGstVideoPlayer>());

    // no pipeline was ever created (nothing loaded): nothing to tear down
    // (isInitialized() can't tell: for GStreamer it is an alias of isLoaded())
    auto gstBackend = std::dynamic_pointer_cast<ofGstVideoPlayer>(backend);
    if (!gstBackend || gstBackend->getGstVideoUtils()->getPipeline() == nullptr)
    {
        backend->close();
        return;
    }

    // the thread only borrows the backend: the main thread keeps ownership and destroys it
    ofBaseVideoPlayer* rawBackend = backend.get();
    PendingClose pending;
    pending.backend = backend;
    pending.done = std::async(std::launch::async, [rawBackend]() {
        auto deadline = std::chrono::steady_clock::now() + kPrerollTimeout;
        // wait for the end of preroll (isLoaded() alone turns true as soon as any element is paused);
        // this also makes the startup prewarm actually initialize the decoder
        while (!(rawBackend->isLoaded() && rawBackend->getWidth() > 0) && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        rawBackend->close();
    });
    m_pending.push_back(std::move(pending));
#else
    player.close();
#endif
}

void VideoPlayerCloser::collect()
{
    for (auto itr = m_pending.begin(); itr != m_pending.end();)
    {
        if (itr->done.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            itr = m_pending.erase(itr);  // destroys the backend on the main thread
        }
        else
        {
            ++itr;
        }
    }
}

void VideoPlayerCloser::waitAll()
{
    for (auto& pending : m_pending)
    {
        pending.done.wait();
    }
    m_pending.clear();
}
