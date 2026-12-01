#pragma once

#include "ofMain.h"

#include <cstdlib>

// The stage bundle, shared with tontonLiveMachine and Patch Grid: the folder named by $TONTON_BUNDLE
// (marked by a .tonton-bundle file). Its data/ holds the songs, the mappings and the settings of the
// app (stage_mapper.xml). Without $TONTON_BUNDLE: settings.xml next to the binary, and its data_dir.
namespace bundle
{
    // the data folder of the bundle, empty without $TONTON_BUNDLE
    inline std::string dataDir()
    {
        const char* root = std::getenv("TONTON_BUNDLE");
        if (root == nullptr || root[0] == '\0') return "";
        return ofFilePath::addTrailingSlash(ofFilePath::join(root, "data"));
    }

    inline std::string settingsPath()
    {
        std::string data = dataDir();
        if (!data.empty()) return data + "stage_mapper.xml";
        // next to the binary; on macOS, up from Contents/MacOS/ to the folder holding the .app
        std::string dir = ofFilePath::getCurrentExeDir();
#ifdef TARGET_OSX
        dir += "../../../";
#endif
        return dir + "settings.xml";
    }
}
