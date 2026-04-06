//
//  cameraSource.cpp
//  tontonStageMapper
//
//  Created by Emmanuel Simon on 31/03/2026.
//


#include "cameraSource.h"

#include "ofVideoGrabber.h"

void CameraSource::setup() {
    // List devices in a scoped block so the temporary grabber is destroyed
    // before we open the real cameras — on macOS/AVFoundation, an alive
    // grabber can hold an exclusive session and block other grabbers.
    std::vector<ofVideoDevice> devices;
    {
        ofVideoGrabber grabber;
        devices = grabber.listDevices();

        m_miniNotesInputs = std::vector<float>(3, 0.0f);
    }
    
    m_grabbers.reserve(devices.size());
    for (int deviceIdx = 0; deviceIdx < (int)devices.size(); deviceIdx++)
    {
        auto& device = devices[deviceIdx];
        ofLog() << "[" << deviceIdx << "] " << device.deviceName << " is_available=" << device.bAvailable;
        if (!device.bAvailable)
        {
            continue;
        }
        if (device.deviceName.find("FaceTime") != std::string::npos) // filter out built-in cameras on macOS
        {
            continue;
        }

        // Use shared_ptr to keep the grabber stable in memory (no move/copy of AVFoundation session).
        // Use the enumeration index as device ID so identical camera models get unique IDs.
        auto cameraGrabber = std::make_shared<ofVideoGrabber>();
        cameraGrabber->setDeviceID(devices[deviceIdx].id);
        cameraGrabber->setDesiredFrameRate(15);
        cameraGrabber->setUseTexture(true);
        // Use 640x480 — a universally supported resolution. 640x360 is non-standard and
        // causes AVFoundation to deliver frames at the nearest native size, triggering
        // "incoming image dimensions don't match" errors every frame.
        bool ok = cameraGrabber->initGrabber(640, 480);
        if (!ok)
        {
            ofLogError() << "CameraSource: failed to open camera at index " << deviceIdx << " (" << device.deviceName << ")";
            continue;
        }
        ofLog() << "CameraSource: opened camera at index " << deviceIdx
                << " actual size=" << cameraGrabber->getWidth() << "x" << cameraGrabber->getHeight();

        ofFbo fbo;
        fbo.allocate(cameraGrabber->getWidth(), cameraGrabber->getHeight(), GL_RGBA);
        m_fbos.push_back(std::move(fbo));
        m_grabbers.push_back(cameraGrabber);

        ofSleepMillis(300); // give some time for the camera to initialize before opening the next one,
        // to avoid overwhelming the system and causing errors.
        // seem to help initializing multiple Logitech cameras on macOS
    }
    
    // Load scratch shader
    ofShader scratchShader;
    bool success = scratchShader.load("shaders/default_150.vert", "video_shaders/scratches.frag");
    if (!success) {
        ofLogError() << "Failed to load scratch shader";
    }
    else {
        ofLog() << "Scratch shader loaded successfully";
        m_shadersVideoEffects.push_back(std::move(scratchShader));
    }
}

void CameraSource::receiveMidiNote() {
    // This function can be called from a MIDI callback, so it should be thread-safe.
    // For simplicity, we'll just log the received note here. You can expand this to trigger effects or other actions.
    ofLog() << "CameraSource received a MIDI note!";

    // find oldest note input
    auto minIt = std::min_element(m_miniNotesInputs.begin(), m_miniNotesInputs.end());
    if (minIt != m_miniNotesInputs.end())
    {        
        // store current time as the note input value
        *minIt = ofGetElapsedTimef();
    }
}

void CameraSource::update() {
    for (auto& grabber: m_grabbers)
    {
        grabber->update();
    }
}


// No need to take care of fbo.begin() and fbo.end() here.
// All within draw() is being rendered into fbo;
void CameraSource::draw(int targetWidth, int targetHeight, int screenId, float exposure) {

    uint32_t id = screenId % m_grabbers.size();

    // compute intensity parameters based on mini notes inputs
    float miniNotesEffect = 0.0f;
    for (auto& input : m_miniNotesInputs)
    {
        float timeSinceNote = ofGetElapsedTimef() - input;
        if (timeSinceNote < 1.0f) // effect lasts for 1.0 seconds after the note
        {
            miniNotesEffect += 1.0f - timeSinceNote; // linear decay
        }
    }
    miniNotesEffect = ofClamp(0.33f * miniNotesEffect, 0.0f, 1.0f);
    
    // Apply shader with scratch effect
    if (!m_shadersVideoEffects.empty())
    {
        ofShader& scratchShader = m_shadersVideoEffects[0];
        scratchShader.begin();
        scratchShader.setUniform1f("time", ofGetElapsedTimef());
        scratchShader.setUniform2f("resolution", targetWidth, targetHeight);
        scratchShader.setUniform1f("bpm", 60.0f);
        scratchShader.setUniform1i("screenId", screenId);
        scratchShader.setUniform1f("exposure", exposure);
        scratchShader.setUniform1f("intensity1", miniNotesEffect);
        scratchShader.setUniformTexture("tex0", m_grabbers[id]->getTexture(), 1);
        scratchShader.setUniformTexture("prevTex", m_fbos[id].getTexture(), 2);
        
        ofSetColor(255, 255 * alpha);
        m_grabbers[id]->draw(0, 0, targetWidth, targetHeight);
        
        scratchShader.end();
    }
    else
    {
        ofSetColor(255, 255 * alpha);
        m_grabbers[id]->draw(0, 0, targetWidth, targetHeight);
    }

    // draw previous texture
    m_fbos[id].begin();
    ofClear(0, 0, 0, 255);
    m_grabbers[id]->draw(0, 0, m_fbos[id].getWidth(), m_fbos[id].getHeight());
    m_fbos[id].end();
}
