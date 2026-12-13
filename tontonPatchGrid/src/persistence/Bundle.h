#pragma once

// Bundle.h — racine du « bundle » de scène et son export aux plugins hébergés.
//
// Un bundle est le dossier qui regroupe tout ce qu'il faut pour un spectacle
// (rack, vidéos, backing tracks, instruments samplés…). Sa racine est marquée
// par un fichier vide `.tonton-bundle`. Le rack peut être rangé n'importe où
// dessous (ex. bundle/configs/rack.json).
//
// La racine est exportée dans la variable d'environnement TONTON_BUNDLE du
// processus : les plugins chargés par tontonPatchGrid (ex. tontonMorphSound) y
// retrouvent leurs fichiers par chemins relatifs, ce qui garde le bundle
// portable d'une machine à l'autre.

#include <filesystem>

namespace up {

inline constexpr const char* kBundleMarker = ".tonton-bundle";
inline constexpr const char* kBundleEnvVar = "TONTON_BUNDLE";

// Dossier le plus proche, en remontant depuis celui du rack, qui contient le
// marqueur ; à défaut, le dossier du rack.
std::filesystem::path findBundleRoot(const std::filesystem::path& rackFile);

// Exporte la racine dans TONTON_BUNDLE (chemin vide : retire la variable).
void exportBundleRoot(const std::filesystem::path& root);

} // namespace up
