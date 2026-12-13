// remote_tests.cpp — pilotage par TLM (tontonOSC) : lecture des messages et choix
// des états, sans réseau ni audio.

#include <string>
#include <vector>

#include "Check.h"
#include "control/Osc.h"
#include "control/RemoteControl.h"

namespace {

using namespace up;

Rack makeRack() {
    Rack rack;
    const auto row = [](std::string id, std::string name, std::vector<std::string> states) {
        Row r;
        r.id   = std::move(id);
        r.name = std::move(name);
        int n  = 0;
        for (auto& s : states) {
            State state;
            state.id      = "state-" + std::to_string(++n);
            state.name    = s;
            r.states.push_back(state);
        }
        r.activeState = "state-1";
        return r;
    };
    rack.rows.push_back(row("row-1", "ORGUES", {"État 1", "Charo", "Pakela"}));
    rack.rows.push_back(row("row-2", "GTR", {"Disto", "Clean"}));
    rack.rows.push_back(row("row-3", "CHANT ALAN", {"Base", "Delay"}));
    return rack;
}

OscMessage set(std::string slot, std::string value) {
    return {"/tonton/set", {std::move(slot), std::move(value)}};
}

// Applique les rappels au rack, comme le ferait l'application.
void applyRecalls(Rack& rack, const std::vector<RemoteRecall>& recalls) {
    for (const auto& r : recalls)
        rack.rows[static_cast<size_t>(r.rowIndex)].activeState = r.stateId;
}

void testOscRoundTrip() {
    const OscMessage m{"/tonton/time", {int32_t{258}, std::string("GTR"), 1.5f, std::string("Clean")}};
    const auto bytes = encodeOsc(m);
    CHECK(bytes.size() % 4 == 0);
    const auto back = parseOsc(bytes.data(), bytes.size());
    CHECK(back.has_value());
    CHECK(back->address == "/tonton/time");
    CHECK(back->args.size() == 4);
    CHECK(std::get<int32_t>(back->args[0]) == 258);
    CHECK(std::get<std::string>(back->args[1]) == "GTR");
    CHECK(std::get<float>(back->args[2]) == 1.5f);

    // Octets exacts envoyés par TLM (tests de tlm-app/src/tonton_osc.rs).
    const std::string tlm("/tonton/set\0,ss\0GTR\0Clean\0\0\0", 28);
    const auto p = parseOsc(reinterpret_cast<const uint8_t*>(tlm.data()), tlm.size());
    CHECK(p.has_value() && p->address == "/tonton/set" && p->args.size() == 2
          && std::get<std::string>(p->args[1]) == "Clean");
    const std::string time("/x\0\0,if\0\0\0\x01\x02\x3f\xc0\0\0", 16);
    const auto t = parseOsc(reinterpret_cast<const uint8_t*>(time.data()), time.size());
    CHECK(t.has_value() && std::get<int32_t>(t->args[0]) == 258 && std::get<float>(t->args[1]) == 1.5f);

    // Tronqué, bundle, type inconnu : refusés.
    CHECK(! parseOsc(bytes.data(), bytes.size() - 4).has_value());
    const std::string bundle("#bundle\0", 8);
    CHECK(! parseOsc(reinterpret_cast<const uint8_t*>(bundle.data()), bundle.size()).has_value());
    const std::string blob("/x\0\0,b\0\0", 8);
    CHECK(! parseOsc(reinterpret_cast<const uint8_t*>(blob.data()), blob.size()).has_value());
}

void testNamesIgnoreCase() {
    CHECK(sameName("État 1", "état 1"));
    CHECK(sameName("CHANT ALAN", "chant alan"));
    CHECK(sameName("Clean", "clean"));
    CHECK(! sameName("Clean", "Clea"));
    CHECK(foldName("ÀÉÎÕÜ×") == "àéîõü×");
}

void testSetRecallsTheNamedState() {
    auto                     rack = makeRack();
    RemoteControl            remote;
    std::vector<std::string> log;

    auto recalls = remote.receive(rack, set("orgues", "charo"), log);
    CHECK((recalls == std::vector<RemoteRecall>{{0, "state-2"}}));
    applyRecalls(rack, recalls);
    CHECK(remote.receive(rack, set("GTR", "Disto"), log).empty()); // déjà dans cet état
    CHECK(log.empty());

    CHECK(remote.receive(rack, set("ORGAN", "Charo"), log).empty());
    CHECK(remote.receive(rack, set("GTR", "Fuzz"), log).empty());
    CHECK(remote.receive(rack, set("ORGAN", "Pakela"), log).empty());
    CHECK(log.size() == 2); // un nom inconnu n'est journalisé qu'une fois
    CHECK(log[0] == "TLM : ligne inconnue « ORGAN »");
    CHECK(log[1] == "TLM : état inconnu « Fuzz » pour GTR");
}

void testRepeatedValuesDoNotOverrideAManualChoice() {
    auto                     rack = makeRack();
    RemoteControl            remote;
    std::vector<std::string> log;

    applyRecalls(rack, remote.receive(rack, set("GTR", "Clean"), log));
    CHECK(rack.rows[1].activeState == "state-2");

    // Choix à la main de la guitare : le renvoi périodique ne l'écrase pas
    // (casse différente comprise).
    rack.rows[1].activeState = "state-1";
    CHECK(remote.receive(rack, set("GTR", "Clean"), log).empty());
    CHECK(remote.receive(rack, set("gtr", "clean"), log).empty());

    // Une nouvelle valeur, si.
    CHECK((remote.receive(rack, set("GTR", "Disto"), log).empty())); // déjà dans cet état
    applyRecalls(rack, remote.receive(rack, set("GTR", "Clean"), log));
    CHECK(rack.rows[1].activeState == "state-2");

    // Rack rouvert : le renvoi suivant remet tout à la demande de TLM.
    rack.rows[1].activeState = "state-1";
    remote.rackChanged();
    const auto recalls = remote.receive(rack, set("GTR", "Clean"), log);
    CHECK((recalls == std::vector<RemoteRecall>{{1, "state-2"}}));
    CHECK(log.empty());
}

void testManualModeHoldsThenCatchesUp() {
    auto                     rack = makeRack();
    RemoteControl            remote;
    std::vector<std::string> log;

    CHECK(remote.setManual(rack, true).empty());
    CHECK(remote.isManual());
    CHECK(remote.receive(rack, set("GTR", "Clean"), log).empty());
    CHECK(remote.receive(rack, set("ORGUES", "Pakela"), log).empty());
    CHECK(rack.rows[1].activeState == "state-1");

    // En sortant : la dernière demande de chaque ligne.
    const auto recalls = remote.setManual(rack, false);
    CHECK((recalls == std::vector<RemoteRecall>{{1, "state-2"}, {0, "state-3"}}));
    CHECK(remote.wanted().at("orgues").slot == "ORGUES");
}

void testOtherMessagesOnlyShowLiveness() {
    auto                     rack = makeRack();
    RemoteControl            remote;
    std::vector<std::string> log;
    CHECK(remote.lastMessage() == RemoteControl::Clock::time_point{});
    const auto now = RemoteControl::Clock::now();
    const OscMessage time{"/tonton/time", {int32_t{1}, 120.0f, int32_t{3}, 1.5f, 16.0f}};
    CHECK(remote.receive(rack, time, log, now).empty());
    CHECK(remote.lastMessage() == now);
    const OscMessage prepare{"/tonton/prepare", {std::string("ORGUES"), std::string("Charo")}};
    CHECK(remote.receive(rack, prepare, log).empty());
    CHECK(rack.rows[0].activeState == "state-1");
    // Message inconnu ou mal formé : ignoré.
    const auto later = now + std::chrono::seconds(1);
    CHECK(remote.receive(rack, {"/tonton/set", {int32_t{1}}}, log, later).empty());
    CHECK(remote.receive(rack, {"/autre", {}}, log, later).empty());
    CHECK(remote.lastMessage() < later);
    CHECK(log.empty());
}

} // namespace

int main() {
    testOscRoundTrip();
    testNamesIgnoreCase();
    testSetRecallsTheNamedState();
    testRepeatedValuesDoNotOverrideAManualChoice();
    testManualModeHoldsThenCatchesUp();
    testOtherMessagesOnlyShowLiveness();
    return uptest::summary();
}
