#pragma once

#include <JuceHeader.h>

class Editor final : public juce::GenericAudioProcessorEditor, private juce::Timer
{

public:

  explicit Editor(juce::AudioProcessor& process);
  ~Editor() override;

private:

  juce::AudioProcessor& process;

  // Grise la ligne « Low latency » (bloquée à vrai) ; la liste recrée ses
  // lignes en défilant, d'où un passage régulier.
  void timerCallback() override;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)

};
