#pragma once

#include "ofMain.h"

class TickCounter {

public:
// TODO use song structure to measure time accurately in case of jump on the song structure
    TickCounter();
    ~TickCounter();

    void restart();
    void addTick();
    unsigned int getTickCount();
    void forceTickValue(unsigned int ticks);
        

private:
    unsigned int m_ticks = 0;
};
