#include "core/SamplerEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace tms
{
namespace
{

// Interpolation cubique d'Hermite (4 points) : bon compromis qualité/CPU
// pour des transpositions de ±1,5 demi-ton.
inline float hermite (const SampleBuffer& buffer, double pos)
{
    const std::int16_t* d = buffer.data.data();
    const auto size = static_cast<std::int64_t> (buffer.size());
    const auto i = static_cast<std::int64_t> (pos);
    const auto f = static_cast<float> (pos - static_cast<double> (i));
    float xm1, x0, x1, x2;
    if (i >= 1 && i + 2 < size)
    {
        xm1 = d[i - 1]; x0 = d[i]; x1 = d[i + 1]; x2 = d[i + 2];
    }
    else
    {
        auto at = [&] (std::int64_t k) { return static_cast<float> (d[std::clamp<std::int64_t> (k, 0, size - 1)]); };
        xm1 = at (i - 1); x0 = at (i); x1 = at (i + 1); x2 = at (i + 2);
    }
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return (((c3 * f + c2) * f + c1) * f + x0) * buffer.scale;
}

} // namespace

// --- PreparedInstrument -------------------------------------------------------

PreparedInstrument::PreparedInstrument (Instrument i) : inst (std::move (i))
{
    for (const auto& z : inst.zones)
    {
        if (std::find (velocities.begin(), velocities.end(), z.velocity) == velocities.end())
            velocities.push_back (z.velocity);
        morphLayers = std::max (morphLayers, z.morphLayer + 1);
    }
    std::sort (velocities.begin(), velocities.end());
    if (velocities.empty())
        velocities.push_back (100);

    const auto nearest = [&] (int note, auto&& accept)
    {
        int best = -1, bestDist = 1 << 30;
        for (size_t zi = 0; zi < inst.zones.size(); ++zi)
        {
            const auto& z = inst.zones[zi];
            if (! accept (z))
                continue;
            // À distance égale on préfère la racine grave (transposer vers le haut).
            const int d = std::abs (note - z.rootNote) * 2 + (z.rootNote > note ? 1 : 0);
            if (d < bestDist)
            {
                bestDist = d;
                best = static_cast<int> (zi);
            }
        }
        return best;
    };

    const int velCount = static_cast<int> (velocities.size());
    map.resize ((size_t) (morphLayers * velCount));
    for (int m = 0; m < morphLayers; ++m)
    {
        for (int v = 0; v < velCount; ++v)
        {
            auto& table = map[(size_t) (m * velCount + v)];
            const int vel = velocities[(size_t) v];
            for (int note = 0; note < 128; ++note)
            {
                // Repli si des notes manquent : autre vélocité, puis autre couche.
                int zi = nearest (note, [&] (const Zone& z) { return z.morphLayer == m && z.velocity == vel; });
                if (zi < 0)
                    zi = nearest (note, [&] (const Zone& z) { return z.morphLayer == m; });
                if (zi < 0)
                    zi = nearest (note, [] (const Zone&) { return true; });
                table[(size_t) note] = zi;
            }
        }
    }
}

const Zone* PreparedInstrument::zoneFor (int morph, int velIndex, int note) const
{
    if (map.empty())
        return nullptr;
    morph = std::clamp (morph, 0, morphLayers - 1);
    velIndex = std::clamp (velIndex, 0, velocityLayerCount() - 1);
    const int zi = map[(size_t) (morph * velocityLayerCount() + velIndex)][(size_t) std::clamp (note, 0, 127)];
    return zi < 0 ? nullptr : &inst.zones[(size_t) zi];
}

// --- SamplerEngine ------------------------------------------------------------

void SamplerEngine::prepare (double hostSampleRate)
{
    hostRate = hostSampleRate > 0.0 ? hostSampleRate : 48000.0;
    releaseXfadeLen = std::max (1, static_cast<int> (0.015 * hostRate));
    killLen = std::max (1, static_cast<int> (0.003 * hostRate));
    for (auto& v : voices)
        v.active = false;
}

void SamplerEngine::fadeOutVoicesNotIn (const PreparedInstrument* const* live, int count)
{
    for (auto& v : voices)
        if (v.active && std::find (live, live + count, v.inst) == live + count)
            kill (v);
}

bool SamplerEngine::onlyUses (const PreparedInstrument* const* live, int count) const
{
    for (const auto& v : voices)
        if (v.active && std::find (live, live + count, v.inst) == live + count)
            return false;
    return true;
}

int SamplerEngine::activeVoiceCount() const
{
    int count = 0;
    for (const auto& v : voices)
        count += v.active ? 1 : 0;
    return count;
}

SamplerEngine::Voice* SamplerEngine::allocateVoice()
{
    // Limite de polyphonie : on éteint en douceur la note la plus ancienne.
    int sounding = 0;
    Voice* oldestSounding = nullptr;
    for (auto& v : voices)
    {
        if (v.active && ! v.killing)
        {
            ++sounding;
            if (oldestSounding == nullptr || v.age < oldestSounding->age)
                oldestSounding = &v;
        }
    }
    if (sounding >= kPolyphony && oldestSounding != nullptr)
        kill (*oldestSounding);

    for (auto& v : voices)
        if (! v.active)
            return &v;

    // Plus aucun emplacement : coupe franche de la voix la plus ancienne.
    Voice* oldest = &voices[0];
    for (auto& v : voices)
        if (v.age < oldest->age)
            oldest = &v;
    return oldest;
}

void SamplerEngine::noteOn (int note, int velocity)
{
    const PreparedInstrument* inst = current;
    if (inst == nullptr || velocity <= 0)
    {
        if (velocity <= 0)
            noteOff (note);
        return;
    }

    for (auto& v : voices)
        if (v.active && v.note == note && ! v.killing)
            startRelease (v);

    // Couches de vélocité : fondu linéaire entre les deux couches encadrantes.
    const float effVel = 127.0f - velocitySensitivity * (127.0f - static_cast<float> (velocity));
    const int layers = inst->velocityLayerCount();
    int lo = 0, hi = 0;
    float wHi = 0.0f;
    if (effVel >= static_cast<float> (inst->velocityAt (layers - 1)))
        lo = hi = layers - 1;
    else if (effVel > static_cast<float> (inst->velocityAt (0)))
    {
        while (hi < layers - 1 && static_cast<float> (inst->velocityAt (hi)) < effVel)
            ++hi;
        lo = hi - 1;
        const float vLo = static_cast<float> (inst->velocityAt (lo));
        const float vHi = static_cast<float> (inst->velocityAt (hi));
        wHi = (effVel - vLo) / (vHi - vLo);
    }

    Voice* v = allocateVoice();
    *v = Voice {};
    v->active = true;
    v->note = note;
    v->held = true;
    v->age = ++ageCounter;
    v->inst = inst;

    const double rateRatio = inst->instrument().sampleRate / hostRate;
    for (int m = 0; m < inst->morphLayerCount(); ++m)
    {
        const int velIdx[2] = { lo, hi };
        const float velW[2] = { 1.0f - wHi, wHi };
        for (int k = 0; k < (lo == hi ? 1 : 2); ++k)
        {
            const Zone* z = inst->zoneFor (m, velIdx[k], note);
            if (z == nullptr || z->attack.empty())
                continue;
            auto& p = v->players[(size_t) v->numPlayers++];
            p = Player {};
            p.zone = z;
            p.morph = m;
            p.velWeight = lo == hi ? 1.0f : velW[k];
            p.baseIncrement = rateRatio * std::pow (2.0, (note - z->rootNote) / 12.0);
        }
    }
    if (v->numPlayers == 0)
        v->active = false;
}

void SamplerEngine::noteOff (int note)
{
    for (auto& v : voices)
    {
        if (! v.active || v.note != note || ! v.held)
            continue;
        v.held = false;
        if (sustainDown)
            v.sustained = true;
        else
            startRelease (v);
    }
}

void SamplerEngine::setSustain (bool down)
{
    sustainDown = down;
    if (down)
        return;
    for (auto& v : voices)
    {
        if (v.active && v.sustained)
        {
            v.sustained = false;
            startRelease (v);
        }
    }
}

void SamplerEngine::setPitchBend (float normalized)
{
    bend = std::clamp (normalized, -1.0f, 1.0f);
}

void SamplerEngine::allNotesOff()
{
    sustainDown = false;
    for (auto& v : voices)
        if (v.active)
            kill (v);
}

void SamplerEngine::startRelease (Voice& v)
{
    v.held = false;
    v.sustained = false;
    for (int i = 0; i < v.numPlayers; ++i)
    {
        auto& p = v.players[(size_t) i];
        if (p.releasing || p.done)
            continue;
        p.releasing = true;
        p.relPos = 0.0;
        p.xfadeRemaining = p.attackActive ? releaseXfadeLen : 0;
    }
}

void SamplerEngine::kill (Voice& v)
{
    if (! v.active || v.killing)
        return;
    v.killing = true;
    v.killRemaining = killLen;
}

float SamplerEngine::renderPlayer (Player& p, double increment)
{
    const Zone& z = *p.zone;
    float a = 0.0f;

    if (p.attackActive)
    {
        const auto size = static_cast<std::int64_t> (z.attack.size());
        a = hermite (z.attack, p.pos);
        p.pos += increment;
        if (z.hasLoop())
        {
            const auto loopLen = static_cast<double> (z.loopEnd - z.loopStart);
            while (p.pos >= static_cast<double> (z.loopEnd))
                p.pos -= loopLen;
        }
        else if (p.pos >= static_cast<double> (size - 1))
        {
            p.attackActive = false;
            if (! p.releasing)
                return a;
        }
    }

    if (! p.releasing)
        return a;

    float r = 0.0f;
    const auto relSize = static_cast<std::int64_t> (z.release.size());
    if (relSize > 0 && p.relPos < static_cast<double> (relSize - 1))
    {
        r = hermite (z.release, p.relPos);
        p.relPos += increment;
    }
    else if (p.xfadeRemaining <= 0)
    {
        p.done = true;
    }

    if (p.xfadeRemaining > 0)
    {
        const float g = static_cast<float> (p.xfadeRemaining) / static_cast<float> (releaseXfadeLen);
        --p.xfadeRemaining;
        if (p.xfadeRemaining == 0)
            p.attackActive = false;
        return a * g + r * (1.0f - g);
    }
    return r;
}

void SamplerEngine::render (float* out, int numSamples)
{
    std::fill (out, out + numSamples, 0.0f);
    if (numSamples <= 0)
        return;

    const double bendFactor = std::pow (2.0, (bend * bendRange) / 12.0);
    const float morphStart = morph;
    const float morphStep = (targetMorph - morph) / static_cast<float> (numSamples);
    const float gainStart = gain;
    const float gainStep = (targetGain - gain) / static_cast<float> (numSamples);

    for (auto& v : voices)
    {
        if (! v.active)
            continue;
        const bool hasMorph = v.inst->morphLayerCount() > 1;

        for (int s = 0; s < numSamples; ++s)
        {
            const float m = morphStart + morphStep * static_cast<float> (s);
            float sum = 0.0f;
            bool anyAlive = false;

            for (int i = 0; i < v.numPlayers; ++i)
            {
                auto& p = v.players[(size_t) i];
                if (p.done)
                    continue;
                // Un son non bouclé arrivé au bout pendant l'appui renvoie 0
                // mais reste vivant : son release sera joué au relâchement.
                const float out1 = renderPlayer (p, p.baseIncrement * bendFactor);
                const float wm = hasMorph ? (p.morph == 0 ? 1.0f - m : m) : 1.0f;
                sum += out1 * p.velWeight * wm;
                anyAlive = anyAlive || ! p.done;
            }

            if (v.killing)
            {
                sum *= static_cast<float> (v.killRemaining) / static_cast<float> (killLen);
                if (--v.killRemaining <= 0)
                    anyAlive = false;
            }

            out[s] += sum;

            if (! anyAlive)
            {
                v.active = false;
                break;
            }
        }
    }

    for (int s = 0; s < numSamples; ++s)
        out[s] *= gainStart + gainStep * static_cast<float> (s);

    morph = targetMorph;
    gain = targetGain;
}

} // namespace tms
