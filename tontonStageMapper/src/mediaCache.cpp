#include "mediaCache.h"

#include "imageSequence.h"
#include "videoClip.h"

void MediaCache::keep(const std::set<std::string>& clips, const std::set<std::string>& videos)
{
    for (auto it = m_clips.begin(); it != m_clips.end();)
    {
        if (clips.count(it->first)) { ++it; continue; }
        ofLogNotice("media") << "released " << it->first;
        it->second->release();
        m_loadingClips.erase(it->first);
        m_overBudget.erase(it->first);
        it = m_clips.erase(it);
    }
    for (auto it = m_videos.begin(); it != m_videos.end();)
    {
        if (videos.count(it->first)) { ++it; continue; }
        ofLogNotice("media") << "released " << it->first;
        it->second.source->closeVideo();  // in the background (VideoPlayerCloser)
        m_overBudget.erase(it->first);
        it = m_videos.erase(it);
    }

    for (auto& path : clips)
    {
        if (m_clips.count(path)) continue;
        std::unique_ptr<Clip> clip;
        ofFile file(path);
        if (!file.exists())  // a file or a directory (ofDirectory::exists() is only true for directories)
        {
            // an empty clip: a video that doesn't exist would be waited for forever
            ofLogWarning("media") << "clip not found: " << path;
            clip = std::make_unique<Clip>();
        }
        else if (ofDirectory(path).isDirectory())
        {
            clip = std::make_unique<ImageSequence>();
        }
        else
        {
            clip = std::make_unique<VideoClip>();
        }
        clip->setup(path);
        m_clips[path] = std::move(clip);
        m_loadingClips.insert(path);
    }
    for (auto& path : videos)
    {
        if (m_videos.count(path)) continue;
        if (!ofFile(path).exists())
        {
            ofLogWarning("media") << "video not found: " << path;
            continue;
        }
        Video video;
        video.source = std::make_unique<VideoClipSource>();
        video.source->setup();
        video.source->loadVideo(path);  // GStreamer prerolls it in its own threads
        m_videos[path] = std::move(video);
    }
}

bool MediaCache::loadNext()
{
    for (auto it = m_loadingClips.begin(); it != m_loadingClips.end();)
    {
        Clip& clip = *m_clips[*it];
        if (clip.loadNext()) return true;
        if (!clip.isLoaded()) { ++it; continue; }  // a video still prerolling
        reportBudget(*it, clip.budgetIssue());
        it = m_loadingClips.erase(it);
    }
    for (auto& [path, video] : m_videos)
    {
        if (video.ready || !video.source->isLoaded()) continue;
        video.source->finishLoading();
        video.ready = true;
        reportBudget(path, video.source->budgetIssue());
        ofLogNotice("media") << "loaded " << path << " (" << video.source->getWidth() << "x" << video.source->getHeight() << ")";
        return true;
    }
    return false;
}

bool MediaCache::isLoading() const
{
    if (!m_loadingClips.empty()) return true;
    for (auto& [path, video] : m_videos)
    {
        if (!video.ready) return true;
    }
    return false;
}

Clip* MediaCache::clip(const std::string& path)
{
    auto it = m_clips.find(path);
    return it != m_clips.end() ? it->second.get() : nullptr;
}

VideoClipSource* MediaCache::video(const std::string& path)
{
    auto it = m_videos.find(path);
    return it != m_videos.end() && it->second.ready ? it->second.source.get() : nullptr;
}

void MediaCache::pauseExcept(const std::set<std::string>& clips, const std::set<std::string>& videos)
{
    for (auto& [path, clip] : m_clips)
    {
        if (!clips.count(path)) clip->pause();
    }
    for (auto& [path, video] : m_videos)
    {
        if (!videos.count(path)) video.source->pause();
    }
}

void MediaCache::reportBudget(const std::string& path, const std::string& issue)
{
    if (issue.empty()) return;
    m_overBudget.insert(path);
    ofLogWarning("media budget") << path << ": " << issue << " (tools/prepare_media.sh brings it within budget)";
}
