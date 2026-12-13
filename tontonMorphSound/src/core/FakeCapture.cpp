#include "core/FakeCapture.h"

#include <cmath>
#include <numbers>

namespace tms
{

std::vector<float> renderFakeCapture (const CapturePlan& plan, const FakeCaptureOptions& o)
{
    const double sr = o.sampleRate;
    const double total = plan.totalDuration() * o.tempoScale + o.recordingOffsetSec + 0.5;
    std::vector<float> out (static_cast<size_t> (total * sr), 0.0f);

    auto renderNote = [&] (int note, int velocity, int morphLayer, double on, double off)
    {
        if (note > o.silentAboveNote || note < o.silentBelowNote)
            return;
        const double f0 = 440.0 * std::pow (2.0, (note - 69) / 12.0);
        const double start = on * o.tempoScale + o.recordingOffsetSec + o.synthLatencySec;
        const double stop = off * o.tempoScale + o.recordingOffsetSec + o.synthLatencySec;
        const double releaseTime = 0.08;
        const auto first = static_cast<size_t> (start * sr);
        const auto last = std::min (out.size(), static_cast<size_t> ((stop + releaseTime * 8) * sr));
        const float amp = o.level * (0.5f + 0.5f * static_cast<float> (velocity) / 127.0f);
        // La couche mod wheel ajoute de la brillance (plus d'harmoniques).
        const int harmonics = morphLayer > 0 ? 15 : 7;

        double phase = 0.0;
        for (size_t i = first; i < last; ++i)
        {
            const double t = static_cast<double> (i) / sr;
            const double vib = o.vibratoSemitones * std::sin (2.0 * std::numbers::pi * o.vibratoHz * (t - start));
            phase += f0 * std::pow (2.0, vib / 12.0) / sr;
            phase -= std::floor (phase);

            double s = 0.0;
            for (int h = 1; h <= harmonics; h += 2)
                if (f0 * h < sr * 0.45)
                    s += std::sin (2.0 * std::numbers::pi * phase * h) / h;

            double env = std::min (1.0, (t - start) / 0.005);
            if (t > stop)
                env *= std::exp (-(t - stop) / releaseTime);
            out[i] += static_cast<float> (s * env) * amp;
        }
    };

    renderNote (plan.syncNote, plan.syncVelocity, 0, plan.syncTime, plan.syncTime + plan.syncLength);
    for (const auto& n : plan.notes())
        renderNote (n.note, n.velocity, n.morphLayer, n.onTime, n.offTime);
    return out;
}

} // namespace tms
