#include "core/MidiFileWriter.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace tms
{
namespace
{

struct Event
{
    std::uint32_t tick = 0;
    int order = 0; // à tick égal : contrôleurs, puis note-off, puis note-on
    std::vector<std::uint8_t> bytes;
};

std::uint32_t secondsToTicks (double seconds)
{
    const double ticksPerSecond = kMidiPpq * kMidiBpm / 60.0;
    return static_cast<std::uint32_t> (std::llround (seconds * ticksPerSecond));
}

void writeVarLen (std::vector<std::uint8_t>& out, std::uint32_t value)
{
    std::uint8_t buffer[5];
    int count = 0;
    buffer[count++] = static_cast<std::uint8_t> (value & 0x7f);
    while ((value >>= 7) != 0)
        buffer[count++] = static_cast<std::uint8_t> ((value & 0x7f) | 0x80);
    while (count > 0)
        out.push_back (buffer[--count]);
}

void writeBE32 (std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back (static_cast<std::uint8_t> (v >> 24));
    out.push_back (static_cast<std::uint8_t> (v >> 16));
    out.push_back (static_cast<std::uint8_t> (v >> 8));
    out.push_back (static_cast<std::uint8_t> (v));
}

std::uint8_t clamp7 (int v) { return static_cast<std::uint8_t> (std::clamp (v, 0, 127)); }

} // namespace

std::vector<std::uint8_t> writeCaptureMidi (const CapturePlan& plan)
{
    std::vector<Event> events;
    auto add = [&] (double t, int order, std::vector<std::uint8_t> bytes)
    { events.push_back ({ secondsToTicks (t), order, std::move (bytes) }); };

    // Remise à zéro de l'état du synthé.
    add (0.0, 0, { 0xB0, 1, 0 });      // mod wheel
    add (0.0, 0, { 0xB0, 64, 0 });     // sustain
    add (0.0, 0, { 0xE0, 0x00, 0x40 }); // pitch bend au centre

    add (plan.syncTime, 2, { 0x90, clamp7 (plan.syncNote), clamp7 (plan.syncVelocity) });
    add (plan.syncTime + plan.syncLength, 1, { 0x80, clamp7 (plan.syncNote), 0 });

    int currentLayer = 0;
    for (const auto& n : plan.notes())
    {
        if (n.morphLayer != currentLayer)
        {
            currentLayer = n.morphLayer;
            add (n.onTime - plan.morphPassGap * 0.5, 0, { 0xB0, 1, clamp7 (currentLayer > 0 ? 127 : 0) });
        }
        add (n.onTime, 2, { 0x90, clamp7 (n.note), clamp7 (n.velocity) });
        add (n.offTime, 1, { 0x80, clamp7 (n.note), 0 });
    }

    add (plan.totalDuration(), 0, { 0xB0, 1, 0 });

    std::stable_sort (events.begin(), events.end(), [] (const Event& a, const Event& b)
                      { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });

    std::vector<std::uint8_t> track;

    // Nom de piste + tempo.
    const std::string name = "tontonMorphSound capture - " + plan.profileId + (plan.morphLayer ? " +modwheel" : "");
    writeVarLen (track, 0);
    track.insert (track.end(), { 0xFF, 0x03 });
    writeVarLen (track, static_cast<std::uint32_t> (name.size()));
    track.insert (track.end(), name.begin(), name.end());

    const auto usPerQuarter = static_cast<std::uint32_t> (60'000'000.0 / kMidiBpm);
    writeVarLen (track, 0);
    track.insert (track.end(), { 0xFF, 0x51, 0x03,
                                 static_cast<std::uint8_t> (usPerQuarter >> 16),
                                 static_cast<std::uint8_t> (usPerQuarter >> 8),
                                 static_cast<std::uint8_t> (usPerQuarter) });

    std::uint32_t lastTick = 0;
    for (const auto& e : events)
    {
        writeVarLen (track, e.tick - lastTick);
        lastTick = e.tick;
        track.insert (track.end(), e.bytes.begin(), e.bytes.end());
    }

    writeVarLen (track, 0);
    track.insert (track.end(), { 0xFF, 0x2F, 0x00 });

    std::vector<std::uint8_t> file { 'M', 'T', 'h', 'd', 0, 0, 0, 6,
                                     0, 0,  // format 0
                                     0, 1,  // une piste
                                     static_cast<std::uint8_t> (kMidiPpq >> 8),
                                     static_cast<std::uint8_t> (kMidiPpq & 0xff),
                                     'M', 'T', 'r', 'k' };
    writeBE32 (file, static_cast<std::uint32_t> (track.size()));
    file.insert (file.end(), track.begin(), track.end());
    return file;
}

} // namespace tms
