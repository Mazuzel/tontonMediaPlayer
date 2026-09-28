#include "ofMain.h"
#include "ofApp.h"
#include "ofAppGLFWWindow.h"
#include "ofxXmlSettings.h"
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
int main() {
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

    // Load settings.xml from the directory next to the binary
    // On macOS, go up 3 levels from Contents/MacOS/ to the directory holding the .app
    std::string settingsDir = ofFilePath::getCurrentExeDir();
#ifdef TARGET_OSX
    settingsDir += "../../../";
#endif
    std::string settingsPath = settingsDir + "settings.xml";
    ofxXmlSettings xmlSettings;
    if (!xmlSettings.load(settingsPath)) {
        ofLogError() << "Could not load settings.xml from " << settingsPath;
    } else {
        ofLogNotice() << "Loaded settings.xml from: " << settingsPath;
    }

    // Optionally set the data path root if specified in settings.xml
    std::string dataDir = xmlSettings.getValue("settings:data_dir", "");
    if (!dataDir.empty()) {
        ofSetDataPathRoot(dataDir);
        ofLogNotice() << "Data path root set to: " << dataDir;
    }

    bool showSecondaryWindow = xmlSettings.getValue("settings:show_video_window", 1) == 1;

    // main window (daw)
    settings.setSize(1000, 700);

    // On Wayland/XWayland, window positioning is unreliable (the compositor
    // manages placement) and monitor indices may not match physical layout.
    // We skip both to avoid off-screen windows or crashes.
    if (!waylandNative) {
        settings.setPosition(glm::vec2(810, 30));
        if (showSecondaryWindow)
            settings.monitor = 1;
    }

    if (showSecondaryWindow)
        settings.resizable = false;

    settings.windowMode = OF_WINDOW;

    if (showSecondaryWindow)
        settings.title = "Tonton Stage Mapper - Control";
    else
        settings.title = "Tonton Stage Mapper";

#if defined(TARGET_LINUX) && defined(GLFW_PLATFORM_X11)
    // OF calls X11-only GLFW functions on Linux; GLFW >= 3.4 picks Wayland by default when available
    glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif

    shared_ptr<ofAppBaseWindow> dawWindow = ofCreateWindow(settings);

    shared_ptr<ofApp> mainApp(new ofApp);

    // secondary window (mapping)
    if (showSecondaryWindow)
    {
        int x = xmlSettings.getValue("settings:window_pos_x", 20);
        int y = xmlSettings.getValue("settings:window_pos_y", 20);
        int w = xmlSettings.getValue("settings:window_pos_w", 1800);
        int h = xmlSettings.getValue("settings:window_pos_h", 1200);
        settings.setSize(w, h);

        if (!waylandNative) {
            settings.setPosition(glm::vec2(x, y));
        }

        settings.resizable = true;
        settings.windowMode = OF_WINDOW;
        settings.monitor = 0;
        settings.title = "Tonton Stage Mapper - Video Output";
        // uncomment next line to share main's OpenGL resources with gui
        settings.shareContextWith = dawWindow;
        shared_ptr<ofAppBaseWindow> mappingWindow = ofCreateWindow(settings);
        mappingWindow->setVerticalSync(false);

        ofAddListener(mappingWindow->events().draw, mainApp.get(), &ofApp::drawMapping);
        mainApp->mappingWindow = mappingWindow;
    }

    ofRunApp(dawWindow, mainApp);
    ofRunMainLoop();
}
