#pragma once

// MainComponent.h — la fenêtre principale : barre d'outils, grille, barre du
// bas (statut, bouton PANIC).
//
// Chef d'orchestre de l'interface : traduit les gestes de la grille en éditions
// du document (menus de plugins, de ligne, d'état, de routage), ouvre les
// éditeurs, gère les fichiers et la confirmation des changements non enregistrés.

#include <functional>
#include <memory>
#include <string>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "app/PluginCatalog.h"
#include "app/PluginWindows.h"
#include "app/RackDocument.h"
#include "app/RackGrid.h"
#include "app/TlmLink.h"
#include "engine/Engine.h"

namespace up::app {

class MainComponent final : public juce::Component, private juce::ChangeListener, private juce::Timer {
public:
    // `audioError` : pourquoi l'audio n'a pas démarré (vide s'il tourne).
    // `tlm` : lien avec TLM, ou nullptr (capture d'écran).
    MainComponent(engine::Engine& engine, RackDocument& document, PluginCatalog& catalog, juce::String audioError,
                  TlmLink* tlm = nullptr);
    ~MainComponent() override;

    // Exécute `action` une fois les modifications enregistrées ou abandonnées
    // par l'utilisateur ; ne fait rien s'il annule.
    void confirmDiscard(std::function<void()> action);
    void showError(const juce::String& title, const juce::String& message);

    juce::String                             windowTitle() const;
    std::function<void(const juce::String&)> onTitleChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void timerCallback() override; // Témoins MIDI, vu-mètres, marque « modifié » des états, lien TLM
    void refreshTlm();
    void refresh();

    // --- Gestes de la grille ----------------------------------------------------
    void onSlotClicked(int rowIndex, int slotIndex, juce::Component& cell, bool contextMenu);
    void showPluginMenu(int rowIndex, int slotIndex, juce::Component& anchor);
    void showSlotMenu(int rowIndex, int slotIndex, juce::Component& anchor);
    void showRowMenu(int rowIndex, juce::Component& anchor);
    void openEditor(int rowIndex, int slotIndex);

    void onStateClicked(int rowIndex, int stateIndex, juce::Component& anchor, bool contextMenu);
    void showStateMenu(int rowIndex, const std::string& stateId, juce::Component& anchor);

    // --- Routage ----------------------------------------------------------------
    void showMidiChannelMenu(int rowIndex, juce::Component& anchor);
    void showInputMenu(int rowIndex, juce::Component& anchor);
    void showOutputMenu(int rowIndex, juce::Component& anchor);
    void showRehearsalOutputMenu(juce::Component& anchor);
    // Menu d'entrées ou de sorties physiques : uniques (mono) puis paires.
    void showChannelMenu(juce::Component& anchor, const juce::String& title, int count, int channel, int channels,
                         std::function<void(int channel, int channels)> onChosen);
    // Canaux physiques proposés : ceux de la carte en live, 8 hors ligne.
    int  physicalChannelCount(bool inputs) const;
    // Carte son : périphériques d'entrée et de sortie, retenus sur la machine.
    void showAudioMenu(juce::Component& anchor);
    void changeAudioDevices(const std::string& inputDevice, const std::string& outputDevice);
    juce::String audioStatusText() const;
    // Buffer : taille imposée au serveur audio, retenue sur la machine.
    void showBufferMenu(juce::Component& anchor);
    void changeBufferSize(int samples);
    void saveLocalSettings() const;

    // --- Fichiers et catalogue --------------------------------------------------
    void       newRack();
    void       openRack();
    void       save(std::function<void()> onSaved = {});
    void       saveAs(std::function<void()> onSaved = {});
    void       showScanner();
    juce::File browseDirectory() const;

    engine::Engine& engine;
    RackDocument&   document;
    PluginCatalog&  catalog;
    TlmLink*        tlm;

    PluginWindows    editors;
    RackGrid         grid;
    juce::Viewport   viewport;
    juce::TextButton newButton, openButton, saveButton, addMidiButton, addAudioButton, scanButton;
    juce::TextButton rehearsalButton, rehearsalOutputButton, manualButton, audioButton, bufferButton;
    juce::TextButton panicButton;
    juce::Label      statusLabel, tlmLabel;
    juce::TooltipWindow tooltips{this, 600};

    std::unique_ptr<juce::FileChooser>    chooser;
    std::unique_ptr<juce::DocumentWindow> scanWindow;
    juce::String                          audioError;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

} // namespace up::app
