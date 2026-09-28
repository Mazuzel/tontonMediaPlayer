#include "FrameProfiler.h"

#include <iomanip>
#include <sstream>

namespace
{
    double elapsedMs(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to)
    {
        return std::chrono::duration<double, std::milli>(to - from).count();
    }
}

void FrameProfiler::setEnabled(bool enabled)
{
    if (enabled == m_enabled) return;
    m_enabled = enabled;

    // start a fresh measurement window
    m_cpuStarts.clear();
    m_cpuStats.clear();
    m_gpuStats.clear();
    m_gpuOpen.clear();
    for (auto& frame : m_gpuFrames) frame.used = 0;
    m_hasLastFrame = false;
    m_frames = 0;
    m_gpuSampleFrames = 0;
    m_hitches = 0;
    m_frameSumMs = 0.0;
    m_frameMaxMs = 0.0;
    m_windowStart = Clock::now();
    m_report = enabled ? "profiler: collecting..." : "";
    ofLogNotice("profiler") << (enabled ? "enabled" : "disabled");
}

void FrameProfiler::beginFrame()
{
    if (!m_enabled) return;

    Clock::time_point now = Clock::now();
    if (m_hasLastFrame)
    {
        closeFrame();

        double frameMs = elapsedMs(m_lastFrameStart, now);
        m_frameSumMs += frameMs;
        m_frameMaxMs = std::max(m_frameMaxMs, frameMs);
        if (frameMs > 1.5 * 1000.0 / m_targetFps)
        {
            m_hitches++;
        }
        m_frames++;
    }
    m_lastFrameStart = now;
    m_hasLastFrame = true;

    // read back the GPU queries issued kGpuLatency frames ago, then reuse that slot
    m_gpuFrameIdx = (m_gpuFrameIdx + 1) % kGpuLatency;
    collectGpuFrame(m_gpuFrames[m_gpuFrameIdx]);
    m_gpuFrames[m_gpuFrameIdx].used = 0;
    m_gpuOpen.clear();

    if (elapsedMs(m_windowStart, now) >= 1000.0 && m_frames > 0)
    {
        buildReport();
        ofLogNotice("profiler") << "\n" << m_report;

        for (auto& entry : m_cpuStats) entry.second = Stat();
        for (auto& entry : m_gpuStats) entry.second = Stat();
        m_frames = 0;
        m_gpuSampleFrames = 0;
        m_hitches = 0;
        m_frameSumMs = 0.0;
        m_frameMaxMs = 0.0;
        m_windowStart = now;
    }
}

void FrameProfiler::closeFrame()
{
    for (auto& entry : m_cpuStats)
    {
        Stat& stat = entry.second;
        stat.sumMs += stat.frameMs;
        stat.maxMs = std::max(stat.maxMs, stat.frameMs);
        stat.frameMs = 0.0;
    }
}

void FrameProfiler::beginCpu(const std::string& name)
{
    if (!m_enabled) return;
    m_cpuStarts[name] = Clock::now();
}

void FrameProfiler::endCpu(const std::string& name)
{
    if (!m_enabled) return;
    auto itr = m_cpuStarts.find(name);
    if (itr == m_cpuStarts.end()) return;  // profiler enabled mid-section
    m_cpuStats[name].frameMs += elapsedMs(itr->second, Clock::now());
    m_cpuStarts.erase(itr);
}

void FrameProfiler::beginGpu(const std::string& name)
{
    if (!m_enabled) return;
#ifndef TARGET_OPENGLES
    if (!m_gpuChecked)
    {
        m_gpuChecked = true;
        m_gpuSupported = GLEW_VERSION_3_3 || GLEW_ARB_timer_query;
        if (!m_gpuSupported) ofLogWarning("profiler") << "GL timer queries not supported, GPU timings disabled";
    }
    if (!m_gpuSupported) return;

    GpuFrame& frame = m_gpuFrames[m_gpuFrameIdx];
    if (frame.used == frame.queries.size())
    {
        GpuQuery query;
        glGenQueries(1, &query.begin);
        glGenQueries(1, &query.end);
        frame.queries.push_back(query);
    }
    GpuQuery& query = frame.queries[frame.used];
    query.name = name;
    glQueryCounter(query.begin, GL_TIMESTAMP);
    m_gpuOpen[name] = frame.used;
    frame.used++;
#endif
}

void FrameProfiler::endGpu(const std::string& name)
{
    if (!m_enabled || !m_gpuSupported) return;
#ifndef TARGET_OPENGLES
    auto itr = m_gpuOpen.find(name);
    if (itr == m_gpuOpen.end()) return;
    glQueryCounter(m_gpuFrames[m_gpuFrameIdx].queries[itr->second].end, GL_TIMESTAMP);
    m_gpuOpen.erase(itr);
#endif
}

void FrameProfiler::collectGpuFrame(GpuFrame& frame)
{
#ifndef TARGET_OPENGLES
    if (frame.used == 0) return;

    // results not ready yet: drop this frame rather than stall
    GLint available = 0;
    glGetQueryObjectiv(frame.queries[frame.used - 1].end, GL_QUERY_RESULT_AVAILABLE, &available);
    if (!available) return;

    std::map<std::string, double> frameTotals;
    for (size_t i = 0; i < frame.used; i++)
    {
        GLuint64 begin = 0;
        GLuint64 end = 0;
        glGetQueryObjectui64v(frame.queries[i].begin, GL_QUERY_RESULT, &begin);
        glGetQueryObjectui64v(frame.queries[i].end, GL_QUERY_RESULT, &end);
        if (end > begin) frameTotals[frame.queries[i].name] += (end - begin) / 1.0e6;
    }
    for (auto& entry : frameTotals)
    {
        Stat& stat = m_gpuStats[entry.first];
        stat.sumMs += entry.second;
        stat.maxMs = std::max(stat.maxMs, entry.second);
    }
    m_gpuSampleFrames++;
#endif
}

void FrameProfiler::appendStats(std::stringstream& out, const std::map<std::string, Stat>& stats, int frames)
{
    for (auto& entry : stats)
    {
        out << "  " << entry.first << " " << entry.second.sumMs / std::max(frames, 1) << "/" << entry.second.maxMs;
    }
}

void FrameProfiler::buildReport()
{
    std::stringstream out;
    out << std::fixed << std::setprecision(1);
    out << "fps " << 1000.0 * m_frames / m_frameSumMs
        << "  frame avg " << m_frameSumMs / m_frames << " max " << m_frameMaxMs << " ms"
        << "  hitches " << m_hitches << "\n";
    out << "cpu ms avg/max";
    appendStats(out, m_cpuStats, m_frames);
    out << "\ngpu ms avg/max";
    if (m_gpuSampleFrames == 0) out << "  n/a";
    appendStats(out, m_gpuStats, m_gpuSampleFrames);
    m_report = out.str();
}
