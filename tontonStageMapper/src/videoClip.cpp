#include "videoClip.h"
#include "VideoPlayerCloser.h"
#include "mediaBudget.h"
#include "VideoAudio.h"

void VideoClip::setup(string path)
{
    // asynchronous: GStreamer prerolls in its own threads, see isLoaded()
    m_player.loadAsync(path);
    disableAudio(m_player);
    m_player.setLoopState(OF_LOOP_NONE);
}

bool VideoClip::isLoaded() const
{
    // with async loading, OF reports isLoaded() as soon as any pipeline element is paused:
    // the size is only known once the first frame is actually prerolled
    return m_player.isLoaded() && m_player.getWidth() > 0;
}

void VideoClip::play()
{
    m_player.setPosition(0);
    m_player.play();
}

void VideoClip::pause()
{
    m_player.setPaused(true);
}

void VideoClip::update()
{
    m_player.update();
}

void VideoClip::draw(int width, int height, uint32_t fps)
{
    m_player.draw(0, 0, width, height);
}

std::string VideoClip::budgetIssue() const
{
    return MediaBudget::videoIssue(m_player, MediaBudget::kTvScreenMaxSize, MediaBudget::kTvScreenMaxSize);
}

void VideoClip::release()
{
    VideoPlayerCloser::get().close(m_player);
}
