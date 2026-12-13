#pragma once

#include "plugin/PluginProcessor.h"

#include <juce_audio_utils/juce_audio_utils.h>

// Zone « glisser le MIDI vers le DAW » : écrit le fichier de capture dans un
// dossier temporaire et lance un glisser-déposer externe.
class MidiDragSource : public juce::Component
{
public:
    explicit MidiDragSource (TontonMorphSoundProcessor& p) : processor (p) {}
    void paint (juce::Graphics& g) override;
    void mouseDrag (const juce::MouseEvent& e) override;

private:
    TontonMorphSoundProcessor& processor;
    bool dragging = false;
};

class TontonMorphSoundEditor : public juce::AudioProcessorEditor,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer
{
public:
    explicit TontonMorphSoundEditor (TontonMorphSoundProcessor&);
    ~TontonMorphSoundEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dropHighlight = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dropHighlight = false; repaint(); }

private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    void timerCallback() override;
    void profileChanged();
    void exportMidi();
    void chooseWav();
    void chooseInstrument();
    void openFile (const juce::File& file);
    void setupKnob (juce::Slider& slider, juce::Label& label, const juce::String& text, const juce::String& paramId,
                    std::unique_ptr<SliderAttachment>& attachment);

    TontonMorphSoundProcessor& processor;
    juce::LookAndFeel_V4 lookAndFeel;
    juce::TooltipWindow tooltips { this };

    juce::ComboBox profileBox;
    juce::ToggleButton morphToggle { "Couche mod wheel (2e passe CC1 = 127)" };
    juce::Label planInfo;
    juce::TextButton exportMidiButton { "Exporter le MIDI..." };
    MidiDragSource midiDrag;

    std::array<juce::TextButton, TontonMorphSoundProcessor::kBankSize> slotButtons;
    juce::TextButton clearButton { "Vider" };
    juce::Label rootLabel;
    juce::TextButton analyzeButton { "Analyser un WAV..." };
    juce::TextButton openButton { "Ouvrir un instrument..." };
    double progressValue = 0.0;
    juce::ProgressBar progressBar { progressValue };
    juce::Label statusLabel;
    juce::Label instrumentLabel;
    juce::TextEditor detailsBox;

    juce::Slider gainKnob, morphKnob, velKnob, bendKnob;
    juce::Label gainLabel, morphLabel, velLabel, bendLabel;
    std::unique_ptr<SliderAttachment> gainAttachment, morphAttachment, velAttachment, bendAttachment;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::String lastDetails;
    bool dropHighlight = false;

    juce::Rectangle<int> captureArea, learnArea, playArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TontonMorphSoundEditor)
};
