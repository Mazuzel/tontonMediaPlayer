#include "app/TlmLink.h"

#include <array>
#include <cstdio>

#include "app/Theme.h"

namespace up::app {

TlmLink::TlmLink(RackDocument& doc, int port) : document(doc), listenPort(port) {
    signature = rackSignature();
    document.addChangeListener(this);
    if (port <= 0)
        return;
    // Local seulement : TLM tourne sur la même machine.
    auto candidate = std::make_unique<juce::DatagramSocket>(false);
    if (! candidate->bindToPort(port, "127.0.0.1")) {
        bindError = "port " + std::to_string(port) + " déjà pris ou indisponible";
        std::fprintf(stderr, "TLM : écoute OSC impossible (%s)\n", bindError.c_str());
        return;
    }
    socket = std::move(candidate);
    std::printf("TLM : écoute OSC sur 127.0.0.1:%d\n", port);
    std::fflush(stdout);
    startTimer(kPollIntervalMs);
}

TlmLink::~TlmLink() {
    stopTimer();
    document.removeChangeListener(this);
}

void TlmLink::timerCallback() {
    std::array<uint8_t, 2048> buffer{};
    std::vector<std::string>  logged;
    // Tout ce qui est arrivé depuis le dernier relevé, sans attendre.
    while (socket->waitUntilReady(true, 0) == 1) {
        const int size = socket->read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (size <= 0)
            break;
        if (const auto message = parseOsc(buffer.data(), static_cast<size_t>(size)))
            apply(remote.receive(document.rack(), *message, logged));
    }
    for (const auto& line : logged)
        log(line);
}

void TlmLink::changeListenerCallback(juce::ChangeBroadcaster*) {
    // Seuls un rack ouvert ou des lignes renommées comptent, pas un rappel d'état.
    auto now = rackSignature();
    if (now != signature) {
        signature = std::move(now);
        remote.rackChanged();
    }
}

std::string TlmLink::rackSignature() const {
    std::string s = document.file().getFullPathName().toStdString();
    for (const auto& row : document.rack().rows) {
        s += '\n' + row.id + '\t' + row.name;
        for (const auto& state : row.states)
            s += '\t' + state.name;
    }
    return s;
}

void TlmLink::apply(const std::vector<RemoteRecall>& recalls) {
    for (const auto& recall : recalls) {
        const auto& rows = document.rack().rows;
        if (recall.rowIndex < 0 || recall.rowIndex >= static_cast<int>(rows.size()))
            continue;
        document.selectState(recall.rowIndex, recall.stateId);
        const auto& row = rows[static_cast<size_t>(recall.rowIndex)];
        for (const auto& state : row.states)
            if (state.id == recall.stateId)
                log("TLM : " + row.name + " → " + state.name);
    }
}

void TlmLink::setManual(bool manual) {
    if (manual == remote.isManual())
        return;
    log(manual ? "Réglage à la main : TLM ignoré" : "Retour au pilotage par TLM");
    apply(remote.setManual(document.rack(), manual));
}

void TlmLink::log(const std::string& line) {
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
    lines.push_back(line);
    while (lines.size() > kLogLines)
        lines.pop_front();
}

juce::String TlmLink::statusText() const {
    if (listenPort <= 0)
        return ui("TLM : désactivé");
    if (socket == nullptr)
        return ui("TLM : ") + ui(bindError);
    juce::String text = ui("TLM (:") + juce::String(listenPort) + ui(")");
    const auto last = remote.lastMessage();
    if (last == RemoteControl::Clock::time_point{}) {
        text += ui(" · rien reçu");
    } else {
        const auto seconds =
            std::chrono::duration_cast<std::chrono::seconds>(RemoteControl::Clock::now() - last).count();
        // TLM renvoie tout toutes les 2 s.
        text += seconds <= 5 ? ui(" · relié") : ui(" · muet depuis ") + juce::String(seconds) + ui(" s");
    }
    if (remote.isManual())
        text += ui(" · à la main");
    return text;
}

juce::String TlmLink::recentLog() const {
    juce::String text;
    for (const auto& line : lines)
        text += (text.isEmpty() ? ui("") : ui("\n")) + ui(line);
    return text.isEmpty() ? ui("Rien reçu de TLM pour l'instant") : text;
}

} // namespace up::app
