#pragma once

#include "ofMain.h"

// tontonStageMapper is a visual app: videos must not decode their audio track nor open an audio output
// (with GStreamer it would add a stream to the audio graph used by elektron_player, and that audio
// output would become the video's clock).
// Call right after ofVideoPlayer::loadAsync(), before the pipeline has parsed the file's streams.
// Other video backends: the player is muted.
void disableAudio(ofVideoPlayer& player);
