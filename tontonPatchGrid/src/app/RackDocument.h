#pragma once

// RackDocument.h — le rack en cours d'édition, synchronisé avec le moteur.
//
// Toute modification passe par ici : le modèle est mis à jour (RackEditing),
// le moteur applique le changement sans toucher aux autres plugins, et la vue
// est prévenue. La notification est asynchrone (ChangeBroadcaster) : la vue
// n'est jamais reconstruite au milieu du clic qui a déclenché l'édition.
//
// États : l'état actif d'une ligne est ce que l'on entend.
//  - Changer d'état (clic ou tlm) ne rend pas le fichier « modifié » ;
//    toucher aux réglages d'un plugin, si.
//  - Enregistrer mémorise les réglages actuels dans l'état actif des lignes
//    modifiées, et crée un état pour une ligne qui a des plugins mais aucun
//    état actif : le fichier restitue ce que l'on entend.
//  - Ouvrir un rack rappelle l'état actif de chaque ligne.
//
// Mix : volume et pan de la ligne valent pour tous ses états. Le mode
// répétition (toutes les lignes sur la sortie commune, mix de répétition),
// mute et solo sont des réglages de session : ils ne rendent pas le fichier
// modifié et ne sont pas enregistrés.

#include <string>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "engine/Engine.h"
#include "model/Rack.h"

namespace up::app {

class RackDocument final : public juce::ChangeBroadcaster {
public:
    explicit RackDocument(engine::Engine& engine);
    ~RackDocument() override;

    const Rack& rack() const noexcept { return current; }
    // État de chargement d'une ligne (plugins, avertissements), aligné sur rack().rows.
    const engine::RowReport& report(int rowIndex) const;
    // Fichier du rack, ou File() s'il n'a jamais été enregistré.
    const juce::File& file() const noexcept { return path; }
    // Vrai si le rack ou les réglages d'un plugin ont changé depuis l'enregistrement.
    bool         isDirty() const;
    juce::String displayName() const;

    // --- Fichier ----------------------------------------------------------------
    void newRack(); // Un instrument MIDI vide, prêt à recevoir un plugin.
    bool open(const juce::File& file, std::string& error);
    bool saveAs(const juce::File& file, std::string& error);

    // --- Édition ------------------------------------------------------------------
    void loadPlugin(int rowIndex, int slotIndex, const juce::PluginDescription& description);
    void clearSlot(int rowIndex, int slotIndex);
    // Décale le plugin d'un slot à gauche (-1) ou à droite (+1) ; s'il y a déjà
    // un plugin, ils échangent leur place. Aucun plugin n'est rechargé.
    void moveSlot(int rowIndex, int slotIndex, int direction);
    void setSlotBypassed(int rowIndex, int slotIndex, bool bypassed);
    bool isSlotBypassed(int rowIndex, int slotIndex) const;
    bool canAddRow() const; // kMaxRows lignes au plus
    // Canaux du device changés (autre carte) : relit les avertissements des lignes.
    void refreshRouting();
    void addRow(InputType type);
    void removeRow(int rowIndex);
    void renameRow(int rowIndex, const std::string& name);
    void setMidiChannel(int rowIndex, int channel);
    void setRelayProgramChange(int rowIndex, bool relay);
    // `channel` : première entrée physique (1 = entrée 1), pour une ligne audio.
    void setInput(int rowIndex, InputType type, int channels, int channel);
    // Sortie de concert. Passer de mono à paire réinstancie les plugins de la ligne.
    void setOutput(int rowIndex, int channel, int channels);

    // --- Mix et répétition ------------------------------------------------------------
    // Volume / pan du mode en cours. Appliqué aussitôt, sans notification : c'est
    // un geste continu (l'appelant met à jour le titre).
    void setMix(int rowIndex, double volumeDb, double pan);
    bool isRehearsal() const;
    void setRehearsal(bool enabled);
    void setRehearsalOutput(int channel, int channels);
    bool isRowMuted(int rowIndex) const;
    bool isRowSoloed(int rowIndex) const;
    void setRowMuted(int rowIndex, bool muted);
    void setRowSoloed(int rowIndex, bool soloed);

    // --- États ----------------------------------------------------------------------
    // Réglages de la ligne changés depuis le dernier rappel ou mémorisation.
    bool isStateModified(int rowIndex) const;
    // Rappelle un état (clic sur l'état, ou demande de tlm en OSC).
    void selectState(int rowIndex, const std::string& stateId);
    // Nouvel état mémorisant les réglages actuels ; il devient l'état actif.
    void addStateFromCurrent(int rowIndex);
    // Mémorise les réglages actuels dans un état existant, qui devient actif.
    void updateState(int rowIndex, const std::string& stateId);
    void renameState(int rowIndex, const std::string& stateId, const std::string& name);
    // Change le mode de rappel de l'état actif et le remémorise dans ce mode.
    void setStateRecallMode(int rowIndex, const std::string& stateId, RecallMode mode);
    void removeState(int rowIndex, const std::string& stateId);

private:
    bool isValidRow(int rowIndex) const;
    void replaceRack(Rack rack, const juce::File& file);
    void captureInto(int rowIndex, State& state);
    void captureActiveStates();
    void syncReports();
    void changed();

    engine::Engine&                engine;
    Rack                           current;
    std::vector<engine::RowReport> reports;
    juce::File                     path;
    bool                           dirty = false;
};

} // namespace up::app
