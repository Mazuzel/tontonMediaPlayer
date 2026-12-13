#include "core/CapturePlan.h"

namespace tms
{

std::vector<int> CapturePlan::rootNotes() const
{
    std::vector<int> roots;
    const int step = noteStep < 1 ? 1 : noteStep;
    for (int n = lowNote; n <= highNote; n += step)
        roots.push_back (n);
    return roots;
}

std::vector<CaptureNote> CapturePlan::notes() const
{
    std::vector<CaptureNote> result;
    const auto roots = rootNotes();
    const int layers = morphLayer ? 2 : 1;
    double t = firstNoteTime;

    for (int layer = 0; layer < layers; ++layer)
    {
        if (layer > 0)
            t += morphPassGap;

        for (int vel : velocities)
        {
            for (int root : roots)
            {
                CaptureNote cn;
                cn.note = root;
                cn.velocity = vel;
                cn.morphLayer = layer;
                cn.onTime = t;
                cn.offTime = t + holdSec;
                result.push_back (cn);
                t += holdSec + releaseSec + gapSec;
            }
        }
    }
    return result;
}

double CapturePlan::totalDuration() const
{
    const auto all = notes();
    if (all.empty())
        return firstNoteTime;
    return all.back().offTime + releaseSec + gapSec;
}

CapturePlan CapturePlan::fromProfile (const std::string& profileId, bool withMorphLayer)
{
    CapturePlan p;
    p.profileId = profileId;
    p.morphLayer = withMorphLayer;

    if (profileId == "lead")
    {
        // Leads : la vélocité ouvre souvent le filtre, on capte deux couches.
        p.lowNote = 36;
        p.highNote = 96;
        p.velocities = { 64, 127 };
        p.holdSec = 4.0;
        p.releaseSec = 2.0;
    }
    else if (profileId == "disto")
    {
        // Grosse disto : tessiture plus grave, release long pour les queues.
        p.lowNote = 28;
        p.highNote = 88;
        p.velocities = { 80, 127 };
        p.holdSec = 4.0;
        p.releaseSec = 2.0;
    }
    else
    {
        // Orgue vintage (Vox, Farfisa) : pas de vélocité, sustain long pour
        // que la boucle englobe plusieurs cycles de vibrato.
        p.profileId = "orgue";
        p.lowNote = 36;
        p.highNote = 96;
        p.velocities = { 100 };
        p.holdSec = 5.0;
        p.releaseSec = 1.0;
    }
    return p;
}

std::vector<std::string> CapturePlan::profileIds()
{
    return { "orgue", "lead", "disto" };
}

std::string CapturePlan::profileLabel (const std::string& profileId)
{
    if (profileId == "lead")  return "Lead";
    if (profileId == "disto") return "Grosse disto";
    return "Orgue vintage";
}

} // namespace tms
