#pragma once

#include "ofMain.h"

#include <chrono>
#include <map>
#include <string>
#include <vector>

// Lightweight per-frame profiler: CPU sections (wall clock), GPU sections (GL timestamp
// queries, read back a few frames later so it never stalls the pipeline) and frame pacing.
// Stats are aggregated over one second and exposed as a short text report.
class FrameProfiler
{
public:
    void setEnabled(bool enabled);
    void setTargetFps(float fps) { m_targetFps = fps; }
    bool isEnabled() const { return m_enabled; }

    // call once per frame, at the start of ofApp::update()
    void beginFrame();

    void beginCpu(const std::string& name);
    void endCpu(const std::string& name);

    // GPU sections must all be issued on the same GL context (the main window's)
    void beginGpu(const std::string& name);
    void endGpu(const std::string& name);

    const std::string& getReport() const { return m_report; }

private:
    using Clock = std::chrono::steady_clock;

    struct Stat
    {
        double sumMs = 0.0;
        double maxMs = 0.0;
        double frameMs = 0.0;  // accumulated during the current frame
    };

    struct GpuQuery
    {
        std::string name;
        GLuint begin = 0;
        GLuint end = 0;
    };

    struct GpuFrame
    {
        std::vector<GpuQuery> queries;
        size_t used = 0;
    };

    void closeFrame();
    void collectGpuFrame(GpuFrame& frame);
    void buildReport();
    static void appendStats(std::stringstream& out, const std::map<std::string, Stat>& stats, int frames);

    bool m_enabled = false;
    float m_targetFps = 24.0f;
    bool m_gpuSupported = false;
    bool m_gpuChecked = false;

    std::map<std::string, Clock::time_point> m_cpuStarts;
    std::map<std::string, Stat> m_cpuStats;
    std::map<std::string, Stat> m_gpuStats;

    static constexpr size_t kGpuLatency = 4;  // frames between issuing and reading GPU queries
    GpuFrame m_gpuFrames[kGpuLatency];
    size_t m_gpuFrameIdx = 0;
    std::map<std::string, size_t> m_gpuOpen;  // name -> query index in current frame

    Clock::time_point m_lastFrameStart;
    Clock::time_point m_windowStart;
    bool m_hasLastFrame = false;
    int m_frames = 0;
    int m_gpuSampleFrames = 0;  // frames whose GPU queries were read back in this window
    int m_hitches = 0;
    double m_frameSumMs = 0.0;
    double m_frameMaxMs = 0.0;

    std::string m_report;
};

// RAII helper for CPU sections
class ScopedCpuTimer
{
public:
    ScopedCpuTimer(FrameProfiler& profiler, const std::string& name) : m_profiler(profiler), m_name(name)
    {
        m_profiler.beginCpu(m_name);
    }
    ~ScopedCpuTimer() { m_profiler.endCpu(m_name); }

private:
    FrameProfiler& m_profiler;
    std::string m_name;
};
