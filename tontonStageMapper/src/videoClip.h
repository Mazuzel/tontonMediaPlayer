#pragma once

#include "ofMain.h"
#include "clip.h"

class VideoClip: public Clip {
public:
    void setup(string path);
    bool isLoaded() const;
    void play();
    void pause();
    void update();
    void draw(int width, int height, uint32_t fps);
    void release();
    std::string budgetIssue() const;
    glm::vec2 contentSize() const { return {m_player.getWidth(), m_player.getHeight()}; }

private:
    ofVideoPlayer m_player;
};
