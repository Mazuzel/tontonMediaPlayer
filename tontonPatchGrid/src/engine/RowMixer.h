#pragma once

// RowMixer.h — sortie d'une ligne : fondu, volume, mesure, panoramique.
//
// Dernier nœud de la chaîne d'une ligne, juste avant les sorties physiques :
//  - fondu (rampe de 20 ms) pour le rappel d'un état « patch complet » : la
//    ligne est fondue au silence, le patch chargé, puis le son revient ;
//  - volume de la ligne (mix de concert ou de répétition, mute et solo compris) ;
//  - sortie sur une paire : panoramique en balance ; une ligne mono y est copiée
//    à l'identique sur les deux côtés. Sur une sortie unique : une ligne stéréo
//    est ramenée en mono par la moyenne de ses deux canaux. Mono ou stéréo, une
//    ligne garde donc le même niveau sur chaque sortie ;
//  - mesure du niveau sur les canaux réellement envoyés à la carte.
//
// Entrées : deux canaux (une source mono y est dupliquée) ; une ligne mono en
// fait la moyenne, si bien qu'un plugin resté stéréo n'y sonne pas 6 dB trop
// fort. Sorties : canal 0 (sortie unique, ou gauche) et canal 1 (droite).
// Réglages par atomiques, lus une fois par bloc ; volume et panoramique sont
// interpolés sur le bloc, sans clic.

#include <algorithm>
#include <atomic>

#include <juce_audio_processors/juce_audio_processors.h>

#include "engine/LoudnessMeter.h"

namespace up::engine {

class RowMixer final : public juce::AudioProcessor {
public:
    static constexpr int    kNumChannels = 2;
    static constexpr double kRampMs      = 20.0;

    RowMixer()
        : AudioProcessor(BusesProperties()
                             .withInput("In", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Out", juce::AudioChannelSet::stereo(), true)) {}

    // --- Réglages (n'importe quel thread) ---------------------------------------

    // Gain de fondu visé (0..1), atteint en kRampMs.
    void setFadeTarget(float gain) noexcept {
        fadeTarget.store(gain);
        silent.store(false);
    }
    // Vrai une fois le fondu descendu à 0 (le rendu a réellement eu lieu).
    bool isSilent() const noexcept { return silent.load(); }

    void setWidth(int channels) noexcept { width.store(std::clamp(channels, 1, kNumChannels)); }
    void setPairOutput(bool pair) noexcept { pairOutput.store(pair); }
    // Gain linéaire de la ligne : volume, mute et solo déjà appliqués.
    void setGain(float linear) noexcept { gainTarget.store(std::max(linear, 0.0f)); }
    void setPan(float pan) noexcept { panTarget.store(std::clamp(pan, -1.0f, 1.0f)); }

    // Niveau de sortie de la ligne, lu sans verrou par l'interface.
    LoudnessMeter& levelMeter() noexcept { return meter; }

    // --- AudioProcessor ---------------------------------------------------------

    const juce::String getName() const override { return "Row mixer"; }

    void prepareToPlay(double sampleRate, int) override {
        fadeStep = static_cast<float>(1000.0 / (kRampMs * sampleRate));
        meter.prepare(sampleRate);
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        const juce::ScopedNoDenormals noDenormals; // État des filtres de mesure dans le silence
        const int numSamples = buffer.getNumSamples();
        if (buffer.getNumChannels() < kNumChannels || numSamples == 0)
            return;
        auto* const* channels = buffer.getArrayOfWritePointers();
        const int    lineWidth = width.load();

        if (lineWidth == 1)
            for (int i = 0; i < numSamples; ++i)
                channels[0][i] = 0.5f * (channels[0][i] + channels[1][i]);

        applyGain(channels, lineWidth, numSamples);

        // Mesure de ce qui part vers la carte : le même signal sur les mêmes
        // sorties affiche la même valeur, que la ligne soit mono ou stéréo.
        if (pairOutput.load()) {
            applyPan(channels, lineWidth, numSamples);
            meter.process(channels, kNumChannels, numSamples);
        } else {
            if (lineWidth == 2)
                for (int i = 0; i < numSamples; ++i)
                    channels[0][i] = 0.5f * (channels[0][i] + channels[1][i]);
            meter.process(channels, 1, numSamples);
        }
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool   acceptsMidi() const override { return false; }
    bool   producesMidi() const override { return false; }

    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool                        hasEditor() const override { return false; }

    int                getNumPrograms() override { return 1; }
    int                getCurrentProgram() override { return 0; }
    void               setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void               changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

private:
    // Fondu par échantillon, volume interpolé sur le bloc.
    void applyGain(float* const* channels, int lineWidth, int numSamples) noexcept {
        const float fadeGoal = fadeTarget.load();
        const float gainGoal = gainTarget.load();

        if (fade == fadeGoal && gain == gainGoal) {
            if (fade * gain != 1.0f)
                for (int ch = 0; ch < lineWidth; ++ch)
                    juce::FloatVectorOperations::multiply(channels[ch], fade * gain, numSamples);
        } else {
            const float gainStep = (gainGoal - gain) / static_cast<float>(numSamples);
            float       f = fade, g = gain;
            for (int i = 0; i < numSamples; ++i) {
                f = fadeGoal > f ? std::min(fadeGoal, f + fadeStep) : std::max(fadeGoal, f - fadeStep);
                g += gainStep;
                for (int ch = 0; ch < lineWidth; ++ch)
                    channels[ch][i] *= f * g;
            }
            fade = f;
            gain = gainGoal;
        }
        silent.store(fade <= 0.0f && fadeGoal <= 0.0f);
    }

    void applyPan(float* const* channels, int lineWidth, int numSamples) noexcept {
        // Même loi en mono et en stéréo : au centre, chaque côté garde son niveau.
        const float pan   = panTarget.load();
        const float left  = pan > 0.0f ? 1.0f - pan : 1.0f;
        const float right = pan < 0.0f ? 1.0f + pan : 1.0f;

        const float leftStep  = (left - panLeft) / static_cast<float>(numSamples);
        const float rightStep = (right - panRight) / static_cast<float>(numSamples);
        float       l = panLeft, r = panRight;
        for (int i = 0; i < numSamples; ++i) {
            l += leftStep;
            r += rightStep;
            const float source = channels[0][i];
            channels[0][i]     = source * l;
            channels[1][i]     = (lineWidth == 1 ? source : channels[1][i]) * r;
        }
        panLeft  = left;
        panRight = right;
    }

    std::atomic<float> fadeTarget{1.0f};
    std::atomic<bool>  silent{false};
    std::atomic<int>   width{kNumChannels};
    std::atomic<bool>  pairOutput{true};
    std::atomic<float> gainTarget{1.0f};
    std::atomic<float> panTarget{0.0f};

    // Thread audio uniquement.
    float         fade     = 1.0f;
    float         gain     = 1.0f;
    float         panLeft  = 1.0f;
    float         panRight = 1.0f;
    float         fadeStep = 1000.0f / (20.0f * 48000.0f);
    LoudnessMeter meter;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RowMixer)
};

} // namespace up::engine
