#include "app/MainComponent.h"

#include <utility>
#include <vector>

#include "app/LocalSettings.h"
#include "app/Theme.h"
#include "model/RackEditing.h"

namespace up::app {

namespace {

constexpr int kToolbarHeight   = 44;
constexpr int kBottomBarHeight = 48;

// Boîte de dialogue asynchrone dont les valeurs de retour sont fixées ici :
// 0 est réservé à l'annulation (Échap ferme la boîte avec 0).
void askAsync(juce::Component* parent, const juce::String& title, const juce::String& message,
              const std::vector<std::pair<juce::String, int>>& buttons, std::function<void(int)> onResult) {
    auto* window = new juce::AlertWindow(title, message, juce::MessageBoxIconType::QuestionIcon, parent);
    for (const auto& [text, value] : buttons)
        window->addButton(text, value, value == 0 ? juce::KeyPress(juce::KeyPress::escapeKey) : juce::KeyPress());
    window->enterModalState(true, juce::ModalCallbackFunction::create([onResult](int result) {
                                if (onResult)
                                    onResult(result);
                            }),
                            true);
}

// Saisie d'un texte (nom, numéro). `onOk` n'est appelé que sur validation.
void askTextAsync(juce::Component* parent, const juce::String& title, const juce::String& message,
                  const juce::String& initialText, std::function<void(const juce::String&)> onOk) {
    auto* window = new juce::AlertWindow(title, message, juce::MessageBoxIconType::NoIcon, parent);
    window->addTextEditor("value", initialText);
    window->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(ui("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    window->enterModalState(true, juce::ModalCallbackFunction::create([window, onOk](int result) {
                                if (result == 1 && onOk)
                                    onOk(window->getTextEditorContents("value"));
                                // La fenêtre est libérée après la fin de son propre callback.
                                juce::MessageManager::callAsync([window] { delete window; });
                            }),
                            false);
}

// Fenêtre du scanner JUCE : liste, scan, exclusion des plugins de la machine.
class ScanWindow final : public juce::DocumentWindow {
public:
    ScanWindow(PluginCatalog& catalog, juce::AudioPluginFormatManager& formats, std::function<void()> onClose)
        : DocumentWindow(ui("Plugins de la machine"), theme::panel, DocumentWindow::closeButton),
          onClose(std::move(onClose)) {
        setUsingNativeTitleBar(true);
        setContentOwned(new juce::PluginListComponent(formats, catalog.list(), catalog.deadMansPedalFile(), nullptr),
                        true);
        setResizable(true, false);
        centreWithSize(760, 520);
        setVisible(true);
    }

    void closeButtonPressed() override { onClose(); }

private:
    std::function<void()> onClose;
};

} // namespace

MainComponent::MainComponent(engine::Engine& engine, RackDocument& document, PluginCatalog& catalog,
                             juce::String audioError, TlmLink* tlm)
    : engine(engine),
      document(document),
      catalog(catalog),
      tlm(tlm),
      grid(document,
           RackGrid::Callbacks{
               .slotClicked = [this](int row, int slot, juce::Component& cell,
                                     bool menu) { onSlotClicked(row, slot, cell, menu); },
               .rowMenuRequested = [this](int row, juce::Component& anchor) { showRowMenu(row, anchor); },
               .rowRenamed       = [this](int row, const std::string& name) { this->document.renameRow(row, name); },
               .stateClicked     = [this](int row, int state, juce::Component& anchor,
                                      bool menu) { onStateClicked(row, state, anchor, menu); },
               .stateAddRequested    = [this](int row) { this->document.addStateFromCurrent(row); },
               .midiChannelRequested = [this](int row, juce::Component& anchor) { showMidiChannelMenu(row, anchor); },
               .inputRequested       = [this](int row, juce::Component& anchor) { showInputMenu(row, anchor); },
               .outputRequested      = [this](int row, juce::Component& anchor) { showOutputMenu(row, anchor); },
               .mixChanged =
                   [this](int row, double volumeDb, double pan) {
                       this->document.setMix(row, volumeDb, pan);
                       if (onTitleChanged)
                           onTitleChanged(windowTitle());
                   },
               .muteToggled = [this](int row) { this->document.setRowMuted(row, ! this->document.isRowMuted(row)); },
               .soloToggled = [this](int row) { this->document.setRowSoloed(row, ! this->document.isRowSoloed(row)); }}),
      audioError(std::move(audioError)) {
    // Un éditeur doit disparaître avant son plugin, quelle que soit l'origine du retrait.
    engine.setProcessorRemovalCallback([this](juce::AudioProcessor& processor) { editors.close(processor); });

    const auto setupButton = [this](juce::TextButton& button, const char* text, const char* tooltip,
                                    std::function<void()> action) {
        button.setButtonText(ui(text));
        button.setTooltip(ui(tooltip));
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    };
    setupButton(newButton, "NOUVEAU", "Nouveau rack (Ctrl+N)", [this] { newRack(); });
    setupButton(openButton, "OUVRIR…", "Ouvrir un rack.json (Ctrl+O)", [this] { openRack(); });
    setupButton(saveButton, "ENREGISTRER",
                "Enregistrer (Ctrl+S) — mémorise aussi les réglages dans l'état actif de chaque ligne. "
                "Ctrl+Maj+S pour enregistrer sous",
                [this] { save(); });
    setupButton(addMidiButton, "+ MIDI", "Ajouter un instrument (entrée MIDI) — 5 lignes au plus",
                [this] { this->document.addRow(InputType::Midi); });
    setupButton(addAudioButton, "+ AUDIO", "Ajouter une entrée audio (guitare, micro…) — 5 lignes au plus",
                [this] { this->document.addRow(InputType::Audio); });
    setupButton(scanButton, "PLUGINS…", "Scanner et gérer les plugins de la machine", [this] { showScanner(); });
    setupButton(rehearsalButton, "RÉPÉTITION",
                "Mode répétition : toutes les lignes sortent sur la sortie commune, avec leur volume et leur pan "
                "de répétition. Désactivé, chaque ligne retrouve sa sortie et son mix de concert.",
                [this] { this->document.setRehearsal(! this->document.isRehearsal()); });
    setupButton(rehearsalOutputButton, "", "Sortie commune du mode répétition",
                [this] { showRehearsalOutputMenu(rehearsalOutputButton); });
    setupButton(manualButton, "À LA MAIN",
                "Réglage à la main : les changements de patch envoyés par TLM sont ignorés (répétition). "
                "Désactivé, chaque ligne reprend le dernier patch demandé par TLM.",
                [this] {
                    if (this->tlm != nullptr)
                        this->tlm->setManual(! this->tlm->isManual());
                    refreshTlm();
                });
    setupButton(audioButton, "CARTE SON…", "Périphériques audio d'entrée et de sortie",
                [this] { showAudioMenu(audioButton); });
    setupButton(bufferButton, "BUFFER", "Taille de buffer : plus petite, moins de latence mais plus de CPU "
                                        "(risque de craquements) ; plus grande, plus stable",
                [this] { showBufferMenu(bufferButton); });

    statusLabel.setColour(juce::Label::textColourId, theme::textDim);
    statusLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(statusLabel);
    tlmLabel.setColour(juce::Label::textColourId, theme::textDim);
    tlmLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(tlmLabel);

    // PANIC : toujours au même endroit, en bas à droite, gros et rouge.
    panicButton.setButtonText("PANIC");
    panicButton.setTooltip(ui("Coupe toutes les notes bloquées et réinitialise les contrôleurs MIDI de toutes les lignes"));
    panicButton.setColour(juce::TextButton::buttonColourId, theme::danger);
    panicButton.setColour(juce::TextButton::textColourOffId, theme::text);
    panicButton.onClick = [this] {
        this->engine.panic();
        panicButton.setButtonText(ui("PANIC ✓"));
        juce::Timer::callAfterDelay(1500, [safe = SafePointer<MainComponent>(this)] {
            if (safe != nullptr)
                safe->panicButton.setButtonText("PANIC");
        });
    };
    addAndMakeVisible(panicButton);

    viewport.setViewedComponent(&grid, false);
    viewport.setScrollBarThickness(10);
    addAndMakeVisible(viewport);

    document.addChangeListener(this);
    catalog.list().addChangeListener(this);

    setWantsKeyboardFocus(true);
    setSize(1180, 640);
    refresh();
    // Vu-mètres et témoins MIDI n'ont de sens qu'avec un device : hors ligne, le
    // relevé ne sert qu'à la marque « modifié » des états, 10 fois par seconde suffit.
    startTimerHz(engine.isRunning() ? 30 : 10);
}

MainComponent::~MainComponent() {
    stopTimer();
    catalog.list().removeChangeListener(this);
    document.removeChangeListener(this);
    engine.setProcessorRemovalCallback(nullptr);
    editors.closeAll();
    scanWindow.reset();
}

// --- Affichage ----------------------------------------------------------------

juce::String MainComponent::windowTitle() const {
    return ui("Tonton Patch Grid — ") + document.displayName() + (document.isDirty() ? " *" : "");
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster*) { refresh(); }

void MainComponent::timerCallback() {
    const bool modifiedChanged = grid.pollLiveStatus([this](int rowIndex) {
        return RackGrid::LiveStatus{engine.midiActivity(rowIndex), document.isStateModified(rowIndex),
                                    engine.takeRowLevel(rowIndex)};
    });
    if (modifiedChanged && onTitleChanged)
        onTitleChanged(windowTitle());
    refreshTlm();
}

void MainComponent::refreshTlm() {
    manualButton.setEnabled(tlm != nullptr && tlm->isListening());
    manualButton.setToggleState(tlm != nullptr && tlm->isManual(), juce::dontSendNotification);
    const auto text = tlm != nullptr ? tlm->statusText() : ui("TLM : désactivé");
    if (tlmLabel.getText() != text)
        tlmLabel.setText(text, juce::dontSendNotification);
    if (tlm != nullptr && tlmLabel.getTooltip() != tlm->recentLog())
        tlmLabel.setTooltip(tlm->recentLog());
}

void MainComponent::refresh() {
    grid.refresh();
    resized();
    refreshTlm();

    const bool canAdd = document.canAddRow();
    addMidiButton.setEnabled(canAdd);
    addAudioButton.setEnabled(canAdd);
    rehearsalButton.setToggleState(document.isRehearsal(), juce::dontSendNotification);
    const auto& rehearsalOutput = document.rack().rehearsal.output;
    rehearsalOutputButton.setButtonText(ui("→ ") + channelsText(rehearsalOutput.channel, rehearsalOutput.channels));

    const int known = catalog.list().getNumTypes();
    statusLabel.setText(audioStatusText() + ui("  ·  ") + juce::String(known) + (known > 1 ? ui(" plugins") : ui(" plugin")),
                        juce::dontSendNotification);
    const auto& info = engine.deviceInfo();
    bufferButton.setButtonText(engine.isRunning() ? ui("BUFFER ") + juce::String(info.blockSize) : ui("BUFFER"));
    audioButton.setTooltip(engine.isRunning() ? ui("Entrée : ") + ui(info.inputDevice) + ui("\nSortie : ") + ui(info.outputDevice)
                                              : ui("Audio indisponible"));

    if (onTitleChanged)
        onTitleChanged(windowTitle());
}

void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(theme::background);
    g.setColour(theme::header);
    g.fillRect(0, 0, getWidth(), kToolbarHeight);
    g.fillRect(0, getHeight() - kBottomBarHeight, getWidth(), kBottomBarHeight);
    g.setColour(theme::outline);
    g.fillRect(0, kToolbarHeight, getWidth(), 1);
    g.fillRect(0, getHeight() - kBottomBarHeight, getWidth(), 1);
}

void MainComponent::resized() {
    auto area    = getLocalBounds();
    auto toolbar = area.removeFromTop(kToolbarHeight).reduced(8, 8);
    auto bottom  = area.removeFromBottom(kBottomBarHeight).reduced(8, 7);
    panicButton.setBounds(bottom.removeFromRight(150));
    bottom.removeFromRight(16);
    tlmLabel.setBounds(bottom.removeFromRight(std::min(340, bottom.getWidth() / 2)));
    statusLabel.setBounds(bottom);

    const auto place = [&toolbar](juce::Component& component, int width, int gapAfter) {
        component.setBounds(toolbar.removeFromLeft(width));
        toolbar.removeFromLeft(gapAfter);
    };
    place(newButton, 84, 6);
    place(openButton, 84, 6);
    place(saveButton, 112, 16);
    place(addMidiButton, 72, 6);
    place(addAudioButton, 80, 16);
    place(scanButton, 92, 16);
    place(rehearsalButton, 104, 0);
    place(rehearsalOutputButton, 60, 16);
    place(manualButton, 96, 16);
    place(audioButton, 110, 6);
    place(bufferButton, 104, 0);

    viewport.setBounds(area.withTrimmedTop(1));
    grid.setSize(std::max(viewport.getMaximumVisibleWidth(), grid.minimumWidth()),
                 std::max(viewport.getMaximumVisibleHeight(), grid.preferredHeight()));
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
    const auto command = juce::ModifierKeys::commandModifier;
    if (key == juce::KeyPress('s', command | juce::ModifierKeys::shiftModifier, 0)) {
        saveAs();
        return true;
    }
    if (key == juce::KeyPress('s', command, 0)) {
        save();
        return true;
    }
    if (key == juce::KeyPress('o', command, 0)) {
        openRack();
        return true;
    }
    if (key == juce::KeyPress('n', command, 0)) {
        newRack();
        return true;
    }
    return false;
}

// --- Gestes de la grille : plugins ------------------------------------------------

void MainComponent::onSlotClicked(int rowIndex, int slotIndex, juce::Component& cell, bool contextMenu) {
    const auto& rows = document.rack().rows;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()))
        return;

    const bool hasPlugin = rows[static_cast<size_t>(rowIndex)].slots[slotIndex].plugin.has_value();
    if (contextMenu && hasPlugin)
        showSlotMenu(rowIndex, slotIndex, cell);
    else if (document.report(rowIndex).slots[slotIndex].status == engine::SlotStatus::Loaded)
        openEditor(rowIndex, slotIndex);
    else
        showPluginMenu(rowIndex, slotIndex, cell);
}

void MainComponent::showPluginMenu(int rowIndex, int slotIndex, juce::Component& anchor) {
    constexpr int kScanItem = 1;
    const auto    types     = catalog.list().getTypes();

    juce::PopupMenu menu;
    if (types.isEmpty()) {
        menu.addItem(kScanItem, ui("Aucun plugin connu : scanner la machine…"));
    } else {
        menu.addSectionHeader(ui("Charger dans le slot ") + juce::String(slotIndex + 1));
        juce::KnownPluginList::addToMenu(menu, types, juce::KnownPluginList::sortByManufacturer);
        menu.addSeparator();
        menu.addItem(kScanItem, ui("Scanner les plugins…"));
    }

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                       [safe = SafePointer<MainComponent>(this), types, rowIndex, slotIndex](int result) {
                           if (safe == nullptr || result == 0)
                               return;
                           if (result == kScanItem) {
                               safe->showScanner();
                               return;
                           }
                           const int index = juce::KnownPluginList::getIndexChosenByMenu(types, result);
                           if (index < 0)
                               return;

                           safe->document.loadPlugin(rowIndex, slotIndex, types[index]);
                           const auto& slot = safe->document.report(rowIndex).slots[slotIndex];
                           if (slot.status == engine::SlotStatus::Failed)
                               safe->showError(ui("Chargement impossible"), ui(slot.error));
                       });
}

void MainComponent::showSlotMenu(int rowIndex, int slotIndex, juce::Component& anchor) {
    enum { kEdit = 1, kBypass, kMoveLeft, kMoveRight, kReplace, kRemove };
    const bool loaded   = document.report(rowIndex).slots[slotIndex].status == engine::SlotStatus::Loaded;
    const bool bypassed = document.isSlotBypassed(rowIndex, slotIndex);

    juce::PopupMenu menu;
    menu.addItem(kEdit, ui("Ouvrir l'éditeur"), loaded);
    menu.addItem(kBypass, ui("Bypass"), loaded, bypassed);
    menu.addSeparator();
    menu.addItem(kMoveLeft, ui("◀  Décaler à gauche"), slotIndex > 0);
    menu.addItem(kMoveRight, ui("▶  Décaler à droite"), slotIndex < kColumnCount - 1);
    menu.addSeparator();
    menu.addItem(kReplace, ui("Remplacer…"));
    menu.addSeparator();
    menu.addItem(kRemove, ui("Retirer le plugin"));

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                       [safe = SafePointer<MainComponent>(this), cell = SafePointer<juce::Component>(&anchor), rowIndex,
                        slotIndex, bypassed](int result) {
                           if (safe == nullptr)
                               return;
                           switch (result) {
                               case kEdit:
                                   safe->openEditor(rowIndex, slotIndex);
                                   break;
                               case kBypass:
                                   safe->document.setSlotBypassed(rowIndex, slotIndex, ! bypassed);
                                   break;
                               case kMoveLeft:
                                   safe->document.moveSlot(rowIndex, slotIndex, -1);
                                   break;
                               case kMoveRight:
                                   safe->document.moveSlot(rowIndex, slotIndex, +1);
                                   break;
                               case kReplace:
                                   if (cell != nullptr)
                                       safe->showPluginMenu(rowIndex, slotIndex, *cell);
                                   break;
                               case kRemove:
                                   safe->document.clearSlot(rowIndex, slotIndex);
                                   break;
                               default:
                                   break;
                           }
                       });
}

void MainComponent::showRowMenu(int rowIndex, juce::Component& anchor) {
    const auto& rows = document.rack().rows;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()))
        return;
    const Row& row = rows[static_cast<size_t>(rowIndex)];

    enum { kInputMidi = 1, kInputMono, kInputStereo, kRelay, kRemove };

    const bool      isAudio = row.input.type == InputType::Audio;
    juce::PopupMenu inputs;
    inputs.addItem(kInputMidi, ui("MIDI (instrument)"), true, ! isAudio);
    inputs.addItem(kInputMono, ui("Audio mono"), true, isAudio && row.input.channels == 1);
    inputs.addItem(kInputStereo, ui("Audio stéréo"), true, isAudio && row.input.channels == 2);

    juce::PopupMenu menu;
    menu.addSectionHeader(ui(row.name));
    menu.addSubMenu(ui("Type d'entrée"), inputs);
    menu.addItem(kRelay, ui("Relayer le Program Change aux plugins"), true, row.relayProgramChange);
    menu.addSeparator();
    menu.addItem(kRemove, ui("Supprimer la ligne…"));

    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&anchor),
        [safe = SafePointer<MainComponent>(this), rowIndex, relay = row.relayProgramChange, name = ui(row.name),
         channel = row.input.channel](int result) {
            if (safe == nullptr || result == 0)
                return;
            auto& doc = safe->document;
            switch (result) {
                case kInputMidi:
                    doc.setInput(rowIndex, InputType::Midi, 1, channel);
                    break;
                case kInputMono:
                    doc.setInput(rowIndex, InputType::Audio, 1, channel);
                    break;
                case kInputStereo:
                    doc.setInput(rowIndex, InputType::Audio, 2, channel);
                    break;
                case kRelay:
                    doc.setRelayProgramChange(rowIndex, ! relay);
                    break;
                case kRemove:
                    askAsync(safe.getComponent(), ui("Supprimer la ligne"),
                             ui("Supprimer « ") + name + ui(" » et décharger ses plugins ?"),
                             {{ui("Supprimer"), 1}, {ui("Annuler"), 0}}, [safe, rowIndex](int answer) {
                                 if (safe != nullptr && answer == 1)
                                     safe->document.removeRow(rowIndex);
                             });
                    break;
                default:
                    break;
            }
        });
}

// --- Routage ----------------------------------------------------------------------

void MainComponent::showMidiChannelMenu(int rowIndex, juce::Component& anchor) {
    const auto& rows = document.rack().rows;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()))
        return;
    const Row& row = rows[static_cast<size_t>(rowIndex)];

    juce::PopupMenu menu;
    menu.addSectionHeader(ui("Canal MIDI de « ") + ui(row.name) + ui(" »"));
    for (int channel = 1; channel <= 16; ++channel)
        menu.addItem(channel, ui("Canal ") + juce::String(channel).paddedLeft('0', 2), true, row.midiChannel == channel);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                       [safe = SafePointer<MainComponent>(this), rowIndex](int result) {
                           if (safe != nullptr && result > 0)
                               safe->document.setMidiChannel(rowIndex, result);
                       });
}

void MainComponent::showInputMenu(int rowIndex, juce::Component& anchor) {
    const auto& rows = document.rack().rows;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()))
        return;
    const Row& row = rows[static_cast<size_t>(rowIndex)];

    showChannelMenu(anchor, ui("Entrée de « ") + ui(row.name) + ui(" »"), physicalChannelCount(true),
                    row.input.channel, row.input.channels,
                    [safe = SafePointer<MainComponent>(this), rowIndex](int channel, int channels) {
                        if (safe != nullptr)
                            safe->document.setInput(rowIndex, InputType::Audio, channels, channel);
                    });
}

void MainComponent::showOutputMenu(int rowIndex, juce::Component& anchor) {
    const auto& rows = document.rack().rows;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()))
        return;
    const Row& row = rows[static_cast<size_t>(rowIndex)];

    showChannelMenu(anchor, ui("Sortie de concert de « ") + ui(row.name) + ui(" »"), physicalChannelCount(false),
                    row.output.channel, row.output.channels,
                    [safe = SafePointer<MainComponent>(this), rowIndex](int channel, int channels) {
                        if (safe != nullptr)
                            safe->document.setOutput(rowIndex, channel, channels);
                    });
}

void MainComponent::showRehearsalOutputMenu(juce::Component& anchor) {
    const auto& output = document.rack().rehearsal.output;
    showChannelMenu(anchor, ui("Sortie commune en répétition"), physicalChannelCount(false), output.channel,
                    output.channels, [safe = SafePointer<MainComponent>(this)](int channel, int channels) {
                        if (safe != nullptr)
                            safe->document.setRehearsalOutput(channel, channels);
                    });
}

void MainComponent::showChannelMenu(juce::Component& anchor, const juce::String& title, int count, int channel,
                                    int channels, std::function<void(int channel, int channels)> onChosen) {
    enum { kSingleBase = 1000, kPairBase = 2000 };

    juce::PopupMenu menu;
    menu.addSectionHeader(title);
    menu.addSectionHeader(ui("Unique (mono)"));
    for (int c = 1; c <= count; ++c)
        menu.addItem(kSingleBase + c, juce::String(c), true, channels == 1 && channel == c);
    menu.addSectionHeader(ui("Paire (stéréo)"));
    for (int c = 1; c < count; c += 2)
        menu.addItem(kPairBase + c, channelsText(c, 2), true, channels == 2 && channel == c);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                       [safe = SafePointer<MainComponent>(this), onChosen = std::move(onChosen)](int result) {
                           if (safe == nullptr || result <= 0)
                               return;
                           if (result >= kPairBase)
                               onChosen(result - kPairBase, 2);
                           else if (result >= kSingleBase)
                               onChosen(result - kSingleBase, 1);
                       });
}

// --- Carte son --------------------------------------------------------------------

juce::String MainComponent::audioStatusText() const {
    if (! engine.isRunning())
        return audioError.isEmpty() ? ui("Sans audio") : ui("Sans audio : ") + audioError;
    const auto& info = engine.deviceInfo();
    return ui(info.type) + ui("  ·  ") + juce::String(juce::roundToInt(info.sampleRate)) + ui(" Hz  ·  ")
           + juce::String(1000.0 * info.blockSize / info.sampleRate, 1) + ui(" ms");
}

void MainComponent::showBufferMenu(juce::Component& anchor) {
    if (! engine.isRunning()) {
        showError(ui("Buffer"), audioStatusText());
        return;
    }
    constexpr int kAutomatic = 1;
    const auto&   info       = engine.deviceInfo();
    const auto    latency    = [&info](int samples) {
        return juce::String(1000.0 * samples / info.sampleRate, 1) + ui(" ms");
    };

    juce::PopupMenu menu;
    menu.addSectionHeader(ui("Taille de buffer (latence d'un buffer)"));
    for (const int samples : engine::kBufferSizes)
        menu.addItem(samples, juce::String(samples) + ui("  —  ") + latency(samples), true,
                     info.requestedBufferSize == samples);
    menu.addSeparator();
    menu.addItem(kAutomatic, ui("Réglage du serveur audio"), true, info.requestedBufferSize == 0);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                       [safe = SafePointer<MainComponent>(this)](int result) {
                           if (safe != nullptr && result > 0)
                               safe->changeBufferSize(result == kAutomatic ? 0 : result);
                       });
}

void MainComponent::changeBufferSize(int samples) {
    std::string error;
    const bool  ok = engine.setBufferSize(document.rack(), samples, error);
    if (ok)
        saveLocalSettings();
    document.refreshRouting();
    refresh();
    if (! ok)
        showError(ui("Buffer"), ui(error));
}

void MainComponent::saveLocalSettings() const {
    const auto& info = engine.deviceInfo();
    LocalSettings{info.inputDevice, info.outputDevice, info.requestedBufferSize}.save();
}

void MainComponent::showAudioMenu(juce::Component& anchor) {
    if (! engine.isRunning()) {
        showError(ui("Carte son"), audioStatusText());
        return;
    }
    enum { kInputBase = 1000, kOutputBase = 2000 };

    const auto  inputs  = engine.audioDevices(true);
    const auto  outputs = engine.audioDevices(false);
    const auto& info    = engine.deviceInfo();

    // « Focusrite Scarlett 2i2 0 — 2 entrées » : le nombre de canaux aide à
    // repérer le périphérique qui porte toutes les entrées de la carte.
    const auto label = [](const engine::AudioDevice& device, bool input) {
        const int channels = input ? device.captureChannels : device.playbackChannels;
        if (channels == 0)
            return ui(device.name);
        return ui(device.name) + ui("  —  ") + juce::String(channels)
               + (input ? (channels > 1 ? ui(" entrées") : ui(" entrée")) : (channels > 1 ? ui(" sorties") : ui(" sortie")));
    };

    juce::PopupMenu menu;
    menu.addSectionHeader(ui("Entrée audio"));
    for (size_t i = 0; i < inputs.size(); ++i)
        menu.addItem(kInputBase + static_cast<int>(i), label(inputs[i], true), true,
                     inputs[i].name == info.inputDevice);
    menu.addSectionHeader(ui("Sortie audio"));
    for (size_t i = 0; i < outputs.size(); ++i)
        menu.addItem(kOutputBase + static_cast<int>(i), label(outputs[i], false), true,
                     outputs[i].name == info.outputDevice);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                       [safe = SafePointer<MainComponent>(this), inputs, outputs](int result) {
                           if (safe == nullptr || result <= 0)
                               return;
                           auto input  = safe->engine.deviceInfo().inputDevice;
                           auto output = safe->engine.deviceInfo().outputDevice;
                           if (result >= kOutputBase)
                               output = outputs[static_cast<size_t>(result - kOutputBase)].name;
                           else
                               input = inputs[static_cast<size_t>(result - kInputBase)].name;
                           safe->changeAudioDevices(input, output);
                       });
}

void MainComponent::changeAudioDevices(const std::string& inputDevice, const std::string& outputDevice) {
    std::string error;
    const bool  ok = engine.setAudioDevices(document.rack(), inputDevice, outputDevice, error);
    if (ok)
        saveLocalSettings();
    document.refreshRouting(); // Canaux disponibles : avertissements des lignes
    refresh();
    if (! ok)
        showError(ui("Carte son"), ui(error));
}

int MainComponent::physicalChannelCount(bool inputs) const {
    const auto& info      = engine.deviceInfo();
    const int   available = inputs ? info.availableInputs : info.availableOutputs;
    return available > 0 ? available : 8;
}

void MainComponent::openEditor(int rowIndex, int slotIndex) {
    auto* processor = engine.slotProcessor(rowIndex, slotIndex);
    if (processor == nullptr)
        return;
    const auto& row = document.rack().rows[static_cast<size_t>(rowIndex)];
    editors.open(*processor, ui(row.name) + ui(" · slot ") + juce::String(slotIndex + 1) + ui(" · ") + processor->getName());
}

// --- Gestes de la grille : états --------------------------------------------------

void MainComponent::onStateClicked(int rowIndex, int stateIndex, juce::Component& anchor, bool contextMenu) {
    const auto& rows = document.rack().rows;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()))
        return;
    const auto& states = rows[static_cast<size_t>(rowIndex)].states;
    if (stateIndex < 0 || stateIndex >= static_cast<int>(states.size()))
        return;

    const auto& stateId = states[static_cast<size_t>(stateIndex)].id;
    if (contextMenu)
        showStateMenu(rowIndex, stateId, anchor);
    else
        document.selectState(rowIndex, stateId);
}

void MainComponent::showStateMenu(int rowIndex, const std::string& stateId, juce::Component& anchor) {
    const auto& row   = document.rack().rows[static_cast<size_t>(rowIndex)];
    const auto* state = findState(row, stateId);
    if (state == nullptr)
        return;
    const bool active = row.activeState == stateId;

    enum { kRecall = 1, kUpdate, kRename, kModeParams, kModeOpaque, kRemove };

    juce::PopupMenu modes;
    modes.addItem(kModeParams, ui("Paramètres — instantané, sans coupure"), active, state->recall == RecallMode::Params);
    modes.addItem(kModeOpaque, ui("Patch complet — fidèle, court fondu"), active, state->recall == RecallMode::Opaque);

    juce::PopupMenu menu;
    menu.addSectionHeader(ui(state->name));
    menu.addItem(kRecall, ui("Rappeler"));
    menu.addItem(kUpdate, ui("Mémoriser les réglages actuels"));
    menu.addSeparator();
    menu.addItem(kRename, ui("Renommer…"));
    menu.addSubMenu(active ? ui("Mode de rappel") : ui("Mode de rappel (sur l'état actif)"), modes);
    menu.addSeparator();
    menu.addItem(kRemove, ui("Supprimer l'état…"));

    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&anchor),
        [safe = SafePointer<MainComponent>(this), rowIndex, stateId, name = ui(state->name)](int result) {
            if (safe == nullptr || result == 0)
                return;
            auto& doc = safe->document;
            switch (result) {
                case kRecall:
                    doc.selectState(rowIndex, stateId);
                    break;
                case kUpdate:
                    doc.updateState(rowIndex, stateId);
                    break;
                case kModeParams:
                    doc.setStateRecallMode(rowIndex, stateId, RecallMode::Params);
                    break;
                case kModeOpaque:
                    doc.setStateRecallMode(rowIndex, stateId, RecallMode::Opaque);
                    break;
                case kRename:
                    askTextAsync(safe.getComponent(), ui("Renommer l'état"), ui("Nouveau nom :"), name,
                                 [safe, rowIndex, stateId](const juce::String& text) {
                                     if (safe != nullptr && text.trim().isNotEmpty())
                                         safe->document.renameState(rowIndex, stateId, text.trim().toStdString());
                                 });
                    break;
                case kRemove:
                    askAsync(safe.getComponent(), ui("Supprimer l'état"), ui("Supprimer l'état « ") + name + ui(" » ?"),
                             {{ui("Supprimer"), 1}, {ui("Annuler"), 0}}, [safe, rowIndex, stateId](int answer) {
                                 if (safe != nullptr && answer == 1)
                                     safe->document.removeState(rowIndex, stateId);
                             });
                    break;
                default:
                    break;
            }
        });
}

// --- Fichiers et catalogue ------------------------------------------------------

juce::File MainComponent::browseDirectory() const {
    if (document.file() != juce::File())
        return document.file().getParentDirectory();
    return juce::File::getSpecialLocation(juce::File::userHomeDirectory);
}

void MainComponent::confirmDiscard(std::function<void()> action) {
    if (! document.isDirty()) {
        action();
        return;
    }
    askAsync(this, ui("Modifications non enregistrées"),
             ui("Enregistrer « ") + document.displayName() + ui(" » avant de continuer ?"),
             {{ui("Enregistrer"), 1}, {ui("Ne pas enregistrer"), 2}, {ui("Annuler"), 0}},
             [safe = SafePointer<MainComponent>(this), action](int result) {
                 if (safe == nullptr)
                     return;
                 if (result == 1)
                     safe->save(action);
                 else if (result == 2)
                     action();
             });
}

void MainComponent::showError(const juce::String& title, const juce::String& message) {
    askAsync(this, title, message, {{"OK", 0}}, {});
}

void MainComponent::newRack() {
    confirmDiscard([safe = SafePointer<MainComponent>(this)] {
        if (safe != nullptr)
            safe->document.newRack();
    });
}

void MainComponent::openRack() {
    confirmDiscard([safe = SafePointer<MainComponent>(this)] {
        if (safe == nullptr)
            return;
        safe->chooser = std::make_unique<juce::FileChooser>(ui("Ouvrir un rack"), safe->browseDirectory(), "*.json");
        safe->chooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& fileChooser) {
                const auto file = fileChooser.getResult();
                if (safe == nullptr || file == juce::File())
                    return;
                std::string error;
                if (! safe->document.open(file, error))
                    safe->showError(ui("Ouverture impossible"), ui(error));
            });
    });
}

void MainComponent::save(std::function<void()> onSaved) {
    if (document.file() == juce::File()) {
        saveAs(std::move(onSaved));
        return;
    }
    std::string error;
    if (! document.saveAs(document.file(), error)) {
        showError(ui("Enregistrement impossible"), ui(error));
        return;
    }
    if (onSaved)
        onSaved();
}

void MainComponent::saveAs(std::function<void()> onSaved) {
    const auto initial = document.file() != juce::File() ? document.file() : browseDirectory().getChildFile("rack.json");
    chooser = std::make_unique<juce::FileChooser>(ui("Enregistrer le rack"), initial, "*.json");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::warnAboutOverwriting,
                         [safe = SafePointer<MainComponent>(this), onSaved](const juce::FileChooser& fileChooser) {
                             auto file = fileChooser.getResult();
                             if (safe == nullptr || file == juce::File())
                                 return;
                             if (! file.hasFileExtension("json"))
                                 file = file.withFileExtension("json");
                             std::string error;
                             if (! safe->document.saveAs(file, error)) {
                                 safe->showError(ui("Enregistrement impossible"), ui(error));
                                 return;
                             }
                             if (onSaved)
                                 onSaved();
                         });
}

void MainComponent::showScanner() {
    if (scanWindow != nullptr) {
        scanWindow->toFront(true);
        return;
    }
    // Fermeture différée : la fenêtre ne peut pas se détruire depuis son propre bouton.
    scanWindow = std::make_unique<ScanWindow>(catalog, engine.pluginFormats(), [safe = SafePointer<MainComponent>(this)] {
        juce::MessageManager::callAsync([safe] {
            if (safe != nullptr)
                safe->scanWindow.reset();
        });
    });
}

} // namespace up::app
