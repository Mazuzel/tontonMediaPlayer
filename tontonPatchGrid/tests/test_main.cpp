// test_main.cpp — tests du cœur (modèle + persistance), sans audio.
//
// Harnais minimal volontaire (Check.h) : pas de dépendance externe.
// Lancer via `ctest` ou directement l'exécutable tontonPatchGrid_tests.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "Check.h"
#include "model/Rack.h"
#include "model/RackEditing.h"
#include "persistence/Bundle.h"
#include "persistence/RackSerializer.h"

namespace {

// Construit un rack représentatif : une ligne clavier (MIDI, synth + reverb)
// avec deux états — un snapshot de params et un rappel opaque de patch.
up::Rack makeSampleRack() {
    using namespace up;

    Rack rack;
    rack.name = "Set live 2026";

    Row row;
    row.id                 = "row-keys";
    row.name               = "Claviers";
    row.input.type         = InputType::Midi;
    row.midiChannel        = 1;
    row.relayProgramChange = false;

    row.slots[0].index  = 0;
    row.slots[0].plugin = PluginRef{PluginFormat::VST3, "Surge XT", "5F3A1234",
                                    "/usr/lib/vst3/Surge XT.vst3"};
    row.slots[1].index  = 1;
    row.slots[1].plugin = PluginRef{PluginFormat::LV2, "Dragonfly Reverb",
                                    "urn:dragonfly:hall", "http://michaelwillis.github.io/dragonfly-reverb/hall"};

    State clean;
    clean.id      = "clean";
    clean.name    = "Clean";
    clean.recall  = RecallMode::Params;
    clean.slots.push_back(SlotState{0, false, {{0, "Gain", 0.35}, {1, "Master", 0.70}}, std::nullopt});
    row.states.push_back(clean);

    State lead;
    lead.id      = "lead-patch";
    lead.name    = "Lead (patch Surge)";
    lead.recall  = RecallMode::Opaque;
    lead.slots.push_back(SlotState{0, false, {}, std::string("U3VyZ2VQYXRjaA==")});
    row.states.push_back(lead);

    row.activeState  = "clean";
    row.output       = {3, 1};
    row.liveMix      = {-2.5, 0.0};
    row.rehearsalMix = {-8.0, -0.4};
    rack.rows.push_back(row);
    rack.rehearsal.output = {3, 2};
    return rack;
}

void testRoundTrip() {
    const up::Rack original = makeSampleRack();

    const std::string json = up::rackToJsonString(original, true);
    CHECK(! json.empty());

    up::Rack        parsed;
    const auto      res = up::rackFromJsonString(json, parsed);
    CHECK(res.ok);
    if (! res.ok)
        std::printf("  erreur parsing : %s\n", res.error.c_str());

    // Égalité structurelle complète (opérateurs == par défaut).
    CHECK(parsed == original);
}

void testFixedFiveSlots() {
    up::Rack rack;
    up::Row  row;
    row.id = "r";
    rack.rows.push_back(row);

    const std::string json = up::rackToJsonString(rack);
    up::Rack          parsed;
    CHECK(up::rackFromJsonString(json, parsed).ok);
    CHECK(parsed.rows.size() == 1);
    CHECK(parsed.rows[0].slots.size() == up::kColumnCount); // toujours 5
}

void testEmptyPluginIsNull() {
    up::Rack rack;
    up::Row  row;
    row.id = "r";
    rack.rows.push_back(row);

    const std::string json = up::rackToJsonString(rack);
    // Les slots vides doivent apparaître explicitement en "plugin": null.
    CHECK(json.find("\"plugin\": null") != std::string::npos);
}

void testDefaultsOnMissingFields() {
    // Un JSON minimal doit se recharger avec des valeurs par défaut saines.
    const std::string minimal = R"({"rows":[{"id":"x"}]})";
    up::Rack          parsed;
    const auto        res = up::rackFromJsonString(minimal, parsed);
    CHECK(res.ok);
    CHECK(parsed.format == "tontonPatchGrid.rack");
    // Un rack d'avant le renommage se relit et se réécrit au nom courant.
    up::Rack old;
    CHECK(up::rackFromJsonString(R"({"format":"ultra_pate.rack","rows":[]})", old).ok);
    CHECK(old.format == "tontonPatchGrid.rack");
    CHECK(parsed.version == 1);
    CHECK(parsed.rows.size() == 1);
    CHECK(parsed.rows[0].midiChannel == 1);
    CHECK(parsed.rows[0].input.type == up::InputType::Midi);
    CHECK(parsed.rows[0].slots.size() == up::kColumnCount);
}

void testUnknownPluginFormatFails() {
    const std::string bad =
        R"({"rows":[{"id":"x","slots":[{"index":0,"plugin":{"format":"AAX"}}]}]})";
    up::Rack   parsed;
    const auto res = up::rackFromJsonString(bad, parsed);
    CHECK(! res.ok); // format inconnu -> échec propre, pas de crash
}

void testInvalidJsonFails() {
    up::Rack   parsed;
    const auto res = up::rackFromJsonString("{ not json", parsed);
    CHECK(! res.ok);
    CHECK(! res.error.empty());
}

void testAddRowPicksFreeIdAndChannel() {
    up::Rack rack;
    const auto* first = up::addRow(rack, up::InputType::Midi);
    CHECK(first != nullptr && first->id == "row-1");
    CHECK(first != nullptr && first->midiChannel == 1);

    up::addRow(rack, up::InputType::Audio);
    CHECK(rack.rows[1].id == "row-2");
    CHECK(rack.rows[1].midiChannel == 2);
    CHECK(rack.rows[1].input.type == up::InputType::Audio);
    CHECK(rack.rows[1].input.channels == 1);

    // Libère le canal 1 et l'id row-2 : ils sont réutilisés.
    rack.rows[0].midiChannel = 3;
    CHECK(up::removeRow(rack, 1));
    const auto* third = up::addRow(rack, up::InputType::Midi);
    CHECK(third != nullptr && third->id == "row-2");
    CHECK(third != nullptr && third->midiChannel == 1);

    CHECK(! up::removeRow(rack, 5));
    CHECK(! up::removeRow(rack, -1));
    CHECK(rack.rows.size() == 2);
}

void testAddRowRoutingAndLimit() {
    up::Rack rack;
    // Chaque ligne sort sur sa propre sortie mono ; les lignes audio prennent
    // chacune une entrée libre.
    const auto* keys   = up::addRow(rack, up::InputType::Midi);
    const auto* guitar = up::addRow(rack, up::InputType::Audio);
    CHECK(keys != nullptr && keys->output == (up::Output{1, 1}));
    CHECK(guitar != nullptr && guitar->output == (up::Output{2, 1}));
    CHECK(guitar != nullptr && guitar->input.channel == 1 && guitar->input.channels == 1);

    // La première ligne passe sur la paire 3/4 : la sortie 1 se libère.
    rack.rows[0].output = {3, 2};
    const auto* voice   = up::addRow(rack, up::InputType::Audio);
    CHECK(voice != nullptr && voice->output.channel == 1);
    CHECK(voice != nullptr && voice->input.channel == 2);

    up::addRow(rack, up::InputType::Audio);
    CHECK(up::canAddRow(rack));
    CHECK(up::addRow(rack, up::InputType::Midi) != nullptr);
    CHECK(rack.rows.size() == static_cast<size_t>(up::kMaxRows));
    CHECK(! up::canAddRow(rack));
    CHECK(up::addRow(rack, up::InputType::Midi) == nullptr);
    CHECK(rack.rows.size() == static_cast<size_t>(up::kMaxRows));
}

void testMixFollowsMode() {
    up::Row row;
    row.liveMix      = {-1.0, 0.0};
    row.rehearsalMix = {-9.0, 0.5};
    CHECK(up::mixFor(row, false).volumeDb == -1.0);
    CHECK(up::mixFor(row, true).pan == 0.5);
    up::mixFor(row, true).volumeDb = -4.0;
    CHECK(row.rehearsalMix.volumeDb == -4.0 && row.liveMix.volumeDb == -1.0);
}

void testLegacyRoutingIsRead() {
    // Ancien format : sortie « main », entrées audio dans l'ordre des lignes.
    const std::string legacy = R"({"rows":[
        {"id":"a","input":{"type":"audio","channels":2},"output":{"target":"main"}},
        {"id":"k","input":{"type":"midi"}},
        {"id":"b","input":{"type":"audio","channels":1}},
        {"id":"c","input":{"type":"audio","channels":1,"channel":1}}]})";
    up::Rack   parsed;
    const auto res = up::rackFromJsonString(legacy, parsed);
    CHECK(res.ok);
    CHECK(parsed.rows.size() == 4);
    CHECK(parsed.rows[0].output == (up::Output{1, 2}));
    CHECK(parsed.rows[0].input.channel == 1);
    CHECK(parsed.rows[2].input.channel == 3);   // après la paire 1/2
    CHECK(parsed.rows[3].input.channel == 1);   // précisé : conservé
    CHECK(parsed.rows[1].liveMix == up::Mix{} && parsed.rows[1].rehearsalMix == up::Mix{});
    CHECK(parsed.rehearsal.output == (up::Output{1, 2}));
}

void testRoutingValuesAreClamped() {
    const std::string wild = R"({"rows":[{"id":"x",
        "output":{"channel":0,"channels":6},
        "mix":{"live":{"volumeDb":40,"pan":-3},"rehearsal":{"volumeDb":-200}}}]})";
    up::Rack parsed;
    CHECK(up::rackFromJsonString(wild, parsed).ok);
    CHECK(parsed.rows[0].output == (up::Output{1, 2}));
    CHECK(parsed.rows[0].liveMix.volumeDb == up::kMaxVolumeDb && parsed.rows[0].liveMix.pan == -1.0);
    CHECK(parsed.rows[0].rehearsalMix.volumeDb == up::kMinVolumeDb);
}

void testTooManyRowsFails() {
    std::string text = R"({"rows":[)";
    for (int i = 0; i <= up::kMaxRows; ++i)
        text += (i > 0 ? "," : "") + std::string(R"({"id":"r)") + std::to_string(i) + R"("})";
    text += "]}";
    up::Rack   parsed;
    const auto res = up::rackFromJsonString(text, parsed);
    CHECK(! res.ok);
    CHECK(res.error.find("5 lignes") != std::string::npos);
}

void testSetSlotPluginClearsStaleStates() {
    up::Rack rack = makeSampleRack();
    up::Row& row  = rack.rows[0];
    row.states[0].slots.push_back(up::SlotState{1, false, {{0, "Mix", 0.5}}, std::nullopt});

    // Même plugin réaffecté : les réglages des états restent valables.
    CHECK(up::setSlotPlugin(row, 1, row.slots[1].plugin));
    CHECK(row.states[0].slots.size() == 2);

    // Plugin remplacé : ses réglages disparaissent de tous les états.
    const up::PluginRef vital{up::PluginFormat::VST3, "Vital", "ABCD0123", ""};
    CHECK(up::setSlotPlugin(row, 0, vital));
    CHECK(row.slots[0].plugin == vital);
    for (const auto& state : row.states)
        for (const auto& slotState : state.slots)
            CHECK(slotState.index != 0);

    // Slot vidé.
    CHECK(up::setSlotPlugin(row, 1, std::nullopt));
    CHECK(! row.slots[1].plugin.has_value());
    CHECK(row.states[0].slots.empty());

    CHECK(! up::setSlotPlugin(row, up::kColumnCount, std::nullopt));
}

void testSwapSlots() {
    up::Rack rack = makeSampleRack();
    up::Row& row  = rack.rows[0]; // Surge en slot 0, reverb en slot 1
    row.states[0].slots.push_back(up::SlotState{1, true, {{0, "Mix", 0.5}}, std::nullopt});
    const auto surge  = row.slots[0].plugin;
    const auto reverb = row.slots[1].plugin;

    CHECK(up::swapSlots(row, 0, 1));
    CHECK(row.slots[0].plugin == reverb && row.slots[1].plugin == surge);
    CHECK(row.slots[0].index == 0 && row.slots[1].index == 1);
    // Les réglages des états suivent leur plugin, triés par slot.
    CHECK(row.states[0].slots.size() == 2);
    CHECK(row.states[0].slots[0].index == 0 && row.states[0].slots[0].bypassed);
    CHECK(row.states[0].slots[0].params.size() == 1 && row.states[0].slots[0].params[0].name == "Mix");
    CHECK(row.states[0].slots[1].index == 1 && row.states[0].slots[1].params.size() == 2);
    CHECK(row.states[1].slots[0].index == 1 && row.states[1].slots[0].opaqueState.has_value());

    // Vers un slot vide : le plugin s'y déplace, avec ses réglages.
    CHECK(up::swapSlots(row, 1, 2));
    CHECK(! row.slots[1].plugin && row.slots[2].plugin == surge);
    CHECK(row.states[1].slots[0].index == 2);

    CHECK(up::swapSlots(row, 3, 3));
    CHECK(! up::swapSlots(row, 4, 5));
    CHECK(! up::swapSlots(row, -1, 0));
}

void testStatesEditing() {
    up::Row row;

    const std::string first = up::addState(row, "", up::RecallMode::Params).id;
    CHECK(first == "state-1");
    CHECK(row.states[0].name == "État 1");

    const std::string second = up::addState(row, "Lead", up::RecallMode::Opaque).id;
    CHECK(second == "state-2");
    CHECK(row.states[1].name == "Lead");
    CHECK(row.states[1].recall == up::RecallMode::Opaque);

    CHECK(up::findState(row, first) == &row.states[0]);
    CHECK(up::findState(row, "absent") == nullptr);

    // Retirer l'état actif laisse la ligne sans état actif.
    row.activeState = second;
    CHECK(up::removeState(row, second));
    CHECK(row.activeState.empty());
    CHECK(row.states.size() == 1);
    CHECK(! up::removeState(row, "absent"));
}

void testMergeCapturedSlots() {
    up::State state;
    state.slots = {up::SlotState{0, false, {{0, "Gain", 0.1}}, std::nullopt},
                   up::SlotState{3, true, {}, std::string("QUJD")}};

    // Relevé des slots 1 et 3 ; le slot 0 (plugin absent) garde ses réglages.
    up::mergeCapturedSlots(state, {up::SlotState{3, false, {{1, "Mix", 0.9}}, std::nullopt},
                                   up::SlotState{1, false, {}, std::nullopt}});
    CHECK(state.slots.size() == 3);
    CHECK(state.slots[0].index == 0 && state.slots[0].params.size() == 1 && state.slots[0].params[0].value == 0.1);
    CHECK(state.slots[1].index == 1);
    CHECK(state.slots[2].index == 3 && ! state.slots[2].bypassed && ! state.slots[2].opaqueState);
    CHECK(state.slots[2].params.size() == 1 && state.slots[2].params[0].name == "Mix");
}

// Racine du bundle : marqueur trouvé en remontant, sinon dossier du rack ; export
// dans l'environnement pour les plugins hébergés.
void testBundleRoot() {
    namespace fs = std::filesystem;
    const auto base = fs::temp_directory_path() / "tontonPatchGrid_bundle_test";
    fs::remove_all(base);
    const auto bundle = base / "tournee-2026";
    fs::create_directories(bundle / "configs");
    std::ofstream(bundle / up::kBundleMarker).put('\n');
    const auto rack = bundle / "configs" / "rack.json";

    CHECK(up::findBundleRoot(rack) == bundle);
    CHECK(up::findBundleRoot(bundle / "rack.json") == bundle);

    const auto loose = base / "sans-marqueur" / "rack.json";
    fs::create_directories(loose.parent_path());
    CHECK(up::findBundleRoot(loose) == loose.parent_path());

    up::exportBundleRoot(bundle);
    const char* exported = std::getenv(up::kBundleEnvVar);
    CHECK(exported != nullptr && fs::path(exported) == bundle);
    up::exportBundleRoot({});
    CHECK(std::getenv(up::kBundleEnvVar) == nullptr);

    fs::remove_all(base);
}

} // namespace

int main() {
    testRoundTrip();
    testFixedFiveSlots();
    testEmptyPluginIsNull();
    testDefaultsOnMissingFields();
    testUnknownPluginFormatFails();
    testInvalidJsonFails();
    testAddRowPicksFreeIdAndChannel();
    testAddRowRoutingAndLimit();
    testMixFollowsMode();
    testLegacyRoutingIsRead();
    testRoutingValuesAreClamped();
    testTooManyRowsFails();
    testSetSlotPluginClearsStaleStates();
    testSwapSlots();
    testStatesEditing();
    testMergeCapturedSlots();
    testBundleRoot();

    return uptest::summary();
}
