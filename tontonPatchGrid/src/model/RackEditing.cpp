#include "model/RackEditing.h"

#include <algorithm>
#include <utility>

namespace up {

namespace {

bool hasRowId(const Rack& rack, const std::string& id) {
    return std::any_of(rack.rows.begin(), rack.rows.end(), [&](const Row& row) { return row.id == id; });
}

bool isChannelUsed(const Rack& rack, int channel) {
    return std::any_of(rack.rows.begin(), rack.rows.end(), [&](const Row& row) { return row.midiChannel == channel; });
}

bool covers(int first, int count, int channel) { return channel >= first && channel < first + count; }

// Première sortie physique qu'aucune ligne n'utilise.
int firstFreeOutput(const Rack& rack) {
    for (int channel = 1;; ++channel)
        if (std::none_of(rack.rows.begin(), rack.rows.end(), [&](const Row& row) {
                return covers(row.output.channel, row.output.channels, channel);
            }))
            return channel;
}

// Première entrée physique qu'aucune ligne audio n'utilise.
int firstFreeInput(const Rack& rack) {
    for (int channel = 1;; ++channel)
        if (std::none_of(rack.rows.begin(), rack.rows.end(), [&](const Row& row) {
                return row.input.type == InputType::Audio && covers(row.input.channel, row.input.channels, channel);
            }))
            return channel;
}

} // namespace

// --- Lignes et slots -------------------------------------------------------------

bool canAddRow(const Rack& rack) { return static_cast<int>(rack.rows.size()) < kMaxRows; }

Row* addRow(Rack& rack, InputType type) {
    if (! canAddRow(rack))
        return nullptr;
    Row row;

    int n = 1;
    while (hasRowId(rack, "row-" + std::to_string(n)))
        ++n;
    row.id   = "row-" + std::to_string(n);
    row.name = "Ligne " + std::to_string(rack.rows.size() + 1);

    row.input.type     = type;
    row.input.channels = 1;
    row.input.channel  = type == InputType::Audio ? firstFreeInput(rack) : 1;
    row.output         = {firstFreeOutput(rack), 1};

    row.midiChannel = 1;
    for (int channel = 1; channel <= 16; ++channel) {
        if (! isChannelUsed(rack, channel)) {
            row.midiChannel = channel;
            break;
        }
    }

    rack.rows.push_back(std::move(row));
    return &rack.rows.back();
}

bool removeRow(Rack& rack, int index) {
    if (index < 0 || index >= static_cast<int>(rack.rows.size()))
        return false;
    rack.rows.erase(rack.rows.begin() + index);
    return true;
}

bool setSlotPlugin(Row& row, int slot, std::optional<PluginRef> plugin) {
    if (slot < 0 || slot >= kColumnCount)
        return false;
    if (row.slots[slot].plugin == plugin)
        return true;

    row.slots[slot].plugin = std::move(plugin);
    for (auto& state : row.states)
        std::erase_if(state.slots, [slot](const SlotState& s) { return s.index == slot; });
    return true;
}

bool swapSlots(Row& row, int a, int b) {
    if (a < 0 || a >= kColumnCount || b < 0 || b >= kColumnCount)
        return false;
    if (a == b)
        return true;

    std::swap(row.slots[a].plugin, row.slots[b].plugin);
    for (auto& state : row.states) {
        for (auto& slot : state.slots)
            slot.index = slot.index == a ? b : slot.index == b ? a : slot.index;
        std::sort(state.slots.begin(), state.slots.end(),
                  [](const SlotState& x, const SlotState& y) { return x.index < y.index; });
    }
    return true;
}

// --- États -----------------------------------------------------------------------

State& addState(Row& row, const std::string& name, RecallMode recall) {
    State state;

    int n = 1;
    while (findState(row, "state-" + std::to_string(n)) != nullptr)
        ++n;
    state.id     = "state-" + std::to_string(n);
    state.name   = name.empty() ? "État " + std::to_string(row.states.size() + 1) : name;
    state.recall = recall;

    row.states.push_back(std::move(state));
    return row.states.back();
}

bool removeState(Row& row, const std::string& id) {
    const auto it = std::find_if(row.states.begin(), row.states.end(), [&](const State& s) { return s.id == id; });
    if (it == row.states.end())
        return false;
    row.states.erase(it);
    if (row.activeState == id)
        row.activeState.clear();
    return true;
}

State* findState(Row& row, const std::string& id) {
    const auto it = std::find_if(row.states.begin(), row.states.end(), [&](const State& s) { return s.id == id; });
    return it == row.states.end() ? nullptr : &*it;
}

const State* findState(const Row& row, const std::string& id) {
    const auto it = std::find_if(row.states.begin(), row.states.end(), [&](const State& s) { return s.id == id; });
    return it == row.states.end() ? nullptr : &*it;
}

void mergeCapturedSlots(State& state, std::vector<SlotState> captured) {
    std::erase_if(state.slots, [&](const SlotState& kept) {
        return std::any_of(captured.begin(), captured.end(), [&](const SlotState& s) { return s.index == kept.index; });
    });
    for (auto& slot : captured)
        state.slots.push_back(std::move(slot));
    std::sort(state.slots.begin(), state.slots.end(),
              [](const SlotState& a, const SlotState& b) { return a.index < b.index; });
}

} // namespace up
