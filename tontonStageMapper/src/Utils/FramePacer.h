#pragma once

#include <chrono>

// Frame rate limiter replacing ofSetFrameRate(): sleeps until the next frame deadline
// (no busy-wait), and drops missed deadlines after a stall instead of catching up,
// so the loop never runs above the target rate.
class FramePacer
{
public:
    void setFps(unsigned int fps);
    unsigned int getFps() const { return m_fps; }

    // call once per frame; returns the number of deadlines dropped (0 when on time)
    unsigned int waitNext();

private:
    using Clock = std::chrono::steady_clock;

    unsigned int m_fps = 24;
    Clock::duration m_interval = std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1)) / 24;
    Clock::time_point m_next;
    bool m_started = false;
};
