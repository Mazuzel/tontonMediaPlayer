#pragma once

// RackGrid.h — la patch grid : une rangée par ligne (5 au plus), avec un
// en-tête (nom, sélecteur d'état, canal MIDI, entrée, sortie), 5 cases, le
// vu-mètre et le mix de la ligne (volume, panoramique, mute, solo).
//
// Composant d'affichage : il montre le RackDocument et remonte les gestes par
// callbacks. C'est MainComponent qui décide quoi faire (menus, éditeurs…).

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/RackDocument.h"

namespace up::app {

class RackGrid final : public juce::Component {
public:
    struct Callbacks {
        // Clic sur une case ; `contextMenu` vaut true pour un clic droit.
        std::function<void(int rowIndex, int slotIndex, juce::Component& cell, bool contextMenu)> slotClicked;
        std::function<void(int rowIndex, juce::Component& anchor)>                                rowMenuRequested;
        std::function<void(int rowIndex, const std::string& name)>                                rowRenamed;
        // État choisi dans le sélecteur (rappel), ou clic droit sur le sélecteur
        // (`contextMenu` = true, options de l'état actif).
        std::function<void(int rowIndex, int stateIndex, juce::Component& anchor, bool contextMenu)> stateClicked;
        // « Nouvel état » dans la liste du sélecteur.
        std::function<void(int rowIndex)> stateAddRequested;
        // Pastilles de l'en-tête : canal MIDI, entrée audio, sortie.
        std::function<void(int rowIndex, juce::Component& anchor)> midiChannelRequested;
        std::function<void(int rowIndex, juce::Component& anchor)> inputRequested;
        std::function<void(int rowIndex, juce::Component& anchor)> outputRequested;
        // Volume ou panoramique déplacé (appelé pendant le geste).
        std::function<void(int rowIndex, double volumeDb, double pan)> mixChanged;
        std::function<void(int rowIndex)>                               muteToggled;
        std::function<void(int rowIndex)>                               soloToggled;
    };

    // Ce qui bouge en permanence, relevé à intervalle régulier.
    struct LiveStatus {
        uint32_t         midiActivity  = 0;     // Compteur de messages MIDI de la ligne
        bool             stateModified = false; // Réglages changés depuis le dernier rappel
        engine::RowLevel level;                 // Niveau de sortie de la ligne
    };

    RackGrid(const RackDocument& document, Callbacks callbacks);
    ~RackGrid() override;

    // Resynchronise l'affichage avec le document (lignes, plugins, états, mix).
    void refresh();

    // Relevé régulier : témoins MIDI, vu-mètres et marque « modifié » des états.
    // Seul ce qui change est redessiné. Renvoie true si une marque « modifié »
    // a changé (le titre de la fenêtre en dépend).
    bool pollLiveStatus(const std::function<LiveStatus(int rowIndex)>& status);

    int preferredHeight() const;
    int minimumWidth() const;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class SlotCell;
    class StateSelector;
    class RowView;

    const RackDocument&                   document;
    Callbacks                             callbacks;
    std::vector<std::unique_ptr<RowView>> rowViews;
};

} // namespace up::app
