#pragma once

#include "ofMain.h"

class Clip {
public:
    virtual ~Clip() = default;

    // setup() must return quickly: heavy work is done by loadNext() and/or asynchronously
    virtual void setup(string path);
    // performs one small loading step; returns false when there was nothing left to do
    virtual bool loadNext();
    // true once the clip can be played and safely released
    virtual bool isLoaded() const;

    virtual void play();
    virtual void pause();
    virtual void update();
    virtual void draw(int width, int height, uint32_t fps);
    virtual void release();
    // what puts this clip over the render budget (see mediaBudget.h); empty when within
    virtual std::string budgetIssue() const;
    // size of the images, (0, 0) when unknown
    virtual glm::vec2 contentSize() const;
};
