#pragma once

// AudioDevices.h — les périphériques audio de la machine, le choix de la carte
// et la taille de buffer.
//
// Sous PipeWire, JACK voit chaque nœud comme un « client » : entrées séparées
// d'une interface, nœud qui porte toutes ses entrées, sorties, moniteurs, ports
// MIDI… JUCE ne donne que les noms. Pour désigner la bonne carte, on compte
// nous-mêmes ses ports audio physiques : `capture_*` (entrées de la carte) et
// `playback_*` (sorties). Moniteurs, MIDI et nœuds internes n'en ont pas.
//
// libjack est chargée dynamiquement, comme le fait JUCE : rien à lier.

#include <string>
#include <vector>

namespace up::engine {

struct AudioDevice {
    std::string name;                 // Nom du client JACK (= nom du périphérique pour JUCE)
    int         captureChannels  = 0; // Entrées physiques
    int         playbackChannels = 0; // Sorties physiques
};

// Clients JACK qui ont des ports audio physiques, dans l'ordre du serveur.
// Vide si JACK (ou pipewire-jack) est absent.
std::vector<AudioDevice> listJackAudioDevices();

// Périphériques qui ont au moins une entrée (`input`) ou une sortie.
std::vector<AudioDevice> usableAudioDevices(const std::vector<AudioDevice>& devices, bool input);

// Choisit un périphérique d'entrée (ou de sortie). `wanted` restreint aux noms
// qui le contiennent (sans casse, nom exact prioritaire) ; vide si aucun ne
// convient. Parmi les candidats : le plus de canaux, puis la même marque que
// `companion` (le périphérique de l'autre sens), puis un périphérique dédié à
// ce sens plutôt qu'un duplex.
std::string chooseAudioDevice(const std::vector<AudioDevice>& devices, const std::string& wanted, bool input,
                              const std::string& companion = {});

// Tailles de buffer proposées (puissances de 2, comme l'exige JACK).
inline constexpr int kBufferSizes[] = {64, 128, 256, 512, 1024};
inline bool isValidBufferSize(int samples) {
    return samples >= 16 && samples <= 4096 && (samples & (samples - 1)) == 0;
}

// Taille de buffer imposée au graphe JACK tant que l'objet vit.
//
// Sous PipeWire, le buffer (« quantum ») est celui du graphe entier et le client
// JACK de JUCE ne le règle pas. Un client discret, sans port, le demande avec
// jack_set_buffer_size : le graphe passe à cette taille en quelques
// millisecondes, et PipeWire revient à son propre réglage dès que ce client se
// ferme (fin de l'application comprise). Avec un vrai serveur JACK, c'est le
// réglage du serveur qui change.
class JackBufferSize {
public:
    JackBufferSize() = default;
    ~JackBufferSize();

    // Demande `samples` ; 0 rend la main au serveur. Faux si JACK est absent
    // ou refuse la taille.
    bool request(int samples);
    int  requested() const noexcept { return requestedSize; }

private:
    void release();

    void* client        = nullptr;
    int   requestedSize = 0;

    JackBufferSize(const JackBufferSize&)            = delete;
    JackBufferSize& operator=(const JackBufferSize&) = delete;
};

} // namespace up::engine
