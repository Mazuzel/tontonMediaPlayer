#pragma once

// RackGraph.h — traduit la topologie d'un Rack en AudioProcessorGraph.
//
// Pour chaque ligne :
//
//   entrée MIDI device ──► filtre canal ──► (MIDI) chaque slot qui accepte le MIDI
//   entrée(s) audio choisie(s) ─► slot 0 ─► … ─► slot 4 ─► mixeur de ligne ─► sortie(s) choisie(s)
//
// - Un slot vide (ou dont le plugin n'a pas pu être chargé) est un simple câble.
// - Un instrument (plugin sans entrée audio) s'ajoute au signal qui le précède
//   au lieu de le couper : plusieurs synthés d'une ligne sont mixés, puis
//   traversent ensemble les effets suivants.
// - Une ligne audio lit les entrées physiques qu'elle a choisies (plusieurs
//   lignes peuvent partager une entrée). Les lignes MIDI démarrent sans signal.
// - La largeur de la chaîne est celle de la sortie de concert (mono ou paire) :
//   les plugins sont configurés sur cette largeur quand ils l'acceptent, sinon
//   les canaux sont adaptés d'un nœud à l'autre à volume conservé : mono→stéréo
//   copie le signal à l'identique, stéréo→mono en fait la moyenne (Downmix).
//   Seul le bus principal des plugins est câblé.
// - Le mixeur de ligne (RowMixer) porte le fondu des rappels « patch complet »,
//   le volume, le panoramique, mute / solo et la mesure du niveau.
// - Mode répétition : toutes les lignes sortent sur la sortie de répétition du
//   rack, avec leur mix de répétition ; en concert, chacune sur sa sortie.
//
// Plugins et câblage sont séparés : une édition (slot, ligne, réglage) ne
// (ré)instancie que ce qui change, puis recâble tout et installe le nouveau
// rendu d'un seul bloc — les autres plugins gardent leur état, sans coupure.
//
// États : captureState() relève les réglages des plugins d'une ligne,
// recallState() les rappelle.
//
// Chaque ligne a son propre AudioProcessorGraph, et les lignes sont rendues en
// parallèle (ParallelRack) : graph() est le processeur à brancher au device.
//
// Aucune dépendance au device : le graphe peut être construit et exécuté hors
// ligne (tests, `--check`). Le moteur se charge de le brancher sur le device.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "engine/LoudnessMeter.h"
#include "engine/ParallelRack.h"
#include "model/Rack.h"

namespace up::engine {

// Fabrique de plugins injectable : le moteur y branche le PluginResolver, les
// tests des faux plugins. Renvoie nullptr et renseigne `error` en cas d'échec.
using PluginFactory = std::function<std::unique_ptr<juce::AudioPluginInstance>(
    const PluginRef& ref, double sampleRate, int blockSize, std::string& error)>;

enum class SlotStatus { Empty, Loaded, Failed };

struct SlotReport {
    SlotStatus  status = SlotStatus::Empty;
    std::string pluginName;
    int         numInputs   = 0;   // Canaux du bus principal
    int         numOutputs  = 0;
    bool        acceptsMidi = false;
    std::string error;             // Renseigné si status == Failed
};

struct RowReport {
    std::string                            id;
    std::string                            name;
    std::array<SlotReport, kColumnCount>   slots;
    std::vector<std::string>               warnings;  // Problèmes non bloquants
};

// Bilan de construction, ligne par ligne (même ordre que Rack::rows).
struct BuildReport {
    std::vector<RowReport> rows;

    int countSlots(SlotStatus status) const {
        int n = 0;
        for (const auto& row : rows)
            for (const auto& slot : row.slots)
                n += slot.status == status ? 1 : 0;
        return n;
    }
    int  pluginsLoaded() const { return countSlots(SlotStatus::Loaded); }
    int  failures() const { return countSlots(SlotStatus::Failed); }
    bool hasWarnings() const {
        for (const auto& row : rows)
            if (! row.warnings.empty())
                return true;
        return false;
    }
    bool ok() const { return failures() == 0 && ! hasWarnings(); }
};

// Niveau de sortie d'une ligne, mesuré sur ce qu'elle envoie à la carte (après volume et panoramique).
struct RowLevel {
    float momentaryLufs = LoudnessMeter::kSilenceLufs;  // Volume perçu, 400 ms glissants
    float peak          = 0.0f;                         // Pic linéaire depuis le relevé précédent
};

struct BuildConfig {
    double sampleRate        = 48000.0;
    int    blockSize         = 512;
    int    numInputChannels  = 0;   // Entrées audio disponibles (device)
    int    numOutputChannels = 2;   // Sorties audio disponibles (device)
};

class MidiChannelFilter;
class RowMixer;

class RackGraph {
public:
    // Appelé juste avant de retirer un plugin du graphe (slot vidé ou remplacé,
    // ligne retirée, reconstruction) : c'est le moment de fermer son éditeur.
    using ProcessorCallback = std::function<void(juce::AudioProcessor&)>;

    explicit RackGraph(PluginFactory factory);
    ~RackGraph();

    // --- Construction complète ------------------------------------------------
    // Ne jamais appeler pendant que le graphe est rendu par un device : le moteur
    // le détache avant.
    BuildReport build(const Rack& rack, const BuildConfig& config);

    // Détruit tous les nœuds (et donc les plugins).
    void clear();

    // --- Édition incrémentale (possible pendant le rendu) ---------------------
    // `rack` est toujours le modèle DÉJÀ modifié.

    // (Ré)instancie le slot selon le modèle ; un slot vide retire le plugin.
    SlotReport loadSlot(const Rack& rack, int rowIndex, int slotIndex);
    // Deux slots de la ligne viennent d'être échangés dans le modèle : les
    // plugins gardent leur instance, leurs réglages et leur bypass, seul le
    // câblage change (sans coupure).
    void swapSlots(const Rack& rack, int rowIndex, int a, int b);
    // La ligne vient d'être insérée à `rowIndex` dans le modèle.
    RowReport insertRow(const Rack& rack, int rowIndex);
    // La ligne `rowIndex` vient d'être retirée du modèle.
    void removeRow(const Rack& rack, int rowIndex);
    // Réglages de lignes modifiés (canal MIDI, relais PC, entrée, sortie). Une
    // ligne dont la largeur de sortie change voit ses plugins réinstanciés sur
    // la nouvelle largeur, réglages et bypass conservés (éditeurs fermés).
    void refresh(const Rack& rack);
    // Le nombre de canaux du graphe a changé (le graphe est déjà reconfiguré).
    void setChannelCounts(const Rack& rack, int numInputChannels, int numOutputChannels);
    // Le device tourne à une autre taille de bloc (le graphe est déjà repréparé).
    void setBlockSize(int blockSize) noexcept { buildConfig.blockSize = blockSize; }

    // Bypass d'un slot chargé (sans effet sur un slot vide). Mémorisé par les états.
    void setSlotBypassed(int rowIndex, int slotIndex, bool bypassed);
    bool isSlotBypassed(int rowIndex, int slotIndex) const;

    // --- Mix et routage -------------------------------------------------------

    // Volume / pan changés dans le modèle : appliqués sans recâblage.
    void updateMix(const Rack& rack);
    // Toutes les lignes vers la sortie de répétition du rack, avec leur mix de
    // répétition. Revient au concert à chaque build().
    void setRehearsal(const Rack& rack, bool enabled);
    bool isRehearsal() const noexcept { return rehearsal; }
    // Mute et solo : réglages de session, jamais enregistrés.
    void setRowMuted(const Rack& rack, int rowIndex, bool muted);
    void setRowSoloed(const Rack& rack, int rowIndex, bool soloed);
    bool isRowMuted(int rowIndex) const;
    bool isRowSoloed(int rowIndex) const;

    // --- États ----------------------------------------------------------------

    // Relève les réglages actuels des plugins chargés de la ligne, un SlotState
    // par slot chargé. `Params` : paramètres automatisables ; `Opaque` : état
    // complet du plugin (base64). Le bypass est relevé dans les deux cas.
    std::vector<SlotState> captureState(int rowIndex, RecallMode mode) const;

    // Rappelle un état sur la ligne. Mode `params` (ou `fade` à false) :
    // immédiat. Mode `opaque` : la ligne est fondue au silence et le patch est
    // chargé lors d'un poll() ultérieur, puis le son revient.
    void recallState(int rowIndex, const State& state, bool fade = true);

    // À appeler régulièrement sur le message thread : termine les rappels dont
    // le fondu est achevé (ou qui attendent depuis trop longtemps). Renvoie vrai
    // si un rappel a été appliqué (bypass et réglages ont changé).
    bool poll(juce::uint32 nowMs);
    // Vrai tant qu'un rappel « patch complet » attend la fin de son fondu.
    bool hasPendingRecall() const;

    // Panic : toutes les lignes envoient à leurs plugins de quoi couper les
    // notes bloquées (voir MidiChannelFilter). Appelable pendant le rendu.
    void panic();

    // Vrai si un réglage de la ligne a changé depuis le dernier rappel ou relevé
    // (paramètre, patch chargé dans l'éditeur, bypass).
    bool isStateModified(int rowIndex) const;
    void clearStateModified(int rowIndex);

    // --- Accès ----------------------------------------------------------------

    void setProcessorRemovalCallback(ProcessorCallback callback) { onProcessorRemoving = std::move(callback); }

    // Plugin chargé dans un slot, ou nullptr.
    juce::AudioProcessor*           slotProcessor(int rowIndex, int slotIndex) const;
    // Bilan du dernier chargement du slot (canaux après adaptation de largeur).
    SlotReport                      slotReport(int rowIndex, int slotIndex) const;
    const std::vector<std::string>& rowWarnings(int rowIndex) const;
    // Messages reçus sur le canal de la ligne (témoin d'activité) ; lu sans
    // verrou, 0 si la ligne n'existe pas. Repart de 0 quand la ligne est recréée.
    uint32_t                        midiActivity(int rowIndex) const;
    // Niveau de sortie de la ligne ; le pic repart de 0 à chaque relevé (un seul
    // lecteur). Niveau de silence si la ligne n'existe pas.
    RowLevel                        takeRowLevel(int rowIndex);
    int                             numRows() const noexcept { return static_cast<int>(rows.size()); }
    const BuildConfig&              config() const noexcept { return buildConfig; }
    // Le rendu de tout le rack, lignes en parallèle.
    juce::AudioProcessor&           graph() noexcept { return parallelRack; }

    // Nombre d'entrées / de sorties audio que le rack réclame au device.
    static int requiredInputChannels(const Rack& rack);
    static int requiredOutputChannels(const Rack& rack);

private:
    using NodeID     = juce::AudioProcessorGraph::NodeID;
    using Connection = juce::AudioProcessorGraph::Connection;

    // Écoute les plugins d'une ligne pour savoir si ses réglages ont changé.
    class ChangeWatcher;

    // Une plage de `count` canaux consécutifs d'un nœud.
    struct AudioTap {
        NodeID node;
        int    first = 0;
        int    count = 0;
    };

    // Rappel « patch complet » en attente de la fin du fondu.
    struct PendingRecall {
        State        state;
        juce::uint32 startedMs = 0;
    };

    // Ce que le graphe contient pour une ligne.
    struct RowState {
        std::unique_ptr<juce::AudioProcessorGraph>     graph;             // Le graphe de la ligne
        NodeID                                         audioIn, audioOut, midiIn;
        NodeID                                         midiFilter;
        MidiChannelFilter*                             filter = nullptr;  // Possédé par son nœud
        NodeID                                         mixerNode;
        RowMixer*                                      mixer = nullptr;   // Possédé par son nœud
        int                                            width = 2;         // Canaux de la chaîne
        bool                                           muted  = false;
        bool                                           soloed = false;
        std::array<std::optional<NodeID>, kColumnCount> slots;
        std::array<std::optional<NodeID>, kColumnCount> downmix;          // Devant un slot mono qui reçoit du stéréo
        std::array<SlotReport, kColumnCount>           slotReports;
        std::vector<Connection>                        connections;       // Posées par le dernier câblage
        std::vector<std::string>                       warnings;
        std::unique_ptr<ChangeWatcher>                 watcher;           // Adresse stable (listener)
        std::optional<PendingRecall>                   pendingRecall;
        // Dernier état opaque chargé dans chaque slot (oublié dès que la ligne
        // est modifiée à la main), et slots déjà rappelés depuis leur
        // instanciation : voir applyState.
        std::array<std::optional<std::string>, kColumnCount> loadedState;
        std::array<bool, kColumnCount>                 recalled{};
    };

    bool       isValidRow(int rowIndex) const;
    const juce::AudioProcessorGraph::Node* slotNode(int rowIndex, int slotIndex) const;
    RowState   createRow(const Row& row, RowReport& report);
    SlotReport instantiateSlot(const Slot& slot, RowState& state, int slotIndex);
    void       removeSlotNode(RowState& state, int slotIndex);
    void       removeRowNodes(RowState& state);
    void       applyState(RowState& state, const State& recalled);
    void       applyChainWidth(const Row& row, RowState& state);

    // Donne au rendu parallèle la liste des graphes des lignes.
    void publishRows();
    void rewire(const Rack& rack);
    void wireRow(const Rack& rack, const Row& row, RowState& state);
    void feedSlot(RowState& state, int slotIndex, const std::vector<AudioTap>& signal, const AudioTap& input);
    void releaseDownmix(RowState& state, int slotIndex);
    void connectAudio(RowState& state, const AudioTap& source, const AudioTap& destination);
    void connectMidi(RowState& state, NodeID source, NodeID destination);

    PluginFactory             pluginFactory;
    ProcessorCallback         onProcessorRemoving;
    BuildConfig               buildConfig;
    std::vector<RowState>     rows;
    // Après les lignes : détruit avant elles, il ne rend plus leurs graphes.
    ParallelRack              parallelRack;
    bool                      rehearsal = false;
};

} // namespace up::engine
