#pragma once

// MidiChannelFilter.h — nœud d'entrée MIDI d'une ligne.
//
// Applique le modèle MIDI « canal = ligne » : seuls les messages du canal de la
// ligne passent vers ses plugins. Les messages système (horloge, start/stop,
// SysEx) passent toujours. Le Program Change est retenu sauf si la ligne
// demande à le relayer : il ne rappelle aucun état (c'est le rôle de tlm, en
// OSC), et un pad touché par erreur ne doit rien changer en jeu.
//
// Côté audio, il compte les messages reçus sur le canal (témoin d'activité),
// lu sans verrou par le message thread.
//
// Panic : sur demande, il envoie aux plugins de la ligne de quoi couper tout
// son bloqué. Sur les 16 canaux : sustain relâché, All Sound Off, All Notes
// Off, Reset All Controllers ; sur le canal de la ligne : pitch bend au centre
// et note-off pour les 128 notes (bien des plugins ignorent All Notes Off). La
// séquence part par tranches de kPanicEventsPerBlock messages : le graphe ne
// réserve que 512 octets de MIDI par bloc, on ne réalloue jamais en jeu.

#include <atomic>
#include <cstdint>

#include <juce_audio_processors/juce_audio_processors.h>

namespace up::engine {

class MidiChannelFilter final : public juce::AudioProcessor {
public:
    // `channel` : 1..16. Hors plage, aucun message de canal ne passe.
    MidiChannelFilter(int channel, bool relayProgramChange) : AudioProcessor(BusesProperties()) {
        setChannel(channel);
        setRelayProgramChange(relayProgramChange);
    }

    // Réglables à chaud depuis le message thread ; lus sans verrou par l'audio.
    void setChannel(int newChannel) noexcept { channel.store(newChannel); }
    void setRelayProgramChange(bool relay) noexcept { relayProgramChange.store(relay); }

    // Messages de canal reçus depuis la création (Program Change compris).
    uint32_t activityCount() const noexcept { return activity.load(std::memory_order_relaxed); }

    // Depuis n'importe quel thread : la séquence de panic part au prochain bloc
    // (et reprend du début si elle était en cours).
    void requestPanic() noexcept { panicRequested.store(true); }

    static constexpr int kPanicEventsPerBlock = 24;
    static constexpr int kPanicSteps          = 16 * 4 + 1 + 128;

    const juce::String getName() const override { return "MIDI ch " + juce::String(channel.load()); }

    void prepareToPlay(double, int) override { scratch.ensureSize(kScratchBytes); }
    void releaseResources() override {}

    // RT-safe : le résultat filtré est au plus aussi gros que l'entrée (plus une
    // tranche de panic), donc la recopie dans `midi` ne réalloue pas en jeu
    // (clear() conserve la capacité).
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override {
        const int  rowChannel = channel.load();
        const bool relay      = relayProgramChange.load();
        uint32_t   received   = 0;

        scratch.clear();
        if (panicRequested.exchange(false))
            panicStep = 0;
        if (panicStep >= 0)
            addPanicSlice(rowChannel);

        for (const auto event : midi) {
            const auto status = event.data[0];
            if (status < 0xF0) {
                if ((status & 0x0F) + 1 != rowChannel)
                    continue;
                ++received;
                if ((status & 0xF0) == 0xC0 && ! relay)
                    continue;
            }
            scratch.addEvent(event.data, event.numBytes, event.samplePosition);
        }
        midi.clear();
        midi.addEvents(scratch, 0, -1, 0);

        if (received > 0)
            activity.fetch_add(received, std::memory_order_relaxed);
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool   acceptsMidi() const override { return true; }
    bool   producesMidi() const override { return true; }
    bool   isMidiEffect() const override { return true; }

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
    static constexpr int kScratchBytes = 4096;

    // Ajoute la tranche suivante de la séquence de panic, en tête du bloc.
    void addPanicSlice(int rowChannel) noexcept {
        const bool rowChannelValid = rowChannel >= 1 && rowChannel <= 16;
        for (int added = 0; added < kPanicEventsPerBlock && panicStep < kPanicSteps; ++panicStep) {
            juce::uint8 data[3] = {0, 0, 0};
            if (panicStep < 64) {
                // Contrôleurs, canal par canal : sustain off, All Sound Off, All Notes Off, Reset All Controllers.
                static constexpr juce::uint8 controllers[] = {64, 120, 123, 121};
                data[0] = static_cast<juce::uint8>(0xB0 | (panicStep / 4));
                data[1] = controllers[panicStep % 4];
            } else if (! rowChannelValid) {
                continue;
            } else if (panicStep == 64) {
                data[0] = static_cast<juce::uint8>(0xE0 | (rowChannel - 1)); // Pitch bend au centre (0x2000)
                data[2] = 0x40;
            } else {
                data[0] = static_cast<juce::uint8>(0x80 | (rowChannel - 1));
                data[1] = static_cast<juce::uint8>(panicStep - 65);
            }
            scratch.addEvent(data, 3, 0);
            ++added;
        }
        if (panicStep >= kPanicSteps)
            panicStep = -1;
    }

    std::atomic<int>      channel{1};
    std::atomic<bool>     relayProgramChange{false};
    std::atomic<uint32_t> activity{0};
    std::atomic<bool>     panicRequested{false};
    int                   panicStep = -1; // Thread audio : prochaine étape, -1 hors panic
    juce::MidiBuffer      scratch;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MidiChannelFilter)
};

} // namespace up::engine
