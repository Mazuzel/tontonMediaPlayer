#include "videoMultiClipSource.h"

void VideoMultiClipSource::setup() {
    m_isPlaying = false;
}

void VideoMultiClipSource::closeVideos() {
    for (unsigned int i = 0; i < m_videoPlayers.size(); i++)
    {
        m_videoPlayers[i].close();
    }
    m_isPlaying = false;
}

void VideoMultiClipSource::update() {
    for (unsigned int i = 0; i < m_videoPlayers.size(); i++)
    {
        m_videoPlayers[i].update();
    }
}

void VideoMultiClipSource::loadVideos(std::string videoDirectory, std::vector<std::string> videoFiles) {
    for (unsigned int i = 0; i < videoFiles.size(); i++)
    {
        m_videoPlayers.emplace_back(ofVideoPlayer());
        m_videoPlayers[i].setSpeed(1.0);
        string videoFullPath = videoDirectory + videoFiles[i];
        m_videoPlayers[i].load(videoFullPath);
        m_videoPlayers[i].setVolume(0);
        m_videoPlayers[i].setLoopState(OF_LOOP_NORMAL);
        m_videoNames.push_back(videoFiles[i]);
    }
}

void VideoMultiClipSource::playVideos() {
    for (unsigned int i = 0; i < m_videoPlayers.size(); i++)
    {
        m_videoPlayers[i].play();
        float posPct = i / float(m_videoPlayers.size());
        m_videoPlayers[i].setPosition(posPct);  // different startup times
    }
    m_isPlaying = true;
}

// No need to take care of fbo.begin() and fbo.end() here.
// All within draw() is being rendered into fbo;
void VideoMultiClipSource::draw(unsigned int videoIndex, int targetWidth, int targetHeight) {
    // Fill FBO with our rects
    ofSetColor(255);

    if (m_isPlaying)
    {
        m_videoPlayers[videoIndex].draw(0, 0, targetWidth, targetHeight);
    }
}

