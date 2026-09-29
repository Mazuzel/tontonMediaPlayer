#pragma once

#include "ofMain.h"
#include "clip.h"

#include <memory>

// class to load and play multiple small video loops
class VideoMultiClipSource {
public:
    void setup();
    void update();
    void draw(unsigned int videoIndex, int targetWidth, int targetHeight, uint32_t fps);
    void closeVideos();
    // creates the clips and starts their loading; finish it with loadNext() / isLoaded()
    void loadVideos(std::string videoDirectory, std::vector<std::string> videoFiles);
    // performs one small loading step; returns false when there was nothing left to do
    bool loadNext();
    bool isLoaded() const;
    void playVideos();
    // "name: issue" for each clip over the render budget
    std::vector<std::string> budgetIssues() const;
    glm::vec2 clipSize(unsigned int videoIndex) const;

private:
    std::vector<std::string> m_videoNames;
    std::vector<std::unique_ptr<Clip>> m_clips;
    bool m_isPlaying = false;
};
