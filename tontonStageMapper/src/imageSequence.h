#pragma once

#include "ofMain.h"

#include "clip.h"

class ImageSequence: public Clip {
public:
    void setup(string path);
    void draw(int width, int height);

private:
    std::vector<ofImage> m_images;
};
