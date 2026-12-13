#include "app/RackDocument.h"

#include <algorithm>

#include "app/Theme.h"
#include "model/RackEditing.h"
#include "persistence/Bundle.h"
#include "persistence/RackSerializer.h"

namespace up::app {

RackDocument::RackDocument(engine::Engine& engineToUse) : engine(engineToUse) {
    // Un rappel « patch complet » s'applique après son fondu : la grille doit
    // alors relire les bypass.
    engine.setDeferredRecallHandler([this] { sendChangeMessage(); });
}

RackDocument::~RackDocument() {
    engine.setDeferredRecallHandler(nullptr);
}

bool RackDocument::isValidRow(int rowIndex) const {
    return rowIndex >= 0 && rowIndex < static_cast<int>(current.rows.size())
           && rowIndex < static_cast<int>(reports.size());
}

const engine::RowReport& RackDocument::report(int rowIndex) const {
    static const engine::RowReport none;
    return isValidRow(rowIndex) ? reports[static_cast<size_t>(rowIndex)] : none;
}

bool RackDocument::isDirty() const {
    if (dirty)
        return true;
    for (int rowIndex = 0; rowIndex < static_cast<int>(current.rows.size()); ++rowIndex)
        if (engine.isStateModified(rowIndex))
            return true;
    return false;
}

juce::String RackDocument::displayName() const {
    if (path != juce::File())
        return path.getFileName();
    return current.name.empty() ? ui("Nouveau rack") : ui(current.name);
}

// --- Fichier ------------------------------------------------------------------

void RackDocument::newRack() {
    Rack rack;
    up::addRow(rack, InputType::Midi);
    replaceRack(std::move(rack), {});
}

bool RackDocument::open(const juce::File& file, std::string& error) {
    Rack rack;
    if (! loadRackFromFile(file.getFullPathName().toStdString(), rack, error))
        return false;
    replaceRack(std::move(rack), file);
    return true;
}

bool RackDocument::saveAs(const juce::File& file, std::string& error) {
    // Les plugins écrivent leurs références relatives au bundle de destination.
    exportBundleRoot(findBundleRoot(file.getFullPathName().toStdString()));
    captureActiveStates();
    if (! saveRackToFile(current, file.getFullPathName().toStdString(), error))
        return false;
    path  = file;
    dirty = false;
    sendChangeMessage();
    return true;
}

void RackDocument::replaceRack(Rack rack, const juce::File& file) {
    current = std::move(rack);
    path    = file;
    // Avant l'instanciation : les plugins restaurés résolvent leurs fichiers dans le bundle.
    exportBundleRoot(file == juce::File() ? std::filesystem::path{}
                                          : findBundleRoot(file.getFullPathName().toStdString()));
    reports = engine.loadRack(current).rows;

    // Ce que l'on entend à l'ouverture, c'est l'état actif de chaque ligne.
    engine.recallActiveStates(current);
    for (int rowIndex = 0; rowIndex < static_cast<int>(current.rows.size()); ++rowIndex)
        engine.clearStateModified(rowIndex);

    dirty = false;
    sendChangeMessage();
}

// --- Édition ------------------------------------------------------------------

void RackDocument::syncReports() {
    // Un recâblage peut changer les avertissements des autres lignes, et une
    // largeur de sortie changée réinstancie les plugins de la ligne.
    for (size_t r = 0; r < reports.size(); ++r) {
        const int rowIndex  = static_cast<int>(r);
        reports[r].warnings = engine.rowWarnings(rowIndex);
        for (int slot = 0; slot < kColumnCount; ++slot)
            reports[r].slots[slot] = engine.slotReport(rowIndex, slot);
    }
}

void RackDocument::changed() {
    dirty = true;
    syncReports();
    sendChangeMessage();
}

void RackDocument::loadPlugin(int rowIndex, int slotIndex, const juce::PluginDescription& description) {
    if (! isValidRow(rowIndex))
        return;
    const auto ref = engine::refFromDescription(description);
    if (! ref || ! setSlotPlugin(current.rows[static_cast<size_t>(rowIndex)], slotIndex, *ref))
        return;

    reports[static_cast<size_t>(rowIndex)].slots[slotIndex] = engine.loadSlot(current, rowIndex, slotIndex);
    changed();
}

void RackDocument::clearSlot(int rowIndex, int slotIndex) {
    if (! isValidRow(rowIndex) || ! setSlotPlugin(current.rows[static_cast<size_t>(rowIndex)], slotIndex, std::nullopt))
        return;

    reports[static_cast<size_t>(rowIndex)].slots[slotIndex] = engine.loadSlot(current, rowIndex, slotIndex);
    changed();
}

void RackDocument::moveSlot(int rowIndex, int slotIndex, int direction) {
    const int target = slotIndex + direction;
    if (! isValidRow(rowIndex) || target == slotIndex
        || ! up::swapSlots(current.rows[static_cast<size_t>(rowIndex)], slotIndex, target))
        return;
    engine.swapSlots(current, rowIndex, slotIndex, target);
    changed(); // Relit aussi les bilans des deux slots
}

void RackDocument::setSlotBypassed(int rowIndex, int slotIndex, bool bypassed) {
    if (! isValidRow(rowIndex))
        return;
    // Le bypass fait partie des réglages mémorisés par les états : la ligne devient « modifiée ».
    engine.setSlotBypassed(rowIndex, slotIndex, bypassed);
    sendChangeMessage();
}

bool RackDocument::isSlotBypassed(int rowIndex, int slotIndex) const {
    return engine.isSlotBypassed(rowIndex, slotIndex);
}

bool RackDocument::canAddRow() const { return up::canAddRow(current); }

void RackDocument::refreshRouting() {
    syncReports();
    sendChangeMessage();
}

void RackDocument::addRow(InputType type) {
    if (up::addRow(current, type) == nullptr)
        return;
    const int rowIndex = static_cast<int>(current.rows.size()) - 1;
    reports.push_back(engine.insertRow(current, rowIndex));
    changed();
}

void RackDocument::removeRow(int rowIndex) {
    if (! isValidRow(rowIndex))
        return;
    up::removeRow(current, rowIndex);
    reports.erase(reports.begin() + rowIndex);
    engine.removeRow(current, rowIndex);
    changed();
}

void RackDocument::renameRow(int rowIndex, const std::string& name) {
    if (! isValidRow(rowIndex) || current.rows[static_cast<size_t>(rowIndex)].name == name)
        return;
    current.rows[static_cast<size_t>(rowIndex)].name = name;
    reports[static_cast<size_t>(rowIndex)].name      = name;
    changed();
}

void RackDocument::setMidiChannel(int rowIndex, int channel) {
    if (! isValidRow(rowIndex))
        return;
    current.rows[static_cast<size_t>(rowIndex)].midiChannel = std::clamp(channel, 1, 16);
    engine.refreshRows(current);
    changed();
}

void RackDocument::setRelayProgramChange(int rowIndex, bool relay) {
    if (! isValidRow(rowIndex))
        return;
    current.rows[static_cast<size_t>(rowIndex)].relayProgramChange = relay;
    engine.refreshRows(current);
    changed();
}

void RackDocument::setInput(int rowIndex, InputType type, int channels, int channel) {
    if (! isValidRow(rowIndex))
        return;
    auto& input    = current.rows[static_cast<size_t>(rowIndex)].input;
    input.type     = type;
    input.channels = std::clamp(channels, 1, 2);
    input.channel  = std::max(channel, 1);
    engine.refreshRows(current);
    changed();
}

void RackDocument::setOutput(int rowIndex, int channel, int channels) {
    if (! isValidRow(rowIndex))
        return;
    current.rows[static_cast<size_t>(rowIndex)].output = {std::max(channel, 1), std::clamp(channels, 1, 2)};
    engine.refreshRows(current);
    changed();
}

// --- Mix et répétition ------------------------------------------------------------

void RackDocument::setMix(int rowIndex, double volumeDb, double pan) {
    if (! isValidRow(rowIndex))
        return;
    auto&     mix = mixFor(current.rows[static_cast<size_t>(rowIndex)], engine.isRehearsal());
    const Mix wanted{std::clamp(volumeDb, kMinVolumeDb, kMaxVolumeDb), std::clamp(pan, -1.0, 1.0)};
    if (mix == wanted)
        return;
    mix   = wanted;
    dirty = true;
    engine.updateMix(current);
}

bool RackDocument::isRehearsal() const { return engine.isRehearsal(); }

void RackDocument::setRehearsal(bool enabled) {
    if (engine.isRehearsal() == enabled)
        return;
    engine.setRehearsal(current, enabled);
    syncReports(); // Les avertissements de sortie dépendent du mode
    sendChangeMessage();
}

void RackDocument::setRehearsalOutput(int channel, int channels) {
    current.rehearsal.output = {std::max(channel, 1), std::clamp(channels, 1, 2)};
    engine.refreshRows(current);
    changed();
}

bool RackDocument::isRowMuted(int rowIndex) const { return engine.isRowMuted(rowIndex); }
bool RackDocument::isRowSoloed(int rowIndex) const { return engine.isRowSoloed(rowIndex); }

void RackDocument::setRowMuted(int rowIndex, bool muted) {
    if (! isValidRow(rowIndex))
        return;
    engine.setRowMuted(current, rowIndex, muted);
    sendChangeMessage();
}

void RackDocument::setRowSoloed(int rowIndex, bool soloed) {
    if (! isValidRow(rowIndex))
        return;
    engine.setRowSoloed(current, rowIndex, soloed);
    sendChangeMessage();
}

// --- États ----------------------------------------------------------------------

bool RackDocument::isStateModified(int rowIndex) const { return engine.isStateModified(rowIndex); }

void RackDocument::captureInto(int rowIndex, State& state) {
    mergeCapturedSlots(state, engine.captureState(rowIndex, state.recall));
    engine.clearStateModified(rowIndex);
}

void RackDocument::captureActiveStates() {
    for (size_t r = 0; r < current.rows.size(); ++r) {
        const int rowIndex = static_cast<int>(r);
        auto&     row      = current.rows[r];

        if (auto* active = up::findState(row, row.activeState)) {
            if (engine.isStateModified(rowIndex)) {
                captureInto(rowIndex, *active);
                dirty = true;
            }
            continue;
        }

        const auto& slots     = report(rowIndex).slots;
        const bool  hasPlugin = std::any_of(slots.begin(), slots.end(), [](const engine::SlotReport& slot) {
            return slot.status == engine::SlotStatus::Loaded;
        });
        if (! hasPlugin)
            continue;

        // Patch complet : c'est le seul mode qui restitue tout (wavetables, samples…).
        auto& state = up::addState(row, "", RecallMode::Opaque);
        captureInto(rowIndex, state);
        row.activeState = state.id;
        dirty           = true;
    }
}

void RackDocument::selectState(int rowIndex, const std::string& stateId) {
    if (! isValidRow(rowIndex))
        return;
    auto&       row   = current.rows[static_cast<size_t>(rowIndex)];
    const auto* state = up::findState(row, stateId);
    if (state == nullptr)
        return;

    engine.recallState(rowIndex, *state);
    row.activeState = state->id;
    sendChangeMessage(); // Performance, pas édition : le fichier n'est pas marqué modifié.
}

void RackDocument::addStateFromCurrent(int rowIndex) {
    if (! isValidRow(rowIndex))
        return;
    auto& row = current.rows[static_cast<size_t>(rowIndex)];

    // Le nouvel état reprend le mode de l'état actif ; à défaut, patch complet.
    const auto* active = up::findState(row, row.activeState);
    const auto  mode   = active != nullptr ? active->recall : RecallMode::Opaque;

    auto& state = up::addState(row, "", mode);
    captureInto(rowIndex, state);
    row.activeState = state.id;
    changed();
}

void RackDocument::updateState(int rowIndex, const std::string& stateId) {
    if (! isValidRow(rowIndex))
        return;
    auto& row   = current.rows[static_cast<size_t>(rowIndex)];
    auto* state = up::findState(row, stateId);
    if (state == nullptr)
        return;

    captureInto(rowIndex, *state);
    row.activeState = state->id;
    changed();
}

void RackDocument::renameState(int rowIndex, const std::string& stateId, const std::string& name) {
    if (! isValidRow(rowIndex) || name.empty())
        return;
    auto* state = up::findState(current.rows[static_cast<size_t>(rowIndex)], stateId);
    if (state == nullptr || state->name == name)
        return;
    state->name = name;
    changed();
}

void RackDocument::setStateRecallMode(int rowIndex, const std::string& stateId, RecallMode mode) {
    if (! isValidRow(rowIndex))
        return;
    auto& row   = current.rows[static_cast<size_t>(rowIndex)];
    auto* state = up::findState(row, stateId);
    // Les données d'un mode ne se convertissent pas dans l'autre : il faut
    // remémoriser depuis les plugins, donc depuis l'état actif.
    if (state == nullptr || state->recall == mode || row.activeState != stateId)
        return;

    state->recall = mode;
    state->slots.clear();
    captureInto(rowIndex, *state);
    changed();
}

void RackDocument::removeState(int rowIndex, const std::string& stateId) {
    if (! isValidRow(rowIndex) || ! up::removeState(current.rows[static_cast<size_t>(rowIndex)], stateId))
        return;
    changed();
}

} // namespace up::app
