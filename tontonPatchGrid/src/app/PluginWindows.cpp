#include "app/PluginWindows.h"

#include <algorithm>

#include "app/Theme.h"

namespace up::app {

class PluginWindows::Window final : public juce::DocumentWindow {
public:
    Window(PluginWindows& owner, juce::AudioProcessor& processor, const juce::String& title)
        : DocumentWindow(title, theme::panel, DocumentWindow::closeButton), processor(processor), owner(owner) {
        setUsingNativeTitleBar(true);

        juce::AudioProcessorEditor* editor = processor.hasEditor() ? processor.createEditorAndMakeActive() : nullptr;
        if (editor == nullptr)
            editor = new juce::GenericAudioProcessorEditor(processor);
        // Plugin sans paramètre : l'éditeur générique serait réduit à rien.
        if (editor->getHeight() < 60)
            editor->setSize(std::max(editor->getWidth(), 360), 60);

        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    // L'éditeur est détruit ici, avant que la fenêtre (et a fortiori le plugin) ne disparaisse.
    ~Window() override { clearContentComponent(); }

    void closeButtonPressed() override { owner.close(processor); }

    juce::AudioProcessor& processor;

private:
    PluginWindows& owner;
};

// Définis ici, là où Window est un type complet.
PluginWindows::PluginWindows() = default;
PluginWindows::~PluginWindows() { closeAll(); }

void PluginWindows::open(juce::AudioProcessor& processor, const juce::String& title) {
    for (auto& window : windows) {
        if (&window->processor == &processor) {
            window->toFront(true);
            return;
        }
    }
    windows.push_back(std::make_unique<Window>(*this, processor, title));
}

void PluginWindows::close(juce::AudioProcessor& processor) {
    std::erase_if(windows, [&](const auto& window) { return &window->processor == &processor; });
}

void PluginWindows::closeAll() { windows.clear(); }

} // namespace up::app
