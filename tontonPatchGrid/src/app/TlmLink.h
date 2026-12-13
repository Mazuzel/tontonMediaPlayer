#pragma once

// TlmLink.h — écoute TLM (tontonLiveMachine) en OSC sur 127.0.0.1:<port> et
// rappelle les états qu'il demande, en tontonOSC (voir control/RemoteControl.h).
//
// La socket UDP est relevée toutes les 10 ms sur le message thread : rien ne
// touche au thread audio, le rappel passe par
// RackDocument::selectState (fondu des rappels « patch complet » compris).
// Un rack ouvert ou remplacé remet tout à la demande de TLM au renvoi
// suivant (2 s au plus).

#include <deque>
#include <memory>
#include <string>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "app/RackDocument.h"
#include "control/RemoteControl.h"

namespace up::app {

class TlmLink final : private juce::Timer, private juce::ChangeListener {
public:
    // Port par défaut, celui de `[followers.PatchGrid] address` dans le profil
    // matériel de TLM.
    static constexpr int kDefaultPort = 9000;

    // `port` 0 : désactivé.
    TlmLink(RackDocument& document, int port);
    ~TlmLink() override;

    bool               isListening() const noexcept { return socket != nullptr; }
    int                port() const noexcept { return listenPort; }
    const std::string& error() const noexcept { return bindError; }

    // Mode « réglage à la main » : les demandes de TLM sont retenues sans être
    // appliquées ; en sortir applique la dernière.
    void setManual(bool manual);
    bool isManual() const noexcept { return remote.isManual(); }

    // Une ligne pour la barre du bas, et le journal récent (infobulle).
    juce::String statusText() const;
    juce::String recentLog() const;

private:
    static constexpr int    kPollIntervalMs = 10;
    static constexpr size_t kLogLines       = 12;

    void timerCallback() override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void apply(const std::vector<RemoteRecall>& recalls);
    void log(const std::string& line);
    std::string rackSignature() const;

    RackDocument&                         document;
    RemoteControl                         remote;
    std::unique_ptr<juce::DatagramSocket> socket;
    int                                   listenPort = 0;
    std::string                           bindError;
    std::string                           signature;
    std::deque<std::string>               lines;

    JUCE_DECLARE_NON_COPYABLE(TlmLink)
};

} // namespace up::app
