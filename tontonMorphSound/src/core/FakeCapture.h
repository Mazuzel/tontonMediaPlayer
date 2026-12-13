#pragma once

#include "core/CapturePlan.h"

#include <vector>

namespace tms
{

// Synthé de test : simule l'enregistrement d'un orgue type Farfisa (harmoniques
// impaires + vibrato) jouant le fichier MIDI de capture. Sert aux tests et à la
// commande `fake-capture` de l'outil en ligne de commande.
struct FakeCaptureOptions
{
    double sampleRate = 48000.0;
    double recordingOffsetSec = 0.137; // le WAV commence plus tôt que le MIDI
    double synthLatencySec = 0.006;
    double vibratoHz = 6.2;
    double vibratoSemitones = 0.25;
    float level = 0.25f;
    int silentAboveNote = 128; // simule un patch limité en tessiture
    int silentBelowNote = -1;
    double tempoScale = 1.0;   // DAW à un autre tempo : 1.2 = MIDI joué à 100 BPM
};

std::vector<float> renderFakeCapture (const CapturePlan& plan, const FakeCaptureOptions& options = {});

} // namespace tms
