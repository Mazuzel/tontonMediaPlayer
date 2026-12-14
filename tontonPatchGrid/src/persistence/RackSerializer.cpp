#include "persistence/RackSerializer.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <nlohmann/json.hpp>

// Toute la logique de conversion vit dans cette seule unité de traduction.
// Les fonctions to_json/from_json sont placées dans le namespace `up` pour être
// trouvées par ADL lors des appels nlohmann (json(rack) / j.get<Rack>()).
// Elles sont déclarées des types les plus imbriqués vers les plus englobants.

using nlohmann::json;

namespace up {

// --- PluginRef ---------------------------------------------------------------
void to_json(json& j, const PluginRef& p) {
    j = json{{"format", toString(p.format)},
             {"name", p.name},
             {"uid", p.uid},
             {"identifier", p.identifier}};
}
void from_json(const json& j, PluginRef& p) {
    const auto fmt = pluginFormatFromString(j.at("format").get<std::string>());
    if (! fmt)
        throw std::runtime_error("Format de plugin inconnu : " + j.at("format").get<std::string>());
    p.format     = *fmt;
    p.name       = j.value("name", "");
    p.uid        = j.value("uid", "");
    p.identifier = j.value("identifier", "");
}

// --- ParamValue --------------------------------------------------------------
void to_json(json& j, const ParamValue& p) {
    j = json{{"index", p.index}, {"name", p.name}, {"value", p.value}};
}
void from_json(const json& j, ParamValue& p) {
    p.index = j.value("index", 0);
    p.name  = j.value("name", "");
    p.value = j.value("value", 0.0);
}

// --- SlotState ---------------------------------------------------------------
void to_json(json& j, const SlotState& s) {
    j = json{{"index", s.index}, {"bypassed", s.bypassed}, {"params", s.params}};
    j["opaqueState"] = s.opaqueState.has_value() ? json(*s.opaqueState) : json(nullptr);
}
void from_json(const json& j, SlotState& s) {
    s.index    = j.value("index", 0);
    s.bypassed = j.value("bypassed", false);
    s.params   = j.contains("params") ? j.at("params").get<std::vector<ParamValue>>()
                                       : std::vector<ParamValue>{};
    if (j.contains("opaqueState") && ! j.at("opaqueState").is_null())
        s.opaqueState = j.at("opaqueState").get<std::string>();
    else
        s.opaqueState = std::nullopt;
}

// --- State -------------------------------------------------------------------
void to_json(json& j, const State& s) {
    j = json{{"id", s.id},
             {"name", s.name},
             {"recall", toString(s.recall)},
             {"slots", s.slots}};
}
void from_json(const json& j, State& s) {
    s.id      = j.value("id", "");
    s.name    = j.value("name", "");
    const auto r = recallModeFromString(j.value("recall", "params"));
    s.recall     = r ? *r : RecallMode::Params;
    s.slots      = j.contains("slots") ? j.at("slots").get<std::vector<SlotState>>()
                                        : std::vector<SlotState>{};
}

// --- Slot --------------------------------------------------------------------
void to_json(json& j, const Slot& s) {
    j = json{{"index", s.index}};
    j["plugin"] = s.plugin.has_value() ? json(*s.plugin) : json(nullptr);
}
void from_json(const json& j, Slot& s) {
    s.index = j.value("index", 0);
    if (j.contains("plugin") && ! j.at("plugin").is_null())
        s.plugin = j.at("plugin").get<PluginRef>();
    else
        s.plugin = std::nullopt;
}

// --- Input -------------------------------------------------------------------
void to_json(json& j, const Input& i) {
    j = json{{"type", toString(i.type)}, {"channels", i.channels}, {"channel", i.channel}};
}
void from_json(const json& j, Input& i) {
    const auto t = inputTypeFromString(j.value("type", "midi"));
    i.type       = t ? *t : InputType::Midi;
    i.channels   = std::clamp(j.value("channels", 1), 1, 2);
    i.channel    = std::max(j.value("channel", 1), 1);
}

// --- Output ------------------------------------------------------------------
void to_json(json& j, const Output& o) { j = json{{"channel", o.channel}, {"channels", o.channels}}; }
void from_json(const json& j, Output& o) {
    // Ancien format : {"target": "main"}, la paire 1/2 (valeurs par défaut).
    o.channel  = std::max(j.value("channel", 1), 1);
    o.channels = std::clamp(j.value("channels", 2), 1, 2);
}

// --- Mix ---------------------------------------------------------------------
void to_json(json& j, const Mix& m) { j = json{{"volumeDb", m.volumeDb}, {"pan", m.pan}}; }
void from_json(const json& j, Mix& m) {
    m.volumeDb = std::clamp(j.value("volumeDb", 0.0), kMinVolumeDb, kMaxVolumeDb);
    m.pan      = std::clamp(j.value("pan", 0.0), -1.0, 1.0);
}

// --- Row ---------------------------------------------------------------------
void to_json(json& j, const Row& r) {
    j = json{{"id", r.id},
             {"name", r.name},
             {"input", r.input},
             {"midiChannel", r.midiChannel},
             {"relayProgramChange", r.relayProgramChange},
             {"slots", json::array()},
             {"states", r.states},
             {"activeState", r.activeState},
             {"output", r.output},
             {"mix", {{"live", r.liveMix}, {"rehearsal", r.rehearsalMix}}}};
    for (const auto& slot : r.slots)
        j["slots"].push_back(slot);
}
void from_json(const json& j, Row& r) {
    r.id                 = j.value("id", "");
    r.name               = j.value("name", "");
    if (j.contains("input"))
        r.input = j.at("input").get<Input>();
    r.midiChannel        = j.value("midiChannel", 1);
    r.relayProgramChange = j.value("relayProgramChange", false);

    // Les 5 slots sont figés : on part d'une chaîne vide indexée, puis on place
    // les slots présents dans le JSON selon leur index (tolérant aux trous).
    for (int i = 0; i < kColumnCount; ++i) {
        r.slots[i]       = Slot{};
        r.slots[i].index = i;
    }
    if (j.contains("slots")) {
        for (const auto& item : j.at("slots")) {
            const Slot s = item.get<Slot>();
            if (s.index >= 0 && s.index < kColumnCount)
                r.slots[s.index] = s;
        }
    }

    r.states      = j.contains("states") ? j.at("states").get<std::vector<State>>()
                                          : std::vector<State>{};
    r.activeState = j.value("activeState", "");
    if (j.contains("output"))
        r.output = j.at("output").get<Output>();
    if (j.contains("mix")) {
        const auto& mix = j.at("mix");
        r.liveMix       = mix.value("live", Mix{});
        r.rehearsalMix  = mix.value("rehearsal", Mix{});
    }
}

// --- Rehearsal ---------------------------------------------------------------
void to_json(json& j, const Rehearsal& r) { j = json{{"output", r.output}}; }
void from_json(const json& j, Rehearsal& r) { r.output = j.value("output", Rehearsal{}.output); }

// --- Rack --------------------------------------------------------------------
void to_json(json& j, const Rack& r) {
    j = json{{"format", r.format},
             {"version", r.version},
             {"name", r.name},
             {"rows", r.rows},
             {"rehearsal", r.rehearsal}};
}
void from_json(const json& j, Rack& r) {
    // `format` n'est qu'un marqueur : toujours réécrit au nom courant
    // (les racks d'avant le 2026-12-01 portent « ultra_pate.rack »).
    r.version = j.value("version", 1);
    r.name    = j.value("name", "");
    r.rows    = j.contains("rows") ? j.at("rows").get<std::vector<Row>>() : std::vector<Row>{};
    if (static_cast<int>(r.rows.size()) > kMaxRows)
        throw std::runtime_error("Un rack compte au plus " + std::to_string(kMaxRows) + " lignes (le fichier en a "
                                 + std::to_string(r.rows.size()) + ")");
    r.rehearsal = j.value("rehearsal", Rehearsal{});

    // Ancien format : les lignes audio sans entrée précisée prenaient les
    // entrées de la carte dans l'ordre des lignes.
    int nextInput = 1;
    for (size_t i = 0; i < r.rows.size(); ++i) {
        auto&       input   = r.rows[i].input;
        const auto& rowJson = j.at("rows").at(i);
        if (input.type != InputType::Audio)
            continue;
        if (! rowJson.contains("input") || ! rowJson.at("input").contains("channel"))
            input.channel = nextInput;
        nextInput = input.channel + input.channels;
    }
}

// --- API publique ------------------------------------------------------------

std::string rackToJsonString(const Rack& rack, bool pretty) {
    const json j = rack;
    return pretty ? j.dump(2) : j.dump();
}

SerializeResult rackFromJsonString(const std::string& text, Rack& out) {
    try {
        const json j = json::parse(text);
        out          = j.get<Rack>();
        return {true, ""};
    } catch (const std::exception& e) {
        return {false, e.what()};
    }
}

bool saveRackToFile(const Rack& rack, const std::string& path, std::string& error) {
    std::ofstream os(path, std::ios::binary);
    if (! os) {
        error = "Impossible d'ouvrir le fichier en écriture : " + path;
        return false;
    }
    os << rackToJsonString(rack, true) << '\n';
    if (! os) {
        error = "Échec d'écriture : " + path;
        return false;
    }
    return true;
}

bool loadRackFromFile(const std::string& path, Rack& out, std::string& error) {
    // Un dossier s'ouvre sans erreur avec ifstream mais fait lever la lecture (EISDIR).
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        error = "C'est un dossier, pas un fichier de rack : " + path;
        return false;
    }
    std::ifstream is(path, std::ios::binary);
    if (! is) {
        error = "Impossible d'ouvrir le fichier : " + path;
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
    const auto        res = rackFromJsonString(text, out);
    if (! res.ok) {
        error = res.error;
        return false;
    }
    return true;
}

} // namespace up
