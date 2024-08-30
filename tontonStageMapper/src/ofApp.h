#pragma once

#include "ofMain.h"
#include "ofxMidi.h"
#include "ofxGui.h"

#include "ofxXmlSettings.h"

#include "shadersSource.h"
#include "videoClipSource.h"
#include "dnnSource.h"
#include "QuadSurface.h"
#include "Vec2.h"
#include "Vec3.h"
#include "songEvent.h"
#include "tickCounter.h"

#define QUAD_CORNER_HWIDTH 12
#define TEXT_LIST_SPACING 15
#define VOLUME_MAX 2.0
#define SCENO_VIEW_X 150
#define SCENO_VIEW_Y 25

enum MidiCommandType {
    PLAY=0,
    STOP=1,
    GO_TO_TICK=2
};

struct MidiCommand {
    MidiCommandType type;
    unsigned int value = 0;
    unsigned int packetCount;
    bool complete = true;
    bool consumed = false;
};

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
    void drawMappingSetup();
    void saveMappingNodes();
    void loadMappingNodes();
    void loadHwConfig();
    void loadSetlist();
    void loadSong();
    double getCurrentSongTimeMs();
    void startVideoPlayback();
    void stopVideoPlayback();
    void addSurface();
    void extendSource(bool& event);
    ofVec2f translateMouseCoordToMappingFbo(ofVec2f mouse);
    ofVec2f translateMappingFboCoordToScreen(ofVec2f mouse);
    ofxMidiIn midiIn;
    
    // song structure and events
    std::vector<songEvent> m_songEvents;

    // internal video handlers
    VideoClipSource m_videoClipSource;
    std::vector<QuadSurface> m_quadSurfaces;
    std::vector<ofFbo> m_fboSources;  // fbo per quad for classic mode
    ofFbo m_extendedFboSource;  // unique fbo for extended mode
    ofFbo m_fboMapping;
    bool m_videoLoaded;
    
    // internal shaders handlers
    ShadersSource m_shadersSource;
    
    // internal dnn source
    DnnSource m_dnnSource;
    
    // mapping setup state
    bool m_setupMappingMode = false;
    int m_quadMovedIdx = -1;
    int m_quadMovedVertexIdx = -1;
    int m_movedQuadX;
    int m_movedQuadY;
    std::vector<Vec3> m_movedQuadVertices;
    
    // default video
    ofShader m_defaultShader;
    bool m_isDefaultShaderLoaded;
    
    // setlist data and state
    std::vector<std::string> m_setlist;
    unsigned int m_currentSongIndex = 0;
    unsigned int m_songSelectorToolIdx = 0;
    
    // framerate
    unsigned int m_videoRefreshRate = 24;
    
    // midi IO
    unsigned int m_midiInputIdx = 0;
    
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
    
    // video monitoring
    float m_measuredVideoDelayMs = 0.0;
    
    // control center GUI
    ofxPanel m_gui;
    ofxToggle m_toggleDnnButton;
    ofxButton m_addSurfaceButton;
    ofxToggle m_extendSource;
    ofxToggle m_showTvFrame;
    
    bool m_surfacesLock = false;
    
    ofImage m_tvFrame;
};
