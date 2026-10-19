#pragma once

#include "ofMain.h"

#include <deque>
#include <functional>
#include "ofxMidi.h"
#include "ofxGui.h"

#include "ofxXmlSettings.h"

#include "pingpong.h"
#include "shadersSource.h"
#include "videoClipSource.h"
#include "videoMultiClipSource.h"
#include "QuadSurface.h"
#include "Vec2.h"
#include "Vec3.h"
#include "songEvent.h"
#include "tickCounter.h"
#include "FrameProfiler.h"
#include "FramePacer.h"
#include "glitchTransition.h"
#include "shaderLibrary.h"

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
    void drawDefaultShader(ofFbo& fbo, int screenId);  // bad tv noise
    void drawLayers(const songEvent& part, float partLength, ofFbo& fbo, int screenId);
    float getCurrentBeat();
    void drawMappingSetup();
    void saveMappingNodes();
    void loadMappingNodes();
    void loadHwConfig();
    void loadSetlist();
    // song loading, spread over frames (screens show the default shader meanwhile)
    void prewarmVideoDecoding();
    void beginSongLoad();
    void runSongLoadSteps();
    void finishSongLoad();
    void reportMediaBudget();
    bool loadSongStructure();
    double getCurrentSongTimeMs();
    unsigned int getCurrentSongPartIdx();
    bool isSongRunning() const;
    void cueSongStart();
    void startVideoPlayback();
    void stopVideoPlayback();
    void addSurface();
    bool isFullscreenMode() const;
    void computeTexturePickers();
    void reallocateFbos();
    ofVec2f translateMouseCoordToMappingFbo(ofVec2f mouse);
    ofVec2f translateMappingFboCoordToScreen(ofVec2f fboCoord);
    std::map<int, std::string> getMidiInDevices();
    ofxMidiIn midiIn;
    
    // song structure and events
    std::vector<songEvent> m_songEvents;

    // internal video handlers
    VideoClipSource m_videoClipSource;
    std::vector<QuadSurface> m_quadSurfaces;
    std::vector<QuadSurface> m_texturePickers;
    std::vector<PingPong<ofFbo>> m_fboSources;  // fbo per quad for classic mode
    PingPong<ofFbo> m_extendedFboSource;  // unique fbo for extended mode
    ofFbo m_fboMapping;
    bool m_videoLoaded;
    
    VideoMultiClipSource m_videoMultiClipSource;
    std::vector<std::string> m_videoClipFiles;
    
    // internal shaders handlers
    ShadersSource m_shadersSource;
    
    // mapping setup state
    bool m_setupMappingMode = false;
    int m_quadMovedIdx = -1;
    int m_quadMovedVertexIdx = -1;
    int m_movedQuadX;
    int m_movedQuadY;
    std::vector<Vec3> m_movedQuadVertices;

    // SHIFT held (not a letter: holding one disables laptop touchpads while typing): drag moves a group of handles together (quick re-alignment of a known scenography
    // when the projector is placed differently): the center handle moves all screens, a corner
    // handle moves the neighbouring corners too
    struct GroupedVertex { int quadIdx; int vertexIdx; Vec3 origin; };
    std::vector<GroupedVertex> m_groupedVertices;
    ofVec2f m_groupDragOrigin;
    void grabHandleGroup(ofVec2f pressFbo);
    void drawMappingSetupLabels();
    
    ofShader m_crtShader;  // CRT look on every screen

    // song change transition, a last pass on the output image
    GlitchTransition m_transition;

    // shaders by name: built-ins (bad_tv, bg_*) + data/shaders
    ShaderLibrary m_shaderLibrary;
    ofFbo* m_shownOutput = &m_fboMapping;  // what the output and control windows display
    bool m_isCrtShaderLoaded = false;
    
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

    // a new song shows the default shader until its first clock tick after MIDI Start: its song and part PCs
    // arrive ahead, while the previous song still plays
    enum class SongStart { Started, WaitingCue, WaitingTick };
    SongStart m_songStart = SongStart::Started;
    unsigned int m_songStartCueTicks = 0;
    
    // commands storage
    int m_loadNewSongIdx = -1;

    // Done: step finished; More: call it again (next unit of work); Wait: async work pending, retry next frame
    enum class LoadStep { Done, More, Wait };
    std::deque<std::function<LoadStep()>> m_loadSteps;
    bool m_songLoading = false;
    uint64_t m_songLoadStartMs = 0;
    unsigned int m_songLoadFrames = 0;
    unsigned int m_songLoadStepIdx = 0;
    double m_lastLoadUnitMs = 0.0;
    size_t m_mediaBudgetIssues = 0;  // media of the loaded song above the render budget
    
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
    ofxButton m_addSurfaceButton;
    ofxToggle m_extendSource;
    ofxToggle m_showTvFrame;
    ofxFloatSlider m_crtIntensity;
    
    bool m_surfacesLock = false;
    
    ofImage m_tvFrame;
    ofImage m_tvFrameMask;  // opaque inside the TV silhouette (see silhouetteMask)
    static ofImage silhouetteMask(const ofPixels& frame);
    
    bool m_subdividedQuads;  // keep this information in memory to avoid overwritting quad config file
    
    int m_previousSongPartIdx = 0;
    
    
    std::vector<std::string> m_mappingSetups {"mono", "multi"};
    uint8_t m_mappingSetupIdx = 0;
    
    bool m_reloadMappingNodesFromFile = false;
    
    // optional controls display
    bool m_showControls = true;

    // frame timings ('p' key or <profiling>1</profiling> in settings.xml)
    FrameProfiler m_profiler;

    // frame rate cap (<render_fps> in settings.xml, default 24)
    FramePacer m_framePacer;
};
