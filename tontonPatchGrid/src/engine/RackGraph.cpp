#include "engine/RackGraph.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <limits>

#include "engine/Downmix.h"
#include "engine/MidiChannelFilter.h"
#include "engine/RowMixer.h"

namespace up::engine {

namespace {

// Bypass d'un slot. Le graphe de JUCE ne saute pas un plugin qui a son propre
// paramètre de bypass (VST3) : il le règle et continue d'appeler processBlock,
// le plugin faisant lui-même son « bypass ». Pour un instrument, c'est du calcul
// perdu, voire pire (Surge XT bypassé coûte trois fois plus que joué, avec un
// pic qui fait un xrun toutes les ~2,5 s à 128 trames). Un instrument bypassé
// est donc suspendu : le graphe ne l'appelle plus et sort du silence, ce
// qu'on attend d'un instrument coupé. Il est réinitialisé avant de reprendre
// (pas de note restée tenue). Un effet garde le bypass du plugin : le son doit
// le traverser.
void setSlotNodeBypassed(juce::AudioProcessorGraph::Node& node, bool bypassed) {
    node.setBypassed(bypassed);
    auto* plugin = dynamic_cast<juce::AudioPluginInstance*>(node.getProcessor());
    if (plugin == nullptr || ! plugin->getPluginDescription().isInstrument || plugin->isSuspended() == bypassed)
        return;
    if (! bypassed)
        plugin->reset();
    plugin->suspendProcessing(bypassed);
}

using Graph      = juce::AudioProcessorGraph;
using UpdateKind = Graph::UpdateKind;
using IO         = Graph::AudioGraphIOProcessor;

// Attente maximale de la fin d'un fondu : si la ligne n'est pas rendue (mode
// hors ligne), l'état est appliqué quand même.
constexpr juce::uint32 kRecallTimeoutMs = 250;

// Après un chargement de patch, un plugin peut notifier ses changements en
// différé : pendant ce délai, ils ne marquent pas la ligne comme modifiée.
constexpr juce::uint32 kIgnoreChangesMs = 500;

constexpr int kMaxParameterName = 256;

// Paramètres qu'un état mémorise : automatisables, hors bypass propre au
// plugin (le bypass est porté par le slot).
bool isRecallable(const juce::AudioProcessor& processor, const juce::AudioProcessorParameter& parameter) {
    return parameter.isAutomatable() && &parameter != processor.getBypassParameter();
}

std::vector<ParamValue> captureParameters(const juce::AudioProcessor& processor) {
    std::vector<ParamValue> values;
    const auto&             parameters = processor.getParameters();
    for (int i = 0; i < parameters.size(); ++i)
        if (isRecallable(processor, *parameters[i]))
            values.push_back({i, parameters[i]->getName(kMaxParameterName).toStdString(), parameters[i]->getValue()});
    return values;
}

void applyParameters(juce::AudioProcessor& processor, const std::vector<ParamValue>& values) {
    const auto& parameters = processor.getParameters();
    for (const auto& value : values) {
        const auto name = juce::String::fromUTF8(value.name.c_str());

        // L'index est direct ; le nom rattrape un plugin dont l'ordre des paramètres a changé.
        juce::AudioProcessorParameter* target = nullptr;
        if (value.index >= 0 && value.index < parameters.size()
            && (name.isEmpty() || parameters[value.index]->getName(kMaxParameterName) == name))
            target = parameters[value.index];
        else if (name.isNotEmpty())
            for (auto* parameter : parameters)
                if (parameter->getName(kMaxParameterName) == name) {
                    target = parameter;
                    break;
                }

        if (target != nullptr && isRecallable(processor, *target))
            target->setValueNotifyingHost(static_cast<float>(std::clamp(value.value, 0.0, 1.0)));
    }
}

std::string encodeState(juce::AudioProcessor& processor) {
    juce::MemoryBlock block;
    processor.getStateInformation(block);
    return juce::Base64::toBase64(block.getData(), block.getSize()).toStdString();
}

void decodeState(juce::AudioProcessor& processor, const std::string& base64) {
    juce::MemoryOutputStream binary;
    if (juce::Base64::convertFromBase64(binary, base64.c_str()))
        processor.setStateInformation(binary.getData(), static_cast<int>(binary.getDataSize()));
}

// « Sortie 3 » / « Sorties 3/4 » : numérotation de la carte son.
std::string describeChannels(const std::string& what, int channel, int count) {
    return count > 1 ? what + "s " + std::to_string(channel) + "/" + std::to_string(channel + 1)
                     : what + " " + std::to_string(channel);
}

// Dernier canal (compté depuis 1) d'une plage de 1 ou 2 canaux.
int channelEnd(int channel, int count) { return std::max(channel, 1) - 1 + std::clamp(count, 1, 2); }

int chainWidth(const Row& row) { return std::clamp(row.output.channels, 1, 2); }

// Met le bus principal du plugin sur `width` canaux, s'il l'accepte.
void adaptBusesLayout(juce::AudioProcessor& processor, int width) {
    const auto set     = juce::AudioChannelSet::canonicalChannelSet(width);
    auto       layout  = processor.getBusesLayout();
    bool       changed = false;
    for (auto* buses : {&layout.inputBuses, &layout.outputBuses}) {
        if (buses->isEmpty() || buses->getReference(0).isDisabled() || buses->getReference(0) == set)
            continue;
        buses->getReference(0) = set;
        changed                = true;
    }
    if (changed && processor.checkBusesLayoutSupported(layout))
        processor.setBusesLayout(layout);
}

} // namespace

// Tout changement de paramètre ou de patch d'un plugin marque la ligne
// « modifiée ». Les notifications peuvent venir de n'importe quel thread (audio
// compris) : uniquement des atomiques ici, aucune allocation.
//
// Une notification ne prouve pas un changement : des plugins renvoient sans
// cesse la même valeur (StftPitchShiftPlugin, son « Bypass pitch shifting »,
// depuis le thread audio ; des LSP au chargement), et les vu-mètres d'un VST3
// bougent à chaque bloc. Seul compte donc un paramètre qu'un état mémorise
// et dont la valeur diffère de celle relevée au dernier rappel ou
// enregistrement (`snapshot`). Sans cela, l'étoile restait en permanence.
class RackGraph::ChangeWatcher final : public juce::AudioProcessorListener {
public:
    std::atomic<bool>         modified{false};
    std::atomic<juce::uint32> ignoreUntilMs{0};

    // Fil des messages. Les tampons de valeurs ne sont libérés qu'avec le
    // watcher : une notification en cours peut encore les lire après unwatch.
    void watch(const juce::AudioProcessor& processor) {
        for (auto& entry : entries) {
            if (entry.processor.load() != nullptr)
                continue;
            const auto& parameters = processor.getParameters();
            const int   count      = parameters.size();
            auto        buffer     = std::make_unique<std::atomic<float>[]>(static_cast<size_t>(std::max(count, 1)));
            for (int i = 0; i < count; ++i)
                buffer[static_cast<size_t>(i)].store(parameters[i]->getValue());
            entry.values.store(buffer.get());
            entry.count.store(count);
            buffers.push_back(std::move(buffer));
            entry.processor.store(&processor, std::memory_order_release);
            return;
        }
    }

    void unwatch(const juce::AudioProcessor& processor) {
        for (auto& entry : entries)
            if (entry.processor.load() == &processor)
                entry.processor.store(nullptr);
    }

    // Fil des messages : les valeurs de référence deviennent les valeurs actuelles.
    void snapshot() {
        for (auto& entry : entries) {
            const auto* processor = entry.processor.load(std::memory_order_acquire);
            if (processor == nullptr)
                continue;
            const auto& parameters = processor->getParameters();
            const int   count      = std::min(entry.count.load(), parameters.size());
            for (int i = 0; i < count; ++i)
                entry.values.load()[i].store(parameters[i]->getValue());
        }
    }

    void audioProcessorParameterChanged(juce::AudioProcessor* processor, int index, float value) override {
        if (processor != nullptr) {
            const auto& parameters = processor->getParameters();
            if (juce::isPositiveAndBelow(index, parameters.size()) && ! isRecallable(*processor, *parameters[index]))
                return;
        }
        const float before = reference(processor, index);
        if (std::abs(before - value) < 1.0e-6f)
            return;
        if (mark() && traceEnabled())
            trace(processor, "paramètre", index, before, value);
    }

    void audioProcessorChanged(juce::AudioProcessor* processor, const ChangeDetails& details) override {
        if (! details.programChanged && ! details.nonParameterStateChanged)
            return;
        if (mark() && traceEnabled())
            trace(processor, details.programChanged ? "programme" : "état interne", -1, 0.0f, 0.0f);
    }

private:
    struct Entry {
        std::atomic<const juce::AudioProcessor*> processor{nullptr};
        std::atomic<std::atomic<float>*>         values{nullptr};
        std::atomic<int>                         count{0};
    };

    std::array<Entry, kColumnCount>                       entries;
    std::vector<std::unique_ptr<std::atomic<float>[]>> buffers;

    // Valeur relevée de ce paramètre ; NaN (donc « différente ») si inconnue.
    float reference(const juce::AudioProcessor* processor, int index) const noexcept {
        for (const auto& entry : entries) {
            if (entry.processor.load(std::memory_order_acquire) != processor)
                continue;
            if (! juce::isPositiveAndBelow(index, entry.count.load()))
                break;
            return entry.values.load()[index].load();
        }
        return std::numeric_limits<float>::quiet_NaN();
    }

    // Vrai si la ligne vient de passer « modifiée ».
    bool mark() noexcept {
        if (juce::Time::getMillisecondCounter() < ignoreUntilMs.load())
            return false;
        return ! modified.exchange(true);
    }

    // Diagnostic (PATCH_GRID_TRACE_MODIFIED=1) : ce qui fait apparaître
    // l'étoile. Alloue et écrit, peut-être depuis le thread audio : seulement
    // pour enquêter, jamais en concert.
    static bool traceEnabled() noexcept {
        static const bool enabled = std::getenv("PATCH_GRID_TRACE_MODIFIED") != nullptr;
        return enabled;
    }

    static void trace(juce::AudioProcessor* processor, const char* kind, int index, float before, float value) {
        juce::String what = processor != nullptr ? processor->getName() : juce::String("?");
        if (index >= 0 && processor != nullptr && juce::isPositiveAndBelow(index, processor->getParameters().size()))
            what << " #" << index << " « " << processor->getParameters()[index]->getName(64) << " » " << before
                 << " → " << value;
        std::fprintf(stderr, "[modifié] %s : %s (%s)\n", kind, what.toRawUTF8(),
                     juce::MessageManager::existsAndIsCurrentThread() ? "thread UI" : "autre thread");
    }
};

RackGraph::RackGraph(PluginFactory factory) : pluginFactory(std::move(factory)) {}

RackGraph::~RackGraph() {
    // Retire les listeners avant que les lignes ne disparaissent. Pas de
    // callback de retrait ici : ses destinataires peuvent déjà être détruits.
    onProcessorRemoving = nullptr;
    clear();
}

int RackGraph::requiredInputChannels(const Rack& rack) {
    int total = 0;
    for (const auto& row : rack.rows)
        if (row.input.type == InputType::Audio)
            total = std::max(total, channelEnd(row.input.channel, row.input.channels));
    return total;
}

int RackGraph::requiredOutputChannels(const Rack& rack) {
    // La sortie de répétition compte toujours : changer de mode ne rouvre pas le device.
    int total = channelEnd(rack.rehearsal.output.channel, rack.rehearsal.output.channels);
    for (const auto& row : rack.rows)
        total = std::max(total, channelEnd(row.output.channel, row.output.channels));
    return total;
}

bool RackGraph::isValidRow(int rowIndex) const {
    return rowIndex >= 0 && rowIndex < static_cast<int>(rows.size());
}

const juce::AudioProcessorGraph::Node* RackGraph::slotNode(int rowIndex, int slotIndex) const {
    if (! isValidRow(rowIndex) || slotIndex < 0 || slotIndex >= kColumnCount)
        return nullptr;
    const auto& state  = rows[static_cast<size_t>(rowIndex)];
    const auto& nodeID = state.slots[slotIndex];
    return nodeID ? state.graph->getNodeForId(*nodeID) : nullptr;
}

// --- Construction complète ----------------------------------------------------

void RackGraph::clear() {
    parallelRack.setRows({});
    for (auto& state : rows)
        removeRowNodes(state);
    rows.clear();
}

void RackGraph::publishRows() {
    std::vector<juce::AudioProcessorGraph*> graphs;
    for (auto& state : rows)
        graphs.push_back(state.graph.get());
    parallelRack.setRows(graphs);
}

BuildReport RackGraph::build(const Rack& rack, const BuildConfig& config) {
    clear();
    rehearsal = false; // Un rack s'ouvre toujours en concert

    buildConfig = config;
    parallelRack.setPlayConfigDetails(config.numInputChannels, config.numOutputChannels, config.sampleRate,
                                      config.blockSize);

    BuildReport report;
    for (const auto& row : rack.rows) {
        auto& rowReport = report.rows.emplace_back();
        rows.push_back(createRow(row, rowReport));
    }

    rewire(rack);
    publishRows();
    for (size_t r = 0; r < rows.size(); ++r)
        report.rows[r].warnings = rows[r].warnings;
    return report;
}

RackGraph::RowState RackGraph::createRow(const Row& row, RowReport& report) {
    report.id   = row.id;
    report.name = row.name;

    RowState state;
    state.watcher = std::make_unique<ChangeWatcher>();

    // Les nœuds d'E/S prennent le nombre de canaux du graphe : à fixer avant de les créer.
    state.graph = std::make_unique<Graph>();
    auto& graph = *state.graph;
    graph.setPlayConfigDetails(buildConfig.numInputChannels, buildConfig.numOutputChannels, buildConfig.sampleRate,
                               buildConfig.blockSize);
    const auto addIONode = [&graph](IO::IODeviceType type) {
        return graph.addNode(std::make_unique<IO>(type), std::nullopt, UpdateKind::none)->nodeID;
    };
    state.audioIn  = addIONode(IO::audioInputNode);
    state.audioOut = addIONode(IO::audioOutputNode);
    state.midiIn   = addIONode(IO::midiInputNode);

    auto filter      = std::make_unique<MidiChannelFilter>(row.midiChannel, row.relayProgramChange);
    state.filter     = filter.get();
    state.midiFilter = graph.addNode(std::move(filter), std::nullopt, UpdateKind::none)->nodeID;

    auto mixer      = std::make_unique<RowMixer>();
    state.mixer     = mixer.get();
    state.mixerNode = graph.addNode(std::move(mixer), std::nullopt, UpdateKind::none)->nodeID;
    state.width     = chainWidth(row);

    for (int i = 0; i < kColumnCount; ++i)
        report.slots[i] = instantiateSlot(row.slots[i], state, i);
    return state;
}

SlotReport RackGraph::instantiateSlot(const Slot& slot, RowState& state, int slotIndex) {
    auto& report = state.slotReports[static_cast<size_t>(slotIndex)];
    report       = {};
    if (! slot.plugin)
        return report;

    report.pluginName = slot.plugin->name.empty() ? slot.plugin->uid : slot.plugin->name;

    std::string error;
    auto instance = pluginFactory ? pluginFactory(*slot.plugin, buildConfig.sampleRate, buildConfig.blockSize, error)
                                  : nullptr;
    if (instance == nullptr) {
        report.status = SlotStatus::Failed;
        report.error  = error.empty() ? "Échec d'instanciation" : error;
        return report;
    }

    // Une ligne mono fait travailler ses plugins en mono (CPU), s'ils l'acceptent.
    adaptBusesLayout(*instance, state.width);
    report.numInputs   = instance->getMainBusNumInputChannels();
    report.numOutputs  = instance->getMainBusNumOutputChannels();
    report.acceptsMidi = instance->acceptsMidi();

    const auto node = state.graph->addNode(std::move(instance), std::nullopt, UpdateKind::none);
    if (node == nullptr) {
        report.status = SlotStatus::Failed;
        report.error  = "Refusé par le graphe audio";
        return report;
    }

    report.status          = SlotStatus::Loaded;
    state.slots[slotIndex] = node->nodeID;
    state.loadedState[static_cast<size_t>(slotIndex)].reset();
    state.recalled[static_cast<size_t>(slotIndex)] = false;
    state.watcher->watch(*node->getProcessor());
    node->getProcessor()->addListener(state.watcher.get());
    return report;
}

void RackGraph::applyChainWidth(const Row& row, RowState& state) {
    const int width = chainWidth(row);
    if (state.width == width)
        return;
    state.width = width;

    // Réinstanciation : le rechargement des réglages ne marque pas la ligne modifiée.
    state.watcher->ignoreUntilMs.store(juce::Time::getMillisecondCounter() + kIgnoreChangesMs);
    for (int i = 0; i < kColumnCount; ++i) {
        if (! state.slots[i])
            continue;
        const auto old = state.graph->getNodeForId(*state.slots[i]);
        if (old == nullptr)
            continue;
        const auto patch    = encodeState(*old->getProcessor());
        const bool bypassed = old->isBypassed();

        removeSlotNode(state, i);
        instantiateSlot(row.slots[i], state, i);
        if (state.slots[i])
            if (const auto node = state.graph->getNodeForId(*state.slots[i])) {
                decodeState(*node->getProcessor(), patch);
                setSlotNodeBypassed(*node, bypassed);
            }
    }
    state.watcher->snapshot();
}

void RackGraph::removeSlotNode(RowState& state, int slotIndex) {
    auto& nodeID = state.slots[slotIndex];
    if (! nodeID)
        return;

    if (const auto node = state.graph->getNodeForId(*nodeID); node != nullptr) {
        node->getProcessor()->removeListener(state.watcher.get());
        state.watcher->unwatch(*node->getProcessor());
        if (onProcessorRemoving)
            onProcessorRemoving(*node->getProcessor());
    }

    // Le rendu en cours garde une référence sur le nœud : le plugin n'est détruit
    // qu'une fois la séquence suivante installée, jamais par le thread audio.
    state.graph->removeNode(*nodeID, UpdateKind::none);
    nodeID.reset();
}

void RackGraph::removeRowNodes(RowState& state) {
    for (int i = 0; i < kColumnCount; ++i) {
        removeSlotNode(state, i);
        releaseDownmix(state, i);
    }
    state.graph->removeNode(state.midiFilter, UpdateKind::none);
    state.graph->removeNode(state.mixerNode, UpdateKind::none);
    state.filter = nullptr;
    state.mixer  = nullptr;
}

// --- Édition incrémentale -----------------------------------------------------

SlotReport RackGraph::loadSlot(const Rack& rack, int rowIndex, int slotIndex) {
    if (! isValidRow(rowIndex) || rowIndex >= static_cast<int>(rack.rows.size()) || slotIndex < 0
        || slotIndex >= kColumnCount)
        return {};

    auto& state = rows[static_cast<size_t>(rowIndex)];
    removeSlotNode(state, slotIndex);
    auto report = instantiateSlot(rack.rows[static_cast<size_t>(rowIndex)].slots[slotIndex], state, slotIndex);
    rewire(rack);
    return report;
}

void RackGraph::swapSlots(const Rack& rack, int rowIndex, int a, int b) {
    if (! isValidRow(rowIndex) || a < 0 || a >= kColumnCount || b < 0 || b >= kColumnCount || a == b)
        return;
    auto& state = rows[static_cast<size_t>(rowIndex)];
    std::swap(state.slots[a], state.slots[b]);
    std::swap(state.slotReports[a], state.slotReports[b]);
    // Les downmix dépendent de la position : le recâblage les recrée au besoin.
    releaseDownmix(state, a);
    releaseDownmix(state, b);
    rewire(rack);
}

RowReport RackGraph::insertRow(const Rack& rack, int rowIndex) {
    RowReport report;
    if (rowIndex < 0 || rowIndex > static_cast<int>(rows.size()) || rowIndex >= static_cast<int>(rack.rows.size()))
        return report;

    auto state = createRow(rack.rows[static_cast<size_t>(rowIndex)], report);
    rows.insert(rows.begin() + rowIndex, std::move(state));
    rewire(rack);
    publishRows();
    report.warnings = rows[static_cast<size_t>(rowIndex)].warnings;
    return report;
}

void RackGraph::removeRow(const Rack& rack, int rowIndex) {
    if (! isValidRow(rowIndex))
        return;
    removeRowNodes(rows[static_cast<size_t>(rowIndex)]);
    // Retirée du rendu avant que son graphe (et ses plugins) ne soit détruit.
    auto removed = std::move(rows[static_cast<size_t>(rowIndex)]);
    rows.erase(rows.begin() + rowIndex);
    publishRows();
    rewire(rack);
}

void RackGraph::refresh(const Rack& rack) {
    for (size_t r = 0; r < rows.size() && r < rack.rows.size(); ++r)
        applyChainWidth(rack.rows[r], rows[r]);
    rewire(rack);
}

void RackGraph::setChannelCounts(const Rack& rack, int numInputChannels, int numOutputChannels) {
    buildConfig.numInputChannels  = numInputChannels;
    buildConfig.numOutputChannels = numOutputChannels;

    // Les nœuds d'E/S relisent le nombre de canaux du graphe de leur ligne.
    for (auto& state : rows) {
        state.graph->setPlayConfigDetails(numInputChannels, numOutputChannels, buildConfig.sampleRate,
                                          buildConfig.blockSize);
        for (const auto nodeID : {state.audioIn, state.audioOut, state.midiIn})
            if (const auto node = state.graph->getNodeForId(nodeID))
                if (auto* io = dynamic_cast<IO*>(node->getProcessor()))
                    io->setParentGraph(state.graph.get());
    }

    rewire(rack);
}

void RackGraph::setSlotBypassed(int rowIndex, int slotIndex, bool bypassed) {
    auto* node = const_cast<juce::AudioProcessorGraph::Node*>(slotNode(rowIndex, slotIndex));
    if (node == nullptr || node->isBypassed() == bypassed)
        return;
    setSlotNodeBypassed(*node, bypassed);
    rows[static_cast<size_t>(rowIndex)].watcher->modified.store(true);
}

bool RackGraph::isSlotBypassed(int rowIndex, int slotIndex) const {
    const auto* node = slotNode(rowIndex, slotIndex);
    return node != nullptr && node->isBypassed();
}

// --- Mix et routage -------------------------------------------------------------

void RackGraph::updateMix(const Rack& rack) {
    const bool anySolo = std::any_of(rows.begin(), rows.end(), [](const RowState& state) { return state.soloed; });
    for (size_t r = 0; r < rows.size() && r < rack.rows.size(); ++r) {
        auto* mixer = rows[r].mixer;
        if (mixer == nullptr)
            continue;
        const auto& mix     = mixFor(rack.rows[r], rehearsal);
        const bool  audible = ! rows[r].muted && (! anySolo || rows[r].soloed) && mix.volumeDb > kMinVolumeDb;
        mixer->setGain(audible ? juce::Decibels::decibelsToGain(static_cast<float>(mix.volumeDb)) : 0.0f);
        mixer->setPan(static_cast<float>(mix.pan));
    }
}

void RackGraph::setRehearsal(const Rack& rack, bool enabled) {
    if (rehearsal == enabled)
        return;
    rehearsal = enabled;
    rewire(rack);
}

void RackGraph::setRowMuted(const Rack& rack, int rowIndex, bool muted) {
    if (! isValidRow(rowIndex))
        return;
    rows[static_cast<size_t>(rowIndex)].muted = muted;
    updateMix(rack);
}

void RackGraph::setRowSoloed(const Rack& rack, int rowIndex, bool soloed) {
    if (! isValidRow(rowIndex))
        return;
    rows[static_cast<size_t>(rowIndex)].soloed = soloed;
    updateMix(rack);
}

bool RackGraph::isRowMuted(int rowIndex) const {
    return isValidRow(rowIndex) && rows[static_cast<size_t>(rowIndex)].muted;
}

bool RackGraph::isRowSoloed(int rowIndex) const {
    return isValidRow(rowIndex) && rows[static_cast<size_t>(rowIndex)].soloed;
}

// --- États --------------------------------------------------------------------

std::vector<SlotState> RackGraph::captureState(int rowIndex, RecallMode mode) const {
    std::vector<SlotState> captured;
    for (int i = 0; i < kColumnCount; ++i) {
        const auto* node = slotNode(rowIndex, i);
        if (node == nullptr)
            continue;

        SlotState slot;
        slot.index    = i;
        slot.bypassed = node->isBypassed();
        if (mode == RecallMode::Params)
            slot.params = captureParameters(*node->getProcessor());
        else
            slot.opaqueState = encodeState(*node->getProcessor());
        captured.push_back(std::move(slot));
    }
    return captured;
}

void RackGraph::recallState(int rowIndex, const State& recalled, bool fade) {
    if (! isValidRow(rowIndex))
        return;
    auto& state = rows[static_cast<size_t>(rowIndex)];

    if (fade && recalled.recall == RecallMode::Opaque && state.mixer != nullptr) {
        // Le dernier rappel demandé remplace un éventuel rappel encore en attente.
        state.pendingRecall = PendingRecall{recalled, juce::Time::getMillisecondCounter()};
        state.mixer->setFadeTarget(0.0f);
        return;
    }

    state.pendingRecall.reset();
    applyState(state, recalled);
}

bool RackGraph::poll(juce::uint32 nowMs) {
    bool applied = false;
    for (auto& state : rows) {
        if (! state.pendingRecall)
            continue;
        const bool faded    = state.mixer != nullptr && state.mixer->isSilent();
        const bool timedOut = nowMs - state.pendingRecall->startedMs >= kRecallTimeoutMs;
        if (! faded && ! timedOut)
            continue;

        const State recalled = std::move(state.pendingRecall->state);
        state.pendingRecall.reset();
        applyState(state, recalled);
        applied = true;
    }
    return applied;
}

// Un état opaque n'est rechargé que s'il change ce que le plugin contient.
// Surge XT, par exemple, charge un patch dans le thread audio quand il se croit
// actif : environ 95 ko, plusieurs millisecondes, donc une rafale de xruns en
// passant sur le seul morceau qui le joue (mesures du 2026-12-02). D'où :
// - un état identique au dernier chargé n'est pas rechargé, sauf si la ligne a
//   été modifiée à la main depuis (le plugin ne le contient plus) ;
// - un instrument suspendu (bypassé) ne charge rien : il ne joue pas, et son
//   chargement attendrait le premier bloc audio de sa reprise. Sauf au premier
//   rappel après son instanciation (ouverture du rack) : il n'a encore rendu
//   aucun bloc et charge tout de suite, hors du thread audio.
void RackGraph::applyState(RowState& state, const State& recalled) {
    if (recalled.recall == RecallMode::Opaque)
        state.watcher->ignoreUntilMs.store(juce::Time::getMillisecondCounter() + kIgnoreChangesMs);
    if (state.watcher->modified.load())
        for (auto& loaded : state.loadedState)
            loaded.reset();

    for (int i = 0; i < kColumnCount; ++i) {
        if (! state.slots[i])
            continue;
        const auto node = state.graph->getNodeForId(*state.slots[i]);
        if (node == nullptr)
            continue;

        const auto slot = std::find_if(recalled.slots.begin(), recalled.slots.end(),
                                       [i](const SlotState& s) { return s.index == i; });
        // Un slot absent de l'état est remis en service, réglages inchangés.
        if (slot == recalled.slots.end()) {
            setSlotNodeBypassed(*node, false);
            continue;
        }

        setSlotNodeBypassed(*node, slot->bypassed);
        auto* processor = node->getProcessor();
        if (recalled.recall == RecallMode::Opaque && slot->opaqueState) {
            auto&      loaded    = state.loadedState[static_cast<size_t>(i)];
            auto*      plugin    = dynamic_cast<juce::AudioPluginInstance*>(processor);
            const bool suspended = plugin != nullptr && plugin->isSuspended();
            const bool unchanged = loaded == slot->opaqueState;
            if (! unchanged && ! (suspended && state.recalled[static_cast<size_t>(i)])) {
                decodeState(*processor, *slot->opaqueState);
                loaded = slot->opaqueState;
            }
        }
        state.recalled[static_cast<size_t>(i)] = true;
        applyParameters(*processor, slot->params);
        if (! slot->params.empty())
            state.loadedState[static_cast<size_t>(i)].reset();  // le contenu a bougé
    }

    state.watcher->snapshot();
    state.watcher->modified.store(false);
    if (state.mixer != nullptr)
        state.mixer->setFadeTarget(1.0f);
}

void RackGraph::panic() {
    for (auto& state : rows)
        if (state.filter != nullptr)
            state.filter->requestPanic();
}

bool RackGraph::hasPendingRecall() const {
    return std::any_of(rows.begin(), rows.end(), [](const RowState& state) { return state.pendingRecall.has_value(); });
}

bool RackGraph::isStateModified(int rowIndex) const {
    return isValidRow(rowIndex) && rows[static_cast<size_t>(rowIndex)].watcher->modified.load();
}

void RackGraph::clearStateModified(int rowIndex) {
    if (! isValidRow(rowIndex))
        return;
    auto& watcher = *rows[static_cast<size_t>(rowIndex)].watcher;
    watcher.snapshot();
    watcher.modified.store(false);
}

// --- Accès --------------------------------------------------------------------

juce::AudioProcessor* RackGraph::slotProcessor(int rowIndex, int slotIndex) const {
    const auto* node = slotNode(rowIndex, slotIndex);
    return node != nullptr ? node->getProcessor() : nullptr;
}

SlotReport RackGraph::slotReport(int rowIndex, int slotIndex) const {
    if (! isValidRow(rowIndex) || slotIndex < 0 || slotIndex >= kColumnCount)
        return {};
    return rows[static_cast<size_t>(rowIndex)].slotReports[static_cast<size_t>(slotIndex)];
}

const std::vector<std::string>& RackGraph::rowWarnings(int rowIndex) const {
    static const std::vector<std::string> none;
    return isValidRow(rowIndex) ? rows[static_cast<size_t>(rowIndex)].warnings : none;
}

uint32_t RackGraph::midiActivity(int rowIndex) const {
    if (! isValidRow(rowIndex))
        return 0;
    const auto* filter = rows[static_cast<size_t>(rowIndex)].filter;
    return filter != nullptr ? filter->activityCount() : 0;
}

RowLevel RackGraph::takeRowLevel(int rowIndex) {
    if (! isValidRow(rowIndex))
        return {};
    auto* mixer = rows[static_cast<size_t>(rowIndex)].mixer;
    if (mixer == nullptr)
        return {};
    return {mixer->levelMeter().momentaryLufs(), mixer->levelMeter().takePeak()};
}

// --- Câblage ------------------------------------------------------------------

void RackGraph::rewire(const Rack& rack) {
    // Le modèle et le graphe doivent décrire les mêmes lignes.
    jassert(rows.size() == rack.rows.size());

    for (auto& state : rows) {
        for (const auto& connection : state.connections)
            state.graph->removeConnection(connection, UpdateKind::none);
        state.connections.clear();
    }

    for (size_t r = 0; r < rows.size() && r < rack.rows.size(); ++r)
        wireRow(rack, rack.rows[r], rows[r]);
    updateMix(rack);

    // Un rebuild par ligne : le thread audio passe de l'ancien câblage au nouveau d'un bloc.
    for (auto& state : rows)
        state.graph->rebuild();
}

void RackGraph::wireRow(const Rack& rack, const Row& row, RowState& state) {
    state.warnings.clear();

    // MIDI : le canal adresse la ligne.
    if (state.filter != nullptr) {
        state.filter->setChannel(row.midiChannel);
        state.filter->setRelayProgramChange(row.relayProgramChange);
    }
    if (row.midiChannel < 1 || row.midiChannel > 16)
        state.warnings.push_back("Canal MIDI invalide (" + std::to_string(row.midiChannel)
                                 + ") : aucun message de canal ne sera reçu");
    connectMidi(state, state.midiIn, state.midiFilter);

    // Audio : point de départ de la chaîne. Le signal est une somme de sources :
    // un instrument (plugin sans entrée audio) ne peut pas consommer ce qui le
    // précède, il s'y ajoute. Deux synthés d'une même ligne jouent donc ensemble,
    // et le bypass de l'un laisse passer l'autre.
    std::vector<AudioTap> signal;
    if (row.input.type == InputType::Audio) {
        const int first     = std::max(row.input.channel, 1) - 1;
        const int wanted    = std::clamp(row.input.channels, 1, 2);
        const int available = std::clamp(buildConfig.numInputChannels - first, 0, wanted);
        if (available < wanted)
            state.warnings.push_back(describeChannels("Entrée", first + 1, wanted) + " indisponible : la carte offre "
                                     + std::to_string(buildConfig.numInputChannels) + " entrée(s)");
        if (available > 0)
            signal.push_back({state.audioIn, first, available});
    }

    for (int i = 0; i < kColumnCount; ++i) {
        const auto& nodeID = state.slots[i];
        const auto  node   = nodeID ? state.graph->getNodeForId(*nodeID) : nullptr;
        if (node == nullptr) {
            releaseDownmix(state, i);
            continue;
        }

        auto*     processor  = node->getProcessor();
        const int numInputs  = processor->getMainBusNumInputChannels();
        const int numOutputs = processor->getMainBusNumOutputChannels();

        if (processor->acceptsMidi())
            connectMidi(state, state.midiFilter, *nodeID);
        feedSlot(state, i, signal, {*nodeID, 0, numInputs});

        // Un plugin sans sortie audio (analyseur, MIDI pur) laisse le signal
        // continuer vers le slot suivant.
        if (numOutputs == 0)
            continue;

        const AudioTap output{*nodeID, 0, numOutputs};
        if (numInputs == 0)
            signal.push_back(output);
        else
            signal = {output};
    }

    // Fin de chaîne : le mixeur de la ligne, toujours rendu (le vu-mètre retombe
    // même sans signal), puis la sortie physique du mode en cours.
    for (const auto& source : signal)
        connectAudio(state, source, {state.mixerNode, 0, RowMixer::kNumChannels});

    const auto& output    = rehearsal ? rack.rehearsal.output : row.output;
    const int   first     = std::max(output.channel, 1) - 1;
    const int   wanted    = std::clamp(output.channels, 1, 2);
    const int   available = std::clamp(buildConfig.numOutputChannels - first, 0, wanted);
    if (available < wanted)
        state.warnings.push_back(describeChannels("Sortie", first + 1, wanted) + " indisponible : la carte offre "
                                 + std::to_string(buildConfig.numOutputChannels) + " sortie(s)");

    if (state.mixer != nullptr) {
        state.mixer->setWidth(state.width);
        state.mixer->setPairOutput(available == 2);
    }
    connectAudio(state, {state.mixerNode, 0, available}, {state.audioOut, first, available});
}

// Branche le signal sur l'entrée d'un slot. Un plugin mono qui reçoit du stéréo
// passe par un Downmix (moyenne des deux canaux) : les canaux d'une même source
// ne sont jamais additionnés, le volume est conservé.
void RackGraph::feedSlot(RowState& state, int slotIndex, const std::vector<AudioTap>& signal, const AudioTap& input) {
    const bool needsDownmix = input.count == 1 && std::any_of(signal.begin(), signal.end(), [](const AudioTap& source) {
                                  return source.count > 1;
                              });
    if (! needsDownmix) {
        releaseDownmix(state, slotIndex);
        for (const auto& source : signal)
            connectAudio(state, source, input);
        return;
    }

    auto& downmix = state.downmix[static_cast<size_t>(slotIndex)];
    if (! downmix)
        if (const auto node = state.graph->addNode(std::make_unique<Downmix>(), std::nullopt, UpdateKind::none))
            downmix = node->nodeID;
    if (! downmix)
        return;

    for (const auto& source : signal)
        connectAudio(state, source, {*downmix, 0, 2});
    connectAudio(state, {*downmix, 0, 1}, input);
}

void RackGraph::releaseDownmix(RowState& state, int slotIndex) {
    auto& downmix = state.downmix[static_cast<size_t>(slotIndex)];
    if (! downmix)
        return;
    state.graph->removeNode(*downmix, UpdateKind::none);
    downmix.reset();
}

// Relie deux plages en adaptant le nombre de canaux : le canal i de la plus
// large reçoit/fournit le dernier canal de la plus étroite. Sert à copier le
// mono vers le stéréo ; le passage stéréo→mono passe par un Downmix ou par le
// mixeur de ligne, qui font la moyenne. Plusieurs sources arrivant sur un même
// canal y sont additionnées (deux synthés d'une ligne, par exemple).
void RackGraph::connectAudio(RowState& state, const AudioTap& source, const AudioTap& destination) {
    if (source.count <= 0 || destination.count <= 0)
        return;
    const int span = std::max(source.count, destination.count);
    for (int i = 0; i < span; ++i) {
        const Connection connection{{source.node, source.first + std::min(i, source.count - 1)},
                                    {destination.node, destination.first + std::min(i, destination.count - 1)}};
        if (state.graph->addConnection(connection, UpdateKind::none))
            state.connections.push_back(connection);
    }
}

void RackGraph::connectMidi(RowState& state, NodeID source, NodeID destination) {
    const Connection connection{{source, Graph::midiChannelIndex}, {destination, Graph::midiChannelIndex}};
    if (state.graph->addConnection(connection, UpdateKind::none))
        state.connections.push_back(connection);
}

} // namespace up::engine
