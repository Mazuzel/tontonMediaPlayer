// engine_tests.cpp — tests du moteur (graphe du rack), sans device audio.
//
// Les plugins sont remplacés par de faux plugins injectés via la PluginFactory :
// on vérifie la topologie réelle du graphe en y faisant passer des blocs hors ligne.

#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "Check.h"
#include "engine/Engine.h"
#include "engine/LoudnessMeter.h"
#include "engine/MidiChannelFilter.h"
#include "engine/PluginResolver.h"
#include "engine/RackGraph.h"
#include "model/Rack.h"

namespace {

using namespace up;
using namespace up::engine;

// Ce qu'un faux plugin a reçu, consultable après sa destruction.
struct Probe {
    int         noteOns        = 0;
    int         noteOffs       = 0;
    int         allNotesOff    = 0;   // CC 123
    int         maxMidiEvents  = 0;   // Plus gros bloc MIDI reçu
    int         programChanges = 0;
    bool        prepared       = false;
    int         stateLoads     = 0;
    std::string patch;           // Dernier patch rechargé via setStateInformation
};

class FakeParameter final : public juce::AudioPluginInstance::HostedParameter {
public:
    explicit FakeParameter(juce::String parameterName, bool canAutomate = true)
        : name(std::move(parameterName)), automatable(canAutomate) {}

    bool isAutomatable() const override { return automatable; }

    float        getValue() const override { return value; }
    void         setValue(float newValue) override { value = newValue; }
    float        getDefaultValue() const override { return 0.0f; }
    juce::String getName(int maximumLength) const override { return name.substring(0, maximumLength); }
    juce::String getLabel() const override { return {}; }
    float        getValueForText(const juce::String& text) const override { return text.getFloatValue(); }
    juce::String getParameterID() const override { return name; }

private:
    juce::String name;
    bool         automatable;
    float        value = 0.0f;
};

// Effet : multiplie son entrée par `gain`. Instrument (0 entrée) : sort `gain` en continu.
// Deux paramètres (Cutoff, Mix) et un « patch » texte pour son état complet.
class FakePlugin final : public juce::AudioPluginInstance {
public:
    FakePlugin(juce::String name, int numInputs, int numOutputs, float gain, std::shared_ptr<Probe> probe,
               bool stereoOnly = false, bool instrument = false)
        : AudioPluginInstance(makeBuses(numInputs, numOutputs)),
          name(std::move(name)), gain(gain), probe(std::move(probe)), stereoOnly(stereoOnly),
          instrument(instrument) {
        addHostedParameter(std::make_unique<FakeParameter>("Cutoff"));
        addHostedParameter(std::make_unique<FakeParameter>("Mix"));
    }

    void setPatch(const juce::String& newPatch) { patch = newPatch; }

    // Vu-mètre, comme les paramètres de sortie d'un VST3 : non automatisable.
    juce::AudioProcessorParameter& addMeter() {
        addHostedParameter(std::make_unique<FakeParameter>("Meter", false));
        return *getParameters().getLast();
    }

    void fillInPluginDescription(juce::PluginDescription& description) const override {
        description.name             = name;
        description.pluginFormatName = "Fake";
        description.isInstrument     = instrument;
    }

    const juce::String getName() const override { return name; }
    void               prepareToPlay(double, int) override { probe->prepared = true; }
    void               releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override {
        probe->maxMidiEvents = std::max(probe->maxMidiEvents, midi.getNumEvents());
        for (const auto event : midi) {
            const auto type = event.data[0] & 0xF0;
            if (type == 0x90 && event.numBytes >= 3 && event.data[2] > 0)
                ++probe->noteOns;
            if (type == 0x80)
                ++probe->noteOffs;
            if (type == 0xB0 && event.numBytes >= 3 && event.data[1] == 123)
                ++probe->allNotesOff;
            if (type == 0xC0)
                ++probe->programChanges;
        }
        if (getMainBusNumInputChannels() == 0) {
            for (int ch = 0; ch < getMainBusNumOutputChannels(); ++ch)
                std::fill_n(buffer.getWritePointer(ch), buffer.getNumSamples(), gain);
        } else {
            buffer.applyGain(gain);
        }
    }

    // `stereoOnly` : refuse de passer en mono, comme bien des synthés.
    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        const auto accepted = [](const juce::AudioChannelSet& set) {
            return set.isDisabled() || set == juce::AudioChannelSet::stereo();
        };
        return ! stereoOnly || (accepted(layout.getMainInputChannelSet()) && accepted(layout.getMainOutputChannelSet()));
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool   acceptsMidi() const override { return true; }
    bool   producesMidi() const override { return false; }

    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool                        hasEditor() const override { return false; }

    int                getNumPrograms() override { return 1; }
    int                getCurrentProgram() override { return 0; }
    void               setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void               changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& block) override {
        juce::MemoryOutputStream(block, false).writeString(patch);
    }
    void setStateInformation(const void* data, int size) override {
        juce::MemoryInputStream stream(data, static_cast<size_t>(size), false);
        patch = stream.readString();
        ++probe->stateLoads;
        probe->patch = patch.toStdString();
    }

private:
    static BusesProperties makeBuses(int numInputs, int numOutputs) {
        BusesProperties buses;
        if (numInputs > 0)
            buses = buses.withInput("In", juce::AudioChannelSet::canonicalChannelSet(numInputs), true);
        if (numOutputs > 0)
            buses = buses.withOutput("Out", juce::AudioChannelSet::canonicalChannelSet(numOutputs), true);
        return buses;
    }

    juce::String           name;
    float                  gain;
    std::shared_ptr<Probe> probe;
    bool                   stereoOnly;
    bool                   instrument;
    juce::String           patch;
};

struct FakeSpec {
    int                    numInputs  = 2;
    int                    numOutputs = 2;
    float                  gain       = 1.0f;
    std::shared_ptr<Probe> probe      = std::make_shared<Probe>();
    bool                   stereoOnly = false;
    bool                   instrument = false;  // Décrit comme instrument : suspendu quand bypassé
};

// Fabrique qui instancie les faux plugins par nom ; tout autre nom est « introuvable ».
PluginFactory makeFactory(std::map<std::string, FakeSpec> specs) {
    return [specs](const PluginRef& ref, double, int, std::string& error) -> std::unique_ptr<juce::AudioPluginInstance> {
        const auto it = specs.find(ref.name);
        if (it == specs.end()) {
            error = "Plugin introuvable : " + ref.name;
            return nullptr;
        }
        const auto& spec = it->second;
        return std::make_unique<FakePlugin>(ref.name, spec.numInputs, spec.numOutputs, spec.gain, spec.probe,
                                            spec.stereoOnly, spec.instrument);
    };
}

PluginRef ref(const std::string& name) { return PluginRef{PluginFormat::VST3, name, "", ""}; }

Row makeRow(const std::string& id, InputType type, int audioChannels, int midiChannel) {
    Row row;
    row.id             = id;
    row.input.type     = type;
    row.input.channels = audioChannels;
    row.midiChannel    = midiChannel;
    return row;
}

BuildConfig makeConfig(int numInputs, int numOutputs = 2) {
    BuildConfig config;
    config.sampleRate        = 48000.0;
    config.blockSize         = 64;
    config.numInputChannels  = numInputs;
    config.numOutputChannels = numOutputs;
    return config;
}

bool near(float a, float b) { return std::abs(a - b) < 1e-5f; }

void prepare(RackGraph& rackGraph) {
    rackGraph.graph().prepareToPlay(rackGraph.config().sampleRate, rackGraph.config().blockSize);
}

// Fait passer un bloc dans le graphe (déjà préparé) ; chaque canal d'entrée est constant.
juce::AudioBuffer<float> process(RackGraph& rackGraph, const std::vector<float>& inputs, juce::MidiBuffer& midi) {
    const auto&              config = rackGraph.config();
    juce::AudioBuffer<float> buffer(std::max(config.numInputChannels, config.numOutputChannels), config.blockSize);
    buffer.clear();
    for (size_t ch = 0; ch < inputs.size(); ++ch)
        std::fill_n(buffer.getWritePointer(static_cast<int>(ch)), config.blockSize, inputs[ch]);

    rackGraph.graph().processBlock(buffer, midi);
    return buffer;
}

juce::AudioBuffer<float> process(RackGraph& rackGraph, const std::vector<float>& inputs) {
    juce::MidiBuffer midi;
    return process(rackGraph, inputs, midi);
}

// --- Construction ---------------------------------------------------------------

void testAudioChainSkipsEmptySlots() {
    // Entrée mono -> gain 0.5 (stéréo) -> slot vide -> gain 0.5 -> main L/R.
    Rack rack;
    Row  row            = makeRow("guitar", InputType::Audio, 1, 1);
    row.slots[0].plugin = ref("Gain");
    row.slots[2].plugin = ref("Gain");
    rack.rows.push_back(row);

    RackGraph  rackGraph(makeFactory({{"Gain", {2, 2, 0.5f}}}));
    const auto report = rackGraph.build(rack, makeConfig(1));
    CHECK(report.ok());
    CHECK(report.pluginsLoaded() == 2);
    CHECK(rackGraph.slotProcessor(0, 0) != nullptr);
    CHECK(rackGraph.slotProcessor(0, 1) == nullptr);

    prepare(rackGraph);
    const auto out = process(rackGraph, {1.0f});
    CHECK(near(out.getSample(0, 10), 0.25f));
    CHECK(near(out.getSample(1, 10), 0.25f)); // mono dupliqué sur les deux canaux
}

void testEmptyAudioRowIsPassthrough() {
    Rack rack;
    rack.rows.push_back(makeRow("line", InputType::Audio, 2, 1));

    RackGraph rackGraph(makeFactory({}));
    CHECK(rackGraph.build(rack, makeConfig(2)).ok());

    prepare(rackGraph);
    const auto out = process(rackGraph, {0.3f, 0.7f});
    CHECK(near(out.getSample(0, 0), 0.3f));
    CHECK(near(out.getSample(1, 0), 0.7f));
}

void testInstrumentsAddUpAlongTheChain() {
    // Synthé A (0.25) -> synthé B (0.5) -> effet gain 2 : les deux synthés sont
    // mixés avant l'effet, et le bypass de l'un laisse passer l'autre.
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("SynthA");
    keys.slots[1].plugin = ref("SynthB");
    keys.slots[2].plugin = ref("Gain");
    rack.rows.push_back(keys);

    RackGraph rackGraph(makeFactory({{"SynthA", {0, 2, 0.25f}}, {"SynthB", {0, 2, 0.5f}}, {"Gain", {2, 2, 2.0f}}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    prepare(rackGraph);

    auto out = process(rackGraph, {});
    CHECK(near(out.getSample(0, 10), 1.5f));
    CHECK(near(out.getSample(1, 10), 1.5f));

    rackGraph.setSlotBypassed(0, 1, true);
    out = process(rackGraph, {});
    CHECK(near(out.getSample(0, 10), 0.5f));

    rackGraph.setSlotBypassed(0, 1, false);
    rackGraph.setSlotBypassed(0, 0, true);
    out = process(rackGraph, {});
    CHECK(near(out.getSample(0, 10), 1.0f));
}

void testMissingPluginIsReportedAndBypassed() {
    Rack rack;
    Row  row            = makeRow("fx", InputType::Audio, 2, 1);
    row.slots[0].plugin = ref("Absent");
    row.slots[1].plugin = ref("Gain");
    rack.rows.push_back(row);

    RackGraph  rackGraph(makeFactory({{"Gain", {2, 2, 0.5f}}}));
    const auto report = rackGraph.build(rack, makeConfig(2));
    CHECK(! report.ok());
    CHECK(report.failures() == 1);
    CHECK(report.pluginsLoaded() == 1);
    CHECK(report.rows[0].slots[0].status == SlotStatus::Failed);
    CHECK(! report.rows[0].slots[0].error.empty());

    // Le reste de la chaîne fonctionne : le slot manquant est un câble.
    prepare(rackGraph);
    const auto out = process(rackGraph, {1.0f, 1.0f});
    CHECK(near(out.getSample(0, 0), 0.5f));
    CHECK(near(out.getSample(1, 0), 0.5f));
}

void testMidiChannelAddressesRow() {
    // Deux instruments : ch 1 (PC retenu) et ch 2 (PC relayé aux plugins).
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("SynthA");
    Row  bass               = makeRow("bass", InputType::Midi, 0, 2);
    bass.relayProgramChange = true;
    bass.slots[0].plugin    = ref("SynthB");
    rack.rows.push_back(keys);
    rack.rows.push_back(bass);

    FakeSpec  synthA{0, 2, 0.1f};
    FakeSpec  synthB{0, 2, 0.2f};
    RackGraph rackGraph(makeFactory({{"SynthA", synthA}, {"SynthB", synthB}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0);
    midi.addEvent(juce::MidiMessage::noteOn(2, 40, (juce::uint8) 100), 1);
    midi.addEvent(juce::MidiMessage::noteOn(2, 43, (juce::uint8) 100), 2);
    midi.addEvent(juce::MidiMessage::programChange(1, 5), 3);
    midi.addEvent(juce::MidiMessage::programChange(2, 7), 4);
    midi.addEvent(juce::MidiMessage::noteOn(3, 64, (juce::uint8) 100), 5); // canal sans ligne

    prepare(rackGraph);
    const auto out = process(rackGraph, {}, midi);
    CHECK(synthA.probe->noteOns == 1);
    CHECK(synthA.probe->programChanges == 0);
    CHECK(synthB.probe->noteOns == 2);
    CHECK(synthB.probe->programChanges == 1);

    // Témoin d'activité : messages du canal de la ligne, PC retenu compris.
    CHECK(rackGraph.midiActivity(0) == 2);
    CHECK(rackGraph.midiActivity(1) == 3);
    CHECK(rackGraph.midiActivity(7) == 0);

    // Les deux lignes sont sommées sur la sortie main.
    CHECK(near(out.getSample(0, 0), 0.3f));
    CHECK(near(out.getSample(1, 0), 0.3f));
}

void testShortInputsAndBadChannelWarn() {
    Rack rack;
    rack.rows.push_back(makeRow("stereo", InputType::Audio, 2, 1));
    rack.rows.push_back(makeRow("bad", InputType::Midi, 0, 17));
    CHECK(RackGraph::requiredInputChannels(rack) == 2);

    RackGraph  rackGraph(makeFactory({}));
    const auto report = rackGraph.build(rack, makeConfig(1)); // le device n'offre qu'une entrée
    CHECK(report.failures() == 0);
    CHECK(report.hasWarnings());
    CHECK(report.rows[0].warnings.size() == 1);
    CHECK(report.rows[1].warnings.size() == 1);

    // La ligne tourne quand même avec ce qui est disponible.
    prepare(rackGraph);
    const auto out = process(rackGraph, {0.4f});
    CHECK(near(out.getSample(0, 0), 0.4f));
    CHECK(near(out.getSample(1, 0), 0.4f));
}

// --- Édition à chaud (graphe préparé, comme pendant le jeu) ---------------------

void testLiveSlotEditing() {
    Rack rack;
    rack.rows.push_back(makeRow("fx", InputType::Audio, 2, 1));

    FakeSpec                  gain{2, 2, 0.5f};
    RackGraph                 rackGraph(makeFactory({{"Gain", gain}}));
    std::vector<juce::String> removed;
    rackGraph.setProcessorRemovalCallback([&](juce::AudioProcessor& p) { removed.push_back(p.getName()); });

    CHECK(rackGraph.build(rack, makeConfig(2)).ok());
    prepare(rackGraph);
    CHECK(near(process(rackGraph, {1.0f, 1.0f}).getSample(0, 0), 1.0f));

    // Chargement : le graphe déjà préparé prépare lui-même le nouveau plugin.
    rack.rows[0].slots[3].plugin = ref("Gain");
    CHECK(rackGraph.loadSlot(rack, 0, 3).status == SlotStatus::Loaded);
    CHECK(gain.probe->prepared);
    CHECK(rackGraph.slotProcessor(0, 3) != nullptr);
    CHECK(near(process(rackGraph, {1.0f, 1.0f}).getSample(1, 0), 0.5f));

    // Retrait : le callback (fermeture d'éditeur) passe avant la destruction.
    rack.rows[0].slots[3].plugin.reset();
    CHECK(rackGraph.loadSlot(rack, 0, 3).status == SlotStatus::Empty);
    CHECK(removed.size() == 1 && removed[0] == "Gain");
    CHECK(rackGraph.slotProcessor(0, 3) == nullptr);
    CHECK(near(process(rackGraph, {1.0f, 1.0f}).getSample(0, 0), 1.0f));
}

void testSwapSlotsKeepsInstances() {
    // Synthé (0,25) puis gain ×2 : 0,5.
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    keys.slots[1].plugin = ref("Gain");
    rack.rows.push_back(keys);

    RackGraph rackGraph(makeFactory({{"Synth", {0, 2, 0.25f}}, {"Gain", {2, 2, 2.0f}}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    prepare(rackGraph);
    const auto* synth = rackGraph.slotProcessor(0, 0);
    const auto* gain  = rackGraph.slotProcessor(0, 1);
    CHECK(near(process(rackGraph, {}).getSample(0, 10), 0.5f));

    // Échange : mêmes instances, ordre inversé (le gain ne reçoit rien, le synthé s'ajoute après).
    std::swap(rack.rows[0].slots[0].plugin, rack.rows[0].slots[1].plugin);
    rackGraph.swapSlots(rack, 0, 0, 1);
    CHECK(rackGraph.slotProcessor(0, 0) == gain && rackGraph.slotProcessor(0, 1) == synth);
    CHECK(rackGraph.slotReport(0, 1).numInputs == 0 && rackGraph.slotReport(0, 0).numInputs == 2);
    CHECK(near(process(rackGraph, {}).getSample(0, 10), 0.25f));

    // Vers un slot vide : le bypass suit le plugin.
    rackGraph.setSlotBypassed(0, 1, true);
    std::swap(rack.rows[0].slots[1].plugin, rack.rows[0].slots[2].plugin);
    rackGraph.swapSlots(rack, 0, 1, 2);
    CHECK(rackGraph.slotProcessor(0, 1) == nullptr && rackGraph.slotProcessor(0, 2) == synth);
    CHECK(rackGraph.isSlotBypassed(0, 2) && ! rackGraph.isSlotBypassed(0, 1));
}

void testRowInsertAndRemove() {
    Rack rack;
    Row  guitar            = makeRow("guitar", InputType::Audio, 1, 1);
    guitar.slots[0].plugin = ref("Gain");
    rack.rows.push_back(guitar);

    RackGraph rackGraph(makeFactory({{"Gain", {2, 2, 0.5f}}, {"Synth", {0, 2, 0.1f}}}));
    CHECK(rackGraph.build(rack, makeConfig(2)).ok());
    prepare(rackGraph);
    CHECK(near(process(rackGraph, {0.2f, 1.0f}).getSample(0, 0), 0.1f)); // 0.5 × entrée 0

    // Instrument MIDI inséré en tête : il ne consomme aucune entrée audio.
    Row keys            = makeRow("keys", InputType::Midi, 0, 2);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.insert(rack.rows.begin(), keys);
    CHECK(rackGraph.insertRow(rack, 0).slots[0].status == SlotStatus::Loaded);
    CHECK(near(process(rackGraph, {0.2f, 1.0f}).getSample(0, 0), 0.2f)); // 0.1 + 0.5 × 0.2

    // Ligne audio vide insérée en tête, sur l'entrée 2 : la guitare garde l'entrée 1.
    Row line           = makeRow("line", InputType::Audio, 1, 3);
    line.input.channel = 2;
    rack.rows.insert(rack.rows.begin(), line);
    CHECK(rackGraph.insertRow(rack, 0).warnings.empty());
    CHECK(near(process(rackGraph, {0.2f, 1.0f}).getSample(0, 0), 1.2f)); // 1.0 + 0.1 + 0.5 × 0.2

    // Retrait de l'instrument (index 1) : la guitare devient l'index 1.
    rack.rows.erase(rack.rows.begin() + 1);
    rackGraph.removeRow(rack, 1);
    CHECK(rackGraph.slotProcessor(1, 0) != nullptr);
    CHECK(near(process(rackGraph, {0.2f, 1.0f}).getSample(0, 0), 1.1f)); // 1.0 + 0.5 × 0.2
}

// Effet neutre qui travaille `busyMicros` par bloc et note le thread qui le rend.
struct ThreadLog {
    std::mutex                  mutex;
    std::set<std::thread::id>   threads;
};

class BusyPlugin final : public juce::AudioPluginInstance {
public:
    BusyPlugin(std::shared_ptr<ThreadLog> log, int busyMicros)
        : AudioPluginInstance(BusesProperties()
                                  .withInput("In", juce::AudioChannelSet::stereo(), true)
                                  .withOutput("Out", juce::AudioChannelSet::stereo(), true)),
          log(std::move(log)), busyMicros(busyMicros) {}

    void fillInPluginDescription(juce::PluginDescription& description) const override { description.name = "Busy"; }
    const juce::String getName() const override { return "Busy"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(busyMicros);
        while (std::chrono::steady_clock::now() < until) {}
        const std::lock_guard<std::mutex> lock(log->mutex);
        log->threads.insert(std::this_thread::get_id());
    }
    double getTailLengthSeconds() const override { return 0.0; }
    bool   acceptsMidi() const override { return false; }
    bool   producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool               hasEditor() const override { return false; }
    int                getNumPrograms() override { return 1; }
    int                getCurrentProgram() override { return 0; }
    void               setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void               changeProgramName(int, const juce::String&) override {}
    void               getStateInformation(juce::MemoryBlock&) override {}
    void               setStateInformation(const void*, int) override {}

private:
    std::shared_ptr<ThreadLog> log;
    int                        busyMicros;
};

PluginFactory busyFactory(std::shared_ptr<ThreadLog> log, int busyMicros) {
    return [log, busyMicros](const PluginRef&, double, int, std::string&) -> std::unique_ptr<juce::AudioPluginInstance> {
        return std::make_unique<BusyPlugin>(log, busyMicros);
    };
}

// Trois lignes chargées : le thread audio n'est pas seul à les rendre, et la
// somme des sorties est celle d'un graphe unique.
void testRowsRenderInParallel() {
    Rack rack;
    for (int i = 0; i < 3; ++i) {
        Row row            = makeRow("row" + std::to_string(i), InputType::Audio, 1, i + 1);
        row.input.channel  = i + 1;
        row.output         = {1, 1};
        row.slots[0].plugin = ref("Busy");
        rack.rows.push_back(row);
    }
    auto      log = std::make_shared<ThreadLog>();
    RackGraph rackGraph(busyFactory(log, 300));
    CHECK(rackGraph.build(rack, makeConfig(3)).ok());
    prepare(rackGraph);

    juce::AudioBuffer<float> out;
    for (int block = 0; block < 100; ++block)
        out = process(rackGraph, {0.1f, 0.2f, 0.3f});
    CHECK(near(out.getSample(0, 10), 0.6f));
    CHECK(log->threads.size() >= 2);
}

// Lignes ajoutées et retirées pendant qu'un autre thread rend des blocs sans
// arrêt : ni plantage, ni ligne rendue après sa destruction.
void testRowEditsWhileRendering() {
    Rack rack;
    Row  base           = makeRow("base", InputType::Audio, 1, 1);
    base.output         = {1, 1};
    base.slots[0].plugin = ref("Busy");
    rack.rows.push_back(base);

    auto      log = std::make_shared<ThreadLog>();
    RackGraph rackGraph(busyFactory(log, 20));
    CHECK(rackGraph.build(rack, makeConfig(1)).ok());
    prepare(rackGraph);

    std::atomic<bool> running{true};
    std::atomic<int>  blocks{0};
    std::thread       audio([&] {
        juce::AudioBuffer<float> buffer(2, rackGraph.config().blockSize);
        juce::MidiBuffer         midi;
        while (running.load()) {
            for (int ch = 0; ch < 2; ++ch)
                std::fill_n(buffer.getWritePointer(ch), buffer.getNumSamples(), 0.5f);
            rackGraph.graph().processBlock(buffer, midi);
            ++blocks;
        }
    });

    for (int i = 0; i < 40; ++i) {
        Row extra            = makeRow("extra", InputType::Audio, 1, 2);
        extra.output         = {1, 1};
        extra.slots[0].plugin = ref("Busy");
        rack.rows.push_back(extra);
        rackGraph.insertRow(rack, 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        rack.rows.pop_back();
        rackGraph.removeRow(rack, 1);
    }
    running.store(false);
    audio.join();
    CHECK(blocks.load() > 40);
    CHECK(near(process(rackGraph, {0.5f}).getSample(0, 10), 0.5f));
}

void testRefreshKeepsPluginsAndAppliesSettings() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    FakeSpec  synth{0, 2, 0.1f};
    RackGraph rackGraph(makeFactory({{"Synth", synth}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    prepare(rackGraph);
    const auto* before = rackGraph.slotProcessor(0, 0);

    rack.rows[0].midiChannel        = 5;
    rack.rows[0].relayProgramChange = true;
    rackGraph.refresh(rack);
    CHECK(rackGraph.slotProcessor(0, 0) == before); // pas de réinstanciation

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0);
    midi.addEvent(juce::MidiMessage::noteOn(5, 62, (juce::uint8) 100), 1);
    midi.addEvent(juce::MidiMessage::programChange(5, 3), 2);
    process(rackGraph, {}, midi);
    CHECK(synth.probe->noteOns == 1);
    CHECK(synth.probe->programChanges == 1);
}

void testChannelCountChange() {
    Rack rack;
    rack.rows.push_back(makeRow("stereo", InputType::Audio, 2, 1));

    RackGraph rackGraph(makeFactory({}));
    CHECK(rackGraph.build(rack, makeConfig(1)).hasWarnings());

    // Le device rouvre avec plus d'entrées : graphe reconfiguré, puis recâblé.
    rackGraph.graph().setPlayConfigDetails(2, 2, 48000.0, 64);
    rackGraph.setChannelCounts(rack, 2, 2);
    CHECK(rackGraph.rowWarnings(0).empty());

    prepare(rackGraph);
    const auto out = process(rackGraph, {0.3f, 0.7f});
    CHECK(near(out.getSample(0, 0), 0.3f));
    CHECK(near(out.getSample(1, 0), 0.7f));
}

// --- Routage et mix --------------------------------------------------------------

// Fait passer deux blocs : le second reflète des réglages de mix stabilisés.
juce::AudioBuffer<float> settle(RackGraph& rackGraph, const std::vector<float>& inputs) {
    process(rackGraph, inputs);
    return process(rackGraph, inputs);
}

void testMonoRowUsesItsInputAndOutput() {
    // Chant : entrée 2, sortie 3 seule ; le plugin est configuré en mono.
    Rack rack;
    Row  voice            = makeRow("voice", InputType::Audio, 1, 1);
    voice.input.channel   = 2;
    voice.output          = {3, 1};
    voice.slots[0].plugin = ref("Gain");
    rack.rows.push_back(voice);
    CHECK(RackGraph::requiredInputChannels(rack) == 2);
    CHECK(RackGraph::requiredOutputChannels(rack) == 3);

    RackGraph  rackGraph(makeFactory({{"Gain", {2, 2, 0.5f}}}));
    const auto report = rackGraph.build(rack, makeConfig(2, 4));
    CHECK(report.ok());
    CHECK(report.rows[0].slots[0].numInputs == 1 && report.rows[0].slots[0].numOutputs == 1);

    prepare(rackGraph);
    const auto out = process(rackGraph, {0.1f, 0.8f});
    CHECK(near(out.getSample(2, 10), 0.4f));
    CHECK(near(out.getSample(0, 10), 0.0f) && near(out.getSample(1, 10), 0.0f) && near(out.getSample(3, 10), 0.0f));

    // Sortie absente de la carte : signalée.
    rack.rows[0].output = {5, 1};
    rackGraph.refresh(rack);
    CHECK(rackGraph.rowWarnings(0).size() == 1);
}

void testStereoOnlyPluginInMonoRowIsAveraged() {
    // Synthé qui refuse le mono, sur une sortie unique : moyenne de ses deux côtés, pas de somme.
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.output          = {1, 1};
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    FakeSpec synth{0, 2, 0.5f};
    synth.stereoOnly = true;
    RackGraph  rackGraph(makeFactory({{"Synth", synth}}));
    const auto report = rackGraph.build(rack, makeConfig(0, 2));
    CHECK(report.ok() && report.rows[0].slots[0].numOutputs == 2);

    prepare(rackGraph);
    const auto out = process(rackGraph, {});
    CHECK(near(out.getSample(0, 10), 0.5f));
    CHECK(near(out.getSample(1, 10), 0.0f));
}

void testStereoToMonoKeepsLevel() {
    // Ligne mono : synthé resté stéréo (0,5 des deux côtés) → effet passé en mono.
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.output          = {1, 1};
    keys.slots[0].plugin = ref("Synth");
    keys.slots[1].plugin = ref("Eq");
    rack.rows.push_back(keys);

    FakeSpec synth{0, 2, 0.5f};
    synth.stereoOnly = true;
    RackGraph  rackGraph(makeFactory({{"Synth", synth}, {"Eq", {2, 2, 1.0f}}}));
    const auto report = rackGraph.build(rack, makeConfig(0, 2));
    CHECK(report.ok() && report.rows[0].slots[1].numInputs == 1);
    prepare(rackGraph);
    CHECK(near(settle(rackGraph, {}).getSample(0, 10), 0.5f)); // moyenne, pas somme

    // La ligne passe en stéréo : chaque côté au même niveau.
    rack.rows[0].output = {1, 2};
    rackGraph.refresh(rack);
    auto out = settle(rackGraph, {});
    CHECK(near(out.getSample(0, 10), 0.5f) && near(out.getSample(1, 10), 0.5f));

    // Retour en mono : le volume n'a pas bougé.
    rack.rows[0].output = {1, 1};
    rackGraph.refresh(rack);
    CHECK(near(settle(rackGraph, {}).getSample(0, 10), 0.5f));
}

void testStereoInputIntoMonoRow() {
    // Entrée en paire (0,2 / 0,6) vers un plugin mono : 0,4, pas 0,8.
    Rack rack;
    Row  line            = makeRow("line", InputType::Audio, 2, 1);
    line.output          = {1, 1};
    line.slots[0].plugin = ref("Gain");
    rack.rows.push_back(line);

    RackGraph rackGraph(makeFactory({{"Gain", {2, 2, 1.0f}}}));
    CHECK(rackGraph.build(rack, makeConfig(2, 2)).ok());
    prepare(rackGraph);
    CHECK(near(settle(rackGraph, {0.2f, 0.6f}).getSample(0, 10), 0.4f));

    // Sans plugin, c'est le mixeur de la ligne qui fait la moyenne.
    rack.rows[0].slots[0].plugin.reset();
    rackGraph.loadSlot(rack, 0, 0);
    CHECK(near(settle(rackGraph, {0.2f, 0.6f}).getSample(0, 10), 0.4f));
}

void testRehearsalRoutesAllRowsWithTheirMix() {
    Rack rack;
    Row  a            = makeRow("a", InputType::Audio, 1, 1);
    a.output          = {1, 1};
    a.rehearsalMix    = {-6.0206, -1.0}; // moitié, tout à gauche
    Row b             = makeRow("b", InputType::Audio, 1, 2);
    b.input.channel   = 2;
    b.output          = {2, 1};
    b.liveMix         = {-6.0206, 0.0};
    b.rehearsalMix    = {0.0, 1.0};      // tout à droite
    rack.rows         = {a, b};
    rack.rehearsal.output = {3, 2};

    RackGraph rackGraph(makeFactory({}));
    CHECK(rackGraph.build(rack, makeConfig(2, 4)).ok());
    prepare(rackGraph);

    // Concert : chaque ligne sur sa sortie, avec son volume de concert.
    auto out = settle(rackGraph, {0.2f, 0.4f});
    CHECK(near(out.getSample(0, 10), 0.2f));
    CHECK(near(out.getSample(1, 10), 0.2f));
    CHECK(near(out.getSample(2, 10), 0.0f));

    // Répétition : tout sur 3/4, volumes et panoramiques de répétition.
    rackGraph.setRehearsal(rack, true);
    CHECK(rackGraph.isRehearsal());
    out = settle(rackGraph, {0.2f, 0.4f});
    CHECK(near(out.getSample(0, 10), 0.0f) && near(out.getSample(1, 10), 0.0f));
    CHECK(near(out.getSample(2, 10), 0.1f));
    CHECK(near(out.getSample(3, 10), 0.4f));

    // Retour au concert : routage et volumes de concert retrouvés.
    rackGraph.setRehearsal(rack, false);
    out = settle(rackGraph, {0.2f, 0.4f});
    CHECK(near(out.getSample(0, 10), 0.2f) && near(out.getSample(1, 10), 0.2f));
    CHECK(near(out.getSample(2, 10), 0.0f) && near(out.getSample(3, 10), 0.0f));

    // Mono centré sur une paire : copié au même niveau de chaque côté.
    rack.rows[0].rehearsalMix.pan = 0.0;
    rackGraph.setRehearsal(rack, true);
    out = settle(rackGraph, {0.2f, 0.0f});
    CHECK(near(out.getSample(2, 10), 0.1f) && near(out.getSample(3, 10), 0.1f));
}

void testMuteSoloAndVolume() {
    Rack rack;
    Row  a          = makeRow("a", InputType::Audio, 1, 1);
    a.output        = {1, 1};
    Row b           = makeRow("b", InputType::Audio, 1, 2);
    b.input.channel = 2;
    b.output        = {2, 1};
    rack.rows       = {a, b};

    RackGraph rackGraph(makeFactory({}));
    CHECK(rackGraph.build(rack, makeConfig(2, 2)).ok());
    prepare(rackGraph);

    rackGraph.setRowSoloed(rack, 1, true);
    auto out = settle(rackGraph, {0.2f, 0.4f});
    CHECK(near(out.getSample(0, 10), 0.0f) && near(out.getSample(1, 10), 0.4f));

    rackGraph.setRowSoloed(rack, 1, false);
    rackGraph.setRowMuted(rack, 0, true);
    CHECK(rackGraph.isRowMuted(0) && ! rackGraph.isRowSoloed(1));
    out = settle(rackGraph, {0.2f, 0.4f});
    CHECK(near(out.getSample(0, 10), 0.0f) && near(out.getSample(1, 10), 0.4f));

    // Volume au plancher : silence ; le mute levé ne suffit pas à le rétablir.
    rackGraph.setRowMuted(rack, 0, false);
    rack.rows[0].liveMix.volumeDb = kMinVolumeDb;
    rackGraph.updateMix(rack);
    out = settle(rackGraph, {0.2f, 0.4f});
    CHECK(near(out.getSample(0, 10), 0.0f));
}

void testOutputWidthChangeKeepsPluginSettings() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    FakeSpec  synth{0, 2, 0.5f};
    RackGraph rackGraph(makeFactory({{"Synth", synth}}));
    CHECK(rackGraph.build(rack, makeConfig(0, 2)).ok());
    prepare(rackGraph);
    CHECK(rackGraph.slotReport(0, 0).numOutputs == 2);

    auto* before = dynamic_cast<FakePlugin*>(rackGraph.slotProcessor(0, 0));
    CHECK(before != nullptr);
    before->setPatch("pad");

    // Passage sur la sortie 2 seule : le synthé est réinstancié en mono, son patch rechargé.
    rack.rows[0].output = {2, 1};
    rackGraph.refresh(rack);
    auto* after = rackGraph.slotProcessor(0, 0);
    CHECK(after != nullptr && after->getMainBusNumOutputChannels() == 1);
    CHECK(rackGraph.slotReport(0, 0).numOutputs == 1);
    CHECK(synth.probe->patch == "pad");
    CHECK(! rackGraph.isStateModified(0));

    const auto out = process(rackGraph, {});
    CHECK(near(out.getSample(1, 10), 0.5f) && near(out.getSample(0, 10), 0.0f));
}

// --- États ----------------------------------------------------------------------

void testCaptureAndRecallParams() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    keys.slots[1].plugin = ref("Fx");
    rack.rows.push_back(keys);

    RackGraph rackGraph(makeFactory({{"Synth", {0, 2, 0.5f}}, {"Fx", {2, 2, 1.0f}}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    CHECK(! rackGraph.isStateModified(0));

    auto& cutoff = *rackGraph.slotProcessor(0, 0)->getParameters()[0];
    cutoff.setValueNotifyingHost(0.25f);
    CHECK(rackGraph.isStateModified(0)); // un réglage a bougé
    rackGraph.setSlotBypassed(0, 1, true);

    const auto captured = rackGraph.captureState(0, RecallMode::Params);
    CHECK(captured.size() == 2);
    CHECK(captured[0].index == 0 && ! captured[0].bypassed && captured[0].params.size() == 2);
    CHECK(captured[0].params[0].name == "Cutoff" && near(static_cast<float>(captured[0].params[0].value), 0.25f));
    CHECK(captured[1].index == 1 && captured[1].bypassed);

    State state;
    state.id     = "clean";
    state.recall = RecallMode::Params;
    state.slots  = captured;

    // On dérègle tout, puis on rappelle : instantané, sans fondu.
    cutoff.setValueNotifyingHost(0.9f);
    rackGraph.setSlotBypassed(0, 1, false);
    rackGraph.recallState(0, state);
    CHECK(near(cutoff.getValue(), 0.25f));
    CHECK(rackGraph.isSlotBypassed(0, 1));
    CHECK(! rackGraph.isStateModified(0));

    // Index périmé : le nom retrouve le paramètre. Slot absent de l'état : remis en service.
    State moved;
    moved.id     = "moved";
    moved.recall = RecallMode::Params;
    moved.slots  = {SlotState{0, false, {{7, "Mix", 0.6}}, std::nullopt}};
    rackGraph.recallState(0, moved);
    CHECK(near(rackGraph.slotProcessor(0, 0)->getParameters()[1]->getValue(), 0.6f));
    CHECK(! rackGraph.isSlotBypassed(0, 1));
}

// Ni un vu-mètre qui bouge pendant le jeu, ni une valeur renvoyée à l'identique
// ne rendent la ligne « modifiée » : sinon l'étoile revient aussitôt après
// l'enregistrement.
void testOnlyRealChangesMarkModified() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    RackGraph rackGraph(makeFactory({{"Synth", {0, 2, 0.5f}}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    auto* synth = dynamic_cast<FakePlugin*>(rackGraph.slotProcessor(0, 0));
    CHECK(synth != nullptr);
    auto& meter = synth->addMeter();
    rackGraph.clearStateModified(0);

    // Chemin d'un paramètre de sortie VST3 (setValueWithoutUpdatingProcessor).
    meter.sendValueChangedMessageToListeners(0.7f);
    CHECK(! rackGraph.isStateModified(0));

    // La même valeur renvoyée par le plugin (StftPitchShiftPlugin le fait sans
    // cesse depuis le thread audio) n'est pas un changement.
    auto& cutoff = *synth->getParameters()[0];
    cutoff.sendValueChangedMessageToListeners(cutoff.getValue());
    CHECK(! rackGraph.isStateModified(0));

    // Le vu-mètre n'entre pas dans l'état ; un vrai réglage marque toujours.
    const auto captured = rackGraph.captureState(0, RecallMode::Params);
    CHECK(captured.size() == 1 && captured[0].params.size() == 2);
    cutoff.setValueNotifyingHost(0.3f);
    CHECK(rackGraph.isStateModified(0));

    // Enregistré : la nouvelle valeur devient la référence.
    rackGraph.clearStateModified(0);
    cutoff.sendValueChangedMessageToListeners(0.3f);
    CHECK(! rackGraph.isStateModified(0));
}

void testOpaqueRecallFadesTheRow() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    FakeSpec  synth{0, 2, 0.5f};
    RackGraph rackGraph(makeFactory({{"Synth", synth}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    prepare(rackGraph);

    auto* plugin = dynamic_cast<FakePlugin*>(rackGraph.slotProcessor(0, 0));
    CHECK(plugin != nullptr);
    plugin->setPatch("lead");

    State lead;
    lead.id     = "lead";
    lead.recall = RecallMode::Opaque;
    lead.slots  = rackGraph.captureState(0, RecallMode::Opaque);
    CHECK(lead.slots.size() == 1 && lead.slots[0].opaqueState.has_value());

    // Rappel : la ligne se tait d'abord, rien n'est encore chargé.
    plugin->setPatch("pad");
    rackGraph.recallState(0, lead);
    CHECK(! rackGraph.poll(juce::Time::getMillisecondCounter()));
    CHECK(synth.probe->stateLoads == 0);

    // 20 ms à 48 kHz = 960 échantillons, soit 15 blocs de 64.
    juce::AudioBuffer<float> out;
    for (int i = 0; i < 20; ++i)
        out = process(rackGraph, {});
    CHECK(near(out.getSample(0, 63), 0.0f));

    // Fondu terminé : le patch est chargé, puis le son revient.
    CHECK(rackGraph.poll(juce::Time::getMillisecondCounter())); // la grille doit se rafraîchir
    CHECK(synth.probe->stateLoads == 1);
    CHECK(synth.probe->patch == "lead");
    for (int i = 0; i < 20; ++i)
        out = process(rackGraph, {});
    CHECK(near(out.getSample(0, 63), 0.5f));
}

void testOpaqueRecallWithoutAudioTimesOut() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    FakeSpec  synth{0, 2, 0.5f};
    RackGraph rackGraph(makeFactory({{"Synth", synth}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());

    State state;
    state.id     = "patch";
    state.recall = RecallMode::Opaque;
    state.slots  = rackGraph.captureState(0, RecallMode::Opaque);

    // Graphe jamais rendu (mode hors ligne) : pas de fondu possible, on n'attend pas indéfiniment.
    rackGraph.recallState(0, state);
    CHECK(synth.probe->stateLoads == 0);
    rackGraph.poll(juce::Time::getMillisecondCounter() + 1000);
    CHECK(synth.probe->stateLoads == 1);
}

void testOpaqueRecallLoadsOnlyWhatChanges() {
    // Le cas de Surge XT dans ORGUES : joué par un seul état, bypassé (suspendu)
    // par les autres, qui portent aussi un patch, le même ou un autre.
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    FakeSpec synth{0, 2, 0.5f};
    synth.instrument = true;
    RackGraph rackGraph(makeFactory({{"Synth", synth}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    prepare(rackGraph);
    auto* plugin = dynamic_cast<FakePlugin*>(rackGraph.slotProcessor(0, 0));
    CHECK(plugin != nullptr);

    const auto opaque = [&](const std::string& id, const juce::String& patch, bool bypassed) {
        plugin->setPatch(patch);
        State state;
        state.id     = id;
        state.recall = RecallMode::Opaque;
        state.slots  = rackGraph.captureState(0, RecallMode::Opaque);
        state.slots[0].bypassed = bypassed;
        return state;
    };
    const State calliope = opaque("calliope", "orgue", true);
    const State pakela   = opaque("pakela", "bardino", true);
    const State bardino  = opaque("bardino", "bardino", false);
    plugin->setPatch("init");

    // Ouverture : chargé même suspendu (aucun bloc rendu, donc hors du thread audio).
    rackGraph.recallState(0, pakela, false);
    CHECK(synth.probe->stateLoads == 1 && synth.probe->patch == "bardino");
    CHECK(plugin->isSuspended());

    // Même patch : repris sans rien recharger.
    rackGraph.recallState(0, bardino, false);
    CHECK(synth.probe->stateLoads == 1);
    CHECK(! plugin->isSuspended());

    // Suspendu : aucun chargement, même pour un autre patch, qui ne jouerait pas.
    rackGraph.recallState(0, calliope, false);
    rackGraph.recallState(0, pakela, false);
    CHECK(synth.probe->stateLoads == 1);
    rackGraph.recallState(0, bardino, false);
    CHECK(synth.probe->stateLoads == 1 && synth.probe->patch == "bardino");

    // Retouché à la main (après la fenêtre où les notifications du chargement
    // sont ignorées) : le plugin ne contient plus l'état, il est rechargé.
    juce::Thread::sleep(600);
    plugin->getParameters()[0]->sendValueChangedMessageToListeners(0.4f);
    CHECK(rackGraph.isStateModified(0));
    rackGraph.recallState(0, pakela, false);
    rackGraph.recallState(0, bardino, false);
    CHECK(synth.probe->stateLoads == 2 && synth.probe->patch == "bardino");
}

// --- Niveaux --------------------------------------------------------------------

void testKWeightingMatchesBs1770() {
    // Coefficients tabulés par ITU-R BS.1770 à 48 kHz.
    const auto [shelf, highPass] = LoudnessMeter::kWeightingFilters(48000.0);
    const auto same              = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    CHECK(same(shelf.b0, 1.53512485958697));
    CHECK(same(shelf.b1, -2.69169618940638));
    CHECK(same(shelf.b2, 1.19839281085285));
    CHECK(same(shelf.a1, -1.69065929318241));
    CHECK(same(shelf.a2, 0.73248077421585));
    CHECK(same(highPass.b0, 1.0) && same(highPass.b1, -2.0) && same(highPass.b2, 1.0));
    CHECK(same(highPass.a1, -1.99004745483398));
    CHECK(same(highPass.a2, 0.99007225036621));
}

// Une seconde de sinus 997 Hz d'amplitude 1, par blocs de 100 ms.
void feedSine(LoudnessMeter& meter, bool stereo) {
    std::vector<float> sine(4800), silence(4800, 0.0f);
    long               n = 0;
    for (int block = 0; block < 10; ++block) {
        for (auto& sample : sine)
            sample = static_cast<float>(std::sin(2.0 * 3.141592653589793 * 997.0 * static_cast<double>(n++) / 48000.0));
        const float* channels[] = {sine.data(), stereo ? sine.data() : silence.data()};
        meter.process(channels, 2, 4800);
    }
}

void testLoudnessOfReferenceSine() {
    // BS.1770 : sinus 1 kHz à 0 dBFS sur un canal = -3,01 LUFS ; sur deux canaux, 0 LUFS.
    LoudnessMeter meter;
    meter.prepare(48000.0);
    CHECK(meter.momentaryLufs() == LoudnessMeter::kSilenceLufs);

    feedSine(meter, false);
    CHECK(std::abs(meter.momentaryLufs() - -3.01f) < 0.1f);
    const float peak = meter.takePeak();
    CHECK(peak > 0.99f && peak <= 1.0f);
    CHECK(meter.takePeak() == 0.0f); // Relevé une seule fois

    meter.prepare(48000.0);
    feedSine(meter, true);
    CHECK(std::abs(meter.momentaryLufs()) < 0.1f);

    // 400 ms de silence effacent la fenêtre.
    std::vector<float> silence(4800, 0.0f);
    const float*       channels[] = {silence.data(), silence.data()};
    for (int block = 0; block < 5; ++block)
        meter.process(channels, 2, 4800);
    CHECK(meter.momentaryLufs() == LoudnessMeter::kSilenceLufs);
}

void testRowLevelIsMeasuredAfterTheChain() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 1);
    keys.slots[0].plugin = ref("Synth");
    rack.rows.push_back(keys);

    RackGraph rackGraph(makeFactory({{"Synth", {0, 2, 0.5f}}}));
    CHECK(rackGraph.build(rack, makeConfig(0)).ok());
    CHECK(rackGraph.takeRowLevel(0).peak == 0.0f);

    prepare(rackGraph);
    process(rackGraph, {});
    CHECK(near(rackGraph.takeRowLevel(0).peak, 0.5f));
    CHECK(rackGraph.takeRowLevel(0).peak == 0.0f);
    CHECK(rackGraph.takeRowLevel(3).momentaryLufs == LoudnessMeter::kSilenceLufs);
}

// --- Choix de la carte son -------------------------------------------------------

void testChooseAudioDevice() {
    // Ce que JACK voit sous PipeWire, Scarlett 2i2 en profil HiFi : une entrée
    // par nœud, un nœud qui porte les deux entrées, la sortie casque, la carte
    // interne (source et puits sous le même nom), un nœud « Split » sans port physique.
    const std::vector<AudioDevice> hifi{{"Focusrite Scarlett 2i2 Input 1 Mic/Inst/Line", 1, 0},
                                        {"Focusrite Scarlett 2i2 Input 2 Mic/Inst/Line", 1, 0},
                                        {"Focusrite Scarlett 2i2 0", 2, 0},
                                        {"Audio interne Stéréo analogique", 2, 2},
                                        {"Focusrite Scarlett 2i2 Headphones / Line 1-2", 0, 2},
                                        {"Split Focusrite Scarlett 2i2 Input 1 Mic/Inst/Line", 0, 0}};
    CHECK(usableAudioDevices(hifi, true).size() == 4);
    CHECK(usableAudioDevices(hifi, false).size() == 2);
    CHECK(chooseAudioDevice(hifi, "", true) == "Focusrite Scarlett 2i2 0");
    CHECK(chooseAudioDevice(hifi, "", false, "Focusrite Scarlett 2i2 0") == "Focusrite Scarlett 2i2 Headphones / Line 1-2");

    // Interface 4 sorties en profil Pro Audio : le nœud le plus large l'emporte.
    const std::vector<AudioDevice> pro{{"Audio interne Stéréo analogique", 2, 2},
                                       {"HDMI", 0, 2},
                                       {"Scarlett 4i4 Pro", 4, 4}};
    CHECK(chooseAudioDevice(pro, "", true) == "Scarlett 4i4 Pro");
    CHECK(chooseAudioDevice(pro, "", false, "Scarlett 4i4 Pro") == "Scarlett 4i4 Pro");

    // Demande : nom exact, sinon le meilleur des noms qui la contiennent (sans casse).
    CHECK(chooseAudioDevice(hifi, "scarlett", true) == "Focusrite Scarlett 2i2 0");
    CHECK(chooseAudioDevice(hifi, "Focusrite Scarlett 2i2 Input 2 Mic/Inst/Line", true)
          == "Focusrite Scarlett 2i2 Input 2 Mic/Inst/Line");
    CHECK(chooseAudioDevice(hifi, "headphones", true).empty()); // n'a pas d'entrée
    CHECK(chooseAudioDevice(hifi, "absent", false).empty());
    CHECK(chooseAudioDevice({}, "", true).empty());
}

void testBufferSizes() {
    for (const int samples : kBufferSizes)
        CHECK(isValidBufferSize(samples));
    CHECK(isValidBufferSize(16) && isValidBufferSize(4096));
    CHECK(! isValidBufferSize(0) && ! isValidBufferSize(8) && ! isValidBufferSize(300) && ! isValidBufferSize(8192));
}

// --- Panic ------------------------------------------------------------------------

void testPanicResetsEveryRow() {
    Rack rack;
    Row  keys            = makeRow("keys", InputType::Midi, 0, 2);
    keys.slots[0].plugin = ref("Synth");
    Row  guitar          = makeRow("guitar", InputType::Audio, 1, 3);
    guitar.slots[0].plugin = ref("Fx");
    rack.rows = {keys, guitar};

    FakeSpec  synth{0, 2, 0.5f};
    FakeSpec  fx{2, 2, 1.0f};
    RackGraph rackGraph(makeFactory({{"Synth", synth}, {"Fx", fx}}));
    CHECK(rackGraph.build(rack, makeConfig(1)).ok());
    prepare(rackGraph);

    rackGraph.panic();
    const int blocks = MidiChannelFilter::kPanicSteps / MidiChannelFilter::kPanicEventsPerBlock + 1;
    for (int i = 0; i < blocks; ++i)
        process(rackGraph, {0.0f});

    // Chaque plugin de chaque ligne : 128 note-off et All Notes Off sur les 16 canaux.
    for (const auto* probe : {synth.probe.get(), fx.probe.get()}) {
        CHECK(probe->noteOffs == 128);
        CHECK(probe->allNotesOff == 16);
        CHECK(probe->maxMidiEvents <= MidiChannelFilter::kPanicEventsPerBlock); // par tranches
    }
    CHECK(rackGraph.midiActivity(0) == 0); // pas compté comme activité reçue

    // Séquence terminée : plus rien ensuite.
    process(rackGraph, {0.0f});
    CHECK(synth.probe->noteOffs == 128 && synth.probe->allNotesOff == 16);
}

// --- Résolution des plugins -----------------------------------------------------

juce::PluginDescription describe(const juce::String& format, const juce::String& name, int uniqueId,
                                 const juce::String& fileOrIdentifier) {
    juce::PluginDescription description;
    description.pluginFormatName = format;
    description.name             = name;
    description.uniqueId         = uniqueId;
    description.fileOrIdentifier = fileOrIdentifier;
    return description;
}

void testPickDescription() {
    const auto surge   = describe("VST3", "Surge XT", 0x5F3A1234, "/usr/lib/vst3/Surge XT.vst3");
    const auto effects = describe("VST3", "Surge XT Effects", 0x0BADCAFE, "/usr/lib/vst3/Surge XT Effects.vst3");
    const auto lv2     = describe("LV2", "Surge XT", 0, "urn:example:surge");
    const juce::Array<juce::PluginDescription> all{effects, lv2, surge};

    // L'uid l'emporte sur le nom (comparaison insensible à la casse).
    auto match = pickDescription(PluginRef{PluginFormat::VST3, "Surge XT Effects", "5f3a1234", ""}, all);
    CHECK(match && match->fileOrIdentifier == surge.fileOrIdentifier);

    // Repli sur le nom quand l'uid ne correspond plus (plugin mis à jour).
    match = pickDescription(PluginRef{PluginFormat::VST3, "surge xt", "DEADBEEF", ""}, all);
    CHECK(match && match->fileOrIdentifier == surge.fileOrIdentifier);

    // Le format est respecté.
    match = pickDescription(PluginRef{PluginFormat::LV2, "Surge XT", "", ""}, all);
    CHECK(match && match->pluginFormatName == "LV2");

    CHECK(! pickDescription(PluginRef{PluginFormat::VST3, "Vital", "", ""}, all));

    // Aller-retour description -> PluginRef -> description.
    const auto vst3Ref = refFromDescription(surge);
    CHECK(vst3Ref && vst3Ref->uid == "5F3A1234" && vst3Ref->format == PluginFormat::VST3);
    match = pickDescription(*vst3Ref, all);
    CHECK(match && match->fileOrIdentifier == surge.fileOrIdentifier);

    const auto lv2Ref = refFromDescription(lv2);
    CHECK(lv2Ref && lv2Ref->uid == "urn:example:surge");

    CHECK(! refFromDescription(describe("AudioUnit", "X", 1, "x")));
}

} // namespace

int main() {
    // Le graphe et les plugins exigent le runtime JUCE (message thread).
    juce::ScopedJuceInitialiser_GUI juceRuntime;

    testAudioChainSkipsEmptySlots();
    testEmptyAudioRowIsPassthrough();
    testInstrumentsAddUpAlongTheChain();
    testMissingPluginIsReportedAndBypassed();
    testMidiChannelAddressesRow();
    testShortInputsAndBadChannelWarn();
    testLiveSlotEditing();
    testSwapSlotsKeepsInstances();
    testRowInsertAndRemove();
    testRowsRenderInParallel();
    testRowEditsWhileRendering();
    testRefreshKeepsPluginsAndAppliesSettings();
    testChannelCountChange();
    testMonoRowUsesItsInputAndOutput();
    testStereoOnlyPluginInMonoRowIsAveraged();
    testStereoToMonoKeepsLevel();
    testStereoInputIntoMonoRow();
    testRehearsalRoutesAllRowsWithTheirMix();
    testMuteSoloAndVolume();
    testOutputWidthChangeKeepsPluginSettings();
    testCaptureAndRecallParams();
    testOnlyRealChangesMarkModified();
    testOpaqueRecallFadesTheRow();
    testOpaqueRecallWithoutAudioTimesOut();
    testOpaqueRecallLoadsOnlyWhatChanges();
    testKWeightingMatchesBs1770();
    testLoudnessOfReferenceSine();
    testRowLevelIsMeasuredAfterTheChain();
    testPanicResetsEveryRow();
    testChooseAudioDevice();
    testBufferSizes();
    testPickDescription();

    return uptest::summary();
}
