#pragma once

#include "core/CapturePlan.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace tms
{

// Échantillons mono sur 16 bits, normalisés sur leur crête (l'échelle redonne le
// niveau d'origine) : moitié moins de RAM qu'en float, sans perte audible.
struct SampleBuffer
{
    std::vector<std::int16_t> data;
    float scale = 1.0f / 32767.0f;

    size_t size() const { return data.size(); }
    bool empty() const { return data.empty(); }
    float at (size_t i) const { return static_cast<float> (data[i]) * scale; }

    static SampleBuffer fromFloat (const std::vector<float>& samples)
    {
        SampleBuffer b;
        float peak = 0.0f;
        for (float s : samples)
            peak = std::max (peak, std::abs (s));
        if (peak <= 0.0f)
            peak = 1.0f;
        b.scale = peak / 32767.0f;
        b.data.resize (samples.size());
        for (size_t i = 0; i < samples.size(); ++i)
            b.data[i] = static_cast<std::int16_t> (std::lround (samples[i] / b.scale));
        return b;
    }

    std::vector<float> toFloat() const
    {
        std::vector<float> out (data.size());
        for (size_t i = 0; i < data.size(); ++i)
            out[i] = at (i);
        return out;
    }

    size_t memoryBytes() const { return data.capacity() * sizeof (std::int16_t); }
};

// Une zone = une note captée (une hauteur, une vélocité, une couche morph).
// Tout est mono : l'instrument est pensé pour la scène, où l'on joue en mono.
struct Zone
{
    int rootNote = 60;
    int velocity = 100;
    int morphLayer = 0;

    // Attaque + sustain. Si la zone boucle, le fondu de boucle est déjà « cuit »
    // dans les échantillons et le vecteur est tronqué juste après loopEnd
    // (quelques échantillons de garde recopiés depuis loopStart pour l'interpolation).
    SampleBuffer attack;
    std::int64_t loopStart = -1; // -1 : pas de boucle (son qui décroît)
    std::int64_t loopEnd = -1;   // exclusif

    // Ce qui suit le relâchement : release du synthé + queue d'effets.
    SampleBuffer release;

    float peak = 0.0f;
    float loopScore = 0.0f; // qualité de la boucle (corrélation normalisée)

    bool hasLoop() const { return loopStart >= 0 && loopEnd > loopStart; }
};

struct Instrument
{
    std::string name;
    double sampleRate = 48000.0;
    CapturePlan plan;
    std::vector<Zone> zones;
    std::vector<std::string> warnings;

    size_t memoryBytes() const
    {
        size_t total = 0;
        for (const auto& z : zones)
            total += z.attack.memoryBytes() + z.release.memoryBytes();
        return total;
    }

    bool hasMorphLayer() const
    {
        for (const auto& z : zones)
            if (z.morphLayer > 0)
                return true;
        return false;
    }
};

} // namespace tms
