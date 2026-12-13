#include "ofMain.h"
#include "ofApp.h"
#include "ofAppGLFWWindow.h"
#include "ofxXmlSettings.h"
#include "bundle.h"
#ifdef TARGET_LINUX
#include <GLFW/glfw3.h>
#endif

#ifdef TARGET_LINUX
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <sys/stat.h>

/// Detect if the session is running under a Wayland compositor.
static bool isWaylandSession() {
    const char* sessionType = getenv("XDG_SESSION_TYPE");
    const char* waylandDisplay = getenv("WAYLAND_DISPLAY");
    return (sessionType && strcmp(sessionType, "wayland") == 0) ||
           (waylandDisplay && waylandDisplay[0] != '\0');
}

/// Log warnings if the user lacks GPU device permissions.
/// This is the most common reason the app crashes without sudo on Linux.
static void checkGpuPermissions() {
    const char* devices[] = {"/dev/dri/card0", "/dev/dri/renderD128"};
    for (auto dev : devices) {
        struct stat st;
        if (stat(dev, &st) == 0 && access(dev, R_OK | W_OK) != 0) {
            ofLogWarning("main") << "No read/write access to " << dev;
            ofLogWarning("main") << "Add your user to the video and render groups:";
            ofLogWarning("main") << "  sudo usermod -aG video,render $USER";
            ofLogWarning("main") << "Then log out and back in (or reboot).";
        }
    }
}
#endif

//========================================================================
int main(int argc, char* argv[]) {
    // the windows: both by default (control: song info, settings, mapping; display: the visuals only),
    // or only one of them
    bool controlOnly = false, displayOnly = false;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--control_only") controlOnly = true;
        else if (arg == "--display_only") displayOnly = true;
        else {
            std::cerr << "unknown option " << arg << " (options: --control_only, --display_only)" << std::endl;
            return 1;
        }
    }
    if (controlOnly && displayOnly) {
        std::cerr << "--control_only and --display_only exclude each other" << std::endl;
        return 1;
    }

    bool waylandNative = false;

#ifdef TARGET_LINUX
    if (isWaylandSession()) {
        ofLogNotice("main") << "Wayland session detected.";
        ofLogNotice("main") << "GLFW 3.3 does not support Wayland natively — using XWayland.";

        // Ensure DISPLAY is set so GLFW can connect to XWayland.
        // On some compositors XWayland starts on-demand and DISPLAY may be unset.
        const char* display = getenv("DISPLAY");
        if (!display || display[0] == '\0') {
            setenv("DISPLAY", ":0", 0);
            ofLogNotice("main") << "DISPLAY was not set — defaulting to :0 for XWayland.";
        }

        // Future-proof: GLFW 3.4+ reads this env var to choose the platform.
        // Setting it now is harmless for 3.3 and ensures X11 if OF upgrades GLFW.
        setenv("GLFW_PLATFORM", "x11", 0); // 0 = don't override if already set

        // Even through XWayland, window positioning and monitor enumeration may
        // behave differently from native X11. Flag this so we can adjust below.
        waylandNative = true;

        checkGpuPermissions();
    }
#endif

    ofGLFWWindowSettings settings;
    settings.glVersionMajor = 3;
    settings.glVersionMinor = 2;

    // the settings: in the stage bundle ($TONTON_BUNDLE), else next to the binary (bundle.h)
    std::string settingsPath = bundle::settingsPath();
    ofxXmlSettings xmlSettings;
    if (!xmlSettings.load(settingsPath)) {
        ofLogError() << "Could not load the settings from " << settingsPath;
    } else {
        ofLogNotice() << "Loaded the settings from: " << settingsPath;
    }

    // the data path root: the bundle's data/, else data_dir of settings.xml (if any)
    std::string dataDir = bundle::dataDir();
    if (dataDir.empty()) dataDir = xmlSettings.getValue("settings:data_dir", "");
    if (!dataDir.empty()) {
        ofSetDataPathRoot(dataDir);
        ofLogNotice() << "Data path root set to: " << dataDir;
    }

#if defined(TARGET_LINUX) && defined(GLFW_PLATFORM_X11)
    // OF calls X11-only GLFW functions on Linux; GLFW >= 3.4 picks Wayland by default when available
    glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif

    // the app is created after its first window (it uses ofEvents())
    auto newApp = [&] {
        shared_ptr<ofApp> app(new ofApp);
        app->displayOnly = displayOnly;
        return app;
    };

    // the display window settings (position and size from the settings; on Wayland/XWayland the
    // compositor places the windows: positions are skipped)
    auto displaySettings = [&](ofGLFWWindowSettings s) {
        s.setSize(xmlSettings.getValue("settings:window_pos_w", 1800), xmlSettings.getValue("settings:window_pos_h", 1200));
        if (!waylandNative) s.setPosition(glm::vec2(xmlSettings.getValue("settings:window_pos_x", 20), xmlSettings.getValue("settings:window_pos_y", 20)));
        s.resizable = true;
        s.windowMode = OF_WINDOW;
        s.monitor = 0;
        s.title = "Tonton Stage Mapper - Video Output";
        return s;
    };

    if (displayOnly) {
        // one window, the display: the app renders and shows the visuals there, nothing else
        shared_ptr<ofAppBaseWindow> window = ofCreateWindow(displaySettings(settings));
        window->setVerticalSync(false);
        ofRunApp(window, newApp());
        ofRunMainLoop();
        return 0;
    }

    // control window
    settings.setSize(1000, 700);
    if (!waylandNative) {
        settings.setPosition(glm::vec2(810, 30));
        if (!controlOnly) settings.monitor = 1;
    }
    settings.resizable = controlOnly;
    settings.windowMode = OF_WINDOW;
    settings.title = "Tonton Stage Mapper - Control";
    shared_ptr<ofAppBaseWindow> dawWindow = ofCreateWindow(settings);
    shared_ptr<ofApp> mainApp = newApp();

    // display window, sharing the control window's OpenGL resources (it shows its image)
    if (!controlOnly)
    {
        auto s = displaySettings(settings);
        s.shareContextWith = dawWindow;
        shared_ptr<ofAppBaseWindow> mappingWindow = ofCreateWindow(s);
        mappingWindow->setVerticalSync(false);

        ofAddListener(mappingWindow->events().draw, mainApp.get(), &ofApp::drawMapping);
        mainApp->mappingWindow = mappingWindow;
    }

    ofRunApp(dawWindow, mainApp);
    ofRunMainLoop();
}
