#include "tickCounter.h"

TickCounter::TickCounter()
{
}

TickCounter::~TickCounter()
{
    
}

void TickCounter::restart()
{
    m_ticks = 0;
}

void TickCounter::addTick()
{
    m_ticks += 1;
}

unsigned int TickCounter::getTickCount()
{
    return m_ticks;
}

void TickCounter::forceTickValue(unsigned int ticks)
{
    m_ticks = ticks;
}
