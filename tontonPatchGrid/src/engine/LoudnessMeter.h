#pragma once

// LoudnessMeter.h — niveau de sortie d'une ligne : volume perçu et pic.
//
// Volume perçu : sonie « momentary » de l'ITU-R BS.1770 / EBU R128, en LUFS.
// Pondération K (plateau aigu qui imite la tête, puis passe-haut qui néglige
// l'extrême grave), énergie des canaux additionnée, moyenne sur 400 ms
// glissants par pas de 100 ms. Pic : échantillon le plus fort (pas de true peak).
//
// Temps réel : process() est appelé par le thread audio, sans allocation ; les
// valeurs sont publiées par atomiques et lues sans verrou. C++ pur.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>
#include <utility>

namespace up::engine {

// Biquad en forme directe II transposée (a0 normalisé à 1).
struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;

    double process(double x) noexcept {
        const double y = b0 * x + z1;
        z1             = b1 * x - a1 * y + z2;
        z2             = b2 * x - a2 * y;
        return y;
    }
    void reset() noexcept { z1 = z2 = 0.0; }
};

class LoudnessMeter {
public:
    static constexpr int   kMaxChannels = 2;
    static constexpr float kSilenceLufs = -70.0f;  // Seuil absolu de la R128 : en dessous, silence
    static constexpr int   kHops        = 4;       // 4 × 100 ms = fenêtre momentary

    // Filtres de pondération K pour une fréquence d'échantillonnage (formules de
    // libebur128, qui redonnent les coefficients tabulés par BS.1770 à 48 kHz).
    static std::pair<Biquad, Biquad> kWeightingFilters(double sampleRate) {
        using std::numbers::pi;

        Biquad shelf;
        {
            const double f0 = 1681.974450955533, gain = 3.999843853973347, q = 0.7071752369554196;
            const double k  = std::tan(pi * f0 / sampleRate);
            const double vh = std::pow(10.0, gain / 20.0);
            const double vb = std::pow(vh, 0.4996667741545416);
            const double a0 = 1.0 + k / q + k * k;
            shelf.b0        = (vh + vb * k / q + k * k) / a0;
            shelf.b1        = 2.0 * (k * k - vh) / a0;
            shelf.b2        = (vh - vb * k / q + k * k) / a0;
            shelf.a1        = 2.0 * (k * k - 1.0) / a0;
            shelf.a2        = (1.0 - k / q + k * k) / a0;
        }

        Biquad highPass;
        {
            const double f0 = 38.13547087602444, q = 0.5003270373238773;
            const double k  = std::tan(pi * f0 / sampleRate);
            const double a0 = 1.0 + k / q + k * k;
            highPass.b0     = 1.0;
            highPass.b1     = -2.0;
            highPass.b2     = 1.0;
            highPass.a1     = 2.0 * (k * k - 1.0) / a0;
            highPass.a2     = (1.0 - k / q + k * k) / a0;
        }
        return {shelf, highPass};
    }

    // Remet la mesure à zéro pour une fréquence d'échantillonnage (hors rendu).
    void prepare(double sampleRate) {
        const auto [shelf, highPass] = kWeightingFilters(sampleRate);
        for (auto& filter : filters)
            filter = {shelf, highPass};
        hopLength = std::max(1, static_cast<int>(std::lround(sampleRate * 0.1)));
        hopCount  = 0;
        hopEnergy = 0.0;
        hops.fill(0.0);
        hopIndex = 0;
        momentary.store(kSilenceLufs);
        peak.store(0.0f);
    }

    // Thread audio.
    void process(const float* const* channels, int numChannels, int numSamples) noexcept {
        numChannels     = std::clamp(numChannels, 0, kMaxChannels);
        float blockPeak = 0.0f;

        for (int i = 0; i < numSamples; ++i) {
            for (int ch = 0; ch < numChannels; ++ch) {
                const float  x = channels[ch][i];
                const double y = filters[ch].second.process(filters[ch].first.process(x));
                blockPeak      = std::max(blockPeak, std::abs(x));
                hopEnergy += y * y;
            }
            if (++hopCount == hopLength) {
                hops[hopIndex] = hopEnergy;
                hopIndex       = (hopIndex + 1) % kHops;
                hopEnergy      = 0.0;
                hopCount       = 0;
                publishMomentary();
            }
        }

        // Le relevé (takePeak) peut remettre à zéro entre la lecture et
        // l'écriture : au pire, un pic est montré un relevé de plus.
        if (blockPeak > peak.load(std::memory_order_relaxed))
            peak.store(blockPeak, std::memory_order_relaxed);
    }

    // Sonie momentary en LUFS (kSilenceLufs pour le silence). Tout thread.
    float momentaryLufs() const noexcept { return momentary.load(std::memory_order_relaxed); }

    // Pic linéaire depuis l'appel précédent, puis remise à zéro. Un seul lecteur.
    float takePeak() noexcept { return peak.exchange(0.0f, std::memory_order_relaxed); }

private:
    void publishMomentary() noexcept {
        double energy = 0.0;
        for (const double hop : hops)
            energy += hop;
        const double meanSquare = energy / (kHops * hopLength);
        const double lufs       = meanSquare > 0.0 ? -0.691 + 10.0 * std::log10(meanSquare) : kSilenceLufs;
        momentary.store(static_cast<float>(std::max<double>(lufs, kSilenceLufs)), std::memory_order_relaxed);
    }

    // Thread audio uniquement (après prepare).
    std::array<std::pair<Biquad, Biquad>, kMaxChannels> filters;
    std::array<double, kHops>                           hops{};
    double                                              hopEnergy = 0.0;
    int                                                 hopLength = 4800;
    int                                                 hopCount  = 0;
    int                                                 hopIndex  = 0;

    std::atomic<float> momentary{kSilenceLufs};
    std::atomic<float> peak{0.0f};
};

} // namespace up::engine
