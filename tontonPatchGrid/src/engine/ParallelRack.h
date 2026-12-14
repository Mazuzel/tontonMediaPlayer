#pragma once

// ParallelRack.h — rend les lignes du rack en parallèle.
//
// Chaque ligne a son propre AudioProcessorGraph (voir RackGraph). Le graphe
// de JUCE rend ses nœuds l'un après l'autre sur le seul thread audio : avec un
// graphe pour tout le rack, ORGUES, ALAN et MAZ passaient en série sur un cœur
// pendant que les autres attendaient. Ici, à chaque bloc :
//
//   1. chaque ligne reçoit une copie des entrées et du MIDI du device ;
//   2. le thread audio et des threads de travail (temps réel, même priorité
//      que lui) se partagent les lignes, chacun prenant la suivante libre ;
//   3. le thread audio attend la dernière, puis additionne les sorties (deux
//      lignes sur la même sortie s'ajoutent, comme dans un graphe unique).
//
// Aucune allocation ni verrou bloquant dans le rendu : tampons préparés hors
// du thread audio, réveil des threads par sémaphore, partage par un compteur
// atomique. La liste des lignes change sur le message thread (setRows) ; le
// thread audio la tient par un try-lock et rend un bloc de silence s'il la
// trouve en cours de changement (édition du rack, jamais en jouant).

#include <atomic>
#include <cstdint>
#include <memory>
#include <semaphore>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

namespace up::engine {

class ParallelRack final : public juce::AudioProcessor {
public:
    // Threads de travail en plus du thread audio : 3 lignes aujourd'hui, et de
    // la place pour une ligne de plus.
    static constexpr int kWorkers = 3;

    ParallelRack();
    ~ParallelRack() override;

    // Message thread. Les graphes des lignes, dans l'ordre ; ceux qui sont
    // nouveaux sont préparés au format en cours. Au retour, le thread audio ne
    // touche plus aux graphes retirés : ils peuvent être détruits.
    void setRows(const std::vector<juce::AudioProcessorGraph*>& graphs);

    // --- AudioProcessor ---------------------------------------------------------
    const juce::String getName() const override { return "Rack"; }
    void   prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void   releaseResources() override;
    void   processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override { return 0.0; }
    bool   acceptsMidi() const override { return true; }
    bool   producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool   hasEditor() const override { return false; }
    int    getNumPrograms() override { return 1; }
    int    getCurrentProgram() override { return 0; }
    void   setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void   changeProgramName(int, const juce::String&) override {}
    void   getStateInformation(juce::MemoryBlock&) override {}
    void   setStateInformation(const void*, int) override {}

private:
    // Une ligne et ses tampons, préparés hors du thread audio.
    struct Lane {
        juce::AudioProcessorGraph* graph = nullptr;
        juce::AudioBuffer<float>   buffer;
        juce::MidiBuffer           midi;
        int                        numSamples = 0;  // Taille du bloc en cours
    };

    void prepareLane(Lane& lane);
    void renderLane(Lane& lane);
    // Prend la ligne suivante du bloc en cours et la rend.
    enum class Rendered { none, one, last };  // last : ce rendu a fini le bloc
    Rendered renderNext();
    void workerLoop();

    juce::SpinLock                     lanesLock;  // Tenu par le thread audio pendant un bloc
    std::vector<std::unique_ptr<Lane>> lanes;
    bool                               prepared = false;

    // Bloc en cours : génération (32 bits) | nombre de lignes (16) | suivante (16).
    // Une génération nouvelle à chaque bloc : un thread en retard ne peut pas
    // prendre une ligne du bloc suivant pour celle d'un bloc fini.
    std::atomic<uint64_t> ticket{0};
    std::atomic<int>      done{0};
    uint32_t              generation = 0;

    // Priorité temps réel du thread audio, recopiée par les threads de travail.
    std::atomic<int>      audioPriority{0};
    bool                  priorityKnown = false;

    std::counting_semaphore<>  wake{0};
    // Rendu par le thread de travail qui finit la dernière ligne d'un bloc, quand
    // ce n'est pas le thread audio : celui-ci l'attend endormi, sans tourner à vide.
    std::binary_semaphore      finished{0};
    std::atomic<bool>          quit{false};
    std::vector<std::thread>   workers;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParallelRack)
};

} // namespace up::engine
