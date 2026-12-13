#pragma once

// PluginResolver.h — du PluginRef portable (rack.json) au plugin instancié.
//
// Stratégie de résolution, dans l'ordre :
//   1. pistes directes : `identifier` (chemin .vst3 ou URI LV2), puis `uid` (LV2) ;
//   2. catalogue de la machine (KnownPluginList), s'il a été fourni ;
//   3. relocalisation : scan des emplacements standard du format (mis en cache).
// Dans chaque liste de candidats, on retient d'abord l'`uid`, sinon le `name`.

#include <map>
#include <memory>
#include <optional>
#include <string>

#include <juce_audio_processors/juce_audio_processors.h>

#include "model/Types.h"

namespace up::engine {

// Nom du format tel que JUCE le rapporte (PluginDescription::pluginFormatName).
juce::String formatNameOf(PluginFormat format);

// UID portable d'une description : UID VST3 en hexadécimal (8 chiffres,
// majuscules) ou URI LV2. C'est la valeur écrite dans PluginRef::uid.
std::string uidOf(const juce::PluginDescription& description);

// Construit la référence portable d'un plugin. Vide si le format n'est ni VST3 ni LV2.
std::optional<PluginRef> refFromDescription(const juce::PluginDescription& description);

// Choisit parmi `candidates` la description correspondant à `ref` (même format,
// puis uid prioritaire, puis nom — comparaisons insensibles à la casse).
std::optional<juce::PluginDescription> pickDescription(const PluginRef&                           ref,
                                                       const juce::Array<juce::PluginDescription>& candidates);

class PluginResolver {
public:
    explicit PluginResolver(juce::AudioPluginFormatManager& formats);

    // Catalogue consulté avant le scan (plus rapide, et silencieux). Doit
    // survivre au resolver ; nullptr pour s'en passer.
    void setKnownPlugins(const juce::KnownPluginList* list) noexcept { knownPlugins = list; }

    // Retrouve la description du plugin. Renseigne `error` en cas d'échec.
    std::optional<juce::PluginDescription> resolve(const PluginRef& ref, std::string& error);

    // Résout puis instancie. Doit être appelé depuis le message thread.
    std::unique_ptr<juce::AudioPluginInstance> instantiate(const PluginRef& ref, double sampleRate,
                                                           int blockSize, std::string& error);

private:
    juce::AudioPluginFormat* findFormat(PluginFormat format) const;

    // Toutes les descriptions trouvées aux emplacements standard du format.
    // Coûteux (charge chaque module) : fait une seule fois par format.
    const juce::Array<juce::PluginDescription>& scanDefaultLocations(juce::AudioPluginFormat& format);

    juce::AudioPluginFormatManager&                              formats;
    const juce::KnownPluginList*                                 knownPlugins = nullptr;
    std::map<juce::String, juce::Array<juce::PluginDescription>> scanCache;
};

} // namespace up::engine
