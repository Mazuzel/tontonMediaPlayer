#pragma once

#include <juce_core/juce_core.h>

// Où vivent les instruments, et comment l'état du plugin les référence de façon
// portable.
//
// - Dans un bundle de scène : l'hôte (ultra_pate) exporte TONTON_BUNDLE, la
//   racine du bundle (dossier qui contient le fichier marqueur .tonton-bundle).
//   Les instruments vont dans <bundle>/instruments/.
// - Sinon (standalone, autre DAW) : bibliothèque commune ~/Documents/tontonMorphSound/.
//
// Les références sont relatives à leur racine : « bundle:instruments/farfisa.tms »,
// « library:farfisa.tms ». Un chemin absolu n'est utilisé qu'en dernier recours.
namespace tms::library
{

constexpr const char* kBundleEnvVar = "TONTON_BUNDLE";
constexpr const char* kBundleInstrumentsDir = "instruments";

juce::File bundleRoot();           // File() hors bundle
juce::File libraryDir();
juce::File activeInstrumentsDir(); // <bundle>/instruments ou la bibliothèque
juce::String describeActiveRoot();

juce::String makeReference (const juce::File& file);

// Résout une référence : chemin exact, puis recherche par nom de fichier
// (bundle d'abord, puis bibliothèque). File() si introuvable.
juce::File resolve (const juce::String& reference);

// Copie le fichier dans la racine active s'il n'y est pas déjà (le bundle reste
// autonome). Un fichier identique déjà présent est réutilisé.
juce::File importIntoActiveRoot (const juce::File& file, juce::String& error);

} // namespace tms::library
