#include "control/RemoteControl.h"

namespace up {

std::string foldName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c + ('a' - 'A'));
        } else if (c == 0xC3 && i + 1 < name.size()) {
            // U+00C0–U+00DE (À…Þ, sauf ×) → U+00E0–U+00FE : même octet de tête,
            // second octet + 0x20.
            auto next = static_cast<unsigned char>(name[i + 1]);
            if (next >= 0x80 && next <= 0x9E && next != 0x97)
                next = static_cast<unsigned char>(next + 0x20);
            out += static_cast<char>(c);
            out += static_cast<char>(next);
            ++i;
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

namespace {

const std::string* stringArg(const OscMessage& message, size_t index) {
    return index < message.args.size() ? std::get_if<std::string>(&message.args[index]) : nullptr;
}

} // namespace

void RemoteControl::resolve(const Rack& rack, const std::string& slot, const std::string& value,
                            std::vector<RemoteRecall>& out, std::vector<std::string>* log) {
    const auto unknown = [&](const std::string& what) {
        if (log != nullptr && reported.insert(foldName(what)).second)
            log->push_back(what);
    };
    for (size_t r = 0; r < rack.rows.size(); ++r) {
        const auto& row = rack.rows[r];
        if (! sameName(row.name, slot))
            continue;
        for (const auto& state : row.states) {
            if (! sameName(state.name, value))
                continue;
            if (row.activeState != state.id)
                out.push_back({static_cast<int>(r), state.id});
            return;
        }
        unknown("TLM : état inconnu « " + value + " » pour " + row.name);
        return;
    }
    unknown("TLM : ligne inconnue « " + slot + " »");
}

std::vector<RemoteRecall> RemoteControl::receive(const Rack& rack, const OscMessage& message,
                                                 std::vector<std::string>& log, Clock::time_point now) {
    std::vector<RemoteRecall> out;
    if (message.address == "/tonton/set") {
        const auto* slot  = stringArg(message, 0);
        const auto* value = stringArg(message, 1);
        if (slot == nullptr || value == nullptr)
            return out;
        last               = now;
        auto&      known   = requests[foldName(*slot)];
        const bool changed = known.slot.empty() || ! sameName(known.value, *value);
        known              = {*slot, *value};
        if (changed && ! manual)
            resolve(rack, *slot, *value, out, &log);
    } else if (message.address == "/tonton/prepare" || message.address == "/tonton/time") {
        last = now;
    }
    return out;
}

std::vector<RemoteRecall> RemoteControl::setManual(const Rack& rack, bool enabled) {
    const bool leaving = manual && ! enabled;
    manual             = enabled;
    std::vector<RemoteRecall> out;
    if (leaving)
        for (const auto& [key, request] : requests)
            resolve(rack, request.slot, request.value, out, nullptr);
    return out;
}

void RemoteControl::rackChanged() {
    requests.clear();
    reported.clear();
}

} // namespace up
