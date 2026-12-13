#pragma once

#include "core/Instrument.h"

#include <array>
#include <cstdint>
#include <vector>

namespace tms
{

// Instrument + tables de correspondance note → zone, calculées hors du thread
// audio (allocations) avant d'être confiées au moteur.
class PreparedInstrument
{
public:
    explicit PreparedInstrument (Instrument inst);

    const Instrument& instrument() const { return inst; }
    int velocityLayerCount() const { return static_cast<int> (velocities.size()); }
    int velocityAt (int index) const { return velocities[(size_t) index]; }
    int morphLayerCount() const { return morphLayers; }

    // Zone la plus proche pour (couche morph, couche vélocité, note), ou nullptr.
    const Zone* zoneFor (int morph, int velIndex, int note) const;

private:
    Instrument inst;
    std::vector<int> velocities; // vélocités captées, triées
    int morphLayers = 1;
    std::vector<std::array<int, 128>> map; // index : morph * nbVélocités + vélocité
};

// Lecteur polyphonique mono, sans allocation dans render().
// Chaque voix garde l'instrument avec lequel elle a démarré : changer d'instrument
// (banque) ne coupe pas les notes tenues ni les queues de release.
class SamplerEngine
{
public:
    static constexpr int kMaxVoices = 24; // voix en cours de fondu comprises
    static constexpr int kPolyphony = 16;

    void prepare (double hostSampleRate);
    // Instrument des prochaines notes. Ne coupe rien.
    void setInstrument (const PreparedInstrument* instrument) { current = instrument; }

    // Éteint en douceur les voix dont l'instrument n'est pas dans `live`
    // (instrument retiré de la banque), et indique si plus aucune voix n'en utilise.
    void fadeOutVoicesNotIn (const PreparedInstrument* const* live, int count);
    bool onlyUses (const PreparedInstrument* const* live, int count) const;

    void noteOn (int note, int velocity);
    void noteOff (int note);
    void setSustain (bool down);
    void setPitchBend (float normalized); // -1 .. 1
    void allNotesOff();

    void setGain (float linear) { targetGain = linear; }
    void setMorph (float amount) { targetMorph = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount); }
    void setVelocitySensitivity (float s) { velocitySensitivity = s; }
    void setBendRange (float semitones) { bendRange = semitones; }

    // Écrit (et n'additionne pas) numSamples échantillons mono dans out.
    void render (float* out, int numSamples);

    int activeVoiceCount() const;

private:
    struct Player
    {
        const Zone* zone = nullptr;
        int morph = 0;
        float velWeight = 0.0f;
        double baseIncrement = 1.0;
        double pos = 0.0;
        double relPos = 0.0;
        bool attackActive = true;
        bool releasing = false;
        bool done = false;
        int xfadeRemaining = 0;
    };

    struct Voice
    {
        bool active = false;
        int note = -1;
        bool held = false;
        bool sustained = false;
        bool killing = false;
        int killRemaining = 0;
        std::uint64_t age = 0;
        const PreparedInstrument* inst = nullptr;
        int numPlayers = 0;
        std::array<Player, 4> players;
    };

    void startRelease (Voice& v);
    void kill (Voice& v);
    Voice* allocateVoice();
    float renderPlayer (Player& p, double increment);

    const PreparedInstrument* current = nullptr;
    std::array<Voice, kMaxVoices> voices;
    double hostRate = 48000.0;
    std::uint64_t ageCounter = 0;
    bool sustainDown = false;

    float targetGain = 1.0f, gain = 1.0f;
    float targetMorph = 0.0f, morph = 0.0f;
    float velocitySensitivity = 1.0f;
    float bendRange = 2.0f;
    float bend = 0.0f;
    int releaseXfadeLen = 720;
    int killLen = 144;
};

} // namespace tms
