#pragma once

// RackEditing.h — opérations d'édition du modèle, garantes de ses invariants.
//
// L'interface passe par ces fonctions plutôt que de modifier le Rack à la main :
// ids uniques, canal MIDI libre, états nettoyés quand un plugin change. Pas de framework ici non plus : c'est du
// modèle pur, testé sans audio.

#include <optional>
#include <string>
#include <vector>

#include "model/Rack.h"

namespace up {

// --- Lignes et slots -------------------------------------------------------------

// Ajoute une ligne vide en fin de rack, ou renvoie nullptr si le rack compte
// déjà kMaxRows lignes. Id et nom uniques, premier canal MIDI libre (1 si les
// 16 sont pris), sortie mono sur la première sortie libre. Une entrée audio
// démarre en mono sur la première entrée libre.
Row* addRow(Rack& rack, InputType type);
bool canAddRow(const Rack& rack);

// Retire la ligne `index`. Renvoie false si l'index est hors plage.
bool removeRow(Rack& rack, int index);

// Place un plugin dans un slot, ou le vide avec nullopt. Si le plugin change,
// les réglages que les états enregistraient pour ce slot sont effacés : ils
// visaient l'ancien plugin. Renvoie false si le slot est hors plage.
bool setSlotPlugin(Row& row, int slot, std::optional<PluginRef> plugin);

// Échange le contenu de deux slots : plugin et réglages que les états
// mémorisent pour lui. Vers un slot vide, cela revient à y déplacer le plugin.
// Renvoie false si un index est hors plage.
bool swapSlots(Row& row, int a, int b);

// --- États -----------------------------------------------------------------------

// Ajoute un état vide : id unique (« state-N »), nom « État N » si `name` est
// vide. Ne change pas l'état actif.
State& addState(Row& row, const std::string& name, RecallMode recall);

// Retire l'état `id`. S'il était actif, la ligne n'a plus d'état actif.
bool removeState(Row& row, const std::string& id);

State*       findState(Row& row, const std::string& id);
const State* findState(const Row& row, const std::string& id);

// Intègre un relevé des plugins dans `state` : les slots relevés remplacent
// leurs anciens réglages, les autres (plugin absent sur cette machine, par
// exemple) sont conservés tels quels.
void mergeCapturedSlots(State& state, std::vector<SlotState> captured);

} // namespace up
