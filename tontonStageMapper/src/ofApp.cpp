#include "ofApp.h"

#include <filesystem>
#include <regex>
#include <tuple>
#include <utility>

#include "color.h"
#include "VideoPlayerCloser.h"
#include "crtShader.h"
#include "glitchTransition.h"
#include "mediaBudget.h"
#include "VideoAudio.h"
#include "layers.h"

namespace fs = std::filesystem;

namespace
{
    // song loading is spread over frames: it may use this share of a frame period...
    const double kLoadBudgetRatio = 0.6;
    // ...and a step predicted to end later than this (in frame periods) waits for the next frame,
    // so a load drops at most about one frame at a time
    const double kLoadOverrunRatio = 1.25;
    // give up waiting for a video that never finishes prerolling
    const uint64_t kVideoLoadTimeoutMs = 10000;
}


//--------------------------------------------------------------
void ofApp::setup(){
    ofSetLogLevel(OF_LOG_NOTICE);
    ofBackground(0);
    
    loadHwConfig();
    
    m_quadSurfaces.push_back(QuadSurface());
    loadMappingNodes();
    
    m_fboMapping.allocate(1920, 1080, GL_RGBA);
    m_transition.setup(m_fboMapping.getWidth(), m_fboMapping.getHeight());
    reallocateFbos();
    
    m_shaderLibrary.builtin("bad_tv");  // compiled now: the default image, shown from the first frame
    m_isCrtShaderLoaded = m_crtShader.setupShaderFromSource(GL_VERTEX_SHADER, kCrtVertexShader)
        && m_crtShader.setupShaderFromSource(GL_FRAGMENT_SHADER, kCrtFragmentShader)
        && m_crtShader.bindDefaults()
        && m_crtShader.linkProgram();
    ofLog() << "init default shader";
    
    
    // OF's limiter catches up missed frames after a stall (runs at vsync rate until back on schedule):
    // pace the loop ourselves instead
    ofSetFrameRate(0);
    m_framePacer.setFps(m_videoRefreshRate);
    m_profiler.setTargetFps(m_videoRefreshRate);
    // no vsync on the control window either (the output window has none): both windows swap in the same
    // loop, and a compositor stops pacing a window it no longer shows (Mutter/XWayland when the output
    // window covers it) -> its vsync'd swap blocks up to ~1 s and lags the whole app. The pacer is the clock.
    ofSetVerticalSync(false);
    
    // open midi in
    midiIn.listInPorts();
    midiIn.openPort(m_midiInputIdx);
    midiIn.ignoreTypes(true, // sysex  <-- ignore timecode messages!
        false, // timing <-- don't ignore clock messages!
        true); // sensing
    // add ofApp as a listener
    midiIn.addListener(this);
    
    loadSetlist();
    prewarmVideoDecoding();
    
    // GUI
    m_addSurfaceButton.addListener(this, &ofApp::addSurface);
    m_gui.setup(); // most of the time you don't need a name
    m_gui.add(m_latencySlider.setup("latency", 50, 0, 300));
    m_gui.add(m_extendSource.setup("extend source", false));
    m_gui.add(m_showTvFrame.setup("show TV frame", true));
    m_gui.add(m_crtIntensity.setup("crt intensity", 0.6, 0.0, 1.0));
    m_gui.add(m_addSurfaceButton.setup("add surface"));
    m_gui.disableHeader();
    m_gui.setPosition(10, 45);
    m_gui.setDefaultWidth(SCENO_VIEW_X - 20);
    m_gui.setWidthElements(SCENO_VIEW_X - 20);

    m_tvFrame.load("assets/TV_v5.png");
    m_tvFrameMask = silhouetteMask(m_tvFrame.getPixels());
}

//--------------------------------------------------------------
ofImage ofApp::silhouetteMask(const ofPixels& frame)
{
    // opaque inside the silhouette of the TV frame picture, transparent around it: the transparent pixels
    // connected to the picture borders (a flood fill, done once). The screen area, transparent too but
    // enclosed by the frame, stays inside.
    ofImage mask;
    if (!frame.isAllocated() || frame.getNumChannels() != 4) return mask;
    int w = frame.getWidth();
    int h = frame.getHeight();
    ofPixels pixels;
    pixels.allocate(w, h, OF_PIXELS_RGBA);
    pixels.setColor(ofColor(255, 255));
    std::vector<bool> outside(w * h, false);
    std::vector<int> stack;
    auto push = [&](int x, int y) {
        int i = y * w + x;
        if (outside[i] || frame.getData()[i * 4 + 3] >= 250) return;  // the soft edge of the frame too
        outside[i] = true;
        stack.push_back(i);
    };
    for (int x = 0; x < w; x++) { push(x, 0); push(x, h - 1); }
    for (int y = 0; y < h; y++) { push(0, y); push(w - 1, y); }
    while (!stack.empty())
    {
        int i = stack.back();
        stack.pop_back();
        pixels.getData()[i * 4 + 3] = 0;
        int x = i % w, y = i / w;
        if (x > 0) push(x - 1, y);
        if (x < w - 1) push(x + 1, y);
        if (y > 0) push(x, y - 1);
        if (y < h - 1) push(x, y + 1);
    }
    mask.setFromPixels(pixels);
    return mask;
}

//--------------------------------------------------------------
void ofApp::update(){
    m_framePacer.waitNext();
    m_profiler.beginFrame();
    ScopedCpuTimer updateTimer(m_profiler, "update");
    
    if (m_surfacesLock) return;  // avoid updating surfaces and fbos during initialization
    
    if (m_reloadMappingNodesFromFile)
    {
        m_reloadMappingNodesFromFile = false;
        m_surfacesLock = true;
        loadMappingNodes();
        reallocateFbos();
        m_surfacesLock = false;
    }
    
    unsigned int currentSongPartIdx = getCurrentSongPartIdx();
    if (!m_songLoading && m_songStart == SongStart::Started && currentSongPartIdx != m_previousSongPartIdx && currentSongPartIdx < m_songEvents.size()) {
        // update extend source parameter
        m_extendSource = m_songEvents[currentSongPartIdx].extendDisplay;
        m_previousSongPartIdx = currentSongPartIdx;
        
        // reset video clips
        m_videoMultiClipSource.playVideos();
    }
    unsigned int currentTick = int(m_tickCounter.getTickCount() / m_ticksPerBeat);
    
    // process commands (TODO use new commands vector and enum)
    if (m_loadNewSongIdx >= 0)
    {
        m_currentSongIndex = m_loadNewSongIdx;
        ofLog() << "loading new song: " << m_setlist[m_loadNewSongIdx];
        m_loadNewSongIdx = -1;
        m_songStart = SongStart::WaitingCue;
        m_profiler.beginCpu("loadSong");
        beginSongLoad();
        m_profiler.endCpu("loadSong");
    }
    if (m_songLoading)
    {
        m_profiler.beginCpu("loadSong");
        runSongLoadSteps();
        m_profiler.endCpu("loadSong");
    }
    VideoPlayerCloser::get().collect();

    // process incoming commands, from oldest to newest
    for (auto& cmd : m_incomingMidiCommands)
    {
        if (!cmd.complete || cmd.consumed)
        {
            continue;  // TODO we need to detect and drop incomplete messages that are not latest in the queue
        }
        
        if (cmd.type == MidiCommandType::GO_TO_TICK)
        {
            ofLog() << "Applying new tick value: " << cmd.value;
            m_tickCounter.forceTickValue(cmd.value * m_ticksPerBeat);
            if (isSongRunning() && m_videoLoaded)
            {
                m_videoClipSource.playVideo(getCurrentSongTimeMs() / 1000.0);
            }
            cmd.consumed = true;
        }
        else if (cmd.type == MidiCommandType::PLAY)
        {
            // start
            ofLog() << "Starting playback";
            m_isPlaying = true;  // first: the song time given to the videos then includes the latency compensation
            if (m_songStart != SongStart::Started) cueSongStart();  // started on the next clock tick
            else if (!m_songLoading) startVideoPlayback();  // else started when the load completes
            cmd.consumed = true;
        }
        else if (cmd.type == MidiCommandType::STOP)
        {
            m_tickCounter.restart();
            ofLog() << "Stopping playback";
            // For song_part_pc, do NOT restart tick counter here.
            // Counter positioning is handled exclusively by JUMP_TO_PART.
            // For legacy protocol, restart counter on stop (original behavior).
            //if (m_timecodeProtocol == TIMECODE_LEGACY)
            //{
            //    m_tickCounter.restart();
            //}
            m_isPlaying = false;
            if (m_songStart == SongStart::WaitingTick) m_songStart = SongStart::WaitingCue;
            cmd.consumed = true;
        }
        else if (cmd.type == MidiCommandType::JUMP_TO_PART)
        {
            unsigned int partIdx = cmd.value;
            if (partIdx < m_songEvents.size())
            {
                // Jump tick counter to the start of the target part.
                m_tickCounter.forceTickValue(m_songEvents[partIdx].tick * m_ticksPerBeat);
                // m_previousSongPartIdx = partIdx;
                // m_extendSource = m_songEvents[partIdx].extendDisplay;
                ofLog() << "[song_part_pc] Jumping to part " << partIdx
                        << " (tick " << m_songEvents[partIdx].tick << ")";
                if (isSongRunning() && m_videoLoaded)
                {
                    m_videoClipSource.playVideo(getCurrentSongTimeMs() / 1000.0);
                    //m_videoMultiClipSource.playVideos();
                }
            }
            else
            {
                ofLogWarning() << "[song_part_pc] Invalid part index: " << partIdx
                               << " (song has " << m_songEvents.size() << " parts)";
            }
            cmd.consumed = true;
        }
    }

    if (m_songStart == SongStart::WaitingTick && m_tickCounter.getTickCount() != m_songStartCueTicks)
    {
        ofLog() << "first clock tick of the new song: starting it";
        m_songStart = SongStart::Started;
        if (isSongRunning()) startVideoPlayback();  // else started when the load completes
    }
    
    // video decoding runs in GStreamer threads; this mostly measures frame uploads to textures
    m_profiler.beginCpu("video");
    if (isSongRunning() && (m_videoClipFiles.size() > 0))
    {
        m_videoMultiClipSource.update();
    }
    
    if (m_videoLoaded && isSongRunning())
    {
        m_videoClipSource.update(true, getCurrentSongTimeMs(), m_measuredVideoDelayMs);
    }
    m_profiler.endCpu("video");
        
    // drawing into fbo
    m_profiler.beginCpu("sources");
    m_profiler.beginGpu("sources");
    if (m_extendSource && !isFullscreenMode())
    {
        ofFbo& fbo = m_extendedFboSource.getTarget();
        drawInScreen(0, fbo, currentSongPartIdx, currentTick);
        m_extendedFboSource.swap();
        drawExtendedScreen();
    }
    else
    {
        for (uint32_t i = 0; i < m_fboSources.size(); i++)
        {
            ofFbo& fbo = m_fboSources[i].getTarget();
            drawInScreen(i, fbo, currentSongPartIdx, currentTick);
            m_fboSources[i].swap();
        }
    }

    m_profiler.endGpu("sources");
    m_profiler.endCpu("sources");

    // CRT pass, the same look everywhere: the big screen is one giant TV, each small screen a TV of the wall
    m_profiler.beginGpu("crt");
    for (uint32_t i = 0; i < m_fboSources.size(); i++)
    {
        ofFbo& source = m_fboSources[i].getSource();
        ofFbo& target = m_fboSources[i].getTarget();
        target.begin();
        ofClear(0);
        if (m_isCrtShaderLoaded)
        {
            m_crtShader.begin();
            m_crtShader.setUniform1f("time", ofGetElapsedTimef());
            m_crtShader.setUniform1f("intensity", m_crtIntensity);
            m_crtShader.setUniform2f("resolution", source.getWidth(), source.getHeight());
            m_crtShader.setUniform1i("screenId", i);
            m_crtShader.setUniform1f("wear", isFullscreenMode() ? 0.0f : 1.0f);
            m_crtShader.setUniformTexture("texture0", source.getTexture(), 1);
        }
        if (m_showTvFrame && !m_extendSource && !isFullscreenMode())
        {
            // image inset in the screen area of the TV frame picture
            unsigned int drawingWidth = (unsigned int)(source.getWidth() * 0.96);
            unsigned int drawingHeight = (unsigned int)(source.getHeight() * 0.88);
            unsigned int x = (unsigned int)(source.getWidth() * 0.02);
            unsigned int y = (unsigned int)(source.getHeight() * 0.07);
            source.draw(x, y, drawingWidth, drawingHeight);
        }
        else
        {
            source.draw(0, 0, source.getWidth(), source.getHeight());
        }
        if (m_isCrtShaderLoaded) m_crtShader.end();
        if (m_showTvFrame && !m_extendSource && !isFullscreenMode() && m_tvFrameMask.isAllocated())
        {
            // transparent around the TV silhouette: nothing overflows onto the neighbor TVs (colors kept,
            // alpha multiplied by the mask's)
            glBlendFuncSeparate(GL_ZERO, GL_ONE, GL_ZERO, GL_SRC_ALPHA);
            m_tvFrameMask.draw(0, 0, target.getWidth(), target.getHeight());
            ofEnableBlendMode(OF_BLENDMODE_ALPHA);
        }
        target.end();
        m_fboSources[i].swap();
    }
    m_profiler.endGpu("crt");
}

void ofApp::drawInScreen(int screenId, ofFbo& fbo, int currentSongPartIdx, int currentTick)
{
    fbo.begin();
    ofClear(0);
    ofSetColor(255);
    if (m_setupMappingMode)
    {
        // default background
        ofBackground(50);
    }
    
    if (isSongRunning() && !m_songEvents.empty() && !m_songEvents[currentSongPartIdx].layers.empty())
    {
        // part length in beats, to know the rotations of its clips (-1: last part, no end)
        float partLength = currentSongPartIdx + 1 < m_songEvents.size()
            ? m_songEvents[currentSongPartIdx + 1].tick - m_songEvents[currentSongPartIdx].tick : -1.0f;
        drawLayers(m_songEvents[currentSongPartIdx], partLength, fbo, screenId);
    }
    else if (isSongRunning())
    {
        bool drawn = false;
        if (m_videoLoaded)
        {
            m_videoClipSource.draw(fbo.getWidth(), fbo.getHeight());
            drawn = true;
        }

        if (m_songEvents.size() > 0 && m_songEvents[currentSongPartIdx].clips.size() > 0)
        {
            int reaffect = m_songEvents[currentSongPartIdx].reaffectScreenEvery;
            int tickOffset = 0;
            if (reaffect > 0)
            {
                tickOffset = currentTick / reaffect;
            }
            
            int clipIdx = 0;
            if (!m_songEvents[currentSongPartIdx].sameClipOnAllScreens) clipIdx = screenId;

            int nClips = (int)m_songEvents[currentSongPartIdx].clips.size();
            int clipListIndex = ((int)(clipIdx - tickOffset) % nClips + nClips) % nClips;  // guard against negative modulo
            int clipIndex = m_songEvents[currentSongPartIdx].clips[clipListIndex].index;
            uint32_t fps = m_songEvents[currentSongPartIdx].clips[clipListIndex].fps;
            unsigned int tickStart = m_songEvents[currentSongPartIdx].clips[clipListIndex].tickStart;
            unsigned int tickEnd = m_songEvents[currentSongPartIdx].clips[clipListIndex].tickEnd;
            if (clipIndex >= 0 && currentTick >= tickStart && currentTick < tickEnd)
            {
                m_videoMultiClipSource.draw(clipIndex, fbo.getWidth(), fbo.getHeight(), fps);
                drawn = true;
            }
            
        }

        // nothing to show in this part: static noise rather than a black screen
        if (!drawn && m_shadersSource.getCurrentShader(currentTick) == nullptr)
        {
            drawDefaultShader(fbo, screenId);
        }
        // TODO 24 tick per beat for tonton media player, tmp way to pass info
        m_shadersSource.draw(fbo.getWidth(), fbo.getHeight(), currentTick, getCurrentSongTimeMs() / 1000.0, screenId);
    }
    else
    {
        drawDefaultShader(fbo, screenId);
    }
    
    fbo.end();
}

float ofApp::getCurrentBeat()
{
    // song position in beats, with the latency compensation of the "latency" slider
    if (m_songEvents.empty()) return 0.0f;
    float bpm = m_songEvents[getCurrentSongPartIdx()].bpm;
    float latencyTicks = m_latencySlider / 1000.0f * bpm / 60.0f * m_ticksPerBeat;
    return (m_tickCounter.getTickCount() + latencyTicks) / (float)m_ticksPerBeat;
}

void ofApp::drawLayers(const songEvent& part, float partLength, ofFbo& fbo, int screenId)
{
    float width = fbo.getWidth();
    float height = fbo.getHeight();
    float beat = getCurrentBeat();
    float songTime = getCurrentSongTimeMs() / 1000.0f;

    float beatInPart = beat - part.tick;
    bool drawnAny = false;

    // a short zap through the static noise, like a channel change, just before a layer starts during the part
    // (it replaces another one, as in Legume "Verse BD") or its clips swap screens: the new image comes on the beat
    bool zapping = false;
    for (auto& layer : part.layers)
    {
        if (layer.zapSeconds <= 0 || !layerShownOnScreen(layer, screenId)) continue;
        float zapBeats = layer.zapSeconds * part.bpm / 60.0f;
        float end = layer.endBeat >= 0 ? layer.endBeat : partLength;
        if (layer.startBeat > 0 && beatInPart >= layer.startBeat - zapBeats && beatInPart < layer.startBeat) zapping = true;
        if (layer.type == LayerType::Clips && layer.clipIndices.size() > 1 && layer.reaffectEvery > 0 && beatInPart >= layer.startBeat)
        {
            float nextRotation = (floor(beat / layer.reaffectEvery) + 1.0f) * layer.reaffectEvery - part.tick;
            if (nextRotation - beatInPart < zapBeats && (end < 0 || nextRotation < end)) zapping = true;
        }
    }

    for (auto& layer : part.layers)
    {
        if (zapping) break;
        if (beatInPart < layer.startBeat || (layer.endBeat >= 0 && beatInPart >= layer.endBeat)) continue;
        if (!layerShownOnScreen(layer, screenId)) continue;
        ofEnableBlendMode(layer.blend);
        ofSetColor(255);

        if (layer.type == LayerType::Shader)
        {
            ofShader* shader = m_shaderLibrary.get(layer.shader);
            if (shader == nullptr) continue;
            drawnAny = true;
            shader->begin();
            shader->setUniform2f("resolution", width, height);
            shader->setUniform1f("time", songTime);
            shader->setUniform1f("beat", beat);
            shader->setUniform1f("bpm", part.bpm);
            shader->setUniform1i("screenId", screenId);
            ofDrawRectangle(0, 0, width, height);
            shader->end();
            continue;
        }

        // an image / video layer: which content, and its size (aspect kept, covering or contained in the screen)
        glm::vec2 content;
        int clipIndex = -1;
        if (layer.type == LayerType::Clips)
        {
            if (layer.clipIndices.empty()) continue;
            int rotation = layer.reaffectEvery > 0 ? (int)floor(beat / layer.reaffectEvery) : 0;
            int count = layer.clipIndices.size();
            clipIndex = layer.clipIndices[((screenId + rotation) % count + count) % count];
            content = m_videoMultiClipSource.clipSize(clipIndex);
        }
        else
        {
            if (!m_videoLoaded) continue;
            content = glm::vec2(m_videoClipSource.getWidth(), m_videoClipSource.getHeight());
        }
        if (content.x <= 0 || content.y <= 0) continue;  // missing clip, or video not ready yet: nothing to show
        float fit = layer.cover ? std::max(width / content.x, height / content.y) : std::min(width / content.x, height / content.y);
        fit *= layer.size;
        if (layer.cover && layer.motion != LayerMotion::None && layer.motion != LayerMotion::Pulse) fit *= 1.15f;  // moves don't uncover the edges
        glm::vec2 drawn = content * fit;

        drawnAny = true;

        LayerTransform motion = layerMotion(layer.motion, layer.amount, beat, screenId);
        ofPushMatrix();
        ofTranslate(width * (0.5f + motion.offset.x), height * (0.5f + motion.offset.y));
        ofRotateDeg(motion.rotationDeg);
        ofScale(motion.scale);
        ofTranslate(-drawn.x / 2, -drawn.y / 2);

        ofShader* outline = layer.outline != LayerOutline::None ? m_shaderLibrary.outline() : nullptr;
        if (outline != nullptr)
        {
            outline->begin();
            outline->setUniform1f("seed", floor(ofGetElapsedTimef() * 12.0f));  // new line shape every 2 frames
            outline->setUniform1i("style", layer.outline == LayerOutline::Punk ? 1 : 2);
            outline->setUniform1f("thickness", std::min(content.x, content.y) * 0.025f);
            outline->setUniform1f("beat", beat);
        }
        if (layer.type == LayerType::Clips)
        {
            m_videoMultiClipSource.draw(clipIndex, drawn.x, drawn.y, layer.fps);
        }
        else
        {
            m_videoClipSource.draw(drawn.x, drawn.y);
        }
        if (outline != nullptr) outline->end();
        ofPopMatrix();
    }
    ofEnableBlendMode(OF_BLENDMODE_ALPHA);

    // zapping, or no layer on this screen at this moment: static noise rather than a black screen
    if (zapping || !drawnAny) drawDefaultShader(fbo, screenId);
}

void ofApp::drawDefaultShader(ofFbo& fbo, int screenId)
{
    ofShader* shader = m_shaderLibrary.builtin("bad_tv");
    if (shader == nullptr) return;
    shader->begin();
    shader->setUniform1f("time", ofGetElapsedTimef());
    shader->setUniform2f("resolution", fbo.getWidth(), fbo.getHeight());
    shader->setUniform1i("screenId", screenId);
    ofDrawRectangle(0, 0, fbo.getWidth(), fbo.getHeight());
    shader->end();
}

void ofApp::computeTexturePickers()
{
    m_surfacesLock = true;

    m_texturePickers.clear();

    int minX = m_fboMapping.getWidth();
    int minY = m_fboMapping.getHeight();
    int maxX = 0;
    int maxY = 0;
    
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {

        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (auto vertice : vertices)
        {
            if (vertice.x < minX) minX = vertice.x;
            if (vertice.x > maxX) maxX = vertice.x;
            if (vertice.y < minY) minY = vertice.y;
            if (vertice.y > maxY) maxY = vertice.y;
        }
    }
    
    // add 8% margins to avoid crop at top and bottom due to projector perspective? TODO
    
    // now, compute automated crops
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {

        // compute normalized tex coords
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        float x0 = 0.5f * (vertices[0].x + vertices[3].x);
        float x1 = 0.5f * (vertices[1].x + vertices[2].x);
        float y0 = 0.5f * (vertices[0].y + vertices[1].y);
        float y1 = 0.5f * (vertices[2].y + vertices[3].y);
        
        x0 = (x0 - minX) / (maxX - minX); // * m_extendedFboSource.getWidth();
        x1 = (x1 - minX) / (maxX - minX); // * m_extendedFboSource.getWidth();
        
        y0 = (y0 - minY) / (maxY - minY); // * m_extendedFboSource.getHeight();
        y1 = (y1 - minY) / (maxY - minY); // * m_extendedFboSource.getHeight();
        
        x0 = std::max(0.0f, x0);
        x1 = std::min(1.0f, x1);
        y0 = std::max(0.0f, y0);
        y1 = std::min(1.0f, y1);
        
        // dummy inverse perspective transform (replace texture with normalized vertex, and vice versa)
        auto& ref = m_texturePickers.emplace_back();
        ref.setup(
            Vec3(0, 0, 0),
            Vec3(m_fboSources[i].getTarget().getWidth(), 0, 0),
            Vec3(m_fboSources[i].getTarget().getWidth(), m_fboSources[i].getTarget().getHeight(), 0),
            Vec3(0, m_fboSources[i].getTarget().getHeight(), 0),
            Vec2((vertices[0].x - minX) / (maxX - minX) , (vertices[0].y - minY) / (maxY - minY)),
            Vec2((vertices[1].x - minX) / (maxX - minX) , (vertices[1].y - minY) / (maxY - minY)),
            Vec2((vertices[2].x - minX) / (maxX - minX) , (vertices[2].y - minY) / (maxY - minY)),
            Vec2((vertices[3].x - minX) / (maxX - minX) , (vertices[3].y - minY) / (maxY - minY))
        );
    }
    m_surfacesLock = false;
}

void ofApp::drawExtendedScreen()
{
    // now, compute automated crops
    for (int i = 0; i < m_texturePickers.size(); i++)
    {
        m_fboSources[i].getTarget().begin();
        ofClear(0);
        m_texturePickers[i].draw(m_extendedFboSource.getSource().getTexture());
        m_fboSources[i].getTarget().end();
        m_fboSources[i].swap();
    }

}

//--------------------------------------------------------------
void ofApp::draw(){
    if (m_surfacesLock) return;  // avoid drawing objects during initialization
    ScopedCpuTimer drawTimer(m_profiler, "draw");

    ofShowCursor();
    ofSetColor(255);
    
    ofClear(0);

    m_profiler.beginGpu("mapping");
    m_fboMapping.begin();
    ofClear(0);
    ofSetColor(255);

    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {
        m_quadSurfaces[i].draw(m_fboSources[i].getSource().getTexture());
        
        if (m_showTvFrame && !isFullscreenMode())
        {
            m_quadSurfaces[i].draw(m_tvFrame.getTexture(), true);
        }
    }

    if (m_setupMappingMode)
    {
        drawMappingSetup();
    }
    m_fboMapping.end();
    m_profiler.endGpu("mapping");

    m_profiler.beginGpu("transition");
    m_shownOutput = &m_transition.apply(m_fboMapping);
    
    ofSetColor(255);
    
    // mini-view of the video window
    // m_fboSources[0].getSource().draw(20, 260, 300, 200);

    ofSetColor(255);
//    if (m_setupMappingMode)
//    {
//        ofClear(0);
//        m_fboMapping.draw(0, 0, ofGetWidth(), ofGetHeight());
//    }
//    else
//    {
//        m_fboMapping.draw(30, 20, ofGetWidth() - 60, ofGetHeight() - 40);
//    }
    m_shownOutput->draw(SCENO_VIEW_X, SCENO_VIEW_Y, ofGetWidth() - SCENO_VIEW_X, ofGetHeight() - SCENO_VIEW_Y);
    if (m_setupMappingMode) drawMappingSetupLabels();
    
    if (m_showControls)
    {
        //---------------------------------------------- status bar
        ofSetColor(255);
        
        // time
        ofDrawBitmapString("time: ", 100, 15);
        ofDrawBitmapString(to_string(getCurrentSongTimeMs() / 1000.0), 145, 15);
        
        // ticks
        ofDrawBitmapString("ticks: ", 240, 15);
        ofDrawBitmapString(to_string(int(m_tickCounter.getTickCount() / m_ticksPerBeat)), 290, 15);
        
        // current song part
        ofDrawBitmapString("song part:", 240, 30);
        ofDrawBitmapString(to_string(getCurrentSongPartIdx()), 330, 30);
        
        // mapping setup name
        ofDrawBitmapString("mapping: " + m_mappingSetups[m_mappingSetupIdx], 240, 520);
        
        // fps
        std::stringstream strmFps;
        strmFps << round(ofGetFrameRate()) << " fps";
        ofDrawBitmapString(strmFps.str(), 420, 15);
        
        // current song
        ofSetColor(255);
        ofDrawBitmapString(m_setlist[m_currentSongIndex] + (m_songLoading ? "  (loading...)" : ""), 600, 15);
        if (m_mediaBudgetIssues > 0)
        {
            ofSetColor(255, 150, 0);
            ofDrawBitmapString(ofToString(m_mediaBudgetIssues) + " media over budget (see console)", 600, 30);
            ofSetColor(255);
        }
        ofSetColor(128);
        if (m_isPlaying)
        {
            ofSetColor(50, 255, 25);
        }
        ofDrawRectangle(580, 5, 10, 10);
        
        //-------------------------------------------- GUI
        ofSetColor(255);
        ofDrawBitmapString("Controls", 10, 15);
        m_gui.draw();

        if (m_profiler.isEnabled())
        {
            ofDrawBitmapStringHighlight(m_profiler.getReport(), SCENO_VIEW_X + 10, ofGetHeight() - 50);
        }
    }
    m_profiler.endGpu("control");
}

//--------------------------------------------------------------
void ofApp::drawMapping(ofEventArgs& args){
    // other GL context: CPU timing only (GL queries are not shared between contexts)
    ScopedCpuTimer outputTimer(m_profiler, "output");
    ofClear(0);
    m_shownOutput->draw(0, 0, ofGetWidth(), ofGetHeight());
}

//--------------------------------------------------------------
void ofApp::drawMappingSetup()
{
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {
        int surfaceRed = (70 + i * 57) % 255;
        int surfaceBlue = 255 - (i * 99) % 200;
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (int j = 0; j < 4; j++)
        {
            ofSetColor(surfaceRed, 50, surfaceBlue);
            if (i == m_quadMovedIdx && j == m_quadMovedVertexIdx)
            {
                ofSetColor(10, 250, 50);
            }
            int x = vertices[j].x - QUAD_CORNER_HWIDTH;
            int y = vertices[j].y - QUAD_CORNER_HWIDTH;
            if (j == 1 || j == 2) {
                x -= QUAD_CORNER_HWIDTH;
            }
            else {
                x += QUAD_CORNER_HWIDTH;
            }
            if (j >= 2)
            {
                y -= QUAD_CORNER_HWIDTH;
            }
            else
            {
                y += QUAD_CORNER_HWIDTH;
            }
            ofDrawRectangle(x, y, 2 * QUAD_CORNER_HWIDTH, 2 * QUAD_CORNER_HWIDTH);
        }
        
        // draw middle handle
        int xc = 0.25 * (vertices[0].x + vertices[1].x + vertices[2].x + vertices[3].x);
        int yc = 0.25 * (vertices[0].y + vertices[1].y + vertices[2].y + vertices[3].y);
        ofSetColor(surfaceRed, 50, surfaceBlue);
        if (i == m_quadMovedIdx && m_quadMovedVertexIdx == -1)
        {
            ofSetColor(10, 250, 50);
        }
        ofDrawRectangle(xc - QUAD_CORNER_HWIDTH, yc - QUAD_CORNER_HWIDTH, 2 * QUAD_CORNER_HWIDTH, 2 * QUAD_CORNER_HWIDTH);
    }

    ofSetColor(255);
}

void ofApp::drawMappingSetupLabels()
{
    // drawn in control window pixels: inside the mapping fbo, text is scaled down with the preview
    // and would also be sent to the projector
    ofPushMatrix();
    ofTranslate(SCENO_VIEW_X + 10, SCENO_VIEW_Y + 10);
    ofScale(2);
    if (ofGetKeyPressed(OF_KEY_SHIFT))
    {
        ofDrawBitmapStringHighlight("GROUP MODE", 0, 12, ofColor(20, 160, 40), ofColor::white);
    }
    else
    {
        ofDrawBitmapStringHighlight("hold SHIFT to move screens as a group", 0, 12, ofColor(0, 0, 0, 200), ofColor(220));
    }
    ofPopMatrix();

    if (m_quadMovedIdx >= 0 && m_quadMovedVertexIdx == -1 && m_quadMovedIdx < m_quadSurfaces.size())
    {
        vector<Vec3> vertices = m_quadSurfaces[m_quadMovedIdx].getVertices();
        float xc = 0.25 * (vertices[0].x + vertices[1].x + vertices[2].x + vertices[3].x);
        float yc = 0.25 * (vertices[0].y + vertices[1].y + vertices[2].y + vertices[3].y);
        ofVec2f center = translateMappingFboCoordToScreen(ofVec2f(xc, yc));
        ofPushMatrix();
        ofTranslate(center.x + 2 * QUAD_CORNER_HWIDTH, center.y);
        ofScale(2);
        ofDrawBitmapStringHighlight("x: delete", 0, 4, ofColor(200, 30, 30), ofColor::white);
        ofPopMatrix();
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
        
        settings.addTag("vertices");
        settings.pushTag("vertices");
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (int j = 0; j < vertices.size(); j++)
        {
            settings.addTag("vertex");
            settings.pushTag("vertex", j);
            settings.addValue("x", int(vertices[j].x));
            settings.addValue("y", int(vertices[j].y));
            settings.popTag();
        }
        settings.popTag(); // vertices

        settings.popTag(); // surface
    }
    settings.popTag();
    settings.save("mapping_" + m_mappingSetups[m_mappingSetupIdx] + ".xml");
}

//--------------------------------------------------------------
void ofApp::loadMappingNodes()
{
    ofxXmlSettings settings;
    if (!settings.load("mapping_" + m_mappingSetups[m_mappingSetupIdx] + ".xml"))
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
        
        settings.pushTag("vertices");
        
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
            settings.popTag(); // vertex
        }
        m_quadSurfaces[i].setVertices(vertices);
        
        settings.popTag(); // vertices
        
        settings.popTag(); // surface
    }
}

//--------------------------------------------------------------
void ofApp::loadHwConfig() {
    ofxXmlSettings settings;

    // Load settings.xml from the directory next to the binary
    // On macOS, go up 3 levels from Contents/MacOS/ to the directory holding the .app
    std::string settingsDir = ofFilePath::getCurrentExeDir();
#ifdef TARGET_OSX
    settingsDir += "../../../";
#endif
    std::string settingsPath = settingsDir + "settings.xml";
    
    map<int, string> midiInDevices = getMidiInDevices();
    vector<int> attributedMidiInDevices;  // list devices already resolved to dispatch properly virtual devices with identical names
    
    if (settings.load(settingsPath)) {
        settings.pushTag("settings");
        
        {
            string deviceId = settings.getValue("midi_in", "default");
            // resolve port
            for (auto itr = midiInDevices.begin(); itr != midiInDevices.end(); ++itr) {
                if (itr->second.find(deviceId) != std::string::npos)
                {
                    // found
                    unsigned int index = std::distance(midiInDevices.begin(), itr);
                    if (std::count(attributedMidiInDevices.begin(), attributedMidiInDevices.end(), index)) {
                        continue;
                    }
                    attributedMidiInDevices.push_back(index);
                    m_midiInputIdx = itr->first;
                    ofLog() << "found sceno control input device " << itr->first << ", " << itr->second;
                    break;
                }
            }
        }

        if (settings.tagExists("songs_root_dir"))
        {
            m_songsRootDir = settings.getValue("songs_root_dir", "songs/");
            ofLogNotice() << "config: songs_root_dir = " << m_songsRootDir;
        }

        m_profiler.setEnabled(settings.getValue("profiling", 0) == 1);
        m_videoRefreshRate = settings.getValue("render_fps", 24);

        // timecode protocol: "legacy" (default) or "song_part_pc"
        string protocol = settings.getValue("timecode_protocol", "legacy");
        if (protocol == "song_part_pc")
        {
            m_timecodeProtocol = TIMECODE_SONG_PART_PC;
            m_songPartPcSongChannel = settings.getValue("song_channel", 16);
            m_songPartPcPartChannel = settings.getValue("part_channel", 15);
            ofLogNotice() << "config: timecode_protocol = song_part_pc"
                          << ", song_channel = " << m_songPartPcSongChannel
                          << ", part_channel = " << m_songPartPcPartChannel;
        }
        else
        {
            m_timecodeProtocol = TIMECODE_LEGACY;
            ofLogNotice() << "config: timecode_protocol = legacy";
        }
//        m_videoStartDelayMs = settings.getValue("video_start_delay_ms", 0);
//        if (settings.tagExists("video_speed_change_delay_ms"))
//        {
//        }
//        if (settings.tagExists("nb_ignored_startup_ticks"))
//        {
//            metronome.setNbIgnoredStartupsTicks(settings.getValue("nb_ignored_startup_ticks", 4));
//        }
        
        m_showControls = settings.getValue("show_video_window", 1) == 1;

        if (settings.tagExists("mapping_setups"))
        {
            settings.pushTag("mapping_setups");
            int numberOfSetups = settings.getNumTags("setup");
            if (numberOfSetups > 0)
            {
                m_mappingSetups.clear();
                for (int i = 0; i < numberOfSetups; i++)
                {
                    settings.pushTag("setup", i);
                    string name = settings.getValue("name", "default");
                    m_mappingSetups.push_back(name);
                    settings.popTag();
                }     
            }

            settings.popTag();
        }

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
            // TODO verifs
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
void ofApp::prewarmVideoDecoding()
{
    // the first video opened after launch pays the GStreamer / decoder initialization (~700 ms):
    // pay it at startup instead, with the first video of the setlist, loaded then closed in the background
    for (auto& song : m_setlist)
    {
        string videoPath = m_songsRootDir + song + "/clip/clip.mp4";
        if (!ofFile(videoPath).exists())
        {
            ofDirectory clipsDir(m_songsRootDir + song + "/clips/");
            if (!clipsDir.exists()) continue;
            clipsDir.allowExt("mp4");
            if (clipsDir.listDir() == 0) continue;
            videoPath = clipsDir.getPath(0);
        }
        ofLogNotice() << "prewarming video decoding with " << videoPath;
        ofVideoPlayer player;
        player.loadAsync(videoPath);
        disableAudio(player);
        VideoPlayerCloser::get().close(player);
        return;
    }
}

void ofApp::beginSongLoad()
{
    // screens show the default shader until the load completes (see drawInScreen)
    m_songLoading = true;
    m_songLoadStartMs = ofGetElapsedTimeMillis();
    m_songLoadFrames = 0;
    m_songLoadStepIdx = 0;
    m_loadSteps.clear();
    m_mediaBudgetIssues = 0;

    // release the previous song right away: never both songs in memory
    m_videoClipSource.closeVideo();
    m_videoMultiClipSource.closeVideos();
    m_videoLoaded = false;

    // the structure is parsed synchronously (fast): MIDI part jumps received during the load need it
    int previousMappingSetupIdx = m_mappingSetupIdx;
    if (!loadSongStructure())
    {
        m_songLoading = false;
        return;
    }

    // the transition marks a mapping change (TV wall <-> fullscreen) and plays its whole duration,
    // whatever the load takes; between two songs on the same mapping, the load is seamless
    if (m_mappingSetupIdx != previousMappingSetupIdx) m_transition.start(m_fboMapping);

    string songDir = m_songsRootDir + m_setlist[m_currentSongIndex];

    // start all video loads first: GStreamer prerolls them in parallel with the steps below
    m_loadSteps.push_back([this, songDir]() {
        string clipPath = songDir + "/clip/clip.mp4";
        if (ofFile(clipPath).exists())
        {
            m_videoClipSource.loadVideo(clipPath);
            m_videoLoaded = true;
        }
        if (m_videoClipFiles.size() > 0)
        {
            m_videoMultiClipSource.loadVideos(songDir + "/clips/", m_videoClipFiles);
        }
        return LoadStep::Done;
    });

    // layer shaders: one per step (a compile takes 10-30 ms), then cached for the next songs
    auto layerShaders = std::make_shared<std::vector<std::string>>();
    for (auto& event : m_songEvents)
    {
        for (auto& layer : event.layers)
        {
            std::string name = layer.type == LayerType::Shader ? layer.shader : layer.outline != LayerOutline::None ? "outline" : "";
            if (!name.empty() && std::count(layerShaders->begin(), layerShaders->end(), name) == 0) layerShaders->push_back(name);
        }
    }
    m_loadSteps.push_back([this, layerShaders]() {
        if (layerShaders->empty()) return LoadStep::Done;
        std::string name = layerShaders->back();
        layerShaders->pop_back();
        if (name == "outline") m_shaderLibrary.outline();
        else m_shaderLibrary.get(name);
        return layerShaders->empty() ? LoadStep::Done : LoadStep::More;
    });

    m_loadSteps.push_back([this]() {
        m_shadersSource.setup(m_songEvents, m_shaderLibrary);
        return LoadStep::Done;
    });

    // image sequences: one image per call
    m_loadSteps.push_back([this]() {
        return m_videoMultiClipSource.loadNext() ? LoadStep::More : LoadStep::Done;
    });

    m_loadSteps.push_back([this]() {
        bool ready = (!m_videoLoaded || m_videoClipSource.isLoaded()) && m_videoMultiClipSource.isLoaded();
        if (ready) return LoadStep::Done;
        if (ofGetElapsedTimeMillis() - m_songLoadStartMs > kVideoLoadTimeoutMs)
        {
            ofLogError() << "song load: videos still not ready after " << kVideoLoadTimeoutMs << " ms, starting without them";
            return LoadStep::Done;
        }
        return LoadStep::Wait;
    });
}

void ofApp::runSongLoadSteps()
{
    // at least one unit of work per frame, then as many as fit in the frame budget
    const double periodMs = 1000.0 / m_framePacer.getFps();
    const uint64_t startUs = ofGetElapsedTimeMicros();
    bool first = true;
    m_songLoadFrames++;

    while (!m_loadSteps.empty())
    {
        double elapsedMs = (ofGetElapsedTimeMicros() - startUs) / 1000.0;
        if (!first && (elapsedMs >= periodMs * kLoadBudgetRatio
                       || elapsedMs + m_lastLoadUnitMs > periodMs * kLoadOverrunRatio))
        {
            return;
        }
        first = false;

        uint64_t unitStartUs = ofGetElapsedTimeMicros();
        LoadStep result = m_loadSteps.front()();
        m_lastLoadUnitMs = (ofGetElapsedTimeMicros() - unitStartUs) / 1000.0;
        if (m_lastLoadUnitMs > periodMs)
        {
            ofLogNotice() << "song load: step " << m_songLoadStepIdx << " took " << m_lastLoadUnitMs << " ms (frame dropped)";
        }

        if (result == LoadStep::Wait) return;  // async work pending: check again next frame
        if (result == LoadStep::Done)
        {
            m_loadSteps.pop_front();
            m_songLoadStepIdx++;
        }
    }

    finishSongLoad();
}

void ofApp::reportMediaBudget()
{
    std::vector<std::string> issues;
    if (m_videoLoaded)
    {
        std::string issue = m_videoClipSource.budgetIssue();
        if (!issue.empty()) issues.push_back("clip/clip.mp4: " + issue);
    }
    for (auto& issue : m_videoMultiClipSource.budgetIssues()) issues.push_back("clips/" + issue);

    string song = m_setlist[m_currentSongIndex];
    for (auto& issue : issues) ofLogWarning("media budget") << song << "/" << issue;
    if (!issues.empty())
    {
        ofLogWarning("media budget") << issues.size() << " media over budget in " << song
                                     << ": tools/prepare_media.sh brings them within budget";
    }
    m_mediaBudgetIssues = issues.size();
}

void ofApp::finishSongLoad()
{
    if (m_videoLoaded) m_videoClipSource.finishLoading();
    m_previousSongPartIdx = 0;
    m_songLoading = false;
    reallocateFbos();  // the song and its clip size are known now
    reportMediaBudget();
    ofLogNotice() << "song " << m_setlist[m_currentSongIndex] << " loaded in "
                  << ofGetElapsedTimeMillis() - m_songLoadStartMs << " ms (" << m_songLoadFrames << " frames)"
                  << (m_videoLoaded ? ", clip " + ofToString(m_videoClipSource.getWidth()) + "x" + ofToString(m_videoClipSource.getHeight()) : "");

    // hot start: the new song's first tick already received during the load
    if (isSongRunning()) startVideoPlayback();
}

bool ofApp::loadSongStructure()
{
    string songName = m_setlist[m_currentSongIndex];

    m_songEvents.clear();

    ofxXmlSettings settings;
    string filePath = m_songsRootDir + songName + "/structure.xml";
    if (settings.load(filePath)) {
        // load song structure
        settings.pushTag("structure");

        // load mapping settings if defined
        if (settings.tagExists("mapping"))
        {
            settings.pushTag("mapping");
            string mappingSetup = settings.getValue("setup", m_mappingSetups[0]);

            for (int i = 0; i < m_mappingSetups.size(); i++)
            {
                if (m_mappingSetups[i] == mappingSetup)
                {
                    m_mappingSetupIdx = i;
                    m_reloadMappingNodesFromFile = true;
                    ofLogNotice() << "Loaded mapping setup: " << mappingSetup;
                    break;
                }
            }
            settings.popTag();
        }

        ClipGroups clipGroups;
        if (settings.tagExists("groups"))
        {
            settings.pushTag("groups");
            for (int i = 0; i < settings.getNumTags("group"); i++)
            {
                clipGroups[settings.getAttribute("group", "name", "", i)] = ofSplitString(settings.getAttribute("group", "files", "", i), ",", true, true);
            }
            settings.popTag();
        }

        settings.pushTag("songparts");
        int numberOfParts = settings.getNumTags("songpart");
        m_videoClipFiles.clear();
        uint32_t nextTick = 0;
        for (int i = 0; i < numberOfParts; i++) {
            settings.pushTag("songpart", i);
            songEvent e;
            e.bpm = settings.getValue("bpm", 120.0);  // same default as elektron_player
            e.programName = settings.getValue("program", "F16");
            if (settings.tagExists("tick_len", 0))
            {
                e.tick = nextTick;
                nextTick += settings.getValue("tick_len", 0);
            }
            else if (settings.tagExists("length", 0))
            {
                e.tick = nextTick;
                nextTick += settings.getValue("length", 0);
            }
            else
            {
                e.tick = settings.getValue("tick", 0);
            }
            if (settings.tagExists("shader"))
            {
                e.shader = settings.getValue("shader", "");
            }
            if (settings.tagExists("clips"))
            {
                settings.pushTag("clips");
                int numberOfClips = settings.getNumTags("clip");
                for (int j = 0; j < numberOfClips; j++)
                {
                    settings.pushTag("clip", j);
                    uint32_t fps = settings.getValue("fps", 2);
                    string file = settings.getValue("file", "");
                    if (file.size() == 0) continue;
                    if (std::count(m_videoClipFiles.begin(), m_videoClipFiles.end(), file) == 0)
                    {
                        m_videoClipFiles.push_back(file);
                    }
                    ClipInfo clipInfo;
                    clipInfo.name = file;
                    clipInfo.fps = fps;
                    
                    clipInfo.index = getFirstOccurenceIndex(m_videoClipFiles, file);
                    
                    clipInfo.tickStart = e.tick;
                    clipInfo.tickEnd = e.tick + 1000;
                    if (settings.tagExists("display_start") && settings.tagExists("display_end"))
                    {
                        clipInfo.tickStart = settings.getValue("display_start", (int)(e.tick));
                        clipInfo.tickEnd = settings.getValue("display_end", (int)(e.tick + 1000));
                    }
                    e.clips.push_back(clipInfo);
                    settings.popTag();
                }
                settings.popTag();
            }
            if (settings.tagExists("reaffect_screen_every"))
            {
                e.reaffectScreenEvery = settings.getValue("reaffect_screen_every", 0);
            }
            if (settings.tagExists("same_clip_on_all_screens"))
            {
                e.sameClipOnAllScreens = settings.getValue("same_clip_on_all_screens", 0) == 1;
            }
            e.extendDisplay = settings.getValue("extend_display", 0) == 1;
            if (settings.tagExists("layers"))
            {
                settings.pushTag("layers");
                for (int j = 0; j < settings.getNumTags("layer"); j++)
                {
                    LayerInfo layer;
                    layer.type = parseLayerType(settings.getAttribute("layer", "type", "shader", j));
                    layer.shader = settings.getAttribute("layer", "name", "", j);
                    for (auto& file : expandClipGroups(settings.getAttribute("layer", "files", "", j), clipGroups))
                    {
                        if (std::count(m_videoClipFiles.begin(), m_videoClipFiles.end(), file) == 0) m_videoClipFiles.push_back(file);
                        layer.clipIndices.push_back(getFirstOccurenceIndex(m_videoClipFiles, file));
                    }
                    layer.fps = settings.getAttribute("layer", "fps", 6, j);
                    layer.reaffectEvery = parseBeats(settings.getAttribute("layer", "reaffect", "", j), 0.0f);
                    layer.size = settings.getAttribute("layer", "size", 1.0, j);
                    layer.cover = settings.getAttribute("layer", "fit", "cover", j) != "contain";
                    layer.blend = parseLayerBlend(settings.getAttribute("layer", "blend", "", j));
                    layer.motion = parseLayerMotion(settings.getAttribute("layer", "motion", "", j));
                    layer.amount = settings.getAttribute("layer", "amount", 1.0, j);
                    layer.outline = parseLayerOutline(settings.getAttribute("layer", "outline", "", j));
                    parseLayerScreens(settings.getAttribute("layer", "screens", "", j), layer);
                    layer.startBeat = parseBeats(settings.getAttribute("layer", "start", "", j), 0.0f);
                    layer.endBeat = parseBeats(settings.getAttribute("layer", "end", "", j), -1.0f);
                    layer.zapSeconds = std::max(0.0, settings.getAttribute("layer", "zap", 0.15, j));
                    e.layers.push_back(layer);
                }
                settings.popTag();
            }
            m_songEvents.push_back(e);
            settings.popTag();
        }
    }
    else {
        ofLogError() << "Impossible de charger " + filePath;
        return false;
    }
    return true;
}

bool isCommandConsumed(MidiCommand cmd)
{
    return cmd.consumed;
}

//--------------------------------------------------------------
void ofApp::newMidiMessage(ofxMidiMessage& message) {
    // ofLog() << "incoming MIDI on ch " << message.channel << " with value " << message.value;

    if (m_timecodeProtocol == TIMECODE_SONG_PART_PC)
    {
        // ── Song/Part PC protocol ────────────────────────────
        // MIDI Start (0xFA) → play, MIDI Stop (0xFC) → stop
        // PC on song_channel → load song, PC on part_channel → jump to part

        if (message.status == MIDI_START)
        {
            MidiCommand cmd;
            cmd.type = MidiCommandType::PLAY;
            cmd.complete = true;
            m_incomingMidiCommands.push_back(cmd);
            ofLog() << "[song_part_pc] received MIDI Start → play (counter reset)";
        }
        else if (message.status == MIDI_STOP)
        {
            MidiCommand cmd;
            cmd.type = MidiCommandType::STOP;
            cmd.complete = true;
            m_incomingMidiCommands.push_back(cmd);
            ofLog() << "[song_part_pc] received MIDI Stop → stop";
        }
        else if (message.status == MIDI_PROGRAM_CHANGE && message.channel == m_songPartPcSongChannel)
        {
            m_loadNewSongIdx = message.value;
            ofLog() << "[song_part_pc] received song index PC: " << message.value;
        }
        else if (message.status == MIDI_PROGRAM_CHANGE && message.channel == m_songPartPcPartChannel)
        {
            MidiCommand cmd;
            cmd.type = MidiCommandType::JUMP_TO_PART;
            cmd.value = message.value;
            cmd.complete = true;
            m_incomingMidiCommands.push_back(cmd);
            ofLog() << "[song_part_pc] received part index PC: " << message.value;
        }
        else if (message.status == MIDI_TIME_CLOCK)
        {
            m_tickCounter.addTick();
        }
    }
    else
    {
        // ── Legacy protocol ──────────────────────────────────
        // PC on ch16 → song index, PC on ch15 → command, PC on ch14 → tick data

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
                ofLog() << "received midi command: play";
            }
            else if (message.value == 2)
            {
                // stop
                MidiCommand cmd;
                cmd.type = MidiCommandType::STOP;
                cmd.complete = true;
                m_incomingMidiCommands.push_back(cmd);
                ofLog() << "received midi command: stop";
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
                ofLog() << "received midi command: go to tick";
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
            // clock ticks
            m_tickCounter.addTick();
        }
    }
    
    // clear consumed midi commands
    m_incomingMidiCommands.erase(
        remove_if(m_incomingMidiCommands.begin(), m_incomingMidiCommands.end(), isCommandConsumed),
        m_incomingMidiCommands.end());
}

//--------------------------------------------------------------
void ofApp::exit(){
    // let background video closes finish before GStreamer and the GL context go away
    VideoPlayerCloser::get().waitAll();
}

//--------------------------------------------------------------
void ofApp::keyPressed(int key){
    switch (key) {
        case 'Q':
            OF_EXIT_APP(0);
            break;
        case 'p':
            m_profiler.setEnabled(!m_profiler.isEnabled());
            break;
        case 'm':
            if (m_setupMappingMode)
            {
                // save before exiting mapping mode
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
        case 'x':
            if (m_quadMovedIdx >= 0 && m_surfacesLock == false)
            {
                m_surfacesLock = true;
                m_quadSurfaces.erase(m_quadSurfaces.begin() + m_quadMovedIdx);
                reallocateFbos();  // one fbo per surface; the mode may change with the surface count
                m_quadMovedIdx = -1;
                m_surfacesLock = false;
            }
            break;
        case 'c':
            m_showControls = !m_showControls;
            break;
        case OF_KEY_LEFT:
            m_mappingSetupIdx = (m_mappingSetupIdx - 1) % m_mappingSetups.size();
            m_reloadMappingNodesFromFile = true;
            break;
        case OF_KEY_RIGHT:
            m_mappingSetupIdx = (m_mappingSetupIdx + 1) % m_mappingSetups.size();
            m_reloadMappingNodesFromFile = true;
            break;
        case OF_KEY_UP:
            m_showTvFrame = !m_showTvFrame;
            break;
        case OF_KEY_DOWN:
            m_showTvFrame = !m_showTvFrame;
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

    if (m_setupMappingMode && !m_groupedVertices.empty())
    {
        auto fboCoordinates = translateMouseCoordToMappingFbo(ofVec2f(x, y));
        float deltaX = fboCoordinates.x - m_groupDragOrigin.x;
        float deltaY = fboCoordinates.y - m_groupDragOrigin.y;
        for (auto& grouped : m_groupedVertices)
        {
            vector<Vec3> vertices = m_quadSurfaces[grouped.quadIdx].getVertices();
            vertices[grouped.vertexIdx].x = grouped.origin.x + deltaX;
            vertices[grouped.vertexIdx].y = grouped.origin.y + deltaY;
            m_quadSurfaces[grouped.quadIdx].setVertices(vertices);
        }
    }
    else if (m_setupMappingMode && m_quadMovedIdx >= 0)
    {
        auto fboCoordinates = translateMouseCoordToMappingFbo(ofVec2f(x, y));

        if (m_quadMovedVertexIdx >= 0)
        {
            vector<Vec3> vertices = m_quadSurfaces[m_quadMovedIdx].getVertices();

            int yHandle = QUAD_CORNER_HWIDTH;
            if (m_quadMovedVertexIdx < 2) yHandle = -QUAD_CORNER_HWIDTH;
            
            int xHandle = QUAD_CORNER_HWIDTH;
            if (m_quadMovedVertexIdx == 0 || m_quadMovedVertexIdx == 3) xHandle = -QUAD_CORNER_HWIDTH;

            vertices[m_quadMovedVertexIdx].x = fboCoordinates.x + xHandle;
            vertices[m_quadMovedVertexIdx].y = fboCoordinates.y + yHandle;
            m_quadSurfaces[m_quadMovedIdx].setVertices(vertices);
        }
        else
        {
            int deltaX = fboCoordinates.x - m_movedQuadX;
            int deltaY = fboCoordinates.y - m_movedQuadY;
            vector<Vec3> vertices = m_quadSurfaces[m_quadMovedIdx].getVertices();
            for (int i = 0; i < 4; i++)
            {
                vertices[i].x = m_movedQuadVertices[i].x + deltaX;
                vertices[i].y = m_movedQuadVertices[i].y + deltaY;
            }
            m_quadSurfaces[m_quadMovedIdx].setVertices(vertices);
        }
    }
}

//--------------------------------------------------------------
void ofApp::mousePressed(int x, int y, int button){
    if (m_setupMappingMode)
    {
        float minDistance = ofGetWidth();
        for (int i = 0; i < m_quadSurfaces.size(); i++)
        {
            vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
            float xc = 0.25 * (vertices[0].x + vertices[1].x + vertices[2].x + vertices[3].x);
            float yc = 0.25 * (vertices[0].y + vertices[1].y + vertices[2].y + vertices[3].y);
            auto quadScreenCoord = translateMappingFboCoordToScreen(ofVec2f(xc, yc));
            
            // check distance with quad center handle
            float distance = sqrt(pow(x - quadScreenCoord.x, 2) + pow(y - quadScreenCoord.y, 2));
            if (distance < QUAD_CORNER_HWIDTH && distance < minDistance)
            // if (abs(x - quadScreenCoord.x) < QUAD_CORNER_HWIDTH && abs(y - quadScreenCoord.y) < QUAD_CORNER_HWIDTH)
            {
                minDistance = distance;
                m_quadMovedIdx = i;
                m_quadMovedVertexIdx = -1;
                m_movedQuadX = xc;
                m_movedQuadY = yc;
                m_movedQuadVertices.clear();
                for (auto vertice : vertices)
                {
                    Vec3 copy;
                    copy.x = vertice.x;
                    copy.y = vertice.y;
                    copy.z = vertice.z;
                    m_movedQuadVertices.push_back(copy);
                }
            }

            // check distance with quad corner handles
            for (int j = 0; j < 4; j++)
            {
                float xHandle = x;
                float yHandle = y;
                if (j < 2) yHandle -= QUAD_CORNER_HWIDTH;
                else yHandle += QUAD_CORNER_HWIDTH;

                if (j == 1 || j == 2) xHandle += QUAD_CORNER_HWIDTH;
                else xHandle -= QUAD_CORNER_HWIDTH;
                
                auto verticeScreenCoord = translateMappingFboCoordToScreen(ofVec2f(vertices[j].x, vertices[j].y));
                distance = sqrt(pow(xHandle - verticeScreenCoord.x, 2) + pow(yHandle - verticeScreenCoord.y, 2));
                if (distance < QUAD_CORNER_HWIDTH && distance < minDistance)
                //if (abs(x - verticeScreenCoord.x) < QUAD_CORNER_HWIDTH && abs(y - verticeScreenCoord.y) < QUAD_CORNER_HWIDTH)
                {
                    minDistance = distance;
                    m_movedQuadVertices.clear();
                    m_quadMovedIdx = i;
                    m_quadMovedVertexIdx = j;
                }
            }
        }

        m_groupedVertices.clear();
        if (ofGetKeyPressed(OF_KEY_SHIFT) && m_quadMovedIdx >= 0)
        {
            grabHandleGroup(translateMouseCoordToMappingFbo(ofVec2f(x, y)));
        }
    }
}

void ofApp::grabHandleGroup(ofVec2f pressFbo)
{
    m_groupDragOrigin = pressFbo;

    if (m_quadMovedVertexIdx < 0)
    {
        // center handle: all screens move together
        for (int i = 0; i < m_quadSurfaces.size(); i++)
        {
            vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
            for (int j = 0; j < 4; j++) m_groupedVertices.push_back({i, j, vertices[j]});
        }
        return;
    }

    // corner handle: take along the corners of other screens lying close to the grabbed one.
    // Measured on the vertices, not on the handles: handles are drawn outside their vertex, so two
    // overlapping neighbours (the usual case on the TV wall) have handles pointing away from each other
    Vec3 grabbed = m_quadSurfaces[m_quadMovedIdx].getVertices()[m_quadMovedVertexIdx];
    const float maxGap = 3 * QUAD_CORNER_HWIDTH;  // a handle width and a half, on each axis
    for (int i = 0; i < m_quadSurfaces.size(); i++)
    {
        vector<Vec3> vertices = m_quadSurfaces[i].getVertices();
        for (int j = 0; j < 4; j++)
        {
            bool isGrabbed = (i == m_quadMovedIdx && j == m_quadMovedVertexIdx);
            if (i == m_quadMovedIdx && !isGrabbed) continue;  // never deform the grabbed screen itself
            if (isGrabbed || (fabs(vertices[j].x - grabbed.x) < maxGap && fabs(vertices[j].y - grabbed.y) < maxGap))
            {
                m_groupedVertices.push_back({i, j, vertices[j]});
            }
        }
    }
}

//--------------------------------------------------------------
void ofApp::mouseReleased(int x, int y, int button){
    m_groupedVertices.clear();
    m_quadMovedIdx = -1;
    m_quadMovedVertexIdx = -1;
    m_movedQuadVertices.clear();
    if (m_setupMappingMode)
    {
        m_surfacesLock = true;
        reallocateFbos();  // footprints may have changed
        m_surfacesLock = false;
    }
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
    if (m_songEvents.size() == 0) return msTime;

    for (size_t i = 0; i < m_songEvents.size(); i++)
    {
        bool lastPart = (i + 1 == m_songEvents.size());
        if (!lastPart && m_tickCounter.getTickCount() >= m_songEvents[i + 1].tick * m_ticksPerBeat)
        {
            // we already passed this whole part, we sum it
            unsigned int partTicksCount = m_songEvents[i + 1].tick - m_songEvents[i].tick;
            msTime += 1000.0 * partTicksCount / m_songEvents[i].bpm * 60.0;
        }
        else
        {
            // we are in the current part (the last part has no end: time keeps running there)
            msTime += 1000.0 * (m_tickCounter.getTickCount() - (m_songEvents[i].tick * m_ticksPerBeat)) / m_ticksPerBeat / m_songEvents[i].bpm * 60.0;
            break;
        }
    }
    
    if (m_isPlaying) msTime += m_latencySlider;  // take latency compensation into account

    return msTime;
}


//--------------------------------------------------------------
bool ofApp::isSongRunning() const
{
    return m_isPlaying && !m_songLoading && m_songStart == SongStart::Started;
}

//--------------------------------------------------------------
void ofApp::cueSongStart()
{
    m_songStart = SongStart::WaitingTick;
    m_songStartCueTicks = m_tickCounter.getTickCount();
}

//--------------------------------------------------------------
void ofApp::startVideoPlayback()
{
    float videoStartTime = getCurrentSongTimeMs() / 1000.0;
    if (m_videoLoaded) m_videoClipSource.playVideo(videoStartTime);
    m_videoMultiClipSource.playVideos();
    m_extendSource = false;
    int currentSongPartIdx = getCurrentSongPartIdx();
    if (currentSongPartIdx >= 0 && currentSongPartIdx < m_songEvents.size())
    {
        m_extendSource = m_songEvents[getCurrentSongPartIdx()].extendDisplay;
    }
    // m_isPlaying = true;
}

//--------------------------------------------------------------
void ofApp::stopVideoPlayback()
{
    // m_videoClipSource.closeVideo();
    m_isPlaying = false;
}

//--------------------------------------------------------------
void ofApp::addSurface()
{
    if (!m_setupMappingMode) return;
    if (m_quadSurfaces.size() > 16) return;  // too many surfaces
    if (m_surfacesLock) return;  // debouncing
    
    m_surfacesLock = true;

    auto quadSurface = QuadSurface();
    vector<Vec3> vertices = quadSurface.getVertices();
    vertices[0].x = 0;
    vertices[0].y = 0;
    vertices[1].x = 100;
    vertices[1].y = 0;
    vertices[2].x = 100;
    vertices[2].y = 100;
    vertices[3].x = 0;
    vertices[3].y = 100;
    quadSurface.setVertices(vertices);
    m_quadSurfaces.push_back(quadSurface);
    reallocateFbos();  // the mode may change with the surface count
    
    m_surfacesLock = false;
}

ofVec2f ofApp::translateMouseCoordToMappingFbo(ofVec2f mouse)
{
    int xCoordInMappingFbo = (mouse.x - SCENO_VIEW_X) * m_fboMapping.getWidth() / (ofGetWidth() - SCENO_VIEW_X);
    int yCoordInMappingFbo = (mouse.y - SCENO_VIEW_Y) * m_fboMapping.getHeight() / (ofGetHeight() - SCENO_VIEW_Y);

    xCoordInMappingFbo = std::min(xCoordInMappingFbo, int(m_fboMapping.getWidth()));
    xCoordInMappingFbo = std::max(xCoordInMappingFbo, 0);

    yCoordInMappingFbo = std::min(yCoordInMappingFbo, int(m_fboMapping.getHeight()));
    yCoordInMappingFbo = std::max(yCoordInMappingFbo, 0);
    
    return ofVec2f(xCoordInMappingFbo, yCoordInMappingFbo);
}

ofVec2f ofApp::translateMappingFboCoordToScreen(ofVec2f fboCoord)
{
    float xQuadInScreen = fboCoord.x * (ofGetWidth() - SCENO_VIEW_X) / m_fboMapping.getWidth() + SCENO_VIEW_X;
    float yquadInScreen = fboCoord.y * (ofGetHeight() - SCENO_VIEW_Y) / m_fboMapping.getHeight() + SCENO_VIEW_Y;
    return ofVec2f(xQuadInScreen, yquadInScreen);
}

bool ofApp::isFullscreenMode() const
{
    // a mapping with a single surface (mapping_mono) is the big screen: clean clip, CRT look, no TV frame
    return m_quadSurfaces.size() == 1;
}

namespace
{
    using MediaBudget::kTvScreenMaxSize;
    using MediaBudget::kBigScreenMaxWidth;
    using MediaBudget::kBigScreenMaxHeight;

    ofRectangle quadFootprint(const std::vector<Vec3>& vertices)
    {
        ofRectangle rect(vertices[0].x, vertices[0].y, 0, 0);
        for (auto& vertex : vertices) rect.growToInclude(vertex.x, vertex.y);
        return rect;
    }

    void allocatePingPong(PingPong<ofFbo>& pfbo, int width, int height)
    {
        width = std::max(width, 1);
        height = std::max(height, 1);
        if (pfbo.at(0).isAllocated() && pfbo.at(0).getWidth() == width && pfbo.at(0).getHeight() == height) return;
        pfbo.at(0).allocate(width, height, GL_RGBA);
        pfbo.at(1).allocate(width, height, GL_RGBA);
    }
}

// Sizes every source FBO from the mapping, the loaded song and the resolution caps; never during a song
// (called at startup, on mapping changes and when a song finishes loading). Unchanged sizes are kept.
void ofApp::reallocateFbos()
{
    // the big image (extended mode, fullscreen): area covered by the surfaces, capped, never above the clip size
    ofRectangle covered = m_quadSurfaces.empty() ? ofRectangle(0, 0, 1, 1) : quadFootprint(m_quadSurfaces[0].getVertices());
    for (auto& surface : m_quadSurfaces) covered.growToInclude(quadFootprint(surface.getVertices()));
    float bigWidth = std::min(covered.width, kBigScreenMaxWidth);
    float bigHeight = std::min(covered.height, kBigScreenMaxHeight);
    if (m_videoLoaded && !m_songLoading && m_videoClipSource.getWidth() > 0)
    {
        bigWidth = std::min(bigWidth, (float)m_videoClipSource.getWidth());
        bigHeight = std::min(bigHeight, (float)m_videoClipSource.getHeight());
    }
    allocatePingPong(m_extendedFboSource, bigWidth, bigHeight);

    // a song with an extended part gets TV screens sharp enough for it: the mode changes during the song,
    // the FBO sizes don't. The GUI toggle only counts when no song is loaded (it keeps the last part's state)
    bool extendedSong = m_songEvents.empty() && m_extendSource;
    for (auto& event : m_songEvents) extendedSong = extendedSong || event.extendDisplay;

    m_fboSources.resize(m_quadSurfaces.size());
    std::stringstream sizes;
    for (size_t i = 0; i < m_quadSurfaces.size(); i++)
    {
        ofRectangle footprint = quadFootprint(m_quadSurfaces[i].getVertices());
        float width, height;
        if (isFullscreenMode())
        {
            width = bigWidth;
            height = bigHeight;
        }
        else if (extendedSong)
        {
            // its share of the extended image
            width = footprint.width * bigWidth / covered.width;
            height = footprint.height * bigHeight / covered.height;
        }
        else
        {
            // a TV of the wall: its footprint, fitted in the TV screen cap, aspect kept
            float scale = std::min(1.0f, std::min(kTvScreenMaxSize / footprint.width, kTvScreenMaxSize / footprint.height));
            width = footprint.width * scale;
            height = footprint.height * scale;
        }
        allocatePingPong(m_fboSources[i], width, height);
        sizes << " " << (int)m_fboSources[i].at(0).getWidth() << "x" << (int)m_fboSources[i].at(0).getHeight();
    }
    computeTexturePickers();

    ofLogNotice() << "fbo sizes: " << (isFullscreenMode() ? "fullscreen" : extendedSong ? "tv wall, extended song" : "tv wall")
                  << ", big image " << (int)bigWidth << "x" << (int)bigHeight << ", screens" << sizes.str();
}

unsigned int ofApp::getCurrentSongPartIdx()
{
    unsigned int totalTickCount = m_tickCounter.getTickCount();

    if (m_songEvents.size() == 0) return 0;

    unsigned int currentSongPart = 0;
    for (unsigned int i = 0; i < m_songEvents.size() - 1; i++)
    {
        int ticksLatencyComp = round(- m_latencySlider / 1000.0 * m_ticksPerBeat * m_songEvents[i].bpm / 60.0);
        if (totalTickCount < m_songEvents[i + 1].tick * m_ticksPerBeat + ticksLatencyComp)
        {
            break;
        }
        currentSongPart = i + 1;
    }
    return currentSongPart;
}


std::map<int, std::string> ofApp::getMidiInDevices()
{
    ofxMidiIn testMidiIn;
    auto devices = testMidiIn.getInPortList();
    std::map<int, std::string> output;

    const std::regex pattern(R"((.*) (\d+$))");
    int port = 0;
    for (auto device : devices)
    {
        // FAILS TO PARSE MACOS IAC DRIVER PROPERLY
//        std::smatch m;
//        std::regex_search(device, m, pattern);
//        if (m.size() != 3)
//        {
//            continue;
//        }
//        output.insert({ std::atoi(m[2].str().c_str()), m[1].str() });

        output.insert({port, device});
        port += 1;
    }

    return output;
}
