#pragma once

#include "ofMain.h"

// class to load and play multiple small video loops
class VideoMultiClipSource {
public:
    void setup();
    void update();
    void draw(unsigned int videoIndex, int targetWidth, int targetHeight);

    void closeVideos();
    void loadVideos(std::string videoDirectory, std::vector<std::string> videoFiles);
    void playVideos();
    void setSpeedChangeDelay(float speedChangeDelay);

private:
    std::vector<std::string> m_videoNames;
    std::vector<ofVideoPlayer> m_videoPlayers;
    bool m_isPlaying;
};
