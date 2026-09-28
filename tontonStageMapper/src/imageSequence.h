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

private:
    std::vector<std::string> m_paths;
    std::vector<ofImage> m_images;
};
