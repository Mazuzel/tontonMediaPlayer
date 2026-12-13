// Tests console du cœur (sans framework externe).

#include "core/Analyzer.h"
#include "core/CapturePlan.h"
#include "core/FakeCapture.h"
#include "core/MidiFileWriter.h"
#include "core/SamplerEngine.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace
{

int failures = 0;

#define CHECK(cond)                                                              \
    do                                                                           \
    {                                                                            \
        if (! (cond))                                                            \
        {                                                                        \
            std::printf ("  ECHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);     \
            ++failures;                                                          \
        }                                                                        \
    } while (false)

void run (const char* name, const std::function<void()>& test)
{
    const int before = failures;
    test();
    std::printf ("%s %s\n", failures == before ? "[ok]  " : "[KO]  ", name);
}

int countNoteOns (const std::vector<std::uint8_t>& midi)
{
    // Parcours simple de la piste unique (sans running status, comme l'écrit le writer).
    size_t i = 22;
    int count = 0;
    while (i < midi.size())
    {
        while (midi[i] & 0x80) ++i; // delta-time
        ++i;
        const auto status = midi[i];
        if (status == 0xFF)
        {
            const auto len = midi[i + 2];
            i += 3 + len;
        }
        else
        {
            if ((status & 0xF0) == 0x90 && midi[i + 2] > 0) ++count;
            i += ((status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0) ? 2 : 3;
        }
    }
    return count;
}

} // namespace

int main()
{
    using namespace tms;

    run ("plan de capture orgue", []
    {
        const auto plan = CapturePlan::fromProfile ("orgue", false);
        CHECK (plan.rootNotes().size() == 21);
        CHECK (plan.notes().size() == 21);
        CHECK (plan.totalDuration() > 100.0 && plan.totalDuration() < 200.0);
        const auto withMorph = CapturePlan::fromProfile ("orgue", true);
        CHECK (withMorph.notes().size() == 42);
        CHECK (withMorph.notes().back().morphLayer == 1);
    });

    run ("fichier MIDI de capture", []
    {
        const auto plan = CapturePlan::fromProfile ("lead", true);
        const auto midi = writeCaptureMidi (plan);
        CHECK (midi.size() > 22);
        CHECK (midi[0] == 'M' && midi[1] == 'T' && midi[2] == 'h' && midi[3] == 'd');
        CHECK (countNoteOns (midi) == static_cast<int> (plan.notes().size()) + 1); // + synchro
    });

    // Une analyse complète, partagée par les tests suivants.
    auto plan = CapturePlan::fromProfile ("orgue", true);
    FakeCaptureOptions fake;
    fake.silentAboveNote = 90; // la note 93 et 96 seront muettes
    const auto wav = renderFakeCapture (plan, fake);
    const auto result = analyzeCapture (wav, fake.sampleRate, plan);

    run ("détection du décalage de synchro", [&]
    {
        const double expected = fake.recordingOffsetSec + fake.synthLatencySec;
        std::printf ("        décalage mesuré %.4f s (attendu %.4f s)\n", result.detectedOffsetSec, expected);
        CHECK (std::abs (result.detectedOffsetSec - expected) < 0.003);
    });

    run ("DAW à 100 BPM et notes graves muettes : tempo compensé", [&]
    {
        auto leadPlan = CapturePlan::fromProfile ("lead", false);
        FakeCaptureOptions slow;
        slow.tempoScale = 120.0 / 100.0;
        slow.silentBelowNote = 40; // 36 et 39 muettes : la 1re attaque est la 3e note
        const auto audio = renderFakeCapture (leadPlan, slow);
        const auto timing = detectTiming (audio, slow.sampleRate, leadPlan, -60.0f);
        std::printf ("        échelle mesurée %.5f (attendue %.5f)\n", timing.scale, slow.tempoScale);
        CHECK (timing.scaleMeasured);
        CHECK (std::abs (timing.scale - slow.tempoScale) < 1e-4);
        const auto r = analyzeCapture (audio, slow.sampleRate, leadPlan);
        CHECK (r.ok);
        CHECK (r.instrument.zones.size() == leadPlan.notes().size() - 4); // 2 notes x 2 vélocités
        int looped = 0;
        for (const auto& z : r.instrument.zones)
            looped += z.hasLoop() && z.loopScore > 0.8f ? 1 : 0;
        CHECK (looped == static_cast<int> (r.instrument.zones.size()));
    });

    run ("analyse : zones, notes muettes, avertissements", [&]
    {
        CHECK (result.ok);
        // 21 racines x 2 couches, moins 2 notes muettes par couche.
        CHECK (result.instrument.zones.size() == 38);
        CHECK (result.instrument.hasMorphLayer());
        int silentWarnings = 0;
        for (const auto& w : result.instrument.warnings)
            if (w.find ("silencieuse") != std::string::npos) ++silentWarnings;
        CHECK (silentWarnings == 4);
    });

    run ("boucles trouvées et continues", [&]
    {
        int looped = 0;
        float worstJump = 0.0f, worstScore = 1.0f;
        for (const auto& z : result.instrument.zones)
        {
            if (! z.hasLoop()) continue;
            ++looped;
            worstScore = std::min (worstScore, z.loopScore);
            // Saut au point de bouclage comparé à la pente locale du signal.
            const float jump = std::abs (z.attack.at ((size_t) z.loopStart) - z.attack.at ((size_t) z.loopEnd - 1));
            float maxStep = 1e-6f;
            for (auto i = z.loopStart + 1; i < z.loopStart + 2000; ++i)
                maxStep = std::max (maxStep, std::abs (z.attack.at ((size_t) i) - z.attack.at ((size_t) i - 1)));
            worstJump = std::max (worstJump, jump / maxStep);
        }
        std::printf ("        %d zones bouclées, pire score %.3f, pire saut %.2f x pente max\n", looped, worstScore, worstJump);
        CHECK (looped == static_cast<int> (result.instrument.zones.size()));
        CHECK (worstScore > 0.8f);
        CHECK (worstJump < 1.5f);
    });

    run ("moteur : note tenue, boucle, release, fin de voix", [&]
    {
        PreparedInstrument prepared (result.instrument);
        CHECK (prepared.zoneFor (0, 0, 95) != nullptr);
        CHECK (prepared.zoneFor (0, 0, 95)->rootNote == 90); // repli sur la note captée la plus proche
        CHECK (prepared.zoneFor (0, 0, 61)->rootNote == 60);
        CHECK (prepared.zoneFor (0, 0, 62)->rootNote == 63);

        SamplerEngine engine;
        engine.prepare (44100.0); // fréquence hôte différente de la capture
        engine.setInstrument (&prepared);
        engine.noteOn (61, 100);
        engine.noteOn (64, 100);

        std::vector<float> block (512);
        double energyHeld = 0.0;
        // 10 s d'appui : bien au-delà de la prise, la boucle doit tenir le son.
        for (int b = 0; b < (int) (10.0 * 44100 / 512); ++b)
        {
            engine.render (block.data(), 512);
            for (float s : block) energyHeld += s * s;
        }
        CHECK (engine.activeVoiceCount() == 2);
        double lastBlock = 0.0;
        for (float s : block) lastBlock += s * s;
        CHECK (lastBlock > 1.0); // le son tient toujours après 10 s

        engine.noteOff (61);
        engine.noteOff (64);
        for (int b = 0; b < (int) (2.0 * 44100 / 512); ++b)
            engine.render (block.data(), 512);
        CHECK (engine.activeVoiceCount() == 0);
        CHECK (energyHeld > 0.0);
    });

    run ("moteur : polyphonie limitée et sustain", [&]
    {
        PreparedInstrument prepared (result.instrument);
        SamplerEngine engine;
        engine.prepare (48000.0);
        engine.setInstrument (&prepared);
        std::vector<float> block (256);
        for (int n = 40; n < 70; ++n)
        {
            engine.noteOn (n, 100);
            engine.render (block.data(), 256);
        }
        engine.render (block.data(), 256);
        CHECK (engine.activeVoiceCount() <= SamplerEngine::kPolyphony);

        engine.allNotesOff();
        engine.render (block.data(), 256);
        CHECK (engine.activeVoiceCount() == 0);

        engine.setSustain (true);
        engine.noteOn (60, 100);
        engine.noteOff (60);
        for (int b = 0; b < 400; ++b) engine.render (block.data(), 256);
        CHECK (engine.activeVoiceCount() == 1);
        engine.setSustain (false);
        for (int b = 0; b < 400; ++b) engine.render (block.data(), 256);
        CHECK (engine.activeVoiceCount() == 0);
    });

    run ("moteur : morph entre couches", [&]
    {
        PreparedInstrument prepared (result.instrument);
        CHECK (prepared.morphLayerCount() == 2);
        auto brightness = [&] (float morph)
        {
            SamplerEngine engine;
            engine.prepare (48000.0);
            engine.setInstrument (&prepared);
            engine.setMorph (morph);
            engine.noteOn (48, 100);
            std::vector<float> block (4800);
            engine.render (block.data(), 4800); // lisse le morph
            engine.render (block.data(), 4800);
            // Énergie de la dérivée / énergie du signal : indicateur de brillance.
            double e = 0, d = 0;
            for (size_t i = 1; i < block.size(); ++i)
            {
                e += block[i] * block[i];
                d += (block[i] - block[i - 1]) * (block[i] - block[i - 1]);
            }
            return d / e;
        };
        CHECK (brightness (1.0f) > brightness (0.0f) * 1.2);
    });

    run ("banque : changer d'instrument garde les notes tenues", [&]
    {
        PreparedInstrument a (result.instrument);
        PreparedInstrument b (result.instrument);
        SamplerEngine engine;
        engine.prepare (48000.0);
        engine.setInstrument (&a);
        engine.noteOn (60, 100);
        std::vector<float> block (256);
        engine.render (block.data(), 256);

        engine.setInstrument (&b); // changement d'instrument, note 60 toujours tenue
        engine.noteOn (64, 100);
        for (int i = 0; i < 50; ++i) engine.render (block.data(), 256);
        CHECK (engine.activeVoiceCount() == 2);
        const PreparedInstrument* both[] = { &a, &b };
        const PreparedInstrument* onlyB[] = { &b };
        CHECK (engine.onlyUses (both, 2));
        CHECK (! engine.onlyUses (onlyB, 1));

        // Instrument retiré de la banque : ses voix s'éteignent en douceur.
        engine.fadeOutVoicesNotIn (onlyB, 1);
        for (int i = 0; i < 4; ++i) engine.render (block.data(), 256);
        CHECK (engine.activeVoiceCount() == 1);
        CHECK (engine.onlyUses (onlyB, 1));
    });

    run ("échantillons 16 bits : mémoire et fidélité", [&]
    {
        const auto& z = result.instrument.zones.front();
        CHECK (z.attack.memoryBytes() == z.attack.size() * 2);
        std::vector<float> ref { 0.0f, 0.1f, -0.25f, 0.5f };
        const auto b = SampleBuffer::fromFloat (ref);
        float worst = 0.0f;
        for (size_t i = 0; i < ref.size(); ++i) worst = std::max (worst, std::abs (b.at (i) - ref[i]));
        CHECK (worst < 0.5f / 32767.0f + 1e-7f);
        std::printf ("        instrument orgue + mod wheel : %.1f Mo en RAM\n",
                     static_cast<double> (result.instrument.memoryBytes()) / (1024.0 * 1024.0));
    });

    std::printf (failures == 0 ? "\nTous les tests passent.\n" : "\n%d échec(s).\n", failures);
    return failures == 0 ? 0 : 1;
}
