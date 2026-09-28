#include "videoClip.h"

void VideoClip::setup(string path)
{
    // asynchronous: GStreamer prerolls in its own threads, see isLoaded()
    m_player.loadAsync(path);
    m_player.setLoopState(OF_LOOP_NONE);
    m_player.setVolume(0);
}

bool VideoClip::isLoaded() const
{
    return m_player.isLoaded();
}

void VideoClip::play()
{
    m_player.setPosition(0);
    m_player.play();
}

void VideoClip::update()
{
    m_player.update();
}

void VideoClip::draw(int width, int height, uint32_t fps)
{
    m_player.draw(0, 0, width, height);
}

void VideoClip::release()
{
    m_player.close();
}
