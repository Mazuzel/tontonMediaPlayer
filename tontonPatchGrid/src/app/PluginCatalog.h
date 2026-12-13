#pragma once

// PluginCatalog.h — les plugins installés sur CETTE machine.
//
// Cache local, distinct du rack : ~/.config/tontonPatchGrid/plugins.xml, rempli par
// le scan. Le rack référence ses plugins de façon portable ; le catalogue sert
// au choix dans la grille et à retrouver vite les plugins au chargement.

#include <juce_audio_processors/juce_audio_processors.h>

namespace up::app {

class PluginCatalog final : private juce::ChangeListener {
public:
    PluginCatalog();
    ~PluginCatalog() override;

    juce::KnownPluginList&       list() noexcept { return knownPlugins; }
    const juce::KnownPluginList& list() const noexcept { return knownPlugins; }

    // Désigne le plugin qui a planté pendant un scan, pour l'écarter au suivant.
    juce::File deadMansPedalFile() const;

    // Dossier des réglages locaux à la machine.
    static juce::File settingsDirectory();

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    juce::File catalogFile() const;

    juce::KnownPluginList knownPlugins;
};

} // namespace up::app
