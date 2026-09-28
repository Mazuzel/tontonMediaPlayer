#include "FramePacer.h"

#include <thread>

void FramePacer::setFps(unsigned int fps)
{
    m_fps = fps > 0 ? fps : 24;
    m_interval = std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1)) / m_fps;
    m_started = false;
}

unsigned int FramePacer::waitNext()
{
    Clock::time_point now = Clock::now();
    if (!m_started)
    {
        m_started = true;
        m_next = now + m_interval;
        return 0;
    }

    if (now < m_next)
    {
        std::this_thread::sleep_until(m_next);
    }
    m_next += m_interval;

    // stalled past one or more deadlines: skip them, keep the frame phase
    now = Clock::now();
    unsigned int dropped = 0;
    if (m_next <= now)
    {
        dropped = static_cast<unsigned int>((now - m_next) / m_interval) + 1;
        m_next += m_interval * dropped;
    }
    return dropped;
}
