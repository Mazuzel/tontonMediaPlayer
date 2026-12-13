#pragma once

// PluginWindows.h — les fenêtres d'éditeurs de plugins.
//
// Au plus une fenêtre par plugin. Règle d'or : un éditeur disparaît toujours
// avant son plugin — le moteur appelle close() avant chaque destruction.

#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

namespace up::app {

class PluginWindows {
public:
    PluginWindows();
    ~PluginWindows();

    // Ouvre l'éditeur (générique si le plugin n'en a pas), ou ramène sa fenêtre devant.
    void open(juce::AudioProcessor& processor, const juce::String& title);
    void close(juce::AudioProcessor& processor);
    void closeAll();

private:
    class Window;
    std::vector<std::unique_ptr<Window>> windows;

    JUCE_DECLARE_NON_COPYABLE(PluginWindows)
};

} // namespace up::app
