#pragma once

#include "ofMain.h"

#include <filesystem>
#include <map>
#include <optional>
#include <set>

#include "layers.h"

// A programme: everything the screens show during a part (the value of the "Sceno" slot in tontonOSC,
// see doc/tonton-osc.md in tontonLiveMachine). The programmes of a song are in
// songs/<Song>/programmes.xml, and one is named "<Song>/<name>":
//
//   <programmes mapping="multi" offset="0">
//       <groups>
//           <group name="bros" files="refrain_musk,refrain_bezos"/>
//       </groups>
//       <programme name="Verse" extend="1">
//           <layer type="clip"/>
//           <layer type="clips" files="bros" start="8"/>
//       </programme>
//   </programmes>
//
// mapping (on <programmes> or a <programme>): the mapping setup (mono, multi); extend: one image over all
// the screens of the wall. Media paths are relative to the song's folder. A clip layer without "from"
// follows the song (its video made on the song's audio), shifted by the offset of <programmes> (seconds).
struct Programme
{
    std::string name;     // "<Song>/<name>"
    std::string song;     // its folder in songs/
    std::string mapping;  // empty: keep the current one
    bool extend = false;
    std::vector<LayerInfo> layers;
    int version = 0;  // changes each time its programmes.xml is read

    // what it shows: clips (image sequences, small videos) and main videos
    void media(std::set<std::string>& clips, std::set<std::string>& videos) const;
    // shaders to compile ("outline" for the outline of transparent images, "key" for the green screens)
    void shaders(std::set<std::string>& names) const;
};

class ProgrammeLibrary
{
public:
    void setRoot(const std::string& songsRootDir) { m_root = songsRootDir; }

    // a copy (programmes.xml may be re-read meanwhile); empty if unknown (logged once per name).
    // A programmes.xml is re-read when it has changed: edit it, the next set or prepare takes it
    std::optional<Programme> find(const std::string& name);
    // whether a programme of this song extends its image (the screens are then sized for it)
    bool songExtends(const std::string& song);

private:
    struct SongFile
    {
        std::filesystem::file_time_type modified;
        int version = 0;
        std::map<std::string, Programme> programmes;
    };
    SongFile* load(const std::string& song);

    std::string m_root = "songs/";
    std::map<std::string, SongFile> m_songs;
    std::set<std::string> m_warned;
    int m_reads = 0;
};

// The music as tlm describes it in /tonton/time, extrapolated between two messages
class TontonTime
{
public:
    static constexpr double kSilenceSeconds = 5.0;  // tlm gone: as if stopped

    void receive(bool playing, float bpm, int part, float beat, float length, float start, double now);
    // once a frame, before reading the positions
    void update(double now);

    bool playing() const { return m_playing; }
    bool heard() const { return m_received; }  // tlm has spoken in the last kSilenceSeconds
    bool partStarted() const { return m_partStarted; }  // a new part since the previous update
    int part() const { return m_part; }
    float bpm() const { return m_bpm; }
    float beatInPart() const { return m_beatInPart; }
    float partLength() const { return m_length; }  // in beats, 0: no end
    float secondsInPart() const { return m_bpm > 0 ? m_beatInPart * 60.0f / m_bpm : 0.0f; }
    // where the part starts in the song played in order (where its stems take it), in seconds: a loop
    // or a jump plays the same moment again. The video of a song made on its audio follows it
    float partStartInSong() const { return m_start; }
    // since the start, for the shaders and the motions
    float songBeat() const { return m_beatBase + m_beatInPart; }
    float songSeconds() const { return m_secondsBase + secondsInPart(); }

private:
    // last message
    bool m_rxPlaying = false;
    float m_rxBpm = 0, m_rxBeat = 0, m_rxLength = 0, m_rxStart = 0;
    int m_rxPart = -1;
    double m_rxTime = -1e9;

    bool m_received = false;
    bool m_playing = false;
    bool m_partStarted = false;
    int m_part = -1;
    float m_bpm = 0, m_beatInPart = 0, m_length = 0, m_start = 0;
    float m_beatBase = 0, m_secondsBase = 0;
};
