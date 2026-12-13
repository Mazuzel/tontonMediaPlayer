#pragma once

#include <string>
#include <vector>

namespace tms
{

// Une note du fichier MIDI de capture, avec sa position temporelle exacte.
// Le découpage du WAV repose entièrement sur ces positions (pas de détection
// d'attaques fragile) : seul le décalage global est mesuré grâce à la note de synchro.
struct CaptureNote
{
    int note = 60;
    int velocity = 100;
    int morphLayer = 0;   // 0 = mod wheel à 0, 1 = mod wheel à 127
    double onTime = 0.0;  // secondes depuis le début du fichier MIDI
    double offTime = 0.0;
};

// Description complète d'une session de capture. Le même plan sert à générer
// le fichier MIDI et à découper le WAV enregistré : il est donc stocké dans
// chaque instrument produit.
struct CapturePlan
{
    std::string profileId = "orgue";
    int lowNote = 36;
    int highNote = 96;
    int noteStep = 3;
    std::vector<int> velocities { 100 };
    bool morphLayer = false;

    double holdSec = 5.0;    // durée d'appui (sustain capté, recherche de boucle)
    double releaseSec = 1.0; // silence après relâchement (release + queue d'effets)
    double gapSec = 0.3;     // marge supplémentaire entre deux notes

    // Note de synchro : jouée seule au début, elle permet de mesurer la latence
    // de l'enregistrement et le décalage éventuel du début du WAV.
    int syncNote = 72;
    int syncVelocity = 127;
    double syncTime = 1.0;
    double syncLength = 0.2;
    double firstNoteTime = 4.0;
    double morphPassGap = 1.0; // pause avant la passe mod wheel (le synthé se stabilise)

    std::vector<int> rootNotes() const;
    std::vector<CaptureNote> notes() const;
    double totalDuration() const;

    // Profils prédéfinis : "orgue", "lead", "disto".
    static CapturePlan fromProfile (const std::string& profileId, bool withMorphLayer);
    static std::vector<std::string> profileIds();
    static std::string profileLabel (const std::string& profileId);
};

} // namespace tms
