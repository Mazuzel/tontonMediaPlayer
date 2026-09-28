#pragma once

#include "ofMain.h"

#include <future>
#include <memory>
#include <vector>

// Closes video players without blocking the main thread.
// With GStreamer, closing a pipeline blocks for 70-260 ms (state changes, release of the
// CUDA decoder context), and a pipeline still prerolling can't be torn down at all.
// The player's backend is detached and closed by a short-lived thread that is the only one
// to use it; the backend object itself is destroyed back on the main thread by collect().
// With other video backends players are closed synchronously.
class VideoPlayerCloser
{
public:
    static VideoPlayerCloser& get();

    // the ofVideoPlayer gets a fresh backend and can be loaded again right away
    void close(ofVideoPlayer& player);
    // call once per frame from the main thread
    void collect();
    // blocks until all pending closes are done (app exit)
    void waitAll();

private:
    struct PendingClose
    {
        std::shared_ptr<ofBaseVideoPlayer> backend;
        std::future<void> done;
    };
    std::vector<PendingClose> m_pending;
};
