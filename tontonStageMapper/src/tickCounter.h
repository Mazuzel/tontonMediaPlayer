#pragma once

#include "ofMain.h"

class TickCounter {

public:
// TODO use song structure to measure time accurately in case of jump on the song structure
    TickCounter();
    ~TickCounter();

    void restart();
    float getElapsedTime();
    void addTick();
    unsigned int getTickCount();
    void forceTickValue(unsigned int ticks);
        

private:
    float m_startTime = 0.0f;
    unsigned int m_ticks = 0;
};
