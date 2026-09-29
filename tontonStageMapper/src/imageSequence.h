#pragma once

#include "ofMain.h"
#include "clip.h"

class ImageSequence: public Clip {
public:
    void setup(string path);
    bool loadNext();
    bool isLoaded() const;
    void draw(int width, int height, uint32_t fps);
    void release();
    std::string budgetIssue() const;
    glm::vec2 contentSize() const { return {m_width, m_height}; }

private:
    // checked on the first image of the sequence
    int m_width = 0;
    int m_height = 0;
    int m_channels = 0;
    bool m_alphaUsed = false;
    bool m_isPng = false;

    std::vector<std::string> m_paths;
    std::vector<ofImage> m_images;
};
