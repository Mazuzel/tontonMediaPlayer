//
//  cameraSource.cpp
//  tontonStageMapper
//
//  Created by Emmanuel Simon on 31/03/2026.
//


#include "cameraSource.h"

#include "ofVideoGrabber.h"

void CameraSource::setup() {
    ofVideoGrabber grabber;
    auto devices = grabber.listDevices();
    
    m_grabbers.reserve(devices.size());
    for (auto device : devices)
    {
        ofLog() << device.deviceName << " is_available=" << device.bAvailable;
        if (!device.bAvailable)
        {
            continue;
        }
        if (device.deviceName.find("FaceTime") != std::string::npos) // filter out built-in cameras on macOS
        {
            continue;
        }

        ofVideoGrabber cameraGrabber;
        cameraGrabber.setDeviceID(device.id);
        cameraGrabber.initGrabber(640, 360);
        ofFbo fbo;
        fbo.allocate(cameraGrabber.getWidth(), cameraGrabber.getHeight(), GL_RGBA);
        m_fbos.push_back(std::move(fbo));
        m_grabbers.push_back(std::move(cameraGrabber));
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

void CameraSource::update() {
    for (auto& grabber: m_grabbers)
    {
        grabber.update();
    }
}


// No need to take care of fbo.begin() and fbo.end() here.
// All within draw() is being rendered into fbo;
void CameraSource::draw(int targetWidth, int targetHeight, int screenId, float exposure) {

    uint32_t id = screenId % m_grabbers.size();
    
    //m_fbos[id].begin();
    //ofClear(0);
    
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
        scratchShader.setUniformTexture("tex0", m_grabbers[id].getTexture(), 1);
        
        ofSetColor(255, 255 * alpha);
        m_grabbers[id].draw(0, 0, targetWidth, targetHeight);
        
        scratchShader.end();
    }
    else
    {
        ofSetColor(255, 255 * alpha);
        m_grabbers[id].draw(0, 0, targetWidth, targetHeight);
    }
    
    //m_fbos[id].end();
}
