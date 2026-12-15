#include "videoClipSource.h"
#include "VideoPlayerCloser.h"
#include "mediaBudget.h"
#include "VideoAudio.h"

#ifdef TARGET_OSX
#include "ofAVFoundationPlayer.h"
#include <objc/message.h>
#include <CoreMedia/CMTime.h>
#endif

namespace
{
#ifdef TARGET_OSX
	// OF's setPosition() seeks with an infinite tolerance on macOS: AVFoundation lands on the nearest
	// keyframe (up to a GOP away), the sync check then sees a big offset and seeks back there forever
	bool seekAccurate(ofVideoPlayer& player, double seconds)
	{
		auto avPlayer = std::dynamic_pointer_cast<ofAVFoundationPlayer>(player.getPlayer());
		if (!avPlayer) return false;
		void* objcPlayer = avPlayer->getAVFoundationVideoPlayer();
		if (objcPlayer == nullptr) return false;
		using SeekFn = void (*)(void*, SEL, CMTime, CMTime);
		reinterpret_cast<SeekFn>(objc_msgSend)(objcPlayer, sel_registerName("seekToTime:withTolerance:"),
			CMTimeMakeWithSeconds(seconds, 1000000000), kCMTimeZero);
		return true;
	}
#endif

	// between two frames, the wanted position moves by a frame period: more is a jump (new part, loop)
	const float kJumpMs = 500.0f;
	// after a start or a seek, GStreamer needs time to reach PLAYING: querying the position earlier
	// reads garbage
	const float kSeekSettleMs = 1000.0f;
	// right after a seek, the remaining offset is corrected down to this (the seek lead is learned)
	const float kFineToleranceMs = 25.0f;
	const int kMaxFineSeeks = 3;
	// during playback, only a real drift triggers a seek (a seek is a small visible jump)
	const float kDriftToleranceMs = 60.0f;
	const float kSyncCheckIntervalMs = 3000.0f;
	const float kMaxSeekLeadMs = 250.0f;
}

void VideoClipSource::setup() {
	m_videoPlayer.setVolume(0);

	m_videoWidth = 800;
	m_videoHeight = 600;

	m_isPlaying = false;
}

void VideoClipSource::closeVideo() {
	VideoPlayerCloser::get().close(m_videoPlayer);
	m_isPlaying = false;
}

void VideoClipSource::update(float currentSongTimeMs) {

	float duration = m_videoPlayer.getDuration();
	bool jump = fabs(currentSongTimeMs - m_lastTimeMs) > kJumpMs;
	m_lastTimeMs = currentSongTimeMs;
	if (jump && duration > 0.0)
	{
		m_fineSeeks = 0;
		seekTo(currentSongTimeMs, duration);
		m_videoPlayer.update();
		return;
	}

	if (currentSongTimeMs >= m_nextSyncCheckMs)
	{
		float pct = m_videoPlayer.getPosition();
		if (pct < 0.0 || pct > 1.0 || duration <= 0.0)
		{
			m_nextSyncCheckMs = currentSongTimeMs + 500.0;  // position not available yet
			m_videoPlayer.update();
			return;
		}
		float videoTimeMs = 1000.0 * pct * duration;
		float measuredDelayMs = videoTimeMs - currentSongTimeMs;
		m_nextSyncCheckMs = currentSongTimeMs + kSyncCheckIntervalMs;

		bool settling = m_seekPending;
		if (settling)
		{
			// what remains after a seek is the time GStreamer took to resume: aim that much ahead next time
			m_seekLeadMs = ofClamp(m_seekLeadMs - measuredDelayMs, 0.0f, kMaxSeekLeadMs);
			m_seekPending = false;
		}

		// correct the position in one go: changing the speed instead blocks the main thread 20-100 ms
		// per call, a seek 3-4 ms. Both clocks (video and MIDI) follow real time, so once the seek
		// lead is learned, corrections are rare
		float tolerance = settling && m_fineSeeks < kMaxFineSeeks ? kFineToleranceMs : kDriftToleranceMs;
		if (fabs(measuredDelayMs) > tolerance && currentSongTimeMs < 1000.0 * duration)
		{
			m_fineSeeks = settling ? m_fineSeeks + 1 : 0;
			ofLog() << "video sync off by " << measuredDelayMs << " ms, seeking (lead " << m_seekLeadMs << " ms)";
			seekTo(currentSongTimeMs, duration);
		}
	}

	m_videoPlayer.update();
}

void VideoClipSource::seekTo(float songTimeMs, float duration) {
	float pct = ofClamp((songTimeMs + m_seekLeadMs) / (1000.0 * duration), 0.0f, 1.0f);
#ifdef TARGET_OSX
	if (!seekAccurate(m_videoPlayer, pct * duration))
#endif
	{
		m_videoPlayer.setPosition(pct);
	}
	m_seekPending = true;
	m_nextSyncCheckMs = songTimeMs + kSeekSettleMs;
}

void VideoClipSource::loadVideo(std::string videoPath) {
	// asynchronous: GStreamer prerolls in its own threads, then call finishLoading()
	m_videoPlayer.loadAsync(videoPath);
	disableAudio(m_videoPlayer);
}

bool VideoClipSource::isLoaded() const {
	// with async loading, OF reports isLoaded() as soon as any pipeline element is paused:
	// the size is only known once the first frame is actually prerolled
	return m_videoPlayer.isLoaded() && m_videoPlayer.getWidth() > 0;
}

void VideoClipSource::finishLoading() {
	m_videoWidth = m_videoPlayer.getWidth();
	m_videoHeight = m_videoPlayer.getHeight();
}

std::string VideoClipSource::budgetIssue() const {
	return MediaBudget::videoIssue(m_videoPlayer, MediaBudget::kBigScreenMaxWidth, MediaBudget::kBigScreenMaxHeight);
}

void VideoClipSource::playVideo(float initTime) {
	float duration = m_videoPlayer.getDuration();
	m_videoPlayer.play();
	m_videoPlayer.setPaused(false);
	m_fineSeeks = 0;
	if (duration > 0.0)
	{
		seekTo(initTime * 1000.0, duration);  // even from 0: the lead compensates the start latency
	}
	else
	{
		m_nextSyncCheckMs = initTime * 1000.0 + kSeekSettleMs;  // ms, like the song time it is compared to
	}
	m_lastTimeMs = initTime * 1000.0;
	m_isPlaying = true;
}

bool VideoClipSource::isOver() const {
	// a frame before the end: the last one is often already black, or not shown at the end of stream
	const float kEndMarginMs = 1000.0f / 24.0f;
	float duration = m_videoPlayer.getDuration();
	return m_isPlaying && duration > 0.0 && m_lastTimeMs >= 1000.0 * duration - kEndMarginMs;
}

void VideoClipSource::pause() {
	if (m_isPlaying) m_videoPlayer.setPaused(true);
	m_isPlaying = false;
}

// No need to take care of fbo.begin() and fbo.end() here.
// All within draw() is being rendered into fbo;
void VideoClipSource::draw(int targetWidth, int targetHeight) {
	// Fill FBO with our rects
	ofSetColor(255);

	if (m_isPlaying)
	{
		m_videoPlayer.draw(0, 0, targetWidth, targetHeight);
	}
}
