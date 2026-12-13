#include "engine/AudioDevices.h"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <tuple>

#include <dlfcn.h>

#include <juce_core/juce_core.h>

namespace up::engine {

namespace {

// Constantes de l'API JACK (jack/types.h).
constexpr int           kJackNoStartServer = 0x01;
constexpr unsigned long kJackPortIsInput   = 0x1;
constexpr unsigned long kJackPortIsOutput  = 0x2;
constexpr const char*   kJackAudioType     = "32 bit float mono audio";

// Les quelques fonctions de libjack utilisées, chargées une fois pour toutes.
struct JackApi {
    void* (*clientOpen)(const char*, int, int*, ...)                      = nullptr;
    int (*clientClose)(void*)                                             = nullptr;
    int (*activate)(void*)                                                = nullptr;
    const char** (*getPorts)(void*, const char*, const char*, unsigned long) = nullptr;
    int (*setBufferSize)(void*, unsigned)                                 = nullptr;
    void (*free)(void*)                                                   = nullptr;
};

const JackApi* jackApi() {
    static const auto api = []() -> std::optional<JackApi> {
        void* library = dlopen("libjack.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (library == nullptr)
            library = dlopen("libjack.so", RTLD_LAZY | RTLD_LOCAL);
        if (library == nullptr)
            return std::nullopt;

        const auto symbol = [library](const char* name) { return dlsym(library, name); };
        JackApi    jack;
        jack.clientOpen    = reinterpret_cast<decltype(jack.clientOpen)>(symbol("jack_client_open"));
        jack.clientClose   = reinterpret_cast<decltype(jack.clientClose)>(symbol("jack_client_close"));
        jack.activate      = reinterpret_cast<decltype(jack.activate)>(symbol("jack_activate"));
        jack.getPorts      = reinterpret_cast<decltype(jack.getPorts)>(symbol("jack_get_ports"));
        jack.setBufferSize = reinterpret_cast<decltype(jack.setBufferSize)>(symbol("jack_set_buffer_size"));
        jack.free          = reinterpret_cast<decltype(jack.free)>(symbol("jack_free"));
        if (jack.free == nullptr)
            jack.free = std::free;
        if (jack.clientOpen == nullptr || jack.clientClose == nullptr || jack.activate == nullptr
            || jack.getPorts == nullptr || jack.setBufferSize == nullptr)
            return std::nullopt;
        return jack; // La bibliothèque reste chargée : JUCE s'en sert aussi.
    }();
    return api ? &*api : nullptr;
}

juce::String text(const std::string& utf8) { return juce::String::fromUTF8(utf8.c_str()); }

int channelsOf(const AudioDevice& device, bool input) {
    return input ? device.captureChannels : device.playbackChannels;
}

// Première partie du nom (« Focusrite », « Scarlett »…) : la marque, en général.
juce::String brandOf(const std::string& name) {
    return text(name).upToFirstOccurrenceOf(" ", false, false).toLowerCase();
}

} // namespace

std::vector<AudioDevice> listJackAudioDevices() {
    std::vector<AudioDevice> devices;
    const auto*              jack = jackApi();
    if (jack == nullptr)
        return devices;

    int         status = 0;
    auto* const client = jack->clientOpen("tontonPatchGrid_scan", kJackNoStartServer, &status);
    if (client == nullptr)
        return devices;

    // Ports vus depuis l'hôte : une entrée de la carte est un port de sortie JACK
    // nommé capture_*, une sortie de la carte un port d'entrée nommé playback_*.
    const auto count = [&](unsigned long flags, const char* prefix, bool capture) {
        const auto** ports = jack->getPorts(client, nullptr, kJackAudioType, flags);
        if (ports == nullptr)
            return;
        for (auto** port = ports; *port != nullptr; ++port) {
            const juce::String fullName = juce::String::fromUTF8(*port);
            const auto         owner    = fullName.upToFirstOccurrenceOf(":", false, false);
            if (! fullName.fromFirstOccurrenceOf(":", false, false).startsWith(prefix) || owner.startsWith("tontonPatchGrid"))
                continue;

            auto it = std::find_if(devices.begin(), devices.end(),
                                   [&](const AudioDevice& device) { return text(device.name) == owner; });
            if (it == devices.end())
                it = devices.insert(devices.end(), AudioDevice{owner.toStdString()});
            ++(capture ? it->captureChannels : it->playbackChannels);
        }
        jack->free(static_cast<void*>(ports));
    };
    count(kJackPortIsOutput, "capture", true);
    count(kJackPortIsInput, "playback", false);

    jack->clientClose(client);
    return devices;
}

std::vector<AudioDevice> usableAudioDevices(const std::vector<AudioDevice>& devices, bool input) {
    std::vector<AudioDevice> usable;
    for (const auto& device : devices)
        if (channelsOf(device, input) > 0)
            usable.push_back(device);
    return usable;
}

std::string chooseAudioDevice(const std::vector<AudioDevice>& devices, const std::string& wanted, bool input,
                              const std::string& companion) {
    const auto usable  = usableAudioDevices(devices, input);
    const auto pattern = text(wanted);

    for (const auto& device : usable)
        if (! wanted.empty() && text(device.name) == pattern)
            return device.name;

    const AudioDevice* best = nullptr;
    auto               rank = [&](const AudioDevice& device) {
        return std::make_tuple(channelsOf(device, input),
                               ! companion.empty() && brandOf(device.name) == brandOf(companion),
                               channelsOf(device, ! input) == 0);
    };
    for (const auto& device : usable) {
        if (! wanted.empty() && ! text(device.name).containsIgnoreCase(pattern))
            continue;
        if (best == nullptr || rank(device) > rank(*best))
            best = &device;
    }
    return best != nullptr ? best->name : std::string();
}

// --- Taille de buffer -------------------------------------------------------------

JackBufferSize::~JackBufferSize() { release(); }

bool JackBufferSize::request(int samples) {
    if (samples <= 0) {
        release();
        return true;
    }
    const auto* jack = jackApi();
    if (jack == nullptr || ! isValidBufferSize(samples))
        return false;

    if (client == nullptr) {
        int status = 0;
        client     = jack->clientOpen("tontonPatchGrid_buffer", kJackNoStartServer, &status);
        if (client == nullptr)
            return false;
        // Un client actif fait partie du graphe : c'est ce qui rend la demande effective.
        if (jack->activate(client) != 0) {
            release();
            return false;
        }
    }
    if (jack->setBufferSize(client, static_cast<unsigned>(samples)) != 0)
        return false;
    requestedSize = samples;
    return true;
}

void JackBufferSize::release() {
    if (client != nullptr)
        if (const auto* jack = jackApi())
            jack->clientClose(client);
    client        = nullptr;
    requestedSize = 0;
}

} // namespace up::engine
