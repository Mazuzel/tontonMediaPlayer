#include "videoMultiClipSource.h"

#include "ofUtils.h"

#include "imageSequence.h"
#include "videoClip.h"

void VideoMultiClipSource::setup() {
    m_isPlaying = false;
}

void VideoMultiClipSource::closeVideos() {
    for (unsigned int i = 0; i < m_clips.size(); i++)
    {
        m_clips[i]->release();
    }
    m_clips.clear();
    m_isPlaying = false;
}

void VideoMultiClipSource::update() {
    for (unsigned int i = 0; i < m_clips.size(); i++)
    {
        m_clips[i]->update();
    }
}

void VideoMultiClipSource::loadVideos(std::string videoDirectory, std::vector<std::string> videoFiles) {
    for (unsigned int i = 0; i < videoFiles.size(); i++)
    {
        string fullPath = videoDirectory + videoFiles[i];
        
        ofDirectory dirTest(fullPath);
        Clip* newClip;
        if (dirTest.isDirectory())
        {
            newClip = new ImageSequence();
        }
        else
        {
            newClip = new VideoClip();
        }
        
        newClip->setup(fullPath);
        m_clips.push_back(newClip);
        m_videoNames.push_back(videoFiles[i]);
    }
}

void VideoMultiClipSource::playVideos() {
    for (unsigned int i = 0; i < m_clips.size(); i++)
    {
        m_clips[i]->play();
    }
    m_isPlaying = true;
}

// No need to take care of fbo.begin() and fbo.end() here.
// All within draw() is being rendered into fbo;
void VideoMultiClipSource::draw(unsigned int videoIndex, int targetWidth, int targetHeight, uint32_t fps) {
    // Fill FBO with our rects
    ofSetColor(255);

    if (m_isPlaying)
    {
        m_clips[videoIndex]->draw(targetWidth, targetHeight, fps);
    }
}

