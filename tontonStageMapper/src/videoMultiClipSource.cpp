#include "videoMultiClipSource.h"

#include "ofUtils.h"

#include "imageSequence.h"
#include "videoClip.h"

void VideoMultiClipSource::setup() {
    m_isPlaying = false;
}

void VideoMultiClipSource::closeVideos() {
    for (auto& clip : m_clips)
    {
        clip->release();
    }
    m_clips.clear();
    m_videoNames.clear();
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
        std::unique_ptr<Clip> newClip;
        if (!ofFile(fullPath).exists())  // a file or a directory (ofDirectory::exists() is only true for directories)
        {
            // an empty clip keeps the indices of the others; a video that doesn't exist would be
            // waited for until the load timeout
            ofLogWarning() << "clip not found: " << fullPath;
            newClip = std::make_unique<Clip>();
        }
        else if (dirTest.isDirectory())
        {
            newClip = std::make_unique<ImageSequence>();
        }
        else
        {
            newClip = std::make_unique<VideoClip>();
        }
        
        newClip->setup(fullPath);
        m_clips.push_back(std::move(newClip));
        m_videoNames.push_back(videoFiles[i]);
    }
}

bool VideoMultiClipSource::loadNext() {
    for (auto& clip : m_clips)
    {
        if (clip->loadNext()) return true;
    }
    return false;
}

bool VideoMultiClipSource::isLoaded() const {
    for (auto& clip : m_clips)
    {
        if (!clip->isLoaded()) return false;
    }
    return true;
}

std::vector<std::string> VideoMultiClipSource::budgetIssues() const {
    std::vector<std::string> issues;
    for (size_t i = 0; i < m_clips.size(); i++)
    {
        std::string issue = m_clips[i]->budgetIssue();
        if (!issue.empty()) issues.push_back(m_videoNames[i] + ": " + issue);
    }
    return issues;
}

glm::vec2 VideoMultiClipSource::clipSize(unsigned int videoIndex) const {
    return videoIndex < m_clips.size() ? m_clips[videoIndex]->contentSize() : glm::vec2(0, 0);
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

    if (m_isPlaying && videoIndex < m_clips.size())
    {
        m_clips[videoIndex]->draw(targetWidth, targetHeight, fps);
    }
}

