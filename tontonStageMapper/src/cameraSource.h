//
//  cameraSource.h
//  tontonStageMapper
//
//  Created by Emmanuel Simon on 31/03/2026.
//

#pragma once

#include "ofMain.h"

#include <vector>
#include "ofVideoGrabber.h"

class CameraSource {
public:
    void setup();
    void update();
    void draw(int targetWidth, int targetHeight, int screenId, float exposure);
    unsigned int getNumCameras() const { return m_grabbers.size(); }

    float alpha = 0.95f;
    bool randomize_screens = true;
    float randomize_speed = 2.0;
private:
    std::vector<ofVideoGrabber> m_grabbers;
    std::vector<ofFbo> m_fbos;

    std::vector<ofShader> m_shadersVideoEffects;
};

