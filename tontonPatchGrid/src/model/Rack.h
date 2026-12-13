#pragma once

// Rack.h — le modèle de données complet de la patch grid.
//
// Hiérarchie :
//   Rack
//    └─ Row (ligne / instrument)          : 1 entrée MIDI ou audio + un nom
//        ├─ Slot[5]                         : chaîne série de 5 emplacements plugin
//        └─ State[]                         : états enregistrés, commutables en live
//             └─ SlotState[]                : ce qu'un état applique à chaque slot
//
// Topologie (quels plugins, où) et états commutables (valeurs de paramètres)
// sont volontairement séparés : la topologie ne change jamais pendant le jeu,
// seuls les paramètres sont rappelés au switch — c'est ce qui rend le switch
// RT-safe et sans coupure.

#include <array>
#include <string>
#include <vector>

#include "model/Types.h"

namespace up {

// État d'un slot au sein d'un State enregistré.
struct SlotState {
    int  index    = 0;      // 0..kColumnCount-1
    bool bypassed = false;

    // Mode `params` : valeurs à rappeler. Mode `opaque` : laissé vide.
    std::vector<ParamValue> params;

    // Mode `opaque` : blob base64 (getStateInformation). Absent en mode params.
    std::optional<std::string> opaqueState;

    bool operator==(const SlotState&) const = default;
};

// Un état enregistré d'une ligne, rappelé par son nom (clic, ou tlm en OSC).
struct State {
    std::string id;                       // Identifiant stable (référencé par activeState)
    std::string name;                     // Nom lisible, ex. "Lead"
    RecallMode  recall  = RecallMode::Params;
    std::vector<SlotState> slots;         // Un SlotState par slot concerné

    bool operator==(const State&) const = default;
};

// Un emplacement plugin dans la chaîne d'une ligne.
struct Slot {
    int                      index = 0;   // 0..kColumnCount-1
    std::optional<PluginRef> plugin;      // Vide si aucun plugin chargé

    bool operator==(const Slot&) const = default;
};

// Configuration de l'entrée d'une ligne. Audio : `channels` entrées physiques
// consécutives à partir de `channel` (1 = première entrée de la carte).
struct Input {
    InputType type     = InputType::Midi;
    int       channels = 1;               // 1 (mono) ou 2 (paire)
    int       channel  = 1;               // Première entrée physique (audio)

    bool operator==(const Input&) const = default;
};

// Sortie physique d'une ligne : une sortie unique (mono) ou une paire.
// La largeur de la sortie fixe celle de la chaîne : une ligne mono fait
// travailler ses plugins en mono quand ils le permettent.
struct Output {
    int channel  = 1;                     // Première sortie physique (1 = sortie 1)
    int channels = 2;                     // 1 (mono) ou 2 (paire)

    bool operator==(const Output&) const = default;
};

// Volume et panoramique d'une ligne, communs à tous ses états.
struct Mix {
    double volumeDb = 0.0;                // kMinVolumeDb..kMaxVolumeDb ; au plancher : silence
    double pan      = 0.0;                // -1 gauche … +1 droite ; sans effet sur une sortie mono

    bool operator==(const Mix&) const = default;
};

// Une ligne = un instrument : une entrée, un nom, une chaîne de 5 slots,
// et une collection d'états commutables.
struct Row {
    // Maintient l'invariant : le slot en position i porte index == i.
    Row() {
        for (int i = 0; i < kColumnCount; ++i)
            slots[i].index = i;
    }

    std::string           id;
    std::string           name;
    Input                 input;
    int                   midiChannel        = 1;     // 1..16 ; canal écouté par la ligne
    bool                  relayProgramChange = false; // Relayer aussi le PC aux plugins ?
    std::array<Slot, kColumnCount> slots;
    std::vector<State>    states;
    std::string           activeState;                // id de l'état actif
    Output                output;                     // Sortie en concert
    Mix                   liveMix;                    // Volume / pan en concert
    Mix                   rehearsalMix;               // Volume / pan en répétition

    bool operator==(const Row&) const = default;
};

// Réglage de mix en vigueur selon le mode (concert ou répétition).
inline const Mix& mixFor(const Row& row, bool rehearsal) { return rehearsal ? row.rehearsalMix : row.liveMix; }
inline Mix&       mixFor(Row& row, bool rehearsal) { return rehearsal ? row.rehearsalMix : row.liveMix; }

// Mode répétition : toutes les lignes sortent au même endroit, avec leur mix
// de répétition. Le mode lui-même n'est pas enregistré (un rack s'ouvre
// toujours en concert) ; seule sa sortie l'est.
struct Rehearsal {
    Output output;                                    // Sortie commune (paire 1/2 par défaut)

    bool operator==(const Rehearsal&) const = default;
};

// Le rack complet : c'est cet objet qu'on sérialise dans rack.json.
struct Rack {
    std::string      format  = "tontonPatchGrid.rack";
    int              version = 1;
    std::string      name;
    std::vector<Row> rows;                            // kMaxRows au plus
    Rehearsal        rehearsal;

    bool operator==(const Rack&) const = default;
};

} // namespace up
