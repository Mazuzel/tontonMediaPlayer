#pragma once

#include "ofMain.h"
#include "pingpong.h"

// Song change transition, applied as a last pass on the whole output image: "datamosh" glitch where
// blocks of the previous song's last image persist and smear over the new content, with tearing,
// color split and noise. Starts with the song load and always plays its full duration, independently
// of the load and of the playback (a hot start may lose a few frames under it).
class GlitchTransition
{
public:
    void setup(int width, int height);

    // freezes the last output image as the mosh source; ignored while a transition is running
    void start(ofFbo& lastOutput);
    bool isActive() const { return m_active; }

    // returns the image to show: the glitched output while active, the output itself otherwise
    ofFbo& apply(ofFbo& output);

private:
    ofShader m_shader;
    bool m_shaderLoaded = false;
    PingPong<ofFbo> m_buffers;  // feedback: each frame smears the previous glitched image
    bool m_active = false;
    float m_startTime = 0.0f;
    int m_frame = 0;
};
