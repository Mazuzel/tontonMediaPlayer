#pragma once

#include "ofMain.h"

#include <map>
#include <memory>
#include <set>

#include "clip.h"
#include "videoClipSource.h"

// Media by file, shared by the programmes: a clip or a video used by several programmes is loaded once.
// What to keep comes from the prepare lists of tontonOSC (and the programme shown): the rest is released.
class MediaCache
{
public:
    // creates what is missing (its loading starts, finished by loadNext()), releases the rest
    void keep(const std::set<std::string>& clips, const std::set<std::string>& videos);
    // one small loading step; false when there was nothing left to do
    bool loadNext();
    bool isLoading() const;

    // nullptr if not kept; a clip or video still loading has a zero contentSize / width
    Clip* clip(const std::string& path);
    VideoClipSource* video(const std::string& path);

    // the media of the programmes not shown don't decode
    void pauseExcept(const std::set<std::string>& clips, const std::set<std::string>& videos);
    size_t size() const { return m_clips.size() + m_videos.size(); }
    size_t budgetIssues() const { return m_overBudget.size(); }  // kept media above the render budget

private:
    struct Video
    {
        std::unique_ptr<VideoClipSource> source;
        bool ready = false;  // loaded and its size known
    };
    void reportBudget(const std::string& path, const std::string& issue);

    std::map<std::string, std::unique_ptr<Clip>> m_clips;
    std::map<std::string, Video> m_videos;
    std::set<std::string> m_loadingClips;  // not loaded yet
    std::set<std::string> m_overBudget;
};
