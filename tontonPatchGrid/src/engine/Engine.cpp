#include "engine/Engine.h"

#include <algorithm>

#include "model/RackEditing.h"

namespace up::engine {

Engine::Engine()
    : resolver(formatManager),
      rackGraph([this](const PluginRef& ref, double sampleRate, int blockSize, std::string& error) {
          return resolver.instantiate(ref, sampleRate, blockSize, error);
      }) {
    juce::addDefaultFormatsToManager(formatManager); // VST3 + LV2 (selon JUCE_PLUGINHOST_*)
}

Engine::~Engine() { stop(); }

// --- Device -------------------------------------------------------------------

bool Engine::openDevice(int numInputChannels, int numOutputChannels, const DeviceOptions& options, std::string& error) {
    const auto& backend = options.backend;
    juce::AudioIODeviceType* type = nullptr;
    juce::StringArray        available;
    for (auto* candidate : deviceManager.getAvailableDeviceTypes()) {
        available.add(candidate->getTypeName());
        if (candidate->getTypeName().equalsIgnoreCase(juce::String(backend)))
            type = candidate;
    }
    if (type == nullptr) {
        error = "Backend audio « " + backend + " » indisponible (disponibles : "
                + available.joinIntoString(", ").toStdString() + ")";
        return false;
    }

    deviceManager.setCurrentAudioDeviceType(type->getTypeName(), true);
    type->scanForDevices();

    // Entrée et sortie désignées dès l'ouverture : sans périphérique d'entrée,
    // JUCE ignorerait les entrées demandées plus tard (première ligne audio).
    juce::AudioDeviceManager::AudioDeviceSetup setup;
    if (type->getTypeName() == "JACK") {
        const auto devices = listJackAudioDevices();
        const auto input   = chooseAudioDevice(devices, options.inputDevice, true);
        const auto output  = chooseAudioDevice(devices, options.outputDevice, false, input);
        for (const auto isInput : {true, false}) {
            const auto& wanted = isInput ? options.inputDevice : options.outputDevice;
            if (wanted.empty() || ! (isInput ? input : output).empty())
                continue;
            std::string available;
            for (const auto& device : usableAudioDevices(devices, isInput))
                available += (available.empty() ? "" : ", ") + device.name;
            error = std::string(isInput ? "Entrée" : "Sortie") + " audio « " + wanted + " » introuvable (disponibles : "
                    + available + ")";
            return false;
        }
        setup.inputDeviceName  = juce::String::fromUTF8(input.c_str());
        setup.outputDeviceName = juce::String::fromUTF8(output.c_str());
    } else {
        const auto pick = [type](const std::string& wanted, bool isInput) {
            if (! wanted.empty())
                return juce::String::fromUTF8(wanted.c_str());
            const auto names = type->getDeviceNames(isInput);
            return names[std::max(0, type->getDefaultDeviceIndex(isInput))];
        };
        setup.inputDeviceName  = pick(options.inputDevice, true);
        setup.outputDeviceName = pick(options.outputDevice, false);
    }
    setup.useDefaultInputChannels  = false;
    setup.useDefaultOutputChannels = false;
    setup.inputChannels.setRange(0, numInputChannels, true);
    setup.outputChannels.setRange(0, numOutputChannels, true);

    // Pas de repli silencieux sur un autre device : en live, mieux vaut une
    // erreur claire qu'un son qui sort ailleurs.
    // Buffer : sous JACK / PipeWire, demandé au graphe avant d'ouvrir le device ;
    // ailleurs, réglage du device.
    const bool jack = type->getTypeName() == "JACK";
    if (jack) {
        if (! jackBuffer.request(options.bufferSize)) {
            error = "Taille de buffer " + std::to_string(options.bufferSize) + " refusée par JACK";
            return false;
        }
    } else {
        setup.bufferSize = options.bufferSize;
    }
    requestedBufferSize = options.bufferSize;

    const auto message = deviceManager.initialise(numInputChannels, numOutputChannels, nullptr, false, {}, &setup);
    if (message.isNotEmpty()) {
        error = message.toStdString();
        return false;
    }
    if (deviceManager.getCurrentAudioDevice() == nullptr) {
        error = "Aucun device " + type->getTypeName().toStdString()
                + " n'a pu être ouvert (serveur JACK / PipeWire joignable ?)";
        return false;
    }
    // Le lecteur n'est pas encore branché : il lira la bonne taille en démarrant.
    if (jack)
        waitForBufferSize(options.bufferSize);
    requestedInputChannels  = numInputChannels;
    requestedOutputChannels = numOutputChannels;
    return true;
}

void Engine::refreshDeviceInfo() {
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr) {
        info.inputChannels = info.outputChannels = info.availableInputs = info.availableOutputs = 0;
        return;
    }
    const auto setup    = deviceManager.getAudioDeviceSetup();
    info.inputDevice    = setup.inputDeviceName.toStdString();
    info.outputDevice   = setup.outputDeviceName.toStdString();
    info.type           = device->getTypeName().toStdString();
    info.name           = device->getName().toStdString();
    info.sampleRate     = device->getCurrentSampleRate();
    info.blockSize      = device->getCurrentBufferSizeSamples();
    info.requestedBufferSize = requestedBufferSize;
    info.inputChannels  = device->getActiveInputChannels().countNumberOfSetBits();
    info.outputChannels = device->getActiveOutputChannels().countNumberOfSetBits();
    info.availableInputs  = device->getInputChannelNames().size();
    info.availableOutputs = device->getOutputChannelNames().size();
    info.latencySamples = device->getInputLatencyInSamples() + device->getOutputLatencyInSamples();
}

void Engine::syncMidiInputs() {
    const juce::String wanted(midiSelection);
    juce::StringArray  stillOpen;
    info.midiInputs.clear();

    for (const auto& device : juce::MidiInput::getAvailableDevices()) {
        const bool wantedHere = wanted == "all" || (wanted != "none" && device.name.containsIgnoreCase(wanted));
        if (! wantedHere)
            continue;
        if (! openedMidiInputs.contains(device.identifier))
            deviceManager.setMidiInputDeviceEnabled(device.identifier, true);
        stillOpen.add(device.identifier);
        info.midiInputs.push_back(device.name.toStdString());
    }

    // Un port débranché est fermé : il sera rouvert proprement s'il revient.
    for (const auto& identifier : openedMidiInputs)
        if (! stillOpen.contains(identifier))
            deviceManager.setMidiInputDeviceEnabled(identifier, false);

    openedMidiInputs = stillOpen;
}

BuildConfig Engine::liveConfig() const {
    return {info.sampleRate, info.blockSize, info.inputChannels, info.outputChannels};
}

BuildConfig Engine::offlineConfig(const Rack& rack) {
    BuildConfig config;
    config.numInputChannels  = RackGraph::requiredInputChannels(rack);
    config.numOutputChannels = RackGraph::requiredOutputChannels(rack);
    return config;
}

void Engine::syncChannels(const Rack& rack) {
    if (currentMode == EngineMode::Offline) {
        const int  inputs  = RackGraph::requiredInputChannels(rack);
        const int  outputs = RackGraph::requiredOutputChannels(rack);
        const auto config  = rackGraph.config();
        if (inputs == config.numInputChannels && outputs == config.numOutputChannels)
            return;
        // Graphe non rendu : on peut le reconfigurer directement.
        rackGraph.graph().setPlayConfigDetails(inputs, outputs, config.sampleRate, config.blockSize);
        rackGraph.setChannelCounts(rack, inputs, outputs);
        return;
    }

    if (currentMode == EngineMode::Live && growDevice(rack))
        rackGraph.setChannelCounts(rack, info.inputChannels, info.outputChannels);
}

bool Engine::growDevice(const Rack& rack) {
    const int inputs  = std::max(RackGraph::requiredInputChannels(rack), requestedInputChannels);
    const int outputs = std::max(RackGraph::requiredOutputChannels(rack), requestedOutputChannels);
    if (inputs == requestedInputChannels && outputs == requestedOutputChannels)
        return false;

    // Le device redémarre ; le lecteur reconfigure et reprépare le graphe au passage.
    auto setup                     = deviceManager.getAudioDeviceSetup();
    setup.useDefaultInputChannels  = false;
    setup.useDefaultOutputChannels = false;
    setup.inputChannels.clear();
    setup.inputChannels.setRange(0, inputs, true);
    setup.outputChannels.clear();
    setup.outputChannels.setRange(0, outputs, true);
    deviceManager.setAudioDeviceSetup(setup, true);
    requestedInputChannels  = inputs;
    requestedOutputChannels = outputs;

    refreshDeviceInfo();
    return true;
}

// --- Cycle de vie -------------------------------------------------------------

bool Engine::start(const Rack& rack, const DeviceOptions& options, BuildReport& report, std::string& error) {
    stop();

    if (! openDevice(RackGraph::requiredInputChannels(rack), RackGraph::requiredOutputChannels(rack), options, error)) {
        deviceManager.closeAudioDevice();
        return false;
    }
    refreshDeviceInfo();

    // Le graphe est construit aux réglages réels du device, ceux que le lecteur
    // lui imposera au démarrage.
    report = rackGraph.build(rack, liveConfig());

    player.setProcessor(&rackGraph.graph());
    deviceManager.addAudioCallback(&player);

    // MIDI : les ports choisis sont suivis, y compris ceux branchés plus tard.
    deviceManager.addMidiInputDeviceCallback({}, &player);
    midiSelection = options.midiInputs;
    syncMidiInputs();
    midiDeviceWatch = juce::MidiDeviceListConnection::make([this] { syncMidiInputs(); });

    currentMode = EngineMode::Live;
    return true;
}

BuildReport Engine::startOffline(const Rack& rack) {
    stop();
    currentMode = EngineMode::Offline;
    return rackGraph.build(rack, offlineConfig(rack));
}

void Engine::stop() {
    stopTimer();

    midiDeviceWatch = {};
    for (const auto& identifier : openedMidiInputs)
        deviceManager.setMidiInputDeviceEnabled(identifier, false);
    openedMidiInputs.clear();
    deviceManager.removeMidiInputDeviceCallback({}, &player);

    deviceManager.removeAudioCallback(&player);
    player.setProcessor(nullptr);
    deviceManager.closeAudioDevice();
    rackGraph.clear();

    jackBuffer.request(0); // PipeWire reprend son propre réglage
    info                    = {};
    requestedInputChannels  = 0;
    requestedOutputChannels = 0;
    requestedBufferSize     = 0;
    currentMode            = EngineMode::Stopped;
}

BuildReport Engine::check(const Rack& rack) {
    auto report = startOffline(rack);
    stop();
    return report;
}

void Engine::timerCallback() {
    if (rackGraph.poll(juce::Time::getMillisecondCounter()) && onDeferredRecall)
        onDeferredRecall();
    if (! rackGraph.hasPendingRecall())
        stopTimer();
}

std::vector<AudioDevice> Engine::audioDevices(bool input) {
    auto* type = deviceManager.getCurrentDeviceTypeObject();
    if (type == nullptr)
        return {};
    type->scanForDevices(); // JUCE doit connaître les noms qu'on lui passera
    if (type->getTypeName() == "JACK")
        return usableAudioDevices(listJackAudioDevices(), input);

    std::vector<AudioDevice> devices;
    for (const auto& name : type->getDeviceNames(input))
        devices.push_back({name.toStdString()});
    return devices;
}

bool Engine::setAudioDevices(const Rack& rack, const std::string& inputDevice, const std::string& outputDevice,
                             std::string& error) {
    if (currentMode != EngineMode::Live) {
        error = "Audio indisponible";
        return false;
    }

    auto setup                     = deviceManager.getAudioDeviceSetup();
    setup.inputDeviceName          = juce::String::fromUTF8(inputDevice.c_str());
    setup.outputDeviceName         = juce::String::fromUTF8(outputDevice.c_str());
    setup.useDefaultInputChannels  = false;
    setup.useDefaultOutputChannels = false;
    setup.inputChannels.clear();
    setup.inputChannels.setRange(0, requestedInputChannels, true);
    setup.outputChannels.clear();
    setup.outputChannels.setRange(0, requestedOutputChannels, true);

    // Le lecteur reconfigure et reprépare le graphe au redémarrage du device.
    const auto message = deviceManager.setAudioDeviceSetup(setup, true);
    refreshDeviceInfo();
    rackGraph.setChannelCounts(rack, info.inputChannels, info.outputChannels);

    if (message.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr) {
        error = message.isNotEmpty() ? message.toStdString() : "Aucun périphérique audio n'a pu être ouvert";
        return false;
    }
    return true;
}

void Engine::waitForBufferSize(int samples) {
    // Le graphe PipeWire change de taille en quelques millisecondes : on laisse
    // au client JACK (celui du device, s'il existe, sinon un nouveau) le temps de le voir.
    if (samples <= 0)
        return;
    for (int waited = 0; waited < 1000; waited += 10) {
        auto* device = deviceManager.getCurrentAudioDevice();
        if (device == nullptr || device->getCurrentBufferSizeSamples() == samples)
            return;
        juce::Thread::sleep(10);
    }
}

bool Engine::setBufferSize(const Rack& rack, int samples, std::string& error) {
    if (currentMode != EngineMode::Live || deviceManager.getCurrentAudioDevice() == nullptr) {
        error = "Audio indisponible";
        return false;
    }
    if (samples != 0 && ! isValidBufferSize(samples)) {
        error = "Taille de buffer invalide : " + std::to_string(samples);
        return false;
    }

    if (deviceManager.getCurrentAudioDevice()->getTypeName() == "JACK") {
        if (! jackBuffer.request(samples)) {
            error = "Taille de buffer " + std::to_string(samples) + " refusée par JACK";
            return false;
        }
        waitForBufferSize(samples);
        // Redémarrage : le lecteur reprépare le graphe et les plugins à la nouvelle taille.
        deviceManager.closeAudioDevice();
        deviceManager.restartLastAudioDevice();
    } else {
        auto setup       = deviceManager.getAudioDeviceSetup();
        setup.bufferSize = samples;
        if (const auto message = deviceManager.setAudioDeviceSetup(setup, true); message.isNotEmpty()) {
            error = message.toStdString();
            return false;
        }
    }
    requestedBufferSize = samples;

    refreshDeviceInfo();
    rackGraph.setBlockSize(info.blockSize);
    rackGraph.setChannelCounts(rack, info.inputChannels, info.outputChannels);
    if (deviceManager.getCurrentAudioDevice() == nullptr) {
        error = "Le périphérique audio n'a pas redémarré";
        return false;
    }
    return true;
}

// --- Chargement et édition ----------------------------------------------------

BuildReport Engine::loadRack(const Rack& rack) {
    switch (currentMode) {
        case EngineMode::Stopped:
            return startOffline(rack);

        case EngineMode::Offline:
            return rackGraph.build(rack, offlineConfig(rack));

        case EngineMode::Live: {
            // Reconstruction complète : le graphe est détaché le temps de la faire.
            player.setProcessor(nullptr);
            growDevice(rack);
            auto report = rackGraph.build(rack, liveConfig());
            player.setProcessor(&rackGraph.graph());
            return report;
        }
    }
    return {};
}

SlotReport Engine::loadSlot(const Rack& rack, int rowIndex, int slotIndex) {
    return rackGraph.loadSlot(rack, rowIndex, slotIndex);
}

RowReport Engine::insertRow(const Rack& rack, int rowIndex) {
    auto report = rackGraph.insertRow(rack, rowIndex);
    syncChannels(rack);
    report.warnings = rackGraph.rowWarnings(rowIndex);
    return report;
}

void Engine::removeRow(const Rack& rack, int rowIndex) { rackGraph.removeRow(rack, rowIndex); }

void Engine::refreshRows(const Rack& rack) {
    rackGraph.refresh(rack);
    syncChannels(rack);
}

// --- États --------------------------------------------------------------------

void Engine::recallState(int rowIndex, const State& state, bool fade) {
    rackGraph.recallState(rowIndex, state, fade);
    if (rackGraph.hasPendingRecall() && ! isTimerRunning())
        startTimer(kPollIntervalMs);
}

void Engine::recallActiveStates(const Rack& rack) {
    for (size_t r = 0; r < rack.rows.size(); ++r)
        if (const auto* state = findState(rack.rows[r], rack.rows[r].activeState))
            rackGraph.recallState(static_cast<int>(r), *state, false);
}

// --- Accès --------------------------------------------------------------------

juce::AudioProcessor* Engine::slotProcessor(int rowIndex, int slotIndex) const {
    return rackGraph.slotProcessor(rowIndex, slotIndex);
}

const std::vector<std::string>& Engine::rowWarnings(int rowIndex) const { return rackGraph.rowWarnings(rowIndex); }

void Engine::setProcessorRemovalCallback(RackGraph::ProcessorCallback callback) {
    rackGraph.setProcessorRemovalCallback(std::move(callback));
}

} // namespace up::engine
