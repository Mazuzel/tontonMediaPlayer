// Main.cpp — hôte console de tontonPatchGrid (phase 2, sans interface graphique).
//
// Charge un rack.json, instancie ses plugins dans le moteur et joue via JACK
// (PipeWire) jusqu'à Ctrl+C.
//
//   tontonPatchGrid_host <rack.json> [--backend jack|alsa] [--midi all|none|<nom>]
//                   [--input <périphérique>] [--output <périphérique>] [--buffer <taille>]
//   tontonPatchGrid_host <rack.json> --check      instancie sans ouvrir de device
//   tontonPatchGrid_host --list-devices           liste les périphériques audio

#include <csignal>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <juce_audio_utils/juce_audio_utils.h>

#include "engine/Engine.h"
#include "model/RackEditing.h"
#include "persistence/Bundle.h"
#include "persistence/RackSerializer.h"

namespace {

volatile std::sig_atomic_t g_quitRequested = 0;

void onQuitSignal(int) { g_quitRequested = 1; }

const char* const kUsage =
    "Usage : tontonPatchGrid_host <rack.json> [--backend jack|alsa] [--midi all|none|<nom>]\n"
    "                        [--input <périphérique>] [--output <périphérique>] [--buffer <taille>] [--check]\n"
    "        tontonPatchGrid_host --list-devices [--backend jack|alsa]\n"
    "  --backend       type de device audio (défaut : jack, servi par PipeWire)\n"
    "  --midi          entrées MIDI à ouvrir (défaut : all)\n"
    "  --input         périphérique d'entrée audio, nom ou partie du nom (défaut : automatique)\n"
    "  --output        périphérique de sortie audio, nom ou partie du nom (défaut : automatique)\n"
    "  --buffer        taille de buffer en échantillons (64, 128, 256…) ; défaut : celle du serveur\n"
    "  --check         instancie le rack hors ligne, affiche le bilan et quitte\n"
    "  --list-devices  liste les périphériques audio utilisables (* : choix automatique)\n";

struct Options {
    std::string                rackPath;
    up::engine::DeviceOptions  device;
    bool                       check = false;
    bool                       listDevices = false;
    bool                       help  = false;
};

bool parseArguments(const juce::StringArray& args, Options& out, std::string& error) {
    for (int i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == "--help" || arg == "-h") {
            out.help = true;
        } else if (arg == "--check") {
            out.check = true;
        } else if (arg == "--list-devices") {
            out.listDevices = true;
        } else if (arg == "--buffer") {
            if (i + 1 >= args.size()) {
                error = "--buffer attend une valeur";
                return false;
            }
            out.device.bufferSize = args[++i].getIntValue();
            if (! up::engine::isValidBufferSize(out.device.bufferSize)) {
                error = "Taille de buffer invalide (puissance de 2, de 16 à 4096)";
                return false;
            }
        } else if (arg == "--backend" || arg == "--midi" || arg == "--input" || arg == "--output") {
            if (i + 1 >= args.size()) {
                error = arg.toStdString() + " attend une valeur";
                return false;
            }
            auto& target = arg == "--backend" ? out.device.backend
                           : arg == "--midi"  ? out.device.midiInputs
                           : arg == "--input" ? out.device.inputDevice
                                              : out.device.outputDevice;
            target = args[++i].toStdString();
        } else if (arg.startsWith("-")) {
            error = "Option inconnue : " + arg.toStdString();
            return false;
        } else if (out.rackPath.empty()) {
            out.rackPath = arg.toStdString();
        } else {
            error = "Argument en trop : " + arg.toStdString();
            return false;
        }
    }
    if (out.rackPath.empty() && ! out.help && ! out.listDevices) {
        error = "Fichier rack manquant";
        return false;
    }
    return true;
}

void printDevice(const up::engine::DeviceInfo& info) {
    std::printf("Audio : %s / %s — %.0f Hz, buffer %d (%.1f ms), %d entrée(s), %d sortie(s), latence %d éch.\n",
                info.type.c_str(), info.name.c_str(), info.sampleRate, info.blockSize,
                1000.0 * info.blockSize / info.sampleRate, info.inputChannels, info.outputChannels,
                info.latencySamples);
    std::printf("        entrée %s · sortie %s\n", info.inputDevice.empty() ? "(aucune)" : info.inputDevice.c_str(),
                info.outputDevice.empty() ? "(aucune)" : info.outputDevice.c_str());
    std::printf("MIDI  : %s\n", info.midiInputs.empty() ? "aucune entrée" : "");
    for (const auto& name : info.midiInputs)
        std::printf("        - %s\n", name.c_str());
}

void printReport(const up::Rack& rack, const up::engine::BuildReport& report) {
    using up::engine::SlotStatus;

    for (size_t r = 0; r < report.rows.size(); ++r) {
        const auto& row    = rack.rows[r];
        const auto& result = report.rows[r];

        std::printf("\n[%s] %s — %s", result.id.c_str(), result.name.c_str(), up::toString(row.input.type));
        if (row.input.type == up::InputType::Audio)
            std::printf(" %d canal(aux)", row.input.channels);
        std::printf(", MIDI canal %d\n", row.midiChannel);

        for (int i = 0; i < up::kColumnCount; ++i) {
            const auto& slot = result.slots[i];
            switch (slot.status) {
                case SlotStatus::Empty:
                    std::printf("  %d  ·\n", i);
                    break;
                case SlotStatus::Loaded:
                    std::printf("  %d  %s  (%d → %d%s)\n", i, slot.pluginName.c_str(), slot.numInputs,
                                slot.numOutputs, slot.acceptsMidi ? ", MIDI" : "");
                    break;
                case SlotStatus::Failed:
                    std::printf("  %d  ÉCHEC  %s\n", i, slot.error.c_str());
                    break;
            }
        }
        for (const auto& warning : result.warnings)
            std::printf("  !  %s\n", warning.c_str());
    }
    std::printf("\n%d plugin(s) chargé(s), %d échec(s)\n", report.pluginsLoaded(), report.failures());
}

// Périphériques utilisables du backend, choix automatique marqué d'une étoile.
bool listDevices(const std::string& backend) {
    if (juce::String(backend).equalsIgnoreCase("JACK")) {
        const auto devices = up::engine::listJackAudioDevices();
        if (devices.empty()) {
            std::fprintf(stderr, "Aucun périphérique JACK (serveur JACK / PipeWire joignable ?)\n");
            return false;
        }
        const auto input  = up::engine::chooseAudioDevice(devices, {}, true);
        const auto output = up::engine::chooseAudioDevice(devices, {}, false, input);
        for (const auto isInput : {true, false}) {
            std::printf("%s :\n", isInput ? "Entrées" : "Sorties");
            for (const auto& device : up::engine::usableAudioDevices(devices, isInput))
                std::printf("  %s %s  (%d)\n", device.name == (isInput ? input : output) ? "*" : " ", device.name.c_str(),
                            isInput ? device.captureChannels : device.playbackChannels);
        }
        return true;
    }

    juce::AudioDeviceManager manager;
    for (auto* type : manager.getAvailableDeviceTypes()) {
        if (! type->getTypeName().equalsIgnoreCase(juce::String(backend)))
            continue;
        type->scanForDevices();
        for (const auto isInput : {true, false}) {
            std::printf("%s (%s) :\n", isInput ? "Entrées" : "Sorties", type->getTypeName().toRawUTF8());
            for (const auto& name : type->getDeviceNames(isInput))
                std::printf("    %s\n", name.toRawUTF8());
        }
        return true;
    }
    std::fprintf(stderr, "Backend audio « %s » indisponible\n", backend.c_str());
    return false;
}

class HostApplication final : public juce::JUCEApplication, private juce::Timer {
public:
    const juce::String getApplicationName() override { return "tontonPatchGrid"; }
    const juce::String getApplicationVersion() override { return "0.2.0"; }
    bool               moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String&) override {
        Options     options;
        std::string error;
        if (! parseArguments(getCommandLineParameterArray(), options, error)) {
            std::fprintf(stderr, "%s\n\n%s", error.c_str(), kUsage);
            return finish(2);
        }
        if (options.help) {
            std::fputs(kUsage, stdout);
            return finish(0);
        }
        if (options.listDevices)
            return finish(listDevices(options.device.backend) ? 0 : 1);

        if (! up::loadRackFromFile(options.rackPath, rack, error)) {
            std::fprintf(stderr, "Chargement du rack impossible : %s\n", error.c_str());
            return finish(1);
        }
        std::printf("Rack « %s » : %zu ligne(s)\n", rack.name.c_str(), rack.rows.size());
        for (const auto& row : rack.rows)
            rowLabels.push_back(row.name.empty() ? row.id : row.name);

        // Racine du bundle exportée avant l'instanciation des plugins.
        up::exportBundleRoot(up::findBundleRoot(options.rackPath));

        engine = std::make_unique<up::engine::Engine>();

        if (options.check) {
            const auto report = engine->check(rack);
            printReport(rack, report);
            return finish(report.ok() ? 0 : 1);
        }

        up::engine::BuildReport report;
        if (! engine->start(rack, options.device, report, error)) {
            std::fprintf(stderr, "Démarrage audio impossible : %s\n", error.c_str());
            return finish(1);
        }
        printDevice(engine->deviceInfo());
        printReport(rack, report);

        // L'état actif de chaque ligne (cet hôte ne suit pas tlm).
        engine->recallActiveStates(rack);

        std::printf("\nEn jeu — Ctrl+C pour quitter.\n");
        std::fflush(stdout);

        std::signal(SIGINT, onQuitSignal);
        std::signal(SIGTERM, onQuitSignal);
        startTimer(100);
    }

    void shutdown() override {
        stopTimer();
        // Bilan du témoin d'activité : utile pour vérifier qu'un clavier atteint sa ligne.
        if (engine != nullptr && engine->isRunning()) {
            std::printf("Messages MIDI reçus par ligne :\n");
            for (size_t r = 0; r < rowLabels.size(); ++r)
                std::printf("  %s : %u\n", rowLabels[r].c_str(), engine->midiActivity(static_cast<int>(r)));
            std::fflush(stdout);
        }
        engine.reset();
    }

    void anotherInstanceStarted(const juce::String&) override {}

private:
    void finish(int exitCode) {
        std::fflush(stdout);
        setApplicationReturnValue(exitCode);
        quit();
    }

    // Le handler de signal ne fait que lever un drapeau ; l'arrêt se fait ici,
    // sur le message thread.
    void timerCallback() override {
        if (g_quitRequested == 0)
            return;
        stopTimer();
        std::printf("\nArrêt.\n");
        finish(0);
    }

    up::Rack                            rack;
    std::unique_ptr<up::engine::Engine> engine;
    std::vector<std::string>            rowLabels;
};

} // namespace

START_JUCE_APPLICATION(HostApplication)
