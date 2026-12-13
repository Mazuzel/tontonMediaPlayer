#pragma once

// Downmix.h — passage stéréo → mono dans une chaîne, à volume conservé.
//
// Inséré devant un plugin mono quand le signal qui lui arrive est stéréo (un
// synthé ou une entrée restés stéréo, par exemple). Les sources sont branchées
// sur ses deux entrées (une source mono y est copiée à l'identique) et il en
// sort la moyenne des deux canaux. Un signal mono passé en stéréo puis ramené
// en mono retrouve exactement son niveau, là où une somme le doublerait (+6 dB).

#include <juce_audio_processors/juce_audio_processors.h>

namespace up::engine {

class Downmix final : public juce::AudioProcessor {
public:
    Downmix()
        : AudioProcessor(BusesProperties()
                             .withInput("In", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Out", juce::AudioChannelSet::mono(), true)) {}

    const juce::String getName() const override { return "Downmix"; }
    void               prepareToPlay(double, int) override {}
    void               releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        if (buffer.getNumChannels() < 2)
            return;
        auto* const       left  = buffer.getWritePointer(0);
        const auto* const right = buffer.getReadPointer(1);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            left[i] = 0.5f * (left[i] + right[i]);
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
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Downmix)
};

} // namespace up::engine
