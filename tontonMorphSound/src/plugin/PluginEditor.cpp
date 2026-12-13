#include "plugin/PluginEditor.h"

#include "core/CapturePlan.h"
#include "plugin/InstrumentLibrary.h"

namespace
{

const juce::Colour kBackground (0xff1c1d21);
const juce::Colour kPanel (0xff26282e);
const juce::Colour kAccent (0xffe8a33d); // ambre « orgue vintage »
const juce::Colour kText (0xffe6e6e6);
const juce::Colour kDim (0xff9a9ca3);

bool isAudioFile (const juce::File& f)
{
    return f.hasFileExtension ("wav;aif;aiff;flac");
}

juce::String formatDuration (double seconds)
{
    const int total = juce::roundToInt (seconds);
    return juce::String (total / 60) + " min " + juce::String (total % 60).paddedLeft ('0', 2) + " s";
}

void drawSection (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title)
{
    g.setColour (kPanel);
    g.fillRoundedRectangle (area.toFloat(), 6.0f);
    g.setColour (kAccent);
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText (title.toUpperCase(), area.reduced (12, 8).removeFromTop (16), juce::Justification::left);
}

} // namespace

// --- MidiDragSource ---------------------------------------------------------------

void MidiDragSource::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (kAccent.withAlpha (dragging ? 0.35f : 0.12f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (kAccent);
    g.drawRoundedRectangle (r, 4.0f, 1.0f);
    g.setFont (juce::FontOptions (13.0f));
    g.drawText ("Glisser le MIDI vers le DAW", getLocalBounds(), juce::Justification::centred);
}

void MidiDragSource::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6)
        return;

    const auto plan = processor.currentCapturePlan();
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("tontonMorphSound-capture-" + juce::String (plan.profileId)
                                         + (plan.morphLayer ? "-modwheel" : "") + ".mid");
    if (! processor.writeCaptureMidi (file))
        return;

    dragging = true;
    repaint();
    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this,
                                                               [safe = juce::Component::SafePointer<MidiDragSource> (this)]
                                                               {
                                                                   if (safe != nullptr)
                                                                   {
                                                                       safe->dragging = false;
                                                                       safe->repaint();
                                                                   }
                                                               });
}

// --- Éditeur -----------------------------------------------------------------------

TontonMorphSoundEditor::TontonMorphSoundEditor (TontonMorphSoundProcessor& p)
    : AudioProcessorEditor (&p), processor (p), midiDrag (p)
{
    lookAndFeel.setColourScheme ({ kBackground, kPanel, kPanel.brighter (0.1f), kDim, kText, kAccent,
                                   juce::Colours::black, kAccent, kText });
    lookAndFeel.setColour (juce::Slider::rotarySliderFillColourId, kAccent);
    lookAndFeel.setColour (juce::Slider::rotarySliderOutlineColourId, kBackground);
    lookAndFeel.setColour (juce::Slider::thumbColourId, kText);
    lookAndFeel.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    lookAndFeel.setColour (juce::ProgressBar::foregroundColourId, kAccent);
    setLookAndFeel (&lookAndFeel);

    // --- Capture
    int itemId = 1;
    for (const auto& id : tms::CapturePlan::profileIds())
        profileBox.addItem (tms::CapturePlan::profileLabel (id), itemId++);
    const auto ids = tms::CapturePlan::profileIds();
    for (size_t i = 0; i < ids.size(); ++i)
        if (processor.getCaptureProfile() == juce::String (ids[i]))
            profileBox.setSelectedId ((int) i + 1, juce::dontSendNotification);
    morphToggle.setToggleState (processor.getCaptureMorph(), juce::dontSendNotification);
    profileBox.onChange = [this] { profileChanged(); };
    morphToggle.onClick = [this] { profileChanged(); };
    exportMidiButton.onClick = [this] { exportMidi(); };
    planInfo.setColour (juce::Label::textColourId, kDim);
    planInfo.setFont (juce::FontOptions (13.0f));
    for (juce::Component* c : { (juce::Component*) &profileBox, (juce::Component*) &morphToggle,
                                (juce::Component*) &planInfo, (juce::Component*) &exportMidiButton,
                                (juce::Component*) &midiDrag })
        addAndMakeVisible (c);

    // --- Banque + apprentissage
    for (int k = 0; k < TontonMorphSoundProcessor::kBankSize; ++k)
    {
        auto& b = slotButtons[(size_t) k];
        b.setClickingTogglesState (false);
        b.setColour (juce::TextButton::buttonOnColourId, kAccent);
        b.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        b.onClick = [this, k] { processor.selectSlot (k); };
        addAndMakeVisible (b);
    }
    clearButton.onClick = [this] { processor.clearSelectedSlot(); };
    addAndMakeVisible (clearButton);
    rootLabel.setFont (juce::FontOptions (12.0f));
    rootLabel.setColour (juce::Label::textColourId, kDim);
    addAndMakeVisible (rootLabel);

    analyzeButton.onClick = [this] { chooseWav(); };
    openButton.onClick = [this] { chooseInstrument(); };
    instrumentLabel.setFont (juce::FontOptions (17.0f, juce::Font::bold));
    instrumentLabel.setColour (juce::Label::textColourId, kText);
    statusLabel.setFont (juce::FontOptions (13.0f));
    statusLabel.setColour (juce::Label::textColourId, kDim);
    detailsBox.setMultiLine (true);
    detailsBox.setReadOnly (true);
    detailsBox.setScrollbarsShown (true);
    detailsBox.setCaretVisible (false);
    detailsBox.setFont (juce::FontOptions (13.0f));
    detailsBox.setColour (juce::TextEditor::backgroundColourId, kBackground);
    detailsBox.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    for (juce::Component* c : { (juce::Component*) &analyzeButton, (juce::Component*) &openButton,
                                (juce::Component*) &progressBar, (juce::Component*) &statusLabel,
                                (juce::Component*) &instrumentLabel, (juce::Component*) &detailsBox })
        addAndMakeVisible (c);

    // --- Jeu
    setupKnob (gainKnob, gainLabel, "Volume", "gain", gainAttachment);
    setupKnob (morphKnob, morphLabel, "Morph", "morph", morphAttachment);
    setupKnob (velKnob, velLabel, "Vélocité"_u8, "velsens", velAttachment);
    setupKnob (bendKnob, bendLabel, "Pitch bend", "bendrange", bendAttachment);

    profileChanged();
    timerCallback();
    setSize (720, 640);
    startTimerHz (10);
}

TontonMorphSoundEditor::~TontonMorphSoundEditor()
{
    setLookAndFeel (nullptr);
}

void TontonMorphSoundEditor::setupKnob (juce::Slider& slider, juce::Label& label, const juce::String& text,
                                        const juce::String& paramId, std::unique_ptr<SliderAttachment>& attachment)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
    label.setText (text, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    label.setColour (juce::Label::textColourId, kDim);
    addAndMakeVisible (slider);
    addAndMakeVisible (label);
    attachment = std::make_unique<SliderAttachment> (processor.parameters, paramId, slider);
}

void TontonMorphSoundEditor::profileChanged()
{
    const auto ids = tms::CapturePlan::profileIds();
    const int index = juce::jlimit (0, (int) ids.size() - 1, profileBox.getSelectedId() - 1);
    processor.setCaptureProfile (ids[(size_t) index], morphToggle.getToggleState());

    const auto plan = processor.currentCapturePlan();
    juce::String velocities;
    for (int v : plan.velocities)
        velocities << (velocities.isEmpty() ? "" : "/") << v;
    planInfo.setText (juce::String ((int) plan.notes().size()) + " notes (" + juce::MidiMessage::getMidiNoteName (plan.lowNote, true, true, 3)
                          + " à "_u8 + juce::MidiMessage::getMidiNoteName (plan.highNote, true, true, 3) + ", vél. "_u8 + velocities
                          + ") - durée "_u8 + formatDuration (plan.totalDuration())
                          + ". Enregistre en démarrant au début du clip, tempo du fichier."_u8,
                      juce::dontSendNotification);
}

void TontonMorphSoundEditor::exportMidi()
{
    const auto plan = processor.currentCapturePlan();
    const auto defaultFile = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                 .getChildFile ("tontonMorphSound-capture-" + juce::String (plan.profileId)
                                                + (plan.morphLayer ? "-modwheel" : "") + ".mid");
    chooser = std::make_unique<juce::FileChooser> ("Exporter le MIDI de capture", defaultFile, "*.mid");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              if (! processor.writeCaptureMidi (file.withFileExtension ("mid")))
                                  statusLabel.setText ("Impossible d'écrire "_u8 + file.getFullPathName(), juce::dontSendNotification);
                          });
}

void TontonMorphSoundEditor::chooseWav()
{
    chooser = std::make_unique<juce::FileChooser> ("Choisir l'enregistrement de capture", juce::File(), "*.wav;*.aif;*.aiff;*.flac");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc) { openFile (fc.getResult()); });
}

void TontonMorphSoundEditor::chooseInstrument()
{
    chooser = std::make_unique<juce::FileChooser> ("Ouvrir un instrument", juce::File(), "*.tms");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc) { openFile (fc.getResult()); });
}

void TontonMorphSoundEditor::openFile (const juce::File& file)
{
    if (! file.existsAsFile())
        return;
    if (file.hasFileExtension ("tms"))
        processor.loadInstrumentAsync (file);
    else if (isAudioFile (file))
        processor.analyzeWavAsync (file);
}

bool TontonMorphSoundEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File (f).hasFileExtension ("tms") || isAudioFile (juce::File (f)))
            return true;
    return false;
}

void TontonMorphSoundEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dropHighlight = false;
    repaint();
    if (! files.isEmpty())
        openFile (juce::File (files[0]));
}

void TontonMorphSoundEditor::timerCallback()
{
    const auto s = processor.getStatus();
    progressValue = s.busy ? (double) s.progress : 0.0;
    progressBar.setVisible (s.busy);
    analyzeButton.setEnabled (! s.busy);
    openButton.setEnabled (! s.busy);
    statusLabel.setText (s.message, juce::dontSendNotification);

    const int selected = processor.selectedSlot();
    const auto& slot = s.slots[(size_t) selected];
    for (int k = 0; k < TontonMorphSoundProcessor::kBankSize; ++k)
    {
        const auto& info = s.slots[(size_t) k];
        auto& b = slotButtons[(size_t) k];
        const auto label = juce::String (k + 1) + (info.name.isNotEmpty() ? " " + info.name : juce::String());
        if (b.getButtonText() != label)
            b.setButtonText (label);
        b.setToggleState (k == selected, juce::dontSendNotification);
        b.setTooltip (info.error.isNotEmpty() ? info.error : info.path);
    }
    clearButton.setEnabled (! s.busy && (slot.name.isNotEmpty() || slot.reference.isNotEmpty()));
    rootLabel.setText ("RAM banque : " + juce::String (static_cast<double> (s.totalBytes) / (1024.0 * 1024.0), 1)
                           + " Mo   -   " + tms::library::describeActiveRoot(),
                       juce::dontSendNotification);

    instrumentLabel.setText (juce::String (selected + 1) + ". "
                                 + (slot.name.isNotEmpty() ? slot.name : juce::String ("(vide)")),
                             juce::dontSendNotification);
    morphKnob.setEnabled (slot.hasMorphLayer);
    morphLabel.setEnabled (slot.hasMorphLayer);

    const auto details = slot.error.isNotEmpty() ? slot.error
                         : slot.path.isEmpty() ? juce::String()
                                               : slot.reference + "\n" + slot.details;
    if (details != lastDetails)
    {
        lastDetails = details;
        detailsBox.setText (details, false);
    }
}

void TontonMorphSoundEditor::paint (juce::Graphics& g)
{
    g.fillAll (kBackground);

    g.setColour (kText);
    g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    g.drawText ("tontonMorphSound", 16, 10, 300, 30, juce::Justification::left);
    g.setColour (kDim);
    g.setFont (juce::FontOptions (13.0f));
    g.drawText ("sampler d'imitation - mono", getWidth() - 316, 10, 300, 30, juce::Justification::right);

    drawSection (g, captureArea, "1. Capture");
    drawSection (g, learnArea, "2. Banque d'instruments");
    drawSection (g, playArea, "3. Jeu");

    if (dropHighlight)
    {
        g.setColour (kAccent.withAlpha (0.15f));
        g.fillRoundedRectangle (learnArea.toFloat(), 6.0f);
        g.setColour (kAccent);
        g.drawRoundedRectangle (learnArea.toFloat().reduced (1.0f), 6.0f, 2.0f);
    }
}

void TontonMorphSoundEditor::resized()
{
    auto area = getLocalBounds().reduced (12);
    area.removeFromTop (36);

    captureArea = area.removeFromTop (128);
    area.removeFromTop (10);
    playArea = area.removeFromBottom (150);
    area.removeFromBottom (10);
    learnArea = area;

    {
        auto r = captureArea.reduced (12, 8);
        r.removeFromTop (22);
        auto row = r.removeFromTop (28);
        profileBox.setBounds (row.removeFromLeft (170));
        row.removeFromLeft (12);
        morphToggle.setBounds (row);
        r.removeFromTop (4);
        planInfo.setBounds (r.removeFromTop (34));
        r.removeFromTop (4);
        auto buttons = r.removeFromTop (26);
        exportMidiButton.setBounds (buttons.removeFromLeft (170));
        buttons.removeFromLeft (12);
        midiDrag.setBounds (buttons.removeFromLeft (220));
    }
    {
        auto r = learnArea.reduced (12, 8);
        r.removeFromTop (22);
        auto slotsRow = r.removeFromTop (28);
        clearButton.setBounds (slotsRow.removeFromRight (70));
        slotsRow.removeFromRight (8);
        const int slotWidth = slotsRow.getWidth() / TontonMorphSoundProcessor::kBankSize;
        for (auto& b : slotButtons)
            b.setBounds (slotsRow.removeFromLeft (slotWidth).reduced (2, 0));
        r.removeFromTop (6);
        auto row = r.removeFromTop (28);
        analyzeButton.setBounds (row.removeFromLeft (170));
        row.removeFromLeft (12);
        openButton.setBounds (row.removeFromLeft (170));
        row.removeFromLeft (12);
        progressBar.setBounds (row);
        r.removeFromTop (4);
        rootLabel.setBounds (r.removeFromTop (18));
        statusLabel.setBounds (r.removeFromTop (20));
        instrumentLabel.setBounds (r.removeFromTop (24));
        detailsBox.setBounds (r);
    }
    {
        auto r = playArea.reduced (12, 8);
        r.removeFromTop (20);
        const int w = r.getWidth() / 4;
        juce::Slider* knobs[] = { &gainKnob, &morphKnob, &velKnob, &bendKnob };
        juce::Label* labels[] = { &gainLabel, &morphLabel, &velLabel, &bendLabel };
        for (int i = 0; i < 4; ++i)
        {
            auto cell = r.removeFromLeft (w);
            labels[i]->setBounds (cell.removeFromTop (16));
            knobs[i]->setBounds (cell.withSizeKeepingCentre (100, cell.getHeight()));
        }
    }
}
