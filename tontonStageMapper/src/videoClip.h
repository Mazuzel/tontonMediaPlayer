#pragma once

#include "ofMain.h"
#include "clip.h"

class VideoClip: public Clip {
public:
    void setup(string path);
    bool isLoaded() const;
    void play();
    void update();
    void draw(int width, int height, uint32_t fps);
    void release();
    std::string budgetIssue() const;

private:
    ofVideoPlayer m_player;
};
