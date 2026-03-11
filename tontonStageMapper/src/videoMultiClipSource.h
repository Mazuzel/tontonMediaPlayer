#pragma once

#include "ofMain.h"

#include "clip.h"

// class to load and play multiple small video loops
class VideoMultiClipSource {
public:
    void setup();
    void update();
    void draw(unsigned int videoIndex, int targetWidth, int targetHeight, uint32_t fps);

    void closeVideos();
    void loadVideos(std::string videoDirectory, std::vector<std::string> videoFiles);
    void playVideos();

private:
    std::vector<std::string> m_videoNames;
    std::vector<Clip*> m_clips;
    bool m_isPlaying;
};
