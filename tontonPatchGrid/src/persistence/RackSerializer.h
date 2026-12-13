#pragma once

// RackSerializer.h — (dé)sérialisation JSON du Rack.
//
// C'est le "contrat d'ouverture" : le seul point qui traduit le modèle vers et
// depuis le fichier human-readable rack.json. Voir docs/format.md pour le schéma.

#include <string>

#include "model/Rack.h"

namespace up {

struct SerializeResult {
    bool        ok = false;
    std::string error;   // Message lisible en cas d'échec de parsing
};

// Sérialise un Rack en texte JSON. `pretty` active l'indentation (recommandé
// pour un fichier édité/relu à la main).
std::string rackToJsonString(const Rack& rack, bool pretty = true);

// Parse un texte JSON vers un Rack. Ne lève pas : renvoie ok=false + message.
SerializeResult rackFromJsonString(const std::string& text, Rack& out);

// Helpers fichier. Renseignent `error` et renvoient false en cas d'échec.
bool saveRackToFile(const Rack& rack, const std::string& path, std::string& error);
bool loadRackFromFile(const std::string& path, Rack& out, std::string& error);

} // namespace up
