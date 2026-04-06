#pragma once

#include "ofMain.h"
#include "ofxMidi.h"
#include "ofxGui.h"

#include "ofxXmlSettings.h"

#include "pingpong.h"
#include "shadersSource.h"
#include "videoClipSource.h"
#include "videoMultiClipSource.h"
#include "cameraSource.h"
#include "dnnSource.h"
#include "QuadSurface.h"
#include "Vec2.h"
#include "Vec3.h"
#include "songEvent.h"
#include "tickCounter.h"

#define QUAD_CORNER_HWIDTH 16
#define TEXT_LIST_SPACING 15
#define VOLUME_MAX 2.0
#define SCENO_VIEW_X 150
#define SCENO_VIEW_Y 25

enum MidiCommandType {
    PLAY=0,
    STOP=1,
    GO_TO_TICK=2,
    JUMP_TO_PART=3
};

enum TimecodeProtocol {
    TIMECODE_LEGACY = 0,
    TIMECODE_SONG_PART_PC = 1
};

struct MidiCommand {
    MidiCommandType type;
    unsigned int value = 0;
    unsigned int packetCount;
    bool complete = true;
    bool consumed = false;
};

inline unsigned int getFirstOccurenceIndex(std::vector<std::string> vec, std::string target)
{
    unsigned int index = -1;
    for (int i = 0; i < vec.size(); i++) {
        if (vec[i] == target) {
            index = i;
            break;
        }
    }
    return index;
}


class ofApp : public ofBaseApp, public ofxMidiListener {

public:
    void setup() override;
    void update() override;
    void draw() override;
    void drawMapping(ofEventArgs& args);
    void exit() override;

    void keyPressed(int key) override;
    void keyReleased(int key) override;
    void mouseMoved(int x, int y ) override;
    void mouseDragged(int x, int y, int button) override;
    void mousePressed(int x, int y, int button) override;
    void mouseReleased(int x, int y, int button) override;
    void mouseScrolled(int x, int y, float scrollX, float scrollY) override;
    void mouseEntered(int x, int y) override;
    void mouseExited(int x, int y) override;
    void windowResized(int w, int h) override;
    void dragEvent(ofDragInfo dragInfo) override;
    void gotMessage(ofMessage msg) override;
    
    // ofxMidiListener callback
    void newMidiMessage(ofxMidiMessage& eventArgs) override;

    shared_ptr<ofAppBaseWindow> mappingWindow = nullptr;

private:
    void drawInScreen(int screenId, ofFbo& fbo, int currentSongPartIdx, int currentTick);
    void drawExtendedScreen();
    void drawMappingSetup();
    void saveMappingNodes();
    void loadMappingNodes();
    void loadHwConfig();
    void loadSetlist();
    void loadSong();
    double getCurrentSongTimeMs();
    unsigned int getCurrentSongPartIdx();
    void startVideoPlayback();
    void stopVideoPlayback();
    void addSurface();
    void autoAllocateFbo(PingPong<ofFbo>& pfbo, std::vector<Vec3> quadVertices);
    void computeTexturePickers();
    void resetFboSources();
    ofVec2f translateMouseCoordToMappingFbo(ofVec2f mouse);
    ofVec2f translateMappingFboCoordToScreen(ofVec2f fboCoord);
    std::map<int, std::string> getMidiInDevices();
    ofxMidiIn midiIn;
    
    ofxMidiIn midiInKeyboardNotes;
    
    // song structure and events
    std::vector<songEvent> m_songEvents;

    // internal video handlers
    VideoClipSource m_videoClipSource;
    std::vector<QuadSurface> m_quadSurfaces;
    std::vector<uint32_t> m_sourcesIds;
    std::vector<QuadSurface> m_texturePickers;
    std::vector<PingPong<ofFbo>> m_fboSources;  // fbo per quad for classic mode
    PingPong<ofFbo> m_extendedFboSource;  // unique fbo for extended mode
    ofFbo m_fboMapping;
    bool m_videoLoaded;
    
    VideoMultiClipSource m_videoMultiClipSource;
    std::vector<std::string> m_videoClipFiles;
    
    // internal shaders handlers
    ShadersSource m_shadersSource;
    
#if WITH_DNN_SOURCE
    // internal dnn source
    DnnSource m_dnnSource;
#endif

    // camera source
    CameraSource m_cameraSource;
    
    // mapping setup state
    bool m_setupMappingMode = false;
    int m_quadMovedIdx = -1;
    int m_quadMovedVertexIdx = -1;
    int m_movedQuadX;
    int m_movedQuadY;
    std::vector<Vec3> m_movedQuadVertices;
    
    // default video
    ofShader m_defaultShader;
    ofShader m_tvFrameShader;
    bool m_isDefaultShaderLoaded;
    
    // setlist data and state
    std::vector<std::string> m_setlist;
    unsigned int m_currentSongIndex = 0;
    unsigned int m_songSelectorToolIdx = 0;
    
    // framerate
    unsigned int m_videoRefreshRate = 24;
    
    // midi IO
    unsigned int m_midiInputIdx = 0;
    unsigned int m_keyboardNotesMidiInputIdx = 0;
    
    // keyboard note display color
    ofColor m_keyboardNoteColor {0, 0, 0};
    
    // setlist
    std::string m_songsRootDir = "songs/";  // path to directory containing songs
    
    TickCounter m_tickCounter;
    unsigned short m_ticksPerBeat = 24;
    
    // play status
    bool m_isPlaying = false;
    
    // commands storage
    int m_loadNewSongIdx = -1;
    
    // incoming midi commands
    std::vector<MidiCommand> m_incomingMidiCommands;
    
    // timecode protocol
    TimecodeProtocol m_timecodeProtocol = TIMECODE_LEGACY;
    int m_songPartPcSongChannel = 16;  // MIDI channel (1-indexed) for song index PCs
    int m_songPartPcPartChannel = 15;  // MIDI channel (1-indexed) for part index PCs
    
    // video monitoring
    float m_measuredVideoDelayMs = 0.0;
    
    // control center GUI
    ofxPanel m_gui;
    ofxFloatSlider m_latencySlider;
    ofxToggle m_toggleDnnButton;
    ofxButton m_addSurfaceButton;
    ofxToggle m_extendSource;
    ofxToggle m_showTvFrame;
    ofxToggle m_unifyScreen;
    ofxToggle m_enableMidiLightSource;
    ofxToggle m_showCameras;
    ofxFloatSlider m_camerasExposureSlider;
    ofxToggle m_toggleVideoEffect1;
    
    bool m_isShaderVideoEffect1Loaded = false;
    ofShader m_shaderVideoEffect1;
    
    bool m_surfacesLock = false;
    
    ofImage m_tvFrame;
    
    bool m_subdividedQuads;  // keep this information in memory to avoid overwritting quad config file
    
    bool m_allowDnn = false;
    
    int m_previousSongPartIdx = 0;
    
    bool m_moveAllScreensTogether = false;
    
    std::vector<std::string> m_mappingSetups {"mono", "multi"};
    uint8_t m_mappingSetupIdx = 0;
    
    bool m_reloadMappingNodesFromFile = false;
    
    // optional controls display
    bool m_showControls = true;
    
    // show cameras feed
    uint64_t m_lastCameraDispatchUpdateTime = 0;
};
