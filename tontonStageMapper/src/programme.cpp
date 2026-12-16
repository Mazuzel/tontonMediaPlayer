#include "programme.h"

#include <filesystem>

namespace fs = std::filesystem;

void Programme::media(std::set<std::string>& clips, std::set<std::string>& videos) const
{
    for (auto& layer : layers)
    {
        if (layer.type == LayerType::Clips) clips.insert(layer.clips.begin(), layer.clips.end());
        if (layer.type == LayerType::MainClip) videos.insert(layer.video);
    }
}

void Programme::shaders(std::set<std::string>& names) const
{
    for (auto& layer : layers)
    {
        if (layer.type == LayerType::Shader || layer.type == LayerType::Filter) names.insert(layer.shader);
        else if (layer.key) names.insert("key");
        else if (layer.outline != LayerOutline::None) names.insert("outline");
    }
}

namespace
{
    LayerInfo parseLayer(const ofXml& xml, const std::string& songDir, const ClipGroups& groups, float songOffset)
    {
        auto attribute = [&](const char* name) { return xml.getAttribute(name).getValue(); };
        auto number = [&](const char* name, float defaultValue) {
            std::string text = attribute(name);
            return text.empty() ? defaultValue : ofToFloat(text);
        };
        LayerInfo layer;
        layer.type = parseLayerType(attribute("type"));
        layer.shader = attribute("name");
        for (auto& file : expandClipGroups(attribute("files"), groups)) layer.clips.push_back(songDir + "clips/" + file);
        std::string video = attribute("file");
        layer.video = songDir + (video.empty() ? "clip/clip.mp4" : video);
        layer.followSong = attribute("from").empty();
        layer.fromSeconds = layer.followSong ? songOffset : number("from", 0.0f);
        layer.fps = number("fps", 6);
        layer.reaffectEvery = parseBeats(attribute("reaffect"), 0.0f);
        layer.size = number("size", 1.0f);
        layer.fit = parseLayerFit(attribute("fit"));
        layer.blend = parseLayerBlend(attribute("blend"));
        layer.motion = parseLayerMotion(attribute("motion"));
        layer.amount = number("amount", 1.0f);
        layer.outline = parseLayerOutline(attribute("outline"));
        layer.key = attribute("key") == "1";
        parseLayerScreens(attribute("screens"), layer);
        layer.startBeat = parseBeats(attribute("start"), 0.0f);
        layer.endBeat = parseBeats(attribute("end"), -1.0f);
        layer.zapSeconds = std::max(0.0f, number("zap", 0.15f));
        return layer;
    }
}

ProgrammeLibrary::SongFile* ProgrammeLibrary::load(const std::string& song)
{
    std::string path = ofToDataPath(m_root + song + "/programmes.xml", true);
    std::error_code error;
    auto modified = fs::last_write_time(path, error);
    auto known = m_songs.find(song);
    if (error)
    {
        if (known != m_songs.end()) m_songs.erase(known);
        return nullptr;
    }
    if (known != m_songs.end() && known->second.modified == modified) return &known->second;

    ofXml xml;
    if (!xml.load(path))
    {
        ofLogError("programmes") << "can't read " << path;
        return known != m_songs.end() ? &known->second : nullptr;  // the previous version, if any
    }
    ofXml root = xml.getChild("programmes");
    std::string songMapping = root.getAttribute("mapping").getValue();
    std::string offset = root.getAttribute("offset").getValue();
    float songOffset = offset.empty() ? 0.0f : ofToFloat(offset);
    ClipGroups groups;
    for (auto& group : root.getChild("groups").getChildren("group"))
    {
        groups[group.getAttribute("name").getValue()] = ofSplitString(group.getAttribute("files").getValue(), ",", true, true);
    }

    SongFile file;
    file.modified = modified;
    file.version = ++m_reads;
    std::string songDir = m_root + song + "/";
    for (auto& element : root.getChildren("programme"))
    {
        Programme programme;
        programme.song = song;
        programme.name = song + "/" + element.getAttribute("name").getValue();
        std::string mapping = element.getAttribute("mapping").getValue();
        programme.mapping = mapping.empty() ? songMapping : mapping;
        programme.extend = element.getAttribute("extend").getValue() == "1";
        programme.version = file.version;
        for (auto& layer : element.getChildren("layer")) programme.layers.push_back(parseLayer(layer, songDir, groups, songOffset));
        if (file.programmes.count(programme.name)) ofLogWarning("programmes") << "twice in " << path << ": " << programme.name;
        file.programmes[programme.name] = programme;
    }
    ofLogNotice("programmes") << song << ": " << file.programmes.size() << " programmes";
    m_songs[song] = std::move(file);
    return &m_songs[song];
}

std::optional<Programme> ProgrammeLibrary::find(const std::string& name)
{
    size_t slash = name.find('/');
    SongFile* file = slash == std::string::npos ? nullptr : load(name.substr(0, slash));
    if (file != nullptr)
    {
        auto programme = file->programmes.find(name);
        if (programme != file->programmes.end())
        {
            m_warned.erase(name);  // known again: warned again if it disappears
            return programme->second;
        }
    }
    if (m_warned.insert(name).second)
    {
        ofLogWarning("programmes") << "unknown programme: " << name
                                   << " (expected in " << m_root << "<Song>/programmes.xml, named <Song>/<name>)";
    }
    return std::nullopt;
}

bool ProgrammeLibrary::songExtends(const std::string& song)
{
    SongFile* file = load(song);
    if (file == nullptr) return false;
    for (auto& [name, programme] : file->programmes)
    {
        if (programme.extend) return true;
    }
    return false;
}

void TontonTime::receive(bool playing, float bpm, int part, float beat, float length, float start, double now)
{
    m_rxStart = start;
    m_rxPlaying = playing;
    m_rxBpm = bpm;
    m_rxPart = part;
    m_rxBeat = beat;
    m_rxLength = length;
    m_rxTime = now;
}

void TontonTime::update(double now)
{
    m_received = now - m_rxTime < kSilenceSeconds;
    m_playing = m_rxPlaying && m_received;
    m_partStarted = false;
    if (!m_playing) return;

    float beat = m_rxBeat + (now - m_rxTime) * m_rxBpm / 60.0;
    if (m_rxLength > 0) beat = std::min(beat, m_rxLength);  // the next part comes in its own message
    if (m_rxPart != m_part)
    {
        // the time since the start goes on from where the previous part was left (a jump shortens it)
        if (m_part >= 0)
        {
            m_beatBase += m_beatInPart;
            m_secondsBase += secondsInPart();
        }
        m_part = m_rxPart;
        m_partStarted = true;
    }
    else
    {
        beat = std::max(beat, m_beatInPart);  // a late message doesn't take the image back
    }
    m_bpm = m_rxBpm;
    m_length = m_rxLength;
    m_start = m_rxStart;
    m_beatInPart = beat;
}
