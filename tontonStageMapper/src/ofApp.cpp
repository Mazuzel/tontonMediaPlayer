#include "ofApp.h"

#include <filesystem>
#include <regex>
#include <tuple>
#include <utility>

#include "color.h"
#include "VideoPlayerCloser.h"
#include "bundle.h"
#include "crtShader.h"
#include "glitchTransition.h"
#include "mediaBudget.h"
#include "VideoAudio.h"
#include "layers.h"

namespace fs = std::filesystem;

namespace
{
    // media loading is spread over frames: it may use this share of a frame period (less while
    // showing: the next song loads while the current one plays)...
    const double kLoadBudgetRatio = 0.6;
    const double kLoadBudgetRatioShowing = 0.25;
    // ...and a step predicted to end later than this (in frame periods) waits for the next frame,
    // so a load drops at most about one frame at a time
    const double kLoadOverrunRatio = 1.25;

    double now()
    {
        return ofGetElapsedTimeMicros() / 1e6;
    }

    // copies the image of source into target (allocated or resized to it); drawing, the source is the bound
    // fbo: it is unbound for the copy, then bound again
    void copyFbo(ofFbo& source, ofFbo& target, ofFbo* bound)
    {
        if (bound) bound->end();
        if (!target.isAllocated() || target.getWidth() != source.getWidth() || target.getHeight() != source.getHeight())
        {
            target.allocate(source.getWidth(), source.getHeight(), GL_RGBA);
        }
        target.begin();
        ofEnableBlendMode(OF_BLENDMODE_DISABLED);
        ofSetColor(255);
        source.draw(0, 0);
        ofEnableBlendMode(OF_BLENDMODE_ALPHA);
        target.end();
        if (bound) bound->begin();
    }
}


//--------------------------------------------------------------
void ofApp::setup(){
    ofSetLogLevel(OF_LOG_NOTICE);
    ofBackground(0);
    
    loadHwConfig();
    m_programmes.setRoot(m_songsRootDir);
    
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
    
    // tontonOSC: tlm sends, we listen (a second Stage Mapper on the same port fails here, visibly)
    ofxOscReceiverSettings osc;
    osc.port = m_oscPort;
    osc.reuse = false;
    if (m_osc.setup(osc)) ofLogNotice("tontonOSC") << "listening on UDP port " << m_oscPort << ", slot " << m_slot;
    else ofLogError("tontonOSC") << "can't listen on UDP port " << m_oscPort;
    
    prewarmVideoDecoding();
    
    // GUI
    m_addSurfaceButton.addListener(this, &ofApp::addSurface);
    m_gui.setup(); // most of the time you don't need a name
    m_gui.add(m_extendSource.setup("extend source", false));
    m_gui.add(m_showTvFrame.setup("show TV frame", true));
    m_gui.add(m_crtIntensity.setup("crt intensity", 0.6, 0.0, 1.0));
    m_gui.add(m_addSurfaceButton.setup("add surface"));
    m_gui.disableHeader();
    m_gui.setPosition(10, 45);
    m_gui.setDefaultWidth(SCENO_VIEW_X - 20);
    m_gui.setWidthElements(SCENO_VIEW_X - 20);
    if (displayOnly) m_gui.unregisterMouseEvents();  // hidden: a click on the display must not reach it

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

    bool wasShowing = isShowing();
    receiveOsc();
    m_time.update(now());
    if (isShowing() && (m_time.partStarted() || !wasShowing)) startProgramme();
    if (wasShowing && !isShowing()) m_media.pauseExcept({}, {});

    m_profiler.beginCpu("load");
    loadMedia();
    m_profiler.endCpu("load");
    VideoPlayerCloser::get().collect();
    
    // video decoding runs in GStreamer threads; this mostly measures frame uploads to textures
    m_profiler.beginCpu("video");
    if (isShowing()) followVideos();
    m_profiler.endCpu("video");
    if (m_fbosWaitVideo && shownVideo() != nullptr)
    {
        m_fbosWaitVideo = false;
        reallocateFbos();  // the big image is never larger than the video
    }
        
    // drawing into fbo
    m_profiler.beginCpu("sources");
    m_profiler.beginGpu("sources");
    if (m_extendSource && !isFullscreenMode())
    {
        ofFbo& fbo = m_extendedFboSource.getTarget();
        drawInScreen(0, fbo);
        m_extendedFboSource.swap();
        drawExtendedScreen();
    }
    else
    {
        for (uint32_t i = 0; i < m_fboSources.size(); i++)
        {
            ofFbo& fbo = m_fboSources[i].getTarget();
            drawInScreen(i, fbo);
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

void ofApp::drawInScreen(int screenId, ofFbo& fbo)
{
    fbo.begin();
    ofClear(0);
    ofSetColor(255);
    if (m_setupMappingMode)
    {
        // default background
        ofBackground(50);
    }
    // stopped, tlm silent or no programme yet: static noise
    if (isShowing()) drawLayers(*m_programme, fbo, screenId);
    else drawDefaultShader(fbo, screenId);
    fbo.end();
}

void ofApp::drawLayers(const Programme& programme, ofFbo& fbo, int screenId)
{
    float width = fbo.getWidth();
    float height = fbo.getHeight();
    float beat = m_time.songBeat();
    float songTime = m_time.songSeconds();
    float bpm = m_time.bpm();
    float beatInPart = m_time.beatInPart();
    float partLength = m_time.partLength() > 0 ? m_time.partLength() : -1.0f;  // -1: no end
    bool drawnAny = false;

    // a short zap through the static noise, like a channel change, just before a layer starts during the part
    // (it replaces another one, as in Legume "Verse BD") or its clips swap screens: the new image comes on the beat
    bool zapping = false;
    for (auto& layer : programme.layers)
    {
        // a filter starting changes the look, not the picture: no zap
        if (layer.type == LayerType::Filter || layer.zapSeconds <= 0 || !layerShownOnScreen(layer, screenId)) continue;
        float zapBeats = layer.zapSeconds * bpm / 60.0f;
        float end = layer.endBeat >= 0 ? layer.endBeat : partLength;
        if (layer.startBeat > 0 && beatInPart >= layer.startBeat - zapBeats && beatInPart < layer.startBeat) zapping = true;
        if (layer.type == LayerType::Clips && layer.clips.size() > 1 && layer.reaffectEvery > 0 && beatInPart >= layer.startBeat)
        {
            float nextRotation = (floor(beatInPart / layer.reaffectEvery) + 1.0f) * layer.reaffectEvery;
            if (nextRotation - beatInPart < zapBeats && (end < 0 || nextRotation < end)) zapping = true;
        }
    }

    for (auto& layer : programme.layers)
    {
        if (zapping) break;
        if (beatInPart < layer.startBeat || (layer.endBeat >= 0 && beatInPart >= layer.endBeat)) continue;
        if (!layerShownOnScreen(layer, screenId)) continue;
        ofEnableBlendMode(layer.blend);
        ofSetColor(255);

        if (layer.type == LayerType::Filter)
        {
            if (ofShader* shader = m_shaderLibrary.get(layer.shader)) drawFilter(layer, *shader, fbo, screenId);
            continue;
        }

        if (layer.type == LayerType::Shader)
        {
            ofShader* shader = m_shaderLibrary.get(layer.shader);
            if (shader == nullptr) continue;
            drawnAny = true;
            shader->begin();
            shader->setUniform2f("resolution", width, height);
            shader->setUniform1f("time", songTime);
            shader->setUniform1f("beat", beat);
            shader->setUniform1f("bpm", bpm);
            shader->setUniform1i("screenId", screenId);
            ofDrawRectangle(0, 0, width, height);
            shader->end();
            continue;
        }

        // an image / video layer: which content, and its size (aspect kept, covering or contained in the screen)
        glm::vec2 content;
        Clip* clip = nullptr;
        VideoClipSource* video = nullptr;
        if (layer.type == LayerType::Clips)
        {
            if (layer.clips.empty()) continue;
            int rotation = layer.reaffectEvery > 0 ? (int)floor(beatInPart / layer.reaffectEvery) : 0;
            int count = layer.clips.size();
            clip = m_media.clip(layer.clips[((screenId + rotation) % count + count) % count]);
            if (clip == nullptr) continue;
            content = clip->contentSize();
        }
        else
        {
            video = m_media.video(layer.video);
            if (video == nullptr || !video->isPlaying() || video->isOver()) continue;  // over: static noise, not black
            content = glm::vec2(video->getWidth(), video->getHeight());
        }
        if (content.x <= 0 || content.y <= 0) continue;  // missing clip, or not loaded yet: nothing to show
        glm::vec2 drawn;
        if (layer.fit == LayerFit::Stretch)
        {
            drawn = glm::vec2(width, height) * layer.size;
        }
        else
        {
            bool cover = layer.fit == LayerFit::Cover;
            float fit = cover ? std::max(width / content.x, height / content.y) : std::min(width / content.x, height / content.y);
            fit *= layer.size;
            if (cover && layer.motion != LayerMotion::None && layer.motion != LayerMotion::Pulse) fit *= 1.15f;  // moves don't uncover the edges
            drawn = content * fit;
        }

        drawnAny = true;

        LayerTransform motion = layerMotion(layer.motion, layer.amount, beat, screenId);
        ofPushMatrix();
        ofTranslate(width * (0.5f + motion.offset.x), height * (0.5f + motion.offset.y));
        ofRotateDeg(motion.rotationDeg);
        ofScale(motion.scale);
        ofTranslate(-drawn.x / 2, -drawn.y / 2);

        // the shader the image is drawn through: the keying of a green screen, or an outline
        ofShader* through = layer.key ? m_shaderLibrary.key()
            : layer.outline != LayerOutline::None ? m_shaderLibrary.outline() : nullptr;
        if (through != nullptr)
        {
            through->begin();
            if (!layer.key)
            {
                through->setUniform1f("seed", floor(ofGetElapsedTimef() * 12.0f));  // new line shape every 2 frames
                through->setUniform1i("style", layer.outline == LayerOutline::Punk ? 1 : 2);
                through->setUniform1f("thickness", std::min(content.x, content.y) * 0.025f);
                through->setUniform1f("beat", beat);
            }
        }
        if (clip != nullptr) clip->draw(drawn.x, drawn.y, layer.fps);
        else video->draw(drawn.x, drawn.y);
        if (through != nullptr) through->end();
        ofPopMatrix();
    }
    ofEnableBlendMode(OF_BLENDMODE_ALPHA);

    // zapping, or no layer on this screen at this moment: static noise rather than a black screen
    if (zapping || !drawnAny) drawDefaultShader(fbo, screenId);

    // kept for the filters of the next frame (every frame: a filter starting finds a fresh image)
    copyFbo(fbo, m_previousFrames[screenId], &fbo);
}

// Draws the image of fbo (drawn by the layers before) again through the filter shader. Uniforms: tex0 (that
// image), previous (the image of this screen on the previous frame), both sampler2DRect in pixels (sample
// them at gl_FragCoord.xy), resolution, time, beat (song beats), partBeat (beats since the start of the
// part), bpm, screenId, amount, progress (0 to 1 from the start to the end of the layer)
void ofApp::drawFilter(const LayerInfo& layer, ofShader& shader, ofFbo& fbo, int screenId)
{
    copyFbo(fbo, m_filterInput, &fbo);
    ofFbo& previous = m_previousFrames[screenId];
    if (!previous.isAllocated()) copyFbo(fbo, previous, &fbo);

    float beatInPart = m_time.beatInPart();
    float end = layer.endBeat >= 0 ? layer.endBeat : m_time.partLength();
    float progress = end > layer.startBeat ? ofClamp((beatInPart - layer.startBeat) / (end - layer.startBeat), 0.0f, 1.0f) : 0.0f;

    ofEnableBlendMode(OF_BLENDMODE_DISABLED);  // the filter's output replaces the image
    shader.begin();
    shader.setUniformTexture("tex0", m_filterInput.getTexture(), 1);
    shader.setUniformTexture("previous", previous.getTexture(), 2);
    shader.setUniform2f("resolution", fbo.getWidth(), fbo.getHeight());
    shader.setUniform1f("time", m_time.songSeconds());
    shader.setUniform1f("beat", m_time.songBeat());
    shader.setUniform1f("partBeat", beatInPart);
    shader.setUniform1f("bpm", m_time.bpm());
    shader.setUniform1i("screenId", screenId);
    shader.setUniform1f("amount", layer.amount);
    shader.setUniform1f("progress", progress);
    ofDrawRectangle(0, 0, fbo.getWidth(), fbo.getHeight());
    shader.end();
    ofEnableBlendMode(OF_BLENDMODE_ALPHA);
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
void ofApp::renderOutput(){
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
    m_profiler.endGpu("transition");
}

//--------------------------------------------------------------
void ofApp::draw(){
    if (m_surfacesLock) return;  // avoid drawing objects during initialization
    ScopedCpuTimer drawTimer(m_profiler, "draw");

    ofSetColor(255);
    ofClear(0);
    renderOutput();
    ofSetColor(255);

    if (displayOnly)
    {
        m_shownOutput->draw(0, 0, ofGetWidth(), ofGetHeight());
        return;
    }

    ofShowCursor();
    m_profiler.beginGpu("control");
    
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
        
        // tlm and where the music is
        std::string tlm = !m_time.heard() ? "tlm: silent" : m_time.playing() ? "tlm: playing" : "tlm: stopped";
        ofDrawBitmapString(tlm, 100, 15);
        if (m_time.playing())
        {
            std::stringstream position;
            position << "part " << m_time.part() << "  beat " << ofToString(m_time.beatInPart(), 1);
            if (m_time.partLength() > 0) position << " / " << ofToString(m_time.partLength(), 0);
            position << "  " << ofToString(m_time.bpm(), 1) << " bpm";
            ofDrawBitmapString(position.str(), 240, 30);
        }
        
        // mapping setup name
        ofDrawBitmapString("mapping: " + m_mappingSetups[m_mappingSetupIdx], 240, 520);
        
        // fps
        std::stringstream strmFps;
        strmFps << round(ofGetFrameRate()) << " fps";
        ofDrawBitmapString(strmFps.str(), 240, 15);
        
        // the programme shown, and the media kept ready
        ofSetColor(255);
        ofDrawBitmapString(m_programme ? m_programme->name : "(no programme)", 600, 15);
        std::string media = ofToString(m_prepared.size()) + " programmes prepared, " + ofToString(m_media.size()) + " media"
            + (m_media.isLoading() ? " (loading...)" : "");
        ofDrawBitmapString(media, 600, 30);
        if (m_media.budgetIssues() > 0)
        {
            ofSetColor(255, 150, 0);
            ofDrawBitmapString(ofToString(m_media.budgetIssues()) + " media over budget (see console)", 600, 45);
            ofSetColor(255);
        }
        ofSetColor(128);
        if (isShowing())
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

    std::string settingsPath = bundle::settingsPath();  // in the stage bundle, else next to the binary
    if (settings.load(settingsPath)) {
        settings.pushTag("settings");

        if (settings.tagExists("songs_root_dir"))
        {
            m_songsRootDir = settings.getValue("songs_root_dir", "songs/");
            ofLogNotice() << "config: songs_root_dir = " << m_songsRootDir;
        }

        // tontonOSC: the UDP port tlm sends to (address of [followers.StageMapper] in its hardware profile)
        // and the slot followed
        m_oscPort = settings.getValue("osc_port", m_oscPort);
        m_slot = settings.getValue("osc_slot", m_slot);

        m_profiler.setEnabled(settings.getValue("profiling", 0) == 1);
        m_videoRefreshRate = settings.getValue("render_fps", 24);
        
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
        ofLogError() << settingsPath << " not found, using default hw config";
    }
}

//--------------------------------------------------------------
void ofApp::prewarmVideoDecoding()
{
    // the first video opened after launch pays the GStreamer / decoder initialization (~700 ms):
    // pay it at startup instead, with the first video found in the songs, loaded then closed in the background
    ofDirectory songs(m_songsRootDir);
    songs.listDir();
    songs.sort();
    for (size_t i = 0; i < songs.size(); i++)
    {
        string songDir = songs.getPath(i) + "/";
        string videoPath = songDir + "clip/clip.mp4";
        if (!ofFile(videoPath).exists())
        {
            ofDirectory clipsDir(songDir + "clips/");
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

//--------------------------------------------------------------
void ofApp::receiveOsc()
{
    // tontonOSC (doc/tonton-osc.md in tontonLiveMachine): messages repeated every 2 s, idempotent
    ofxOscMessage message;
    while (m_osc.getNextMessage(message))
    {
        const std::string& address = message.getAddress();
        size_t count = message.getNumArgs();
        auto type = [&](size_t i) { return i < count ? message.getArgType(i) : OFXOSC_TYPE_NONE; };
        auto text = [&](size_t i) { return type(i) == OFXOSC_TYPE_STRING ? message.getArgAsString(i) : std::string(); };
        auto number = [&](size_t i) -> double {
            if (type(i) == OFXOSC_TYPE_INT32) return message.getArgAsInt32(i);
            if (type(i) == OFXOSC_TYPE_FLOAT) return message.getArgAsFloat(i);
            return 0.0;
        };
        bool ourSlot = ofToLower(text(0)) == ofToLower(m_slot);

        if (address == "/tonton/set" && ourSlot && count == 2)
        {
            // applied when it differs from the last value received: the repeats don't undo a change made here,
            // unless its programmes.xml was edited meanwhile (the edit shows within the 2 s of the next repeat)
            std::string value = text(1);
            if (value == m_lastSet)
            {
                auto programme = m_programmes.find(value);
                if (!programme || (m_programme && programme->version == m_programme->version)) continue;
            }
            m_lastSet = value;
            setProgramme(value);
        }
        else if (address == "/tonton/prepare" && ourSlot)
        {
            std::vector<std::string> names;
            for (size_t i = 1; i < count; i++) names.push_back(text(i));
            std::sort(names.begin(), names.end());  // the order has no meaning
            if (names != m_prepared) prepare(names);
        }
        else if (address == "/tonton/time" && count >= 5)
        {
            // the start of the part in the song came later: 0 from an older tlm
            m_time.receive(number(0) != 0, number(1), (int)number(2), number(3), number(4), count >= 6 ? number(5) : 0.0f, now());
        }
    }
}

//--------------------------------------------------------------
void ofApp::setProgramme(const std::string& name)
{
    std::optional<Programme> programme = m_programmes.find(name);
    if (!programme) return;  // unknown (logged once): the current one stays
    bool newSong = programme->song != m_programmeSong;
    m_programme = programme;
    m_programmeSong = programme->song;
    ofLogNotice("tontonOSC") << "programme " << name;
    keepMedia();  // not prepared: loaded now, it shows what is ready meanwhile

    // a mapping change (TV wall <-> fullscreen) is marked by the glitch transition, played whole
    if (!m_programme->mapping.empty())
    {
        auto setup = std::find(m_mappingSetups.begin(), m_mappingSetups.end(), m_programme->mapping);
        if (setup == m_mappingSetups.end())
        {
            ofLogWarning("programmes") << name << ": unknown mapping " << m_programme->mapping;
        }
        else if (setup - m_mappingSetups.begin() != m_mappingSetupIdx)
        {
            m_mappingSetupIdx = setup - m_mappingSetups.begin();
            m_reloadMappingNodesFromFile = true;
            m_transition.start(m_fboMapping);
        }
    }
    m_extendSource = m_programme->extend;
    if (newSong)
    {
        // the screens are sized per song (an extended programme sizes them for the whole song): now, or
        // with the new mapping (next frame), then again once its video is loaded
        if (!m_reloadMappingNodesFromFile) reallocateFbos();
        bool video = std::any_of(m_programme->layers.begin(), m_programme->layers.end(),
                                 [](const LayerInfo& layer) { return layer.type == LayerType::MainClip; });
        m_fbosWaitVideo = video && shownVideo() == nullptr;
    }
    if (isShowing()) startProgramme();
}

//--------------------------------------------------------------
void ofApp::prepare(const std::vector<std::string>& names)
{
    m_prepared = names;
    // the list covers the current song: a programme left out belongs to a song that is over. A song
    // without programmes (no set) shows the static noise, not the last programme of the previous song
    if (m_programme && !std::count(names.begin(), names.end(), m_programme->name))
    {
        ofLogNotice("tontonOSC") << "programme " << m_programme->name << " no longer prepared: none shown";
        m_programme.reset();
        m_programmeSong.clear();
        m_lastSet.clear();  // the same value set again shows it again
        m_media.pauseExcept({}, {});
    }
    keepMedia();
    ofLogNotice("tontonOSC") << m_prepared.size() << " programmes prepared, " << m_media.size() << " media kept";
}

//--------------------------------------------------------------
void ofApp::keepMedia()
{
    // what the prepared programmes and the one shown use: loaded once each, the rest released
    std::set<std::string> clips, videos, shaders;
    auto add = [&](const Programme& programme) {
        programme.media(clips, videos);
        programme.shaders(shaders);
    };
    for (auto& name : m_prepared)
    {
        if (auto programme = m_programmes.find(name)) add(*programme);
    }
    if (m_programme) add(*m_programme);
    m_media.keep(clips, videos);
    m_shadersToCompile.insert(shaders.begin(), shaders.end());  // already compiled: nothing to do
}

//--------------------------------------------------------------
void ofApp::startProgramme()
{
    // a part starts: the clips from their start, the videos at their position (followVideos)
    std::set<std::string> clips, videos;
    m_programme->media(clips, videos);
    for (auto& path : clips)
    {
        if (Clip* clip = m_media.clip(path)) clip->play();
    }
    m_media.pauseExcept(clips, videos);
}

//--------------------------------------------------------------
void ofApp::followVideos()
{
    std::set<std::string> clips;
    for (auto& layer : m_programme->layers)
    {
        if (layer.type == LayerType::Clips) clips.insert(layer.clips.begin(), layer.clips.end());
        if (layer.type != LayerType::MainClip) continue;
        VideoClipSource* video = m_media.video(layer.video);
        if (video == nullptr) continue;
        // where the part starts in the video: from, or the song's time. A loop or a jump plays the right segment again
        float seconds = layer.fromSeconds + (layer.followSong ? m_time.partStartInSong() : 0.0f) + m_time.secondsInPart();
        if (!video->isPlaying()) video->playVideo(seconds);
        else video->update(seconds * 1000.0f);
    }
    for (auto& path : clips)
    {
        if (Clip* clip = m_media.clip(path)) clip->update();
    }
}

//--------------------------------------------------------------
void ofApp::loadMedia()
{
    // at least one unit of work per frame, then as many as fit in the frame budget
    const double periodMs = 1000.0 / m_framePacer.getFps();
    const double budgetMs = periodMs * (isShowing() ? kLoadBudgetRatioShowing : kLoadBudgetRatio);
    const uint64_t startUs = ofGetElapsedTimeMicros();
    bool first = true;
    while (true)
    {
        double elapsedMs = (ofGetElapsedTimeMicros() - startUs) / 1000.0;
        if (!first && (elapsedMs >= budgetMs || elapsedMs + m_lastLoadUnitMs > periodMs * kLoadOverrunRatio)) return;

        uint64_t unitStartUs = ofGetElapsedTimeMicros();
        bool worked = true;
        if (!m_shadersToCompile.empty())
        {
            // one shader per unit (a compile takes 10-30 ms), then cached by the library
            std::string name = *m_shadersToCompile.begin();
            m_shadersToCompile.erase(m_shadersToCompile.begin());
            if (name == "outline") m_shaderLibrary.outline();
            else if (name == "key") m_shaderLibrary.key();
            else m_shaderLibrary.get(name);
        }
        else
        {
            worked = m_media.loadNext();
        }
        if (!worked) return;
        first = false;
        m_lastLoadUnitMs = (ofGetElapsedTimeMicros() - unitStartUs) / 1000.0;
        if (m_lastLoadUnitMs > periodMs) ofLogNotice("media") << "a load step took " << m_lastLoadUnitMs << " ms (frame dropped)";
    }
}

//--------------------------------------------------------------
bool ofApp::isShowing() const
{
    return m_programme.has_value() && m_time.playing();
}

//--------------------------------------------------------------
VideoClipSource* ofApp::shownVideo()
{
    if (!m_programme) return nullptr;
    for (auto& layer : m_programme->layers)
    {
        if (layer.type == LayerType::MainClip) return m_media.video(layer.video);
    }
    return nullptr;
}

//--------------------------------------------------------------
void ofApp::exit(){
    // let background video closes finish before GStreamer and the GL context go away
    VideoPlayerCloser::get().waitAll();
}

//--------------------------------------------------------------
void ofApp::keyPressed(int key){
    if (displayOnly)
    {
        // the display window controls nothing: fullscreen and quit only
        if (key == 'f') ofToggleFullscreen();
        if (key == 'Q') OF_EXIT_APP(0);
        return;
    }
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
    if (displayOnly) return;  // no mapping setup on the display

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
    if (displayOnly) return;  // no mapping setup on the display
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
    if (displayOnly) return;  // no mapping setup on the display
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

// Sizes every source FBO from the mapping, the song shown and the resolution caps; never during a song
// (called at startup, on mapping changes and when a song starts, then once its video is loaded).
// Unchanged sizes are kept.
void ofApp::reallocateFbos()
{
    // the big image (extended mode, fullscreen): area covered by the surfaces, capped, never above the clip size
    ofRectangle covered = m_quadSurfaces.empty() ? ofRectangle(0, 0, 1, 1) : quadFootprint(m_quadSurfaces[0].getVertices());
    for (auto& surface : m_quadSurfaces) covered.growToInclude(quadFootprint(surface.getVertices()));
    float bigWidth = std::min(covered.width, kBigScreenMaxWidth);
    float bigHeight = std::min(covered.height, kBigScreenMaxHeight);
    if (VideoClipSource* video = shownVideo())
    {
        bigWidth = std::min(bigWidth, (float)video->getWidth());
        bigHeight = std::min(bigHeight, (float)video->getHeight());
    }
    allocatePingPong(m_extendedFboSource, bigWidth, bigHeight);

    // a song with an extended programme gets TV screens sharp enough for it: the mode changes during the song,
    // the FBO sizes don't. The GUI toggle only counts without a programme (it keeps the last one's state)
    bool extendedSong = m_programme ? m_programmes.songExtends(m_programmeSong) : (bool)m_extendSource;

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

