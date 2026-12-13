// tms_cli : génération du MIDI de capture, analyse d'un WAV, rendu de contrôle.
// Pratique pour traiter des captures en lot sans ouvrir de DAW.

#include "core/Analyzer.h"
#include "core/FakeCapture.h"
#include "core/MidiFileWriter.h"
#include "core/SamplerEngine.h"
#include "io/AudioFileIO.h"
#include "io/InstrumentFile.h"

#include <juce_core/juce_core.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace
{

int usage()
{
    std::printf (
        "Usage :\n"
        "  tms_cli midi <profil> [--morph] <sortie.mid>\n"
        "  tms_cli analyze <profil> [--morph] <capture.wav> <sortie.tms>\n"
        "  tms_cli render <instrument.tms> <sortie.wav>       (gamme de contrôle)\n"
        "  tms_cli info <instrument.tms>\n"
        "  tms_cli fake-capture <profil> [--morph] <sortie.wav> (orgue synthétique de test)\n"
        "Profils : orgue, lead, disto\n");
    return 1;
}

// Sépare les options (--morph) des arguments positionnels.
struct Args
{
    std::vector<std::string> positional;
    bool morph = false;
};

Args parse (int argc, char** argv)
{
    Args a;
    for (int i = 2; i < argc; ++i)
    {
        const std::string s = argv[i];
        if (s == "--morph")
            a.morph = true;
        else
            a.positional.push_back (s);
    }
    return a;
}

void printInstrument (const tms::Instrument& inst)
{
    int looped = 0;
    for (const auto& z : inst.zones)
        looped += z.hasLoop() ? 1 : 0;
    std::printf ("Instrument « %s » : %zu zones (%d bouclées), %.0f Hz, profil %s%s\n",
                 inst.name.c_str(), inst.zones.size(), looped, inst.sampleRate,
                 inst.plan.profileId.c_str(), inst.hasMorphLayer() ? " + couche mod wheel" : "");
    for (const auto& w : inst.warnings)
        std::printf ("  ! %s\n", w.c_str());
}

} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
        return usage();

    const std::string command = argv[1];
    const auto args = parse (argc, argv);
    std::string error;

    if (command == "midi" && args.positional.size() == 2)
    {
        const auto plan = tms::CapturePlan::fromProfile (args.positional[0], args.morph);
        const auto bytes = tms::writeCaptureMidi (plan);
        std::ofstream out (args.positional[1], std::ios::binary);
        out.write (reinterpret_cast<const char*> (bytes.data()), static_cast<std::streamsize> (bytes.size()));
        std::printf ("%s : %zu notes, durée %.1f s\n", args.positional[1].c_str(), plan.notes().size(), plan.totalDuration());
        return out.good() ? 0 : 1;
    }

    if (command == "fake-capture" && args.positional.size() == 2)
    {
        const auto plan = tms::CapturePlan::fromProfile (args.positional[0], args.morph);
        tms::FakeCaptureOptions options;
        const auto audio = tms::renderFakeCapture (plan, options);
        if (! tms::io::writeMonoWav (args.positional[1], audio, options.sampleRate, error))
        {
            std::fprintf (stderr, "%s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    if (command == "analyze" && args.positional.size() == 3)
    {
        tms::io::MonoAudio audio;
        if (! tms::io::readMonoAudio (args.positional[1], audio, error))
        {
            std::fprintf (stderr, "%s\n", error.c_str());
            return 1;
        }
        const auto plan = tms::CapturePlan::fromProfile (args.positional[0], args.morph);
        auto result = tms::analyzeCapture (audio.samples, audio.sampleRate, plan);
        if (! result.ok)
        {
            std::fprintf (stderr, "Analyse impossible : %s\n", result.error.c_str());
            return 1;
        }
        result.instrument.name = juce::File (args.positional[2]).getFileNameWithoutExtension().toStdString();
        std::printf ("Décalage de synchro : %.1f ms, échelle de tempo %.4f\n",
                     result.detectedOffsetSec * 1000.0, result.detectedTempoScale);
        printInstrument (result.instrument);
        if (! tms::io::saveInstrument (result.instrument, args.positional[2], error))
        {
            std::fprintf (stderr, "%s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    if (command == "info" && args.positional.size() == 1)
    {
        tms::Instrument inst;
        if (! tms::io::loadInstrument (args.positional[0], inst, error))
        {
            std::fprintf (stderr, "%s\n", error.c_str());
            return 1;
        }
        printInstrument (inst);
        return 0;
    }

    if (command == "render" && args.positional.size() == 2)
    {
        tms::Instrument inst;
        if (! tms::io::loadInstrument (args.positional[0], inst, error))
        {
            std::fprintf (stderr, "%s\n", error.c_str());
            return 1;
        }
        tms::PreparedInstrument prepared (std::move (inst));
        tms::SamplerEngine engine;
        const double sr = 48000.0;
        engine.prepare (sr);
        engine.setInstrument (&prepared);

        // Gamme chromatique sur une octave (notes non captées comprises), puis un accord tenu.
        std::vector<float> out;
        auto play = [&] (double seconds)
        {
            const auto n = static_cast<size_t> (seconds * sr);
            const auto start = out.size();
            out.resize (start + n);
            for (size_t pos = 0; pos < n; pos += 512)
                engine.render (out.data() + start + pos, static_cast<int> (std::min<size_t> (512, n - pos)));
        };
        for (int note = 60; note <= 72; ++note)
        {
            engine.noteOn (note, 110);
            play (0.35);
            engine.noteOff (note);
            play (0.05);
        }
        for (int note : { 48, 55, 60, 64, 67 })
            engine.noteOn (note, 110);
        play (8.0); // bien au-delà de la prise : vérifie la boucle à l'oreille
        engine.allNotesOff();
        for (int note : { 48, 55, 60, 64, 67 })
            engine.noteOff (note);
        play (2.0);

        if (! tms::io::writeMonoWav (args.positional[1], out, sr, error))
        {
            std::fprintf (stderr, "%s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    return usage();
}
