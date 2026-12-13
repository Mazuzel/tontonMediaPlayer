#include <StftPitchShiftPlugin/Editor.h>

#include <StftPitchShiftPlugin/Logger.h>

Editor::Editor(juce::AudioProcessor& process) :
  GenericAudioProcessorEditor(process),
  process(process)
{
  const int w = 550;
  const int h = 550;

  setSize(w, h);
  startTimer(250);
}

namespace
{
  void greyLowLatency(juce::Component& component)
  {
    for (auto* child : component.getChildren())
    {
      if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->getText() == "Low latency")
        component.setEnabled(false);
      else
        greyLowLatency(*child);
    }
  }
}

void Editor::timerCallback()
{
  greyLowLatency(*this);
}

Editor::~Editor()
{
  juce::ignoreUnused(process);
}
