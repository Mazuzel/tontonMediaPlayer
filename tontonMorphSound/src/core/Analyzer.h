#pragma once

#include "core/Instrument.h"

#include <atomic>
#include <functional>
#include <vector>

namespace tms
{

struct AnalysisResult
{
    Instrument instrument;
    double detectedOffsetSec = 0.0; // décalage mesuré entre MIDI et WAV
    double detectedTempoScale = 1.0; // > 1 : le DAW a joué le MIDI plus lentement que 120 BPM
    bool ok = false;
    std::string error;
};

struct AnalysisOptions
{
    float silenceThresholdDb = -60.0f;  // en dessous : considéré comme silence
    double loopCrossfadeSec = 0.1;
    double minLoopSec = 0.25;
    double loopWindowSec = 0.08;        // fenêtre de corrélation (≥ une période grave)
    float decayRatioForNoLoop = 0.5f;   // fin du sustain < 50 % du début : pas de boucle
};

// Transforme un enregistrement mono du fichier MIDI de capture en instrument.
// progress (optionnel) reçoit une valeur entre 0 et 1 ; cancel permet d'interrompre.
AnalysisResult analyzeCapture (const std::vector<float>& mono,
                               double sampleRate,
                               const CapturePlan& plan,
                               const AnalysisOptions& options = {},
                               const std::function<void (float)>& progress = {},
                               const std::atomic<bool>* cancel = nullptr);

// Correspondance temps MIDI → temps WAV : wav = syncOnset + (t - plan.syncTime) * scale.
// L'échelle compense un DAW qui a importé le MIDI en temps musical à un autre tempo.
struct CaptureTiming
{
    double syncOnsetSec = 0.0;
    double scale = 1.0;
    bool scaleMeasured = false;

    double toWav (double midiTime, double syncTime) const { return syncOnsetSec + (midiTime - syncTime) * scale; }
};

// Exposés pour les tests.
CaptureTiming detectTiming (const std::vector<float>& mono, double sampleRate,
                            const CapturePlan& plan, float thresholdDb);

struct LoopPoints
{
    std::int64_t start = -1;
    std::int64_t end = -1;
    float score = 0.0f;
};

LoopPoints findLoop (const std::vector<float>& x, std::int64_t searchStart, std::int64_t loopEnd,
                     std::int64_t minLength, std::int64_t window);

void bakeLoopCrossfade (std::vector<float>& x, std::int64_t loopStart, std::int64_t loopEnd,
                        std::int64_t crossfade);

} // namespace tms
