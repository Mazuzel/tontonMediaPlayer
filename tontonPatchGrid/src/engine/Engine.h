#pragma once

// Engine.h — le moteur audio : device (JACK sur PipeWire), lecteur et graphe.
//
// Modes :
//   Live     device ouvert, le graphe est rendu en temps réel ;
//   Offline  graphe construit sans device (JACK absent, validation, capture) :
//            les plugins sont chargés et leurs éditeurs utilisables, sans son ;
//   Stopped  rien de chargé.
//
// Le moteur ne possède pas le Rack : l'appelant modifie son modèle, puis appelle
// l'opération correspondante avec le modèle à jour (loadSlot, insertRow, …).
//
// Un rappel « patch complet » est suivi toutes les 10 ms sur le message
// thread jusqu'à la fin de son fondu, et seulement pendant ce temps :
// l'application au repos ne se réveille pas pour rien.
//
// Toutes les méthodes s'appellent depuis le message thread.

#include <functional>
#include <string>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "engine/AudioDevices.h"
#include "engine/PluginResolver.h"
#include "engine/RackGraph.h"
#include "model/Rack.h"

namespace up::engine {

struct DeviceOptions {
    // Type de device JUCE : "JACK" (via pipewire-jack) ou "ALSA" en secours.
    std::string backend = "JACK";
    // Entrées MIDI à ouvrir : "all", "none" ou une sous-chaîne du nom du port.
    std::string midiInputs = "all";
    // Périphériques audio : nom exact ou partie du nom (« Scarlett »).
    // Vide : choix automatique (voir chooseAudioDevice).
    std::string inputDevice;
    std::string outputDevice;
    // Taille de buffer en échantillons (puissance de 2). 0 : celle du serveur
    // (PipeWire) ou du pilote.
    int bufferSize = 0;
};

struct DeviceInfo {
    std::string              type;
    std::string              name;
    double                   sampleRate      = 0.0;
    int                      blockSize       = 0;
    int                      inputChannels   = 0;
    int                      outputChannels  = 0;
    int                      availableInputs  = 0;  // Canaux que la carte propose
    int                      availableOutputs = 0;
    std::string              inputDevice;           // Périphériques ouverts (noms JACK)
    std::string              outputDevice;
    int                      requestedBufferSize = 0; // 0 : taille du serveur
    int                      latencySamples  = 0;   // Entrée + sortie
    std::vector<std::string> midiInputs;
};

enum class EngineMode { Stopped, Offline, Live };

class Engine final : private juce::Timer {
public:
    // Un rappel « patch complet » vient d'être appliqué, après son fondu
    // (appelé sur le message thread).
    using DeferredRecallHandler = std::function<void()>;

    Engine();
    ~Engine() override;

    // --- Cycle de vie -----------------------------------------------------------

    // Renvoie false et renseigne `error` si le device n'a pas pu être ouvert.
    // Un plugin introuvable n'est pas bloquant : il figure dans `report`.
    bool start(const Rack& rack, const DeviceOptions& options, BuildReport& report, std::string& error);
    // Construit le rack sans device.
    BuildReport startOffline(const Rack& rack);
    void        stop();

    // Instancie le rack hors ligne (48 kHz / 512) puis le décharge.
    BuildReport check(const Rack& rack);

    // --- Chargement et édition (plugins non touchés conservés) ------------------

    // Remplace tout le rack, en gardant le device ouvert (démarre hors ligne si arrêté).
    BuildReport loadRack(const Rack& rack);
    SlotReport  loadSlot(const Rack& rack, int rowIndex, int slotIndex);
    void        swapSlots(const Rack& rack, int rowIndex, int a, int b) { rackGraph.swapSlots(rack, rowIndex, a, b); }
    RowReport   insertRow(const Rack& rack, int rowIndex);
    void        removeRow(const Rack& rack, int rowIndex);
    void        refreshRows(const Rack& rack);

    // --- Mix et routage -----------------------------------------------------------

    // Volume / pan changés dans le modèle : appliqués sans recâblage.
    void updateMix(const Rack& rack) { rackGraph.updateMix(rack); }
    // Répétition : toutes les lignes vers la sortie de répétition, avec leur mix de répétition.
    void setRehearsal(const Rack& rack, bool enabled) { rackGraph.setRehearsal(rack, enabled); }
    bool isRehearsal() const noexcept { return rackGraph.isRehearsal(); }
    void setRowMuted(const Rack& rack, int rowIndex, bool muted) { rackGraph.setRowMuted(rack, rowIndex, muted); }
    void setRowSoloed(const Rack& rack, int rowIndex, bool soloed) { rackGraph.setRowSoloed(rack, rowIndex, soloed); }
    bool isRowMuted(int rowIndex) const { return rackGraph.isRowMuted(rowIndex); }
    bool isRowSoloed(int rowIndex) const { return rackGraph.isRowSoloed(rowIndex); }

    void setSlotBypassed(int rowIndex, int slotIndex, bool bypassed) { rackGraph.setSlotBypassed(rowIndex, slotIndex, bypassed); }
    bool isSlotBypassed(int rowIndex, int slotIndex) const { return rackGraph.isSlotBypassed(rowIndex, slotIndex); }

    // --- États ------------------------------------------------------------------

    std::vector<SlotState> captureState(int rowIndex, RecallMode mode) const { return rackGraph.captureState(rowIndex, mode); }
    void recallState(int rowIndex, const State& state, bool fade = true);
    // Rappelle, sans fondu, l'état actif de chaque ligne (à l'ouverture d'un rack).
    void recallActiveStates(const Rack& rack);

    bool isStateModified(int rowIndex) const { return rackGraph.isStateModified(rowIndex); }
    void clearStateModified(int rowIndex) { rackGraph.clearStateModified(rowIndex); }

    // Coupe les notes bloquées et réinitialise les contrôleurs MIDI de toutes les lignes.
    void panic() { rackGraph.panic(); }
    void setDeferredRecallHandler(DeferredRecallHandler handler) { onDeferredRecall = std::move(handler); }

    // --- Accès ------------------------------------------------------------------

    juce::AudioProcessor*           slotProcessor(int rowIndex, int slotIndex) const;
    SlotReport                      slotReport(int rowIndex, int slotIndex) const { return rackGraph.slotReport(rowIndex, slotIndex); }
    const std::vector<std::string>& rowWarnings(int rowIndex) const;
    // Compteur de messages MIDI reçus par la ligne (témoin d'activité), lu sans verrou.
    uint32_t midiActivity(int rowIndex) const { return rackGraph.midiActivity(rowIndex); }
    // Niveau de sortie de la ligne (volume perçu, pic depuis le relevé précédent).
    RowLevel takeRowLevel(int rowIndex) { return rackGraph.takeRowLevel(rowIndex); }

    // Prévenu avant la destruction de chaque plugin (fermeture des éditeurs).
    void setProcessorRemovalCallback(RackGraph::ProcessorCallback callback);
    // Catalogue de plugins de la machine, utilisé pour retrouver les plugins.
    void setKnownPlugins(const juce::KnownPluginList* list) noexcept { resolver.setKnownPlugins(list); }

    juce::AudioPluginFormatManager& pluginFormats() noexcept { return formatManager; }
    EngineMode                      mode() const noexcept { return currentMode; }
    bool                            isRunning() const noexcept { return currentMode == EngineMode::Live; }
    const DeviceInfo&               deviceInfo() const noexcept { return info; }

    // Périphériques utilisables en entrée (ou en sortie) pour le backend en
    // cours, relus à chaque appel : une interface branchée depuis apparaît. Les
    // nombres de canaux ne sont connus qu'avec JACK (0 sinon).
    std::vector<AudioDevice> audioDevices(bool input);
    // Change de périphériques en live, canaux du rack conservés. Renseigne
    // `error` et renvoie false en cas d'échec (le son est alors coupé).
    bool setAudioDevices(const Rack& rack, const std::string& inputDevice, const std::string& outputDevice,
                         std::string& error);
    // Change la taille de buffer en live (0 : celle du serveur). Le device
    // redémarre pour repréparer les plugins : court silence.
    bool setBufferSize(const Rack& rack, int samples, std::string& error);

private:
    // Fin des fondus de rappel.
    static constexpr int kPollIntervalMs = 10;
    void timerCallback() override;

    bool        openDevice(int numInputChannels, int numOutputChannels, const DeviceOptions& options, std::string& error);
    void        refreshDeviceInfo();
    BuildConfig liveConfig() const;
    static BuildConfig offlineConfig(const Rack& rack);

    // Ouvre les ports MIDI choisis présents et ferme ceux qui ont disparu ;
    // rappelé à chaque branchement ou débranchement d'un périphérique.
    void syncMidiInputs();

    // Ajuste les entrées et sorties audio au rack : en live, rouvre le device
    // avec plus de canaux si besoin (jamais moins, pour ne pas couper le son à
    // chaque édition).
    void syncChannels(const Rack& rack);
    // En live : rouvre le device si le rack réclame plus de canaux. Vrai s'il a rouvert.
    bool growDevice(const Rack& rack);
    // Attend (1 s au plus) que le device tourne à la taille de buffer demandée.
    void waitForBufferSize(int samples);

    // L'ordre de déclaration fixe l'ordre de destruction (inverse) : le device
    // s'arrête avant le lecteur, puis les plugins avant leurs formats.
    juce::AudioPluginFormatManager formatManager;
    PluginResolver                 resolver;
    RackGraph                      rackGraph;
    JackBufferSize                 jackBuffer;      // Libéré après la fermeture du device
    juce::AudioProcessorPlayer     player;
    juce::AudioDeviceManager       deviceManager;

    DeviceInfo                     info;
    EngineMode                     currentMode            = EngineMode::Stopped;
    int                            requestedInputChannels  = 0;
    int                            requestedOutputChannels = 0;
    int                            requestedBufferSize     = 0;
    DeferredRecallHandler          onDeferredRecall;

    std::string                    midiSelection = "none";
    juce::StringArray              openedMidiInputs;   // Identifiants des ports ouverts
    juce::MidiDeviceListConnection midiDeviceWatch;

    JUCE_DECLARE_NON_COPYABLE(Engine)
};

} // namespace up::engine
