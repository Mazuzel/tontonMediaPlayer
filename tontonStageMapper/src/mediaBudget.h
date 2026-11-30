#pragma once

#include "ofMain.h"

// Render budget for media (see "Résolutions cibles" in the working doc): the FBO sizes follow it, and
// media above it are reported at load time. tools/prepare_media.sh brings media within it.
namespace MediaBudget
{
    const float kTvScreenMaxSize = 400.0f;       // sub-clips and image sequences (TV wall screens)
    // main clip (fullscreen, extended mode): 1600x900, standard 16:9 below the projector's 1920x1080, since
    // the mapping never uses the whole projected image (keystone, lost edges)
    const float kBigScreenMaxWidth = 1600.0f;
    const float kBigScreenMaxHeight = 900.0f;
    const float kMaxSourceFps = 30.0f;           // rendered at 24 fps; faster sources waste decoding

    // empty when the video is within budget
    inline std::string videoIssue(const ofVideoPlayer& player, float maxWidth, float maxHeight)
    {
        std::vector<std::string> issues;
        float width = player.getWidth();
        float height = player.getHeight();
        if (width > maxWidth || height > maxHeight)
        {
            issues.push_back(ofToString(width) + "x" + ofToString(height) + " > " + ofToString(maxWidth) + "x" + ofToString(maxHeight));
        }
        float duration = player.getDuration();
        int frames = player.getTotalNumFrames();
        if (frames > 0 && duration > 0 && frames / duration > kMaxSourceFps + 0.5f)
        {
            issues.push_back(ofToString(round(frames / duration)) + " fps > " + ofToString(kMaxSourceFps));
        }
        return ofJoinString(issues, ", ");
    }
}
