#pragma once

#include "core/Analyzer.h"
#include "core/SamplerEngine.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

// Les littéraux char* de JUCE sont supposés ASCII : tout texte accentué passe par ce suffixe.
inline juce::String operator""_u8 (const char* text, size_t size)
{
    return juce::String::fromUTF8 (text, static_cast<int> (size));
}

class TontonMorphSoundProcessor : public juce::AudioProcessor,
                                  private juce::Timer
{
public:
    // Banque : plusieurs instruments chargés en RAM, choisis par le paramètre
    // « Instrument » (rappel instantané, y compris en mode params d'ultra_pate).
    static constexpr int kBankSize = 8;

    TontonMorphSoundProcessor();
    ~TontonMorphSoundProcessor() override;

    // --- AudioProcessor -------------------------------------------------------
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // --- Capture / apprentissage / banque (thread message) --------------------
    juce::AudioProcessorValueTreeState parameters;

    juce::String getCaptureProfile() const;
    bool getCaptureMorph() const;
    void setCaptureProfile (const juce::String& profileId, bool morphLayer);
    tms::CapturePlan currentCapturePlan() const;
    bool writeCaptureMidi (const juce::File& destination) const;

    int selectedSlot() const; // 0 .. kBankSize-1, d'après le paramètre « Instrument »
    void selectSlot (int slot);

    // Ces opérations visent l'emplacement sélectionné.
    void analyzeWavAsync (const juce::File& wav);
    void loadInstrumentAsync (const juce::File& tms);
    void clearSelectedSlot();

    struct SlotInfo
    {
        juce::String reference;
        juce::String name;
        juce::String path;
        juce::String details;
        juce::String error;
        bool hasMorphLayer = false;
        size_t bytes = 0;
    };

    struct Status
    {
        bool busy = false;
        float progress = 0.0f;
        juce::String message;
        std::array<SlotInfo, kBankSize> slots;
        size_t totalBytes = 0;
    };
    Status getStatus() const;

private:
    struct BankSlot
    {
        SlotInfo info;
        juce::File file;
        juce::Time fileTime;
        std::unique_ptr<tms::PreparedInstrument> prepared;
    };

    void timerCallback() override;
    void loadSlot (int slot, const juce::File& file, bool notifyHost);
    void installSlot (int slot, std::unique_ptr<tms::PreparedInstrument> prepared, SlotInfo info,
                      const juce::File& file, bool notifyHost);
    void restoreBankAsync (std::array<juce::String, kBankSize> references);
    void notifyHostStateChanged();
    void setStatusMessage (const juce::String& text, bool isBusy, float amount = 0.0f);
    void handleMidi (const juce::MidiMessage& m);

    tms::SamplerEngine engine;
    juce::ThreadPool workers { juce::ThreadPoolOptions{}.withNumberOfThreads (1) };
    std::atomic<bool> cancelAnalysis { false };

    // Banque. Le thread audio ne lit que `live`. Un instrument remplacé part dans
    // `retired` avec l'époque de son retrait ; le timer ne le libère que lorsque
    // le thread audio a confirmé, pour une époque au moins égale, qu'aucune voix
    // ne l'utilise plus.
    mutable std::mutex bankLock;
    std::array<BankSlot, kBankSize> bank;
    std::array<std::atomic<tms::PreparedInstrument*>, kBankSize> live {};
    struct Retired
    {
        std::unique_ptr<tms::PreparedInstrument> prepared;
        std::uint64_t epoch = 0;
    };
    std::vector<Retired> retired;
    std::atomic<std::uint64_t> epoch { 0 };
    std::atomic<std::uint64_t> cleanEpoch { 0 };

    mutable std::mutex statusLock;
    bool busy = false;
    float progress = 0.0f;
    juce::String message;

    std::atomic<float>* gainParam = nullptr;
    std::atomic<float>* morphParam = nullptr;
    std::atomic<float>* velSensParam = nullptr;
    std::atomic<float>* bendRangeParam = nullptr;
    std::atomic<float>* instrumentParam = nullptr;
    float modWheel = 0.0f;
    std::vector<float> mono;

    JUCE_DECLARE_WEAK_REFERENCEABLE (TontonMorphSoundProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TontonMorphSoundProcessor)
};
