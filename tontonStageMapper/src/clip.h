#pragma once

#include "ofMain.h"

class Clip {
public:
    virtual void setup(string path);
    virtual void play();
    virtual void update();
    virtual void draw(int width, int height, uint32_t fps);
    virtual void release();
};
