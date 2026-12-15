#pragma once

#include "ofMain.h"

#include <deque>
#include <optional>
#include "ofxGui.h"
#include "ofxOsc.h"

#include "ofxXmlSettings.h"

#include "pingpong.h"
#include "QuadSurface.h"
#include "Vec2.h"
#include "Vec3.h"
#include "FrameProfiler.h"
#include "FramePacer.h"
#include "glitchTransition.h"
#include "shaderLibrary.h"
#include "mediaCache.h"
#include "programme.h"

#define QUAD_CORNER_HWIDTH 16
#define TEXT_LIST_SPACING 15
#define VOLUME_MAX 2.0
#define SCENO_VIEW_X 150
#define SCENO_VIEW_Y 25

// Follows tlm in tontonOSC (doc/tonton-osc.md in tontonLiveMachine): /tonton/set gives the programme
// to show, /tonton/prepare the ones to keep ready, /tonton/time where the music is.
class ofApp : public ofBaseApp {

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

    shared_ptr<ofAppBaseWindow> mappingWindow = nullptr;
    // --display_only: the app's only window is the display, it shows the visuals and nothing else (no
    // controls, no mapping setup, keys f and Q only)
    bool displayOnly = false;

private:
    void drawInScreen(int screenId, ofFbo& fbo);
    void drawExtendedScreen();
    void drawDefaultShader(ofFbo& fbo, int screenId);  // bad tv noise
    void drawLayers(const Programme& programme, ofFbo& fbo, int screenId);
    void drawFilter(const LayerInfo& layer, ofShader& shader, ofFbo& fbo, int screenId);
    void drawMappingSetup();
    void renderOutput();  // the mapped image, into m_shownOutput
    void saveMappingNodes();
    void loadMappingNodes();
    void loadHwConfig();
    void prewarmVideoDecoding();

    // tontonOSC
    void receiveOsc();
    void setProgramme(const std::string& name);
    void prepare(const std::vector<std::string>& names);
    void keepMedia();
    void startProgramme();  // the programme starts: on the set, a new part, or play
    void followVideos();
    void loadMedia();  // a share of each frame
    bool isShowing() const;
    VideoClipSource* shownVideo();  // the main video of the programme shown, once loaded

    void addSurface();
    bool isFullscreenMode() const;
    void computeTexturePickers();
    void reallocateFbos();
    ofVec2f translateMouseCoordToMappingFbo(ofVec2f mouse);
    ofVec2f translateMappingFboCoordToScreen(ofVec2f fboCoord);

    ofxOscReceiver m_osc;
    int m_oscPort = 9001;
    std::string m_slot = "Sceno";  // the emplacement followed (case insensitive, like tlm)
    std::string m_lastSet;  // last value received: a repeated set is ignored
    std::vector<std::string> m_prepared;  // programmes to keep ready
    ProgrammeLibrary m_programmes;
    std::optional<Programme> m_programme;  // the one shown
    std::string m_programmeSong;  // its song: the screens are sized per song
    TontonTime m_time;
    MediaCache m_media;
    std::set<std::string> m_shadersToCompile;  // one per load step (10-30 ms each)
    bool m_fbosWaitVideo = false;  // the big image waits for the size of the shown video

    std::vector<QuadSurface> m_quadSurfaces;
    std::vector<QuadSurface> m_texturePickers;
    std::vector<PingPong<ofFbo>> m_fboSources;  // fbo per quad for classic mode
    PingPong<ofFbo> m_extendedFboSource;  // unique fbo for extended mode
    ofFbo m_fboMapping;
    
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

    // mapping change transition (TV wall <-> fullscreen), a last pass on the output image
    GlitchTransition m_transition;

    // shaders by name: built-ins (bad_tv, bg_*) + data/shaders
    ShaderLibrary m_shaderLibrary;
    // filter layers: the image drawn so far (one, reused), and the image of the previous frame per screen
    ofFbo m_filterInput;
    std::map<int, ofFbo> m_previousFrames;
    ofFbo* m_shownOutput = &m_fboMapping;  // what the output and control windows display
    bool m_isCrtShaderLoaded = false;
    
    // framerate
    unsigned int m_videoRefreshRate = 24;
    
    std::string m_songsRootDir = "songs/";  // the songs and their programmes, see programme.h

    // media loading, spread over frames
    double m_lastLoadUnitMs = 0.0;
    
    // control center GUI
    ofxPanel m_gui;
    ofxButton m_addSurfaceButton;
    ofxToggle m_extendSource;
    ofxToggle m_showTvFrame;
    ofxFloatSlider m_crtIntensity;
    
    bool m_surfacesLock = false;
    
    ofImage m_tvFrame;
    ofImage m_tvFrameMask;  // opaque inside the TV silhouette (see silhouetteMask)
    static ofImage silhouetteMask(const ofPixels& frame);
    
    bool m_subdividedQuads;  // keep this information in memory to avoid overwritting quad config file
    
    std::vector<std::string> m_mappingSetups {"mono", "multi"};
    uint8_t m_mappingSetupIdx = 0;
    
    bool m_reloadMappingNodesFromFile = false;
    
    // optional controls display
    bool m_showControls = true;

    // frame timings ('p' key or <profiling>1</profiling> in the settings)
    FrameProfiler m_profiler;

    // frame rate cap (<render_fps> in the settings, default 24)
    FramePacer m_framePacer;
};
