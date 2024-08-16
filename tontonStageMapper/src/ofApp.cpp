#include "ofApp.h"

#include <filesystem>
#include <tuple>
#include <utility>

#include "color.h"

namespace fs = std::filesystem;


//--------------------------------------------------------------
void ofApp::setup(){
    ofSetLogLevel(OF_LOG_VERBOSE);
    ofBackground(0);
    
    loadHwConfig();
    
    m_quadSurfaces.push_back(QuadSurface());
    loadMappingNodes();
    
    for (uint32_t i = 0; i < m_quadSurfaces.size(); i++)
    {
        ofFbo fbo;
        fbo.allocate(960, 540, GL_RGBA);
        m_fboSources.push_back(fbo);
    }
    m_fboMapping.allocate(1920, 1080, GL_RGBA);
    
    m_isDefaultShaderLoaded = m_defaultShader.load("shaders/default.vert", "shaders/bad_tv.frag");
    ofLog() << "init default shader";
    
    ofSetFrameRate(m_videoRefreshRate);
    ofSetVerticalSync(true);
    
    // open midi in
    midiIn.listInPorts();
    midiIn.openPort(m_midiInputIdx);
    midiIn.ignoreTypes(true, // sysex  <-- ignore timecode messages!
        false, // timing <-- don't ignore clock messages!
        true); // sensing
    // add ofApp as a listener
    midiIn.addListener(this);
    
    loadSetlist();
    
    m_dnnSource.setup();
}

//--------------------------------------------------------------
void ofApp::update(){
    
    m_dnnSource.update();
    
    // process commands (TODO use new commands vector and enum)
    if (m_loadNewSongIdx >= 0)
    {
        m_currentSongIndex = m_loadNewSongIdx;
        ofLog() << "new song loaded: " << m_loadNewSongIdx;
        loadSong();
        m_loadNewSongIdx = -1;
    }

    // process incoming commands, from oldest to newest
    for (auto& cmd : m_incomingMidiCommands)
    {
        if (!cmd.complete || cmd.consumed)
        {
            continue;  // TODO we need to detect and drop incomplete messages that are not latest in the queue
        }
        
        if (cmd.type == MidiCommandType::GO_TO_TICK)
        {
            m_tickCounter.forceTickValue(cmd.value * 24);  // TODO remove this magic number of ticks sub count
            if (m_isPlaying)
            {
                m_videoClipSource.playVideo(getCurrentSongTimeMs() / 1000.0);
            }
            cmd.consumed = true;
        }
        else if (cmd.type == MidiCommandType::PLAY)
        {
            // start
            m_tickCounter.restart();
            startVideoPlayback();
            cmd.consumed = true;
            m_isPlaying = true;
        }
    }

    if (m_videoLoaded && m_isPlaying)
    {
        //float currentSongTimeMs = getCurrentSongTimeMs();
        //m_videoClipSource.update(m_videoResync, currentSongTimeMs, m_measuredVideoDelayMs);
        m_videoClipSource.update(true, getCurrentSongTimeMs(), m_measuredVideoDelayMs);
    }
    
    // drawing into fbo
    for (uint32_t i = 0; i < m_fboSources.size(); i++)
    {
        m_fboSources[i].begin();
        ofClear(0);
        ofSetColor(255);
        if (m_setupMappingMode)
        {
            // on dessine un arriËre plan au cas o˘ il n'y ait pas de vidÈo
            ofBackground(50);
        }
        if (m_isPlaying)
        {
            if (m_videoLoaded)
            {
                m_videoClipSource.draw(m_fboSources[i].getWidth(), m_fboSources[i].getHeight());
            }
            // TODO 24 tick per beat for tonton media player, tmp way to pass info
            m_shadersSource.draw(m_fboSources[i].getWidth(), m_fboSources[i].getHeight(), int(m_tickCounter.getTickCount()/24), m_tickCounter.getElapsedTime(), i);
        }
        else if (m_isDefaultShaderLoaded)
        {
            m_defaultShader.begin();
            m_defaultShader.setUniform1f("time", ofGetElapsedTimef());
            m_defaultShader.setUniform1f("bpm", 60.0);
            m_defaultShader.setUniform2f("resolution", m_fboSources[i].getWidth(), m_fboSources[i].getHeight());
            ofDrawRectangle(0, 0, m_fboSources[i].getWidth(), m_fboSources[i].getHeight());
            m_defaultShader.end();
            
            m_dnnSource.draw(m_fboSources[i].getWidth(), m_fboSources[i].getHeight());
        }
        m_fboSources[i].end();
    }
}

//--------------------------------------------------------------
void ofApp::draw(){
    ofShowCursor();
    ofSetColor(255);

    m_fboMapping.begin();
    ofClear(0, 0, 0, 0);
    ofSetColor(255);
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {
        m_quadSurfaces[i].draw(m_fboSources[i].getTexture());
    }

    if (m_setupMappingMode)
    {
        drawMappingSetup();
    }
    m_fboMapping.end();
    
    ofSetColor(255);
    
    // mini-view of the video window
    // m_fboSources[0].draw(20, 260, 300, 200);
    ofSetColor(35);
    ofDrawRectangle(100 - 2, 80 - 2, 600 + 4, 440 + 4);
    ofSetColor(255);
    m_fboMapping.draw(100, 80, ofGetWidth() - 200, ofGetHeight() - 160);

    ofSetColor(255);
    if (m_setupMappingMode)
    {
        m_fboMapping.draw(0, 0, ofGetWidth(), ofGetHeight());
    }
    
    //---------------------------------- status bar
    // current song
    ofDrawBitmapString(m_setlist[m_currentSongIndex], 680, 15);
    ofSetColor(128);
    if (m_isPlaying)
    {
        ofSetColor(50, 255, 25);
    }
    ofDrawRectangle(660, 5, 10, 10);
    ofSetColor(255);
    
    // fps
    std::stringstream strmFps;
    strmFps << round(ofGetFrameRate()) << " fps";
    ofDrawBitmapString(strmFps.str(), 420, 15);
}

//--------------------------------------------------------------
void ofApp::drawMapping(ofEventArgs& args){
    m_fboMapping.draw(0, 0, ofGetWidth(), ofGetHeight());
}

//--------------------------------------------------------------
void ofApp::drawMappingSetup()
{
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (int j = 0; j < 4; j++)
        {
            ofSetColor(255, 50, 150);
            if (i == m_quadMovedIdx && j == m_quadMovedVertexIdx)
            {
                ofSetColor(10, 250, 50);
            }
            ofDrawRectangle(
                vertices[j].x - QUAD_CORNER_HWIDTH,
                vertices[j].y - QUAD_CORNER_HWIDTH,
                2 * QUAD_CORNER_HWIDTH,
                2 * QUAD_CORNER_HWIDTH);
        }
    }

    ofSetColor(255);
}

//--------------------------------------------------------------
void ofApp::saveMappingNodes()
{
    ofxXmlSettings settings;

    settings.addTag("surfaces");
    settings.pushTag("surfaces");
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {
        settings.addTag("surface");
        settings.pushTag("surface", i);
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (int j = 0; j < vertices.size(); j++)
        {
            settings.addTag("vertex");
            settings.pushTag("vertex", j);
            settings.addValue("x", int(vertices[j].x));
            settings.addValue("y", int(vertices[j].y));
            settings.popTag();
        }
        settings.popTag();
    }
    settings.popTag();
    settings.save("mapping.xml");
}

//--------------------------------------------------------------
void ofApp::loadMappingNodes()
{
    ofxXmlSettings settings;
    if (!settings.load("mapping.xml"))
    {
        ofLogError() << "Failed to load mapping file (mapping.xml)";
        return;
    }
    settings.pushTag("surfaces");
    int numberOfSurfaces = settings.getNumTags("surface");
    m_quadSurfaces.clear();
    for (int i = 0; i < numberOfSurfaces; i++)
    {
        m_quadSurfaces.push_back(QuadSurface());
        settings.pushTag("surface", i);
        int numberOfVertices = settings.getNumTags("vertex");
        if (numberOfVertices != 4)
        {
            ofLogError() << "unexpected surface in mapping.xml, with nb vertices = " << numberOfVertices;
            break;
        }
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (int j = 0; j < numberOfVertices; j++)
        {
            settings.pushTag("vertex", j);
            vertices[j].x = settings.getValue("x", 0);
            vertices[j].y = settings.getValue("y", 0);
            settings.popTag();
        }
        m_quadSurfaces[i].setVertices(vertices);
        settings.popTag();
    }
}

//--------------------------------------------------------------
void ofApp::loadHwConfig() {
    ofxXmlSettings settings;
    string filePath = "settings.xml";
    if (settings.load(filePath)) {
        settings.pushTag("settings");

        m_midiInputIdx = settings.getValue("midi_in", 0);
        if (settings.tagExists("songs_root_dir"))
        {
            m_songsRootDir = settings.getValue("songs_root_dir", "songs/");
            ofLogNotice() << "config: songs_root_dir = " << m_songsRootDir;
        }
//        m_videoStartDelayMs = settings.getValue("video_start_delay_ms", 0);
//        if (settings.tagExists("video_speed_change_delay_ms"))
//        {
//            m_videoClipSource.setSpeedChangeDelay(settings.getValue("video_speed_change_delay_ms", 30.0));
//        }
//        if (settings.tagExists("nb_ignored_startup_ticks"))
//        {
//            metronome.setNbIgnoredStartupsTicks(settings.getValue("nb_ignored_startup_ticks", 4));
//        }

    }
    else {
        ofLogError() << "settings.xml not found, using default hw config";
    }
}

//--------------------------------------------------------------
void ofApp::loadSetlist() {
    ofDirectory dir;
    dir.listDir(m_songsRootDir);
    ofxXmlSettings settings;
    string filePath = "setlist.xml";
    if (settings.load(filePath)) {
        settings.pushTag("setlist");
        int numberOfSongs = settings.getNumTags("song");
        for (int i = 0; i < numberOfSongs; i++) {
            settings.pushTag("song", i);
            std::string songName = settings.getValue("name", "");
            // TODO vÈrifications
            m_setlist.push_back(songName);
            settings.popTag();
        }
    }
    else {
        ofLogError() << "setlist.xml not found, creating a default setlist";
        for (int i = 0; i < dir.size(); i++) {
            m_setlist.push_back(dir.getName(i));
        }
    }
    ofLog() << "init setlist";
}

//--------------------------------------------------------------
void ofApp::loadSong()
{
    m_videoClipSource.closeVideo();

    string songName = m_setlist[m_currentSongIndex];

    m_videoLoaded = false;
    if (ofFile(m_songsRootDir + songName + "/export/clip/clip.mp4").exists())
    {
        m_videoClipSource.loadVideo(m_songsRootDir + songName + "/export/clip/clip.mp4");
        m_videoLoaded = true;
        ofLogNotice() << "Loaded video clip: " << m_songsRootDir + songName + "/export/clip/clip.mp4";
    }

    m_songEvents.clear();

    ofxXmlSettings settings;
    string filePath = m_songsRootDir + songName + "/export/structure.xml";
    if (settings.load(filePath)) {
        settings.pushTag("structure");
        settings.pushTag("songparts");
        int numberOfParts = settings.getNumTags("songpart");
        for (int i = 0; i < numberOfParts; i++) {
            settings.pushTag("songpart", i);
            songEvent e;
            e.bpm = settings.getValue("bpm", 0.0);
            e.programName = settings.getValue("program", "F16");
            e.tick = settings.getValue("tick", 0);
            if (settings.tagExists("shader"))
            {
                e.shader = settings.getValue("shader", "");
            }
            m_songEvents.push_back(e);
            settings.popTag();
        }
    }
    else {
        ofLogError() << "Impossible de charger " + filePath;
        return;
    }

    // load shaders
    m_shadersSource.setup(m_songEvents);
}

bool isCommandConsumed(MidiCommand cmd)
{
    return cmd.consumed;
}

//--------------------------------------------------------------
void ofApp::newMidiMessage(ofxMidiMessage& message) {
    if (message.channel == 16)  // Program change message
    {
        m_loadNewSongIdx = message.value;
    }
    else if (message.channel == 15) // Command message
    {
        if (message.value == 1)
        {
            MidiCommand cmd;
            cmd.type = MidiCommandType::PLAY;
            cmd.complete = true;
            m_incomingMidiCommands.push_back(cmd);
        }
        else if (message.value == 2)
        {
            // stop
            m_isPlaying = false;
        }
        else if (message.value == 3)
        {
            // go to tick message
            MidiCommand cmd;
            cmd.type = MidiCommandType::GO_TO_TICK;
            cmd.value = 0;
            cmd.complete = false;
            cmd.packetCount = 0;
            m_incomingMidiCommands.push_back(cmd);
        }
    }
    else if (message.channel == 14) // tick value message
    {
        if (m_incomingMidiCommands.size() <= 0) return;
        if (m_incomingMidiCommands.back().type != MidiCommandType::GO_TO_TICK) return;
        if (m_incomingMidiCommands.back().complete) return;
        if (m_incomingMidiCommands.back().packetCount >= 2) return;

        if (m_incomingMidiCommands.back().packetCount == 0)
        {
            m_incomingMidiCommands.back().value = message.value;
        }
        else if (m_incomingMidiCommands.back().packetCount == 1)
        {
            m_incomingMidiCommands.back().value += 128 * message.value;
            m_incomingMidiCommands.back().complete = true;
        }
        m_incomingMidiCommands.back().packetCount += 1;

    }
    else
    {
        // todo handle ticks and use them inside tickCounter
        m_tickCounter.addTick();
    }
    
    // clear incoming midi commands vector
    remove_if(m_incomingMidiCommands.begin(), m_incomingMidiCommands.end(), isCommandConsumed);
    
    // TODO : pass bpm and visual program change info as midi messages?
}

//--------------------------------------------------------------
void ofApp::exit(){

}

//--------------------------------------------------------------
void ofApp::keyPressed(int key){
    switch (key) {
        case 'Q':
            OF_EXIT_APP(0);
            break;
        case 'm':
            if (m_setupMappingMode)
            {
                saveMappingNodes();
            }
            m_setupMappingMode = !m_setupMappingMode;
            break;
        case 'f':
            if (mappingWindow != nullptr)
            {
                mappingWindow->toggleFullscreen();
            }
            break;
    }
}

//--------------------------------------------------------------
void ofApp::keyReleased(int key){

}

//--------------------------------------------------------------
void ofApp::mouseMoved(int x, int y ){

}

//--------------------------------------------------------------
void ofApp::mouseDragged(int x, int y, int button){

    if (m_setupMappingMode && m_quadMovedIdx >= 0 && m_quadMovedVertexIdx >= 0)
    {
        int xCoordInMappingFbo = x * m_fboMapping.getWidth() / ofGetWidth();
        int yCoordInMappingFbo = y * m_fboMapping.getHeight() / ofGetHeight();

        xCoordInMappingFbo = min(xCoordInMappingFbo, int(m_fboMapping.getWidth()));
        xCoordInMappingFbo = max(xCoordInMappingFbo, 0);

        yCoordInMappingFbo = min(yCoordInMappingFbo, int(m_fboMapping.getHeight()));
        yCoordInMappingFbo = max(yCoordInMappingFbo, 0);

        vector<Vec3> vertices = m_quadSurfaces[m_quadMovedIdx].getVertices();
        vertices[m_quadMovedVertexIdx].x = xCoordInMappingFbo;
        vertices[m_quadMovedVertexIdx].y = yCoordInMappingFbo;
        m_quadSurfaces[m_quadMovedIdx].setVertices(vertices);
    }
}

//--------------------------------------------------------------
void ofApp::mousePressed(int x, int y, int button){
    if (m_setupMappingMode)
    {
        for (int i = 0; i < m_quadSurfaces.size(); i++)
        {
            vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
            for (int j = 0; j < 4; j++)
            {
                int xInScreen = vertices[j].x * ofGetWidth() / m_fboMapping.getWidth();
                int yInScreen = vertices[j].y * ofGetHeight() / m_fboMapping.getHeight();
                if (abs(x - xInScreen) < QUAD_CORNER_HWIDTH && abs(y - yInScreen) < QUAD_CORNER_HWIDTH)
                {
                    m_quadMovedIdx = i;
                    m_quadMovedVertexIdx = j;
                }
            }
        }
    }
}

//--------------------------------------------------------------
void ofApp::mouseReleased(int x, int y, int button){
    m_quadMovedIdx = -1;
    m_quadMovedVertexIdx = -1;
}

//--------------------------------------------------------------
void ofApp::mouseScrolled(int x, int y, float scrollX, float scrollY){

}

//--------------------------------------------------------------
void ofApp::mouseEntered(int x, int y){

}

//--------------------------------------------------------------
void ofApp::mouseExited(int x, int y){

}

//--------------------------------------------------------------
void ofApp::windowResized(int w, int h){

}

//--------------------------------------------------------------
void ofApp::gotMessage(ofMessage msg){

}

//--------------------------------------------------------------
void ofApp::dragEvent(ofDragInfo dragInfo){ 

}

//--------------------------------------------------------------
double ofApp::getCurrentSongTimeMs()
{
    double msTime = 0.0;
    for (int i = 0; i < m_songEvents.size() - 1; i++)
    {
        if (m_tickCounter.getTickCount() >= m_songEvents[i + 1].tick)
        {
            // we already passed this whole part, we sum it
            unsigned int partTicksCount = m_songEvents[i + 1].tick - m_songEvents[i].tick;
            msTime += 1000.0 * partTicksCount / m_ticksPerBeat / m_songEvents[i].bpm * 60.0;
        }
        else
        {
            // we are in the current part
            msTime += 1000.0 * (m_tickCounter.getTickCount() - m_songEvents[i].tick) / m_ticksPerBeat / m_songEvents[i].bpm * 60.0;
            break;
        }
    }
    return msTime;
}


//--------------------------------------------------------------
void ofApp::startVideoPlayback()
{
    float videoStartTime = getCurrentSongTimeMs() / 1000.0;
    m_videoClipSource.playVideo(videoStartTime);
    // m_isPlaying = true;
}

//--------------------------------------------------------------
void ofApp::stopVideoPlayback()
{
    // m_videoClipSource.closeVideo();
    m_isPlaying = false;
}
