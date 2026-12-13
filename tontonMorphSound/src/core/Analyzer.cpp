#include "core/Analyzer.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace tms
{
namespace
{

float dbToGain (float db) { return std::pow (10.0f, db / 20.0f); }

std::string noteName (int note)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return std::string (names[((note % 12) + 12) % 12]) + std::to_string (note / 12 - 1);
}

double rms (const std::vector<float>& x, std::int64_t begin, std::int64_t end)
{
    begin = std::max<std::int64_t> (begin, 0);
    end = std::min<std::int64_t> (end, static_cast<std::int64_t> (x.size()));
    if (end <= begin)
        return 0.0;
    double sum = 0.0;
    for (auto i = begin; i < end; ++i)
        sum += static_cast<double> (x[(size_t) i]) * x[(size_t) i];
    return std::sqrt (sum / static_cast<double> (end - begin));
}

void applyFadeOut (std::vector<float>& x, std::int64_t length)
{
    const auto n = static_cast<std::int64_t> (x.size());
    length = std::min (length, n);
    for (std::int64_t i = 0; i < length; ++i)
        x[(size_t) (n - length + i)] *= 1.0f - static_cast<float> (i + 1) / static_cast<float> (length);
}

} // namespace

namespace
{

// Premier dépassement de seuil dans [from, to), confirmé par un niveau soutenu
// (un clic isolé ne compte pas), ou -1.
std::int64_t findOnset (const std::vector<float>& x, std::int64_t from, std::int64_t to,
                        float threshold, std::int64_t confirmLen)
{
    to = std::min (to, static_cast<std::int64_t> (x.size()));
    for (auto i = std::max<std::int64_t> (from, 0); i < to; ++i)
        if (std::abs (x[(size_t) i]) > threshold && rms (x, i, i + confirmLen) > threshold * 0.5)
            return i;
    return -1;
}

// Début du premier passage où le signal reste sous le seuil pendant silentLen, ou -1.
std::int64_t findSilence (const std::vector<float>& x, std::int64_t from, std::int64_t to,
                          float threshold, std::int64_t silentLen)
{
    to = std::min (to, static_cast<std::int64_t> (x.size()));
    std::int64_t run = 0;
    for (auto i = std::max<std::int64_t> (from, 0); i < to; ++i)
    {
        if (std::abs (x[(size_t) i]) < threshold)
        {
            if (++run >= silentLen)
                return i - silentLen + 1;
        }
        else
        {
            run = 0;
        }
    }
    return -1;
}

} // namespace

CaptureTiming detectTiming (const std::vector<float>& mono, double sampleRate,
                            const CapturePlan& plan, float thresholdDb)
{
    CaptureTiming timing;
    timing.syncOnsetSec = plan.syncTime;
    const auto n = static_cast<std::int64_t> (mono.size());
    if (n == 0)
        return timing;

    // Plancher de bruit estimé sur les 20 premières ms : le seuil doit rester
    // au-dessus du souffle éventuel du synthé ou de la chaîne d'enregistrement.
    const auto noiseLen = std::min<std::int64_t> (n, static_cast<std::int64_t> (0.02 * sampleRate));
    const float noise = static_cast<float> (rms (mono, 0, noiseLen));
    const float threshold = std::max (dbToGain (thresholdDb), noise * 8.0f);
    const auto confirmLen = static_cast<std::int64_t> (0.01 * sampleRate);
    const auto silentLen = static_cast<std::int64_t> (0.05 * sampleRate);
    const auto toIndex = [&] (double sec) { return static_cast<std::int64_t> (std::llround (sec * sampleRate)); };

    const auto sync = findOnset (mono, 0, n, threshold, confirmLen);
    if (sync < 0)
        return timing;
    timing.syncOnsetSec = static_cast<double> (sync) / sampleRate;

    // Attaque d'une note attendue vers `expected` : silence, puis dépassement de seuil.
    auto noteOnsetNear = [&] (double expectedSec, double toleranceSec) -> double
    {
        const auto from = toIndex (expectedSec - toleranceSec);
        const auto to = toIndex (expectedSec + toleranceSec);
        const auto silence = findSilence (mono, from, to, threshold, silentLen);
        if (silence < 0)
            return -1.0;
        const auto onset = findOnset (mono, silence, to, threshold, confirmLen);
        return onset < 0 ? -1.0 : static_cast<double> (onset) / sampleRate;
    };

    // Première attaque après la note de synchro.
    const auto afterSync = findSilence (mono, sync + confirmLen, n, threshold, silentLen);
    const auto firstSound = afterSync < 0 ? -1 : findOnset (mono, afterSync, n, threshold, confirmLen);
    const auto notes = plan.notes();
    if (firstSound < 0 || notes.empty())
        return timing;
    const double firstSec = static_cast<double> (firstSound) / sampleRate;

    // Les premières notes peuvent être muettes (patch limité dans le grave) : on
    // essaie d'attribuer cette attaque à chacune des premières notes et on garde
    // l'hypothèse que confirment le mieux les notes suivantes.
    int bestCount = 0;
    double bestScale = 1.0;
    for (size_t k = 0; k < std::min<size_t> (4, notes.size()); ++k)
    {
        const double scale = (firstSec - timing.syncOnsetSec) / (notes[k].onTime - plan.syncTime);
        if (scale < 0.4 || scale > 2.5)
            continue;
        CaptureTiming candidate { timing.syncOnsetSec, scale, true };
        int count = 0;
        for (size_t m = k + 1; m < std::min (notes.size(), k + 7); ++m)
        {
            const double predicted = candidate.toWav (notes[m].onTime, plan.syncTime);
            const double found = noteOnsetNear (predicted, 0.1);
            if (found >= 0.0 && std::abs (found - predicted) < 0.05)
                ++count;
        }
        if (count > bestCount)
        {
            bestCount = count;
            bestScale = scale;
        }
    }
    if (bestCount == 0)
        return timing;

    timing.scale = bestScale;
    timing.scaleMeasured = true;

    // Affinage sur la base de temps la plus longue possible : une note de la fin.
    for (size_t j = notes.size(); j-- > notes.size() - std::min<size_t> (notes.size(), 10);)
    {
        const double span = notes[j].onTime - plan.syncTime;
        const double predicted = timing.toWav (notes[j].onTime, plan.syncTime);
        const double found = noteOnsetNear (predicted, 0.25 + 0.002 * span);
        if (found < 0.0)
            continue;
        const double refined = (found - timing.syncOnsetSec) / span;
        if (std::abs (refined / timing.scale - 1.0) < 0.01)
            timing.scale = refined;
        break;
    }
    return timing;
}

LoopPoints findLoop (const std::vector<float>& x, std::int64_t searchStart, std::int64_t loopEnd,
                     std::int64_t minLength, std::int64_t window)
{
    LoopPoints best;
    searchStart = std::max (searchStart, window);
    const auto lastStart = loopEnd - minLength;
    if (lastStart <= searchStart || loopEnd > static_cast<std::int64_t> (x.size()))
        return best;

    // Préfixe des énergies pour normaliser rapidement chaque candidat.
    std::vector<double> energy (x.size() + 1, 0.0);
    for (size_t i = 0; i < x.size(); ++i)
        energy[i + 1] = energy[i] + static_cast<double> (x[i]) * x[i];

    const float* ref = x.data() + (loopEnd - window);
    const double refEnergy = energy[(size_t) loopEnd] - energy[(size_t) (loopEnd - window)];
    if (refEnergy <= 1e-12)
        return best;

    const double maxLength = static_cast<double> (loopEnd - searchStart);

    // On compare la fenêtre qui précède loopStart à celle qui précède loopEnd :
    // c'est exactement ce que le fondu de boucle va mélanger.
    auto score = [&] (std::int64_t start)
    {
        const float* cand = x.data() + (start - window);
        double dot = 0.0;
        for (std::int64_t i = 0; i < window; ++i)
            dot += static_cast<double> (cand[i]) * ref[i];
        const double candEnergy = energy[(size_t) start] - energy[(size_t) (start - window)];
        if (candEnergy <= 1e-12)
            return -1.0;
        const double corr = dot / std::sqrt (candEnergy * refEnergy);
        const double levelMatch = std::sqrt (std::min (candEnergy, refEnergy) / std::max (candEnergy, refEnergy));
        // Léger bonus aux boucles longues : elles gardent vibrato et chorus naturels.
        const double lengthBonus = 0.02 * static_cast<double> (loopEnd - start) / maxLength;
        return corr * levelMatch + lengthBonus;
    };

    // Passe grossière, puis affinage autour des meilleurs candidats.
    constexpr std::int64_t coarseStep = 64;
    std::vector<std::pair<double, std::int64_t>> coarse;
    for (auto s = searchStart; s <= lastStart; s += coarseStep)
        coarse.emplace_back (score (s), s);

    const size_t keep = std::min<size_t> (8, coarse.size());
    std::partial_sort (coarse.begin(), coarse.begin() + (std::ptrdiff_t) keep, coarse.end(),
                       [] (const auto& a, const auto& b) { return a.first > b.first; });

    double bestScore = -2.0;
    for (size_t k = 0; k < keep; ++k)
    {
        const auto centre = coarse[k].second;
        const auto from = std::max (searchStart, centre - coarseStep);
        const auto to = std::min (lastStart, centre + coarseStep);
        for (auto s = from; s <= to; ++s)
        {
            const double sc = score (s);
            if (sc > bestScore)
            {
                bestScore = sc;
                best.start = s;
            }
        }
    }

    best.end = loopEnd;
    best.score = static_cast<float> (bestScore);
    return best;
}

void bakeLoopCrossfade (std::vector<float>& x, std::int64_t loopStart, std::int64_t loopEnd,
                        std::int64_t crossfade)
{
    crossfade = std::min ({ crossfade, loopStart, (loopEnd - loopStart) / 2 });
    for (std::int64_t i = 0; i < crossfade; ++i)
    {
        const float a = (static_cast<float> (i) + 0.5f) / static_cast<float> (crossfade);
        auto& dst = x[(size_t) (loopEnd - crossfade + i)];
        dst = dst * (1.0f - a) + x[(size_t) (loopStart - crossfade + i)] * a;
    }

    // Échantillons de garde : l'interpolation lit jusqu'à 2 échantillons après
    // la position courante, ils doivent prolonger la boucle et non la prise.
    constexpr std::int64_t guard = 4;
    x.resize ((size_t) (loopEnd + guard));
    for (std::int64_t k = 0; k < guard; ++k)
        x[(size_t) (loopEnd + k)] = x[(size_t) (loopStart + k)];
}

AnalysisResult analyzeCapture (const std::vector<float>& mono,
                               double sampleRate,
                               const CapturePlan& plan,
                               const AnalysisOptions& options,
                               const std::function<void (float)>& progress,
                               const std::atomic<bool>* cancel)
{
    AnalysisResult result;
    auto& inst = result.instrument;
    inst.sampleRate = sampleRate;
    inst.plan = plan;

    if (mono.empty() || sampleRate <= 0.0)
    {
        result.error = "Enregistrement vide.";
        return result;
    }

    const float threshold = dbToGain (options.silenceThresholdDb);
    const auto timing = detectTiming (mono, sampleRate, plan, options.silenceThresholdDb);
    result.detectedOffsetSec = timing.syncOnsetSec - plan.syncTime;
    result.detectedTempoScale = timing.scale;
    if (! timing.scaleMeasured)
        inst.warnings.push_back ("Tempo non vérifié (synchro introuvable ou queue trop longue) : "
                                 "l'enregistrement doit avoir été fait à 120 BPM.");
    else if (std::abs (timing.scale - 1.0) > 0.005)
        inst.warnings.push_back ("Le DAW a joué le MIDI à environ " + std::to_string (std::lround (120.0 / timing.scale))
                                 + " BPM au lieu de 120 : compensé automatiquement.");

    float globalPeak = 0.0f;
    for (float s : mono)
        globalPeak = std::max (globalPeak, std::abs (s));
    if (globalPeak < threshold)
    {
        result.error = "Enregistrement silencieux : vérifie que la piste du synthé a bien été enregistrée.";
        return result;
    }
    if (globalPeak >= 0.999f)
        inst.warnings.push_back ("L'enregistrement sature (crête à 0 dBFS) : baisse le volume du synthé et réenregistre.");

    const auto toSample = [&] (double t)
    { return static_cast<std::int64_t> (std::llround (timing.toWav (t, plan.syncTime) * sampleRate)); };
    const auto n = static_cast<std::int64_t> (mono.size());
    const auto preRoll = static_cast<std::int64_t> (0.02 * sampleRate);
    const auto keepBeforeOnset = static_cast<std::int64_t> (0.001 * sampleRate);
    const auto fade10ms = static_cast<std::int64_t> (0.01 * sampleRate);

    const auto notes = plan.notes();
    int missing = 0;

    for (size_t idx = 0; idx < notes.size(); ++idx)
    {
        if (cancel != nullptr && cancel->load())
        {
            result.error = "Analyse annulée.";
            return result;
        }
        if (progress)
            progress (static_cast<float> (idx) / static_cast<float> (notes.size()));

        const auto& cn = notes[idx];
        const auto on = toSample (cn.onTime) - preRoll;
        const auto off = toSample (cn.offTime);
        const auto relEnd = toSample (cn.offTime + plan.releaseSec + plan.gapSec * 0.5);

        if (on < 0 || relEnd > n)
        {
            ++missing;
            continue;
        }

        Zone zone;
        zone.rootNote = cn.note;
        zone.velocity = cn.velocity;
        zone.morphLayer = cn.morphLayer;

        // Attaque : on retire le silence de tête (latence résiduelle du synthé).
        auto first = on;
        while (first < off && std::abs (mono[(size_t) first]) < threshold)
            ++first;
        if (first >= off)
        {
            inst.warnings.push_back ("Note " + noteName (cn.note) + " (vél. " + std::to_string (cn.velocity)
                                     + ") silencieuse : ignorée, les notes voisines la remplaceront.");
            continue;
        }
        first = std::max (on, first - keepBeforeOnset);
        std::vector<float> attack (mono.begin() + first, mono.begin() + off);

        std::vector<float> release (mono.begin() + off, mono.begin() + relEnd);
        {
            // Release : on coupe le silence de queue puis on termine par un fondu.
            auto last = static_cast<std::int64_t> (release.size()) - 1;
            while (last > 0 && std::abs (release[(size_t) last]) < threshold * 0.5f)
                --last;
            const auto keep = std::min<std::int64_t> (static_cast<std::int64_t> (release.size()),
                                                      std::max (last + fade10ms, fade10ms / 2));
            release.resize ((size_t) keep);
            applyFadeOut (release, std::min (fade10ms, keep));
        }

        for (float s : attack)
            zone.peak = std::max (zone.peak, std::abs (s));

        // Boucle : uniquement si le son tient (orgue, lead, disto) et pas s'il décroît.
        const auto attackLen = static_cast<std::int64_t> (attack.size());
        const auto window = static_cast<std::int64_t> (options.loopWindowSec * sampleRate);
        const auto crossfade = static_cast<std::int64_t> (options.loopCrossfadeSec * sampleRate);
        const auto searchStart = std::max<std::int64_t> ({ static_cast<std::int64_t> (0.3 * sampleRate),
                                                           attackLen / 4, window + crossfade });
        const auto loopEnd = attackLen - static_cast<std::int64_t> (0.02 * sampleRate);
        const auto probe = static_cast<std::int64_t> (0.2 * sampleRate);

        bool looped = false;
        if (loopEnd - searchStart > static_cast<std::int64_t> (options.minLoopSec * sampleRate))
        {
            const double startLevel = rms (attack, searchStart, searchStart + probe);
            const double endLevel = rms (attack, loopEnd - probe, loopEnd);
            const bool sustains = startLevel > threshold && endLevel >= startLevel * options.decayRatioForNoLoop;

            if (sustains)
            {
                const auto lp = findLoop (attack, searchStart, loopEnd,
                                          static_cast<std::int64_t> (options.minLoopSec * sampleRate), window);
                if (lp.start >= 0)
                {
                    bakeLoopCrossfade (attack, lp.start, lp.end, crossfade);
                    zone.loopStart = lp.start;
                    zone.loopEnd = lp.end;
                    zone.loopScore = lp.score;
                    looped = true;
                    if (lp.score < 0.6f)
                        inst.warnings.push_back ("Boucle imparfaite sur " + noteName (cn.note) + " (score "
                                                 + std::to_string (lp.score).substr (0, 4) + ").");
                }
            }
        }
        if (! looped)
            applyFadeOut (attack, fade10ms);

        zone.attack = SampleBuffer::fromFloat (attack);
        zone.release = SampleBuffer::fromFloat (release);
        inst.zones.push_back (std::move (zone));
    }

    if (missing > 0)
        inst.warnings.push_back (std::to_string (missing) + " note(s) hors de l'enregistrement : le WAV est trop court "
                                 "ou ne commence pas avec le fichier MIDI.");

    if (progress)
        progress (1.0f);

    if (inst.zones.empty())
    {
        result.error = "Aucune note exploitable : le WAV correspond-il bien au profil de capture choisi ?";
        return result;
    }

    result.ok = true;
    return result;
}

} // namespace tms
