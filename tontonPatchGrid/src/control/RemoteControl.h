#pragma once

// RemoteControl.h — tontonPatchGrid suit TLM en tontonOSC (doc/tonton-osc.md de
// tontonLiveMachine), sans JUCE ni réseau : reçoit les messages OSC lus, rend
// les états à rappeler.
//
//   /tonton/set      s emplacement, s valeur
//   /tonton/prepare  s emplacement, s valeurs…   (ignoré : tout est chargé)
//   /tonton/time     i, f, i, f, f               (ignoré : sert de signe de vie)
//
// Emplacement = `name` d'une ligne, valeur = `name` d'un état de cette ligne,
// comparés sans tenir compte de la casse. Pas de numéro de ligne.
//
// Règles :
//  - `/set` rappelle l'état demandé quand la valeur **diffère de la dernière
//    reçue** pour cette ligne (et que la ligne n'y est pas déjà). TLM renvoie
//    tout toutes les 2 s : cette répétition ne change rien, et un état choisi
//    à la main entre-temps n'est donc pas écrasé. Rack ouvert ou remplacé :
//    tout est oublié, le renvoi suivant remet chaque ligne à la demande de TLM ;
//  - mode « réglage à la main » : les demandes sont retenues mais rien n'est
//    rappelé ; en sortir rappelle la dernière demande de chaque ligne ;
//  - un nom inconnu (ligne ou état) : rien ne change, une ligne de journal
//    (une fois par nom).

#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "control/Osc.h"
#include "model/Rack.h"

namespace up {

// Un état à rappeler.
struct RemoteRecall {
    int         rowIndex = -1;
    std::string stateId;

    bool operator==(const RemoteRecall&) const = default;
};

class RemoteControl {
public:
    using Clock = std::chrono::steady_clock;

    // Traite un message ; rend les rappels à faire et ajoute au journal ce qui
    // mérite d'être vu.
    std::vector<RemoteRecall> receive(const Rack& rack, const OscMessage& message, std::vector<std::string>& log,
                                      Clock::time_point now = Clock::now());

    // Mode « réglage à la main ». En sortir rend les rappels de la dernière
    // demande de TLM.
    std::vector<RemoteRecall> setManual(const Rack& rack, bool manual);
    bool                      isManual() const noexcept { return manual; }

    // Rack ouvert ou remplacé : les demandes sont oubliées, le prochain renvoi
    // de TLM remet tout à sa demande.
    void rackChanged();

    // Dernier message reçu de TLM (time_point{} : jamais).
    Clock::time_point lastMessage() const noexcept { return last; }
    // Dernière demande de TLM par ligne (clé : nom sans casse) : noms tels
    // que reçus.
    struct Request {
        std::string slot, value;
    };
    const std::map<std::string, Request>& wanted() const noexcept { return requests; }

private:
    // Rappel pour une demande, s'il y a lieu (ligne et état trouvés, ligne pas
    // déjà dans cet état).
    void resolve(const Rack& rack, const std::string& slot, const std::string& value,
                 std::vector<RemoteRecall>& out, std::vector<std::string>* log);

    std::map<std::string, Request> requests;
    std::set<std::string>          reported; // Noms inconnus déjà au journal
    bool                           manual = false;
    Clock::time_point              last{};
};

// Nom sans casse (UTF-8 : ASCII et lettres latines accentuées, « État » → « état »).
std::string foldName(const std::string& name);
inline bool sameName(const std::string& a, const std::string& b) { return foldName(a) == foldName(b); }

} // namespace up
