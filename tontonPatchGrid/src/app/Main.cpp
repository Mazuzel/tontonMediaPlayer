// Main.cpp — l'application tontonPatchGrid : la patch grid.
//
//   tontonPatchGrid [rack.json] [--backend jack|alsa] [--midi all|none|<nom>]
//              [--input <périphérique>] [--output <périphérique>] [--buffer <taille>] [--no-audio]
//              [--osc <port>]
//   tontonPatchGrid [rack.json] --snapshot capture.png [--size 1180x640]
//
// Sans device audio (JACK absent, --no-audio), l'application démarre quand même
// en mode hors ligne : plugins et éditeurs utilisables, sans son.
// --snapshot rend la fenêtre dans un PNG puis quitte (vérification visuelle, doc).
// --osc : port UDP (127.0.0.1) où TLM envoie les états à jouer (tontonOSC) ; 9000 par
// défaut, 0 pour ne pas écouter.

#include <csignal>
#include <cstdio>
#include <memory>
#include <string>

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "app/LocalSettings.h"
#include "app/MainComponent.h"
#include "app/PluginCatalog.h"
#include "app/RackDocument.h"
#include "app/Theme.h"
#include "app/TlmLink.h"
#include "engine/Engine.h"

namespace {

using namespace up::app;

volatile std::sig_atomic_t g_quitRequested = 0;

void onQuitSignal(int) { g_quitRequested = 1; }

const char* const kUsage =
    "Usage : tontonPatchGrid [rack.json] [--backend jack|alsa] [--midi all|none|<nom>]\n"
    "                   [--input <périphérique>] [--output <périphérique>] [--buffer <taille>] [--no-audio]\n"
    "                   [--osc <port> (défaut 9000, 0 : pas d'écoute de TLM)]\n"
    "                   [--snapshot capture.png [--size 1180x640]]\n";

struct Options {
    std::string                   rackPath;
    up::engine::DeviceOptions     device;
    bool                          noAudio = false;
    std::string                   snapshotPath;
    int                           width  = 1180;
    int                           height = 640;
    int                           oscPort = up::app::TlmLink::kDefaultPort;
};

bool parseArguments(const juce::StringArray& args, Options& out, std::string& error) {
    for (int i = 0; i < args.size(); ++i) {
        const auto& arg       = args[i];
        const auto  takeValue = [&]() -> juce::String {
            if (i + 1 >= args.size()) {
                error = arg.toStdString() + " attend une valeur";
                return {};
            }
            return args[++i];
        };

        if (arg == "--no-audio") {
            out.noAudio = true;
        } else if (arg == "--backend" || arg == "--midi" || arg == "--snapshot" || arg == "--size" || arg == "--input"
                   || arg == "--output" || arg == "--buffer" || arg == "--osc") {
            const auto value = takeValue();
            if (value.isEmpty())
                return false;
            if (arg == "--backend")
                out.device.backend = value.toStdString();
            else if (arg == "--midi")
                out.device.midiInputs = value.toStdString();
            else if (arg == "--input")
                out.device.inputDevice = value.toStdString();
            else if (arg == "--output")
                out.device.outputDevice = value.toStdString();
            else if (arg == "--buffer") {
                out.device.bufferSize = value.getIntValue();
                if (! up::engine::isValidBufferSize(out.device.bufferSize)) {
                    error = "Taille de buffer invalide (puissance de 2, de 16 à 4096) : " + value.toStdString();
                    return false;
                }
            }
            else if (arg == "--osc") {
                out.oscPort = value.getIntValue();
                if (! value.containsOnly("0123456789") || out.oscPort < 0 || out.oscPort > 65535) {
                    error = "Port OSC invalide (0 à 65535) : " + value.toStdString();
                    return false;
                }
            }
            else if (arg == "--snapshot")
                out.snapshotPath = value.toStdString();
            else {
                out.width  = value.upToFirstOccurrenceOf("x", false, true).getIntValue();
                out.height = value.fromFirstOccurrenceOf("x", false, true).getIntValue();
                if (out.width < 200 || out.height < 150) {
                    error = "Taille invalide : " + value.toStdString();
                    return false;
                }
            }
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
    return true;
}

class MainWindow final : public juce::DocumentWindow {
public:
    explicit MainWindow(std::unique_ptr<MainComponent> component)
        : DocumentWindow("Tonton Patch Grid", theme::background, DocumentWindow::allButtons) {
        setUsingNativeTitleBar(true);
        auto* content           = component.release();
        content->onTitleChanged = [this](const juce::String& title) { setName(title); };
        setName(content->windowTitle());
        setContentOwned(content, true);
        setResizable(true, false);
        setResizeLimits(760, 300, 10000, 10000);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
        content->grabKeyboardFocus();
    }

    MainComponent& content() { return *static_cast<MainComponent*>(getContentComponent()); }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class Application final : public juce::JUCEApplication, private juce::Timer {
public:
    const juce::String getApplicationName() override { return "tontonPatchGrid"; }
    const juce::String getApplicationVersion() override { return "0.3.0"; }
    bool               moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String&) override {
        Options     options;
        std::string error;
        if (! parseArguments(getCommandLineParameterArray(), options, error)) {
            std::fprintf(stderr, "%s\n\n%s", error.c_str(), kUsage);
            setApplicationReturnValue(2);
            quit();
            return;
        }
        const bool snapshot = ! options.snapshotPath.empty();

        lookAndFeel = std::make_unique<theme::LookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel(lookAndFeel.get());

        catalog = std::make_unique<PluginCatalog>();
        engine  = std::make_unique<up::engine::Engine>();
        engine->setKnownPlugins(&catalog->list());

        // Le device est ouvert avec un rack vide ; le document y charge ensuite
        // le vrai rack (et les entrées audio sont ajoutées au besoin).
        juce::String audioError;
        if (! options.noAudio && ! snapshot) {
            // Carte son : celle de la ligne de commande, sinon celle retenue sur la machine.
            auto       device   = options.device;
            const auto saved    = LocalSettings::load();
            const bool useSaved = device.inputDevice.empty() && device.outputDevice.empty();
            if (useSaved) {
                device.inputDevice  = saved.inputDevice;
                device.outputDevice = saved.outputDevice;
            }
            if (device.bufferSize == 0)
                device.bufferSize = saved.bufferSize;
            up::engine::BuildReport ignored;
            bool started = engine->start(up::Rack{}, device, ignored, error);
            if (! started && useSaved && (! saved.inputDevice.empty() || ! saved.outputDevice.empty())) {
                // Carte retenue absente (débranchée ?) : choix automatique.
                device.inputDevice.clear();
                device.outputDevice.clear();
                started = engine->start(up::Rack{}, device, ignored, error);
            }
            if (started) {
                const auto& info = engine->deviceInfo();
                std::printf("Audio : %s · %.0f Hz · buffer %d · entrée %s · sortie %s\n", info.type.c_str(),
                            info.sampleRate, info.blockSize, info.inputDevice.c_str(), info.outputDevice.c_str());
                std::fflush(stdout);
            } else {
                std::fprintf(stderr, "Audio indisponible : %s\n", error.c_str());
                audioError = ui(error);
            }
        }
        if (! engine->isRunning())
            engine->startOffline(up::Rack{});

        document = std::make_unique<RackDocument>(*engine);
        std::string openError;
        auto rackFile = juce::File::getCurrentWorkingDirectory().getChildFile(ui(options.rackPath));
        // Un dossier de bundle désigne son rack.json.
        if (rackFile.isDirectory())
            rackFile = rackFile.getChildFile("rack.json");
        if (options.rackPath.empty() || ! document->open(rackFile, openError)) {
            if (! options.rackPath.empty())
                std::fprintf(stderr, "Rack non ouvert (%s) : nouveau rack vide.\n", openError.c_str());
            document->newRack();
        }

        if (! snapshot)
            tlm = std::make_unique<TlmLink>(*document, options.oscPort);
        auto component = std::make_unique<MainComponent>(*engine, *document, *catalog, audioError, tlm.get());

        if (snapshot) {
            component->setSize(options.width, options.height);
            snapshotComponent = std::move(component);
            // Laisse passer les notifications asynchrones du document avant de rendre.
            juce::Timer::callAfterDelay(300, [this, path = options.snapshotPath] { writeSnapshot(path); });
            return;
        }

        mainWindow = std::make_unique<MainWindow>(std::move(component));
        if (! openError.empty()) {
            std::fprintf(stderr, "Ouverture impossible : %s\n", openError.c_str());
            mainWindow->content().showError(ui("Ouverture impossible"), ui(openError));
        }

        std::signal(SIGINT, onQuitSignal);
        std::signal(SIGTERM, onQuitSignal);
        startTimer(100);
    }

    void shutdown() override {
        stopTimer();
        mainWindow.reset();
        snapshotComponent.reset();
        tlm.reset();
        document.reset();
        engine.reset();
        catalog.reset();
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
        lookAndFeel.reset();
    }

    // Fermeture de la fenêtre, Ctrl+C : on propose d'enregistrer d'abord.
    void systemRequestedQuit() override {
        if (mainWindow != nullptr)
            mainWindow->content().confirmDiscard([] { juce::JUCEApplication::quit(); });
        else
            quit();
    }

    void anotherInstanceStarted(const juce::String&) override {}

private:
    void timerCallback() override {
        if (g_quitRequested == 0)
            return;
        g_quitRequested = 0;
        systemRequestedQuit();
    }

    void writeSnapshot(const std::string& path) {
        const auto file  = juce::File::getCurrentWorkingDirectory().getChildFile(ui(path));
        const auto image = snapshotComponent->createComponentSnapshot(snapshotComponent->getLocalBounds());

        file.deleteFile(); // FileOutputStream ajoute à la fin d'un fichier existant
        juce::FileOutputStream stream(file);
        const bool ok = stream.openedOk() && juce::PNGImageFormat().writeImageToStream(image, stream);
        std::fprintf(ok ? stdout : stderr, ok ? "Capture : %s\n" : "Capture impossible : %s\n",
                     file.getFullPathName().toRawUTF8());
        setApplicationReturnValue(ok ? 0 : 1);
        quit();
    }

    std::unique_ptr<theme::LookAndFeel>  lookAndFeel;
    std::unique_ptr<PluginCatalog>       catalog;
    std::unique_ptr<up::engine::Engine>  engine;
    std::unique_ptr<RackDocument>        document;
    std::unique_ptr<TlmLink>             tlm;
    std::unique_ptr<MainWindow>          mainWindow;
    std::unique_ptr<MainComponent>       snapshotComponent;
};

} // namespace

START_JUCE_APPLICATION(Application)
