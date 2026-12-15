#pragma once

#include "ofMain.h"

// The video of a song (clip/clip.mp4), kept on time: update() gets where the video should be, and seeks
// when it drifts or when that position jumps (a new part, a loop, a jump)
class VideoClipSource {
public:
	void setup();
	void update(float videoTimeMs);
	void draw(int targetWidth, int targetHeight);

	void closeVideo();
	void loadVideo(std::string videoPath);
	bool isLoaded() const;
	void finishLoading();
	int getWidth() const { return m_videoWidth; }
	std::string budgetIssue() const;
	int getHeight() const { return m_videoHeight; }
	void playVideo(float initTime);
	void pause();
	bool isPlaying() const { return m_isPlaying; }
	// the song has gone past the end of the video: nothing left to show (the screen falls back to the static
	// noise, not to the last decoded frame, often black)
	bool isOver() const;

private:
	int m_videoWidth = 0;
	int m_videoHeight = 0;
	ofVideoPlayer m_videoPlayer;
	bool m_isPlaying = false;
	float m_lastTimeMs = 0;
	void seekTo(float songTimeMs, float duration);

	float m_nextSyncCheckMs = 0;
	float m_seekLeadMs = 40.0f;  // learned: how far ahead to seek so the video lands on time
	bool m_seekPending = false;  // the next check measures the result of a seek
	int m_fineSeeks = 0;
};

