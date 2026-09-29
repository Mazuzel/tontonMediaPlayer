#pragma once

#include "ofMain.h"

class VideoClipSource {
public:
	void setup();
	void update(bool resync, float currentSongTimeMs, float& measuredDelayMs);
	void draw(int targetWidth, int targetHeight);

	void closeVideo();
	void loadVideo(std::string videoPath);
	bool isLoaded() const;
	void finishLoading();
	int getWidth() const { return m_videoWidth; }
	std::string budgetIssue() const;
	int getHeight() const { return m_videoHeight; }
	void playVideo(float initTime);

private:
	int m_videoWidth;
	int m_videoHeight;
	ofVideoPlayer m_videoPlayer;
	bool m_isPlaying;
	void seekTo(float songTimeMs, float duration);

	float m_nextSyncCheckMs = 0;
	float m_seekLeadMs = 40.0f;  // learned: how far ahead to seek so the video lands on time
	bool m_seekPending = false;  // the next check measures the result of a seek
	int m_fineSeeks = 0;
};

