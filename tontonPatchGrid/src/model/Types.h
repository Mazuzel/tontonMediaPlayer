#pragma once

// Types.h — briques de base du modèle de données.
//
// Ce fichier ne dépend d'AUCUN framework (ni JUCE, ni audio). C'est volontaire :
// le modèle est le patrimoine de données de l'application, il doit rester
// portable, lisible et réutilisable indépendamment du moteur audio.

#include <optional>
#include <string>
#include <string_view>

namespace up {

// Nombre de colonnes (slots) par ligne. Figé par conception.
inline constexpr int kColumnCount = 5;

// Nombre maximal de lignes d'un rack : l'application reste simple et lisible.
inline constexpr int kMaxRows = 5;

// Volume de ligne : à kMinVolumeDb (ou en dessous), la ligne est silencieuse.
inline constexpr double kMinVolumeDb = -60.0;
inline constexpr double kMaxVolumeDb = 12.0;

// -----------------------------------------------------------------------------
// Énumérations + conversions texte (pour un JSON human-readable et stable).
// -----------------------------------------------------------------------------

// Format d'hébergement du plugin. VST3 et LV2 sont hébergés nativement par JUCE.
enum class PluginFormat { VST3, LV2 };

// Nature de l'entrée d'une ligne.
enum class InputType { Midi, Audio };

// Mode de rappel d'un état enregistré :
//  - Params : snapshot de valeurs de paramètres, rappel instantané et RT-safe.
//  - Opaque : blob complet du plugin (getStateInformation), rappel fidèle mais
//             coûteux — appliqué avec un court mute/fade, entre deux parties.
enum class RecallMode { Params, Opaque };

inline const char* toString(PluginFormat f) {
    switch (f) {
        case PluginFormat::VST3: return "VST3";
        case PluginFormat::LV2:  return "LV2";
    }
    return "VST3";
}

inline std::optional<PluginFormat> pluginFormatFromString(std::string_view s) {
    if (s == "VST3") return PluginFormat::VST3;
    if (s == "LV2")  return PluginFormat::LV2;
    return std::nullopt;
}

inline const char* toString(InputType t) {
    switch (t) {
        case InputType::Midi:  return "midi";
        case InputType::Audio: return "audio";
    }
    return "midi";
}

inline std::optional<InputType> inputTypeFromString(std::string_view s) {
    if (s == "midi")  return InputType::Midi;
    if (s == "audio") return InputType::Audio;
    return std::nullopt;
}

inline const char* toString(RecallMode m) {
    switch (m) {
        case RecallMode::Params: return "params";
        case RecallMode::Opaque: return "opaque";
    }
    return "params";
}

inline std::optional<RecallMode> recallModeFromString(std::string_view s) {
    if (s == "params") return RecallMode::Params;
    if (s == "opaque") return RecallMode::Opaque;
    return std::nullopt;
}

// -----------------------------------------------------------------------------
// Référence portable vers un plugin.
// -----------------------------------------------------------------------------
//
// Conçue pour retrouver le plugin même après migration de machine : on cherche
// d'abord par `uid` / `name`, et `identifier` (chemin ou URI) sert de piste de
// relocalisation. Rien d'opaque ici, tout est lisible.
struct PluginRef {
    PluginFormat format = PluginFormat::VST3;
    std::string  name;        // Nom lisible, ex. "Surge XT"
    std::string  uid;         // Identifiant stable : UID VST3 (hex) ou URI LV2
    std::string  identifier;  // Chemin fichier ou URI, pour la relocalisation

    bool operator==(const PluginRef&) const = default;
};

// -----------------------------------------------------------------------------
// Valeur d'un paramètre dans un snapshot.
// -----------------------------------------------------------------------------
//
// On stocke à la fois l'`index` (rapide) et le `name` (lisible + re-résolution
// si l'ordre des paramètres change entre versions du plugin). `value` est
// toujours normalisée dans [0, 1], comme l'automation hôte.
struct ParamValue {
    int         index = 0;
    std::string name;
    double      value = 0.0;

    bool operator==(const ParamValue&) const = default;
};

} // namespace up
