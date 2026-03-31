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
        ofVideoGrabber cameraGrabber;
        cameraGrabber.setDeviceID(device.id);
        cameraGrabber.initGrabber(600, 400);
        ofFbo fbo;
        fbo.allocate(cameraGrabber.getWidth(), cameraGrabber.getHeight(), GL_RGBA);
        m_fbos.push_back(std::move(fbo));
        m_grabbers.push_back(std::move(cameraGrabber));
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
void CameraSource::draw(int targetWidth, int targetHeight, int screenId) {

    uint32_t id = screenId % m_grabbers.size();
    
    m_fbos[id].begin();
    ofClear(0);
    ofSetColor(255, 255 * alpha);
    m_grabbers[id].draw(0, 0, targetWidth, targetHeight);
    m_fbos[id].end();
}
