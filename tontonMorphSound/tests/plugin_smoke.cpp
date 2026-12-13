// Test de fumée du plugin : instancie le processeur réel, charge un instrument
// dans un bundle de scène, joue des notes, change d'instrument, sauvegarde et
// restaure l'état après déplacement du bundle, et (optionnellement) exporte une
// capture de l'interface.
// Usage : tms_plugin_smoke <instrument.tms> <dossier de travail> [capture.png]

#include "plugin/InstrumentLibrary.h"
#include "plugin/PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdio>
#include <cstdlib>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{

int failures = 0;

void check (bool ok, const char* what)
{
    std::printf ("%s %s\n", ok ? "[ok]  " : "[KO]  ", what);
    failures += ok ? 0 : 1;
}

std::unique_ptr<TontonMorphSoundProcessor> makeProcessor()
{
    std::unique_ptr<TontonMorphSoundProcessor> p (dynamic_cast<TontonMorphSoundProcessor*> (createPluginFilter()));
    p->setRateAndBufferSizeDetails (44100.0, 256);
    p->prepareToPlay (44100.0, 256);
    return p;
}

void waitIdle (TontonMorphSoundProcessor& p)
{
    juce::Thread::sleep (50);
    for (int i = 0; i < 400 && p.getStatus().busy; ++i)
        juce::Thread::sleep (25);
}

void setBundle (const juce::File& dir)
{
    ::setenv (tms::library::kBundleEnvVar, dir.getFullPathName().toRawUTF8(), 1);
}

// Joue des blocs ; renvoie l'énergie totale du canal 0.
double play (TontonMorphSoundProcessor& p, int blocks, juce::MidiBuffer midi = {})
{
    juce::AudioBuffer<float> buffer (p.getTotalNumOutputChannels(), 256);
    double energy = 0.0;
    for (int b = 0; b < blocks; ++b)
    {
        if (b > 0)
            midi.clear();
        p.processBlock (buffer, midi);
        energy += buffer.getRMSLevel (0, 0, 256);
    }
    return energy;
}

} // namespace

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf ("Usage : tms_plugin_smoke <instrument.tms> <dossier de travail> [capture.png]\n");
        return 1;
    }

    juce::ScopedJuceInitialiser_GUI juce;
    const juce::File source (juce::String::fromUTF8 (argv[1]));
    const juce::File work (juce::String::fromUTF8 (argv[2]));
    work.deleteRecursively();
    const auto bundle = work.getChildFile ("tournee-2026");
    bundle.getChildFile ("configs").createDirectory();
    bundle.getChildFile (".tonton-bundle").create();
    setBundle (bundle);

    auto processor = makeProcessor();

    // 1. Chargement d'un .tms extérieur : il est copié dans le bundle.
    processor->loadInstrumentAsync (source);
    waitIdle (*processor);
    auto status = processor->getStatus();
    std::printf ("        %s\n", status.message.toRawUTF8());
    check (status.slots[0].name.isNotEmpty(), "chargement dans l'emplacement 1");
    check (bundle.getChildFile ("instruments").getChildFile (source.getFileName()).existsAsFile(),
           "instrument copié dans <bundle>/instruments");
    check (status.slots[0].reference == "bundle:instruments/" + source.getFileName(), "référence relative au bundle");

    // 2. Même instrument dans l'emplacement 2, puis note tenue et changement d'instrument.
    processor->selectSlot (1);
    processor->loadInstrumentAsync (source);
    waitIdle (*processor);
    processor->selectSlot (0);
    juce::MidiBuffer noteOn;
    noteOn.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 10);
    check (play (*processor, 100, noteOn) > 1.0, "note jouée");
    processor->selectSlot (1);
    juce::MidiBuffer second;
    second.addEvent (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100), 0);
    play (*processor, 10, second);
    check (play (*processor, 50) > 1.0, "changement d'instrument sans coupure");

    // 3. Panic d'ultra_pate : CC121 remet le mod wheel à zéro.
    juce::MidiBuffer panic;
    panic.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 0);
    panic.addEvent (juce::MidiMessage::controllerEvent (1, 120, 0), 1);
    panic.addEvent (juce::MidiMessage::controllerEvent (1, 123, 0), 2);
    panic.addEvent (juce::MidiMessage::controllerEvent (1, 121, 0), 3);
    play (*processor, 20, panic);
    check (play (*processor, 5) < 1e-3, "silence après panic");

    // 4. Vider un emplacement : l'instrument retiré est libéré après confirmation audio.
    processor->clearSelectedSlot();
    play (*processor, 4);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1200); // timer de libération
    check (processor->getStatus().slots[1].name.isEmpty(), "emplacement vidé");

    juce::MemoryBlock state;
    processor->getStateInformation (state);
    const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    std::printf ("        état : %s\n", xml != nullptr ? xml->toString (juce::XmlElement::TextFormat().singleLine()).toRawUTF8() : "?");
    check (! xml->toString().contains (bundle.getFullPathName()), "aucun chemin absolu dans l'état");

    // 5. Bundle déplacé (autre machine / autre compte) : l'état se restaure.
    const auto moved = work.getChildFile ("ailleurs").getChildFile ("tournee-2026");
    moved.getParentDirectory().createDirectory();
    check (bundle.moveFileTo (moved), "déplacement du bundle");
    setBundle (moved);
    auto restored = makeProcessor();
    restored->setStateInformation (state.getData(), (int) state.getSize());
    waitIdle (*restored);
    status = restored->getStatus();
    std::printf ("        %s\n", status.message.toRawUTF8());
    check (status.slots[0].name.isNotEmpty() && status.slots[0].path.startsWith (moved.getFullPathName()),
           "restauration depuis le bundle déplacé");
    check (restored->selectedSlot() == 1, "paramètre Instrument restauré");

    // 6. Rappel « opaque » répété du même état : aucun rechargement.
    const auto before = status.slots[0].path;
    restored->setStateInformation (state.getData(), (int) state.getSize());
    waitIdle (*restored);
    check (restored->getStatus().message == juce::String::fromUTF8 ("Banque prête.") && restored->getStatus().slots[0].path == before,
           "rappel du même état sans rechargement");

    if (argc >= 4)
    {
        restored->selectSlot (0);
        std::unique_ptr<juce::AudioProcessorEditor> editor (restored->createEditorIfNeeded());
        editor->setVisible (true);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream out (juce::File (juce::String::fromUTF8 (argv[3])));
        out.setPosition (0);
        out.truncate();
        juce::PNGImageFormat png;
        check (png.writeImageToStream (image, out), "capture de l'interface");
        restored->editorBeingDeleted (editor.get());
    }

    std::printf (failures == 0 ? "\nTest de fumée OK.\n" : "\n%d échec(s).\n", failures);
    return failures == 0 ? 0 : 1;
}
