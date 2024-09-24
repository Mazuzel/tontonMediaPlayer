#pragma once

#include "ofMain.h"

#include "clip.h"

class VideoClip: public Clip {
public:
    void setup(string path);
    void play();
    void update();
    void draw(int width, int height);
    void release();

private:
    ofVideoPlayer m_player;
};
