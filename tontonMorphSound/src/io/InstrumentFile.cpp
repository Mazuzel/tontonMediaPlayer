#include "io/InstrumentFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace tms::io
{
namespace
{

// v2 : FLAC 16 bits normalisé + gain par bloc (v1 : FLAC 24 bits au niveau d'origine).
constexpr int kFormatVersion = 2;

juce::var planToVar (const CapturePlan& p)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("profileId", juce::String (p.profileId));
    o->setProperty ("lowNote", p.lowNote);
    o->setProperty ("highNote", p.highNote);
    o->setProperty ("noteStep", p.noteStep);
    juce::Array<juce::var> vels;
    for (int v : p.velocities)
        vels.add (v);
    o->setProperty ("velocities", vels);
    o->setProperty ("morphLayer", p.morphLayer);
    o->setProperty ("holdSec", p.holdSec);
    o->setProperty ("releaseSec", p.releaseSec);
    o->setProperty ("gapSec", p.gapSec);
    o->setProperty ("syncNote", p.syncNote);
    o->setProperty ("syncVelocity", p.syncVelocity);
    o->setProperty ("syncTime", p.syncTime);
    o->setProperty ("syncLength", p.syncLength);
    o->setProperty ("firstNoteTime", p.firstNoteTime);
    o->setProperty ("morphPassGap", p.morphPassGap);
    return juce::var (o);
}

CapturePlan planFromVar (const juce::var& v)
{
    CapturePlan p;
    p.profileId = v.getProperty ("profileId", "orgue").toString().toStdString();
    p.lowNote = v.getProperty ("lowNote", p.lowNote);
    p.highNote = v.getProperty ("highNote", p.highNote);
    p.noteStep = v.getProperty ("noteStep", p.noteStep);
    if (const auto* vels = v.getProperty ("velocities", {}).getArray())
    {
        p.velocities.clear();
        for (const auto& vel : *vels)
            p.velocities.push_back (static_cast<int> (vel));
    }
    p.morphLayer = v.getProperty ("morphLayer", p.morphLayer);
    p.holdSec = v.getProperty ("holdSec", p.holdSec);
    p.releaseSec = v.getProperty ("releaseSec", p.releaseSec);
    p.gapSec = v.getProperty ("gapSec", p.gapSec);
    p.syncNote = v.getProperty ("syncNote", p.syncNote);
    p.syncVelocity = v.getProperty ("syncVelocity", p.syncVelocity);
    p.syncTime = v.getProperty ("syncTime", p.syncTime);
    p.syncLength = v.getProperty ("syncLength", p.syncLength);
    p.firstNoteTime = v.getProperty ("firstNoteTime", p.firstNoteTime);
    p.morphPassGap = v.getProperty ("morphPassGap", p.morphPassGap);
    return p;
}

// Le bloc est écrit normalisé (crête à 0 dBFS) : les 16 bits sont exploités en
// entier et la conversion est exacte. Le gain redonne le niveau d'origine.
bool encodeFlac (const SampleBuffer& samples, double sampleRate, juce::MemoryBlock& dest)
{
    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (dest, false);
    auto writer = flac.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                    .withSampleRate (sampleRate)
                                                    .withNumChannels (1)
                                                    .withBitsPerSample (16));
    if (writer == nullptr)
        return false;
    std::vector<int> ints (samples.size());
    for (size_t i = 0; i < samples.size(); ++i)
        ints[i] = static_cast<int> (samples.data[i]) << 16; // entiers 32 bits alignés à gauche
    const int* channels[] = { ints.data(), nullptr };
    const bool ok = writer->write (channels, static_cast<int> (ints.size()));
    writer.reset(); // vide le flux dans dest
    return ok;
}

bool decodeFlac (const void* data, size_t size, float gain, SampleBuffer& out)
{
    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::AudioFormatReader> reader (
        flac.createReaderFor (new juce::MemoryInputStream (data, size, false), true));
    if (reader == nullptr)
        return false;
    const auto length = static_cast<int> (reader->lengthInSamples);
    juce::AudioBuffer<float> buffer (1, length);
    if (! reader->read (&buffer, 0, length, 0, true, false))
        return false;
    buffer.applyGain (gain);
    out = SampleBuffer::fromFloat (std::vector<float> (buffer.getReadPointer (0), buffer.getReadPointer (0) + length));
    return true;
}

} // namespace

bool saveInstrument (const Instrument& inst, const std::string& path, std::string& error)
{
    juce::Array<juce::var> zones;
    std::vector<juce::MemoryBlock> blobs;

    for (const auto& z : inst.zones)
    {
        juce::MemoryBlock attack, release;
        if (! encodeFlac (z.attack, inst.sampleRate, attack) || ! encodeFlac (z.release, inst.sampleRate, release))
        {
            error = "Échec de l'encodage FLAC.";
            return false;
        }

        auto* o = new juce::DynamicObject();
        o->setProperty ("rootNote", z.rootNote);
        o->setProperty ("velocity", z.velocity);
        o->setProperty ("morphLayer", z.morphLayer);
        o->setProperty ("loopStart", static_cast<juce::int64> (z.loopStart));
        o->setProperty ("loopEnd", static_cast<juce::int64> (z.loopEnd));
        o->setProperty ("loopScore", z.loopScore);
        o->setProperty ("peak", z.peak);
        o->setProperty ("attackGain", z.attack.scale * 32767.0f);
        o->setProperty ("releaseGain", z.release.scale * 32767.0f);
        o->setProperty ("attackBlob", static_cast<int> (blobs.size()));
        blobs.push_back (std::move (attack));
        o->setProperty ("releaseBlob", static_cast<int> (blobs.size()));
        blobs.push_back (std::move (release));
        zones.add (juce::var (o));
    }

    juce::Array<juce::var> warnings;
    for (const auto& w : inst.warnings)
        warnings.add (juce::String::fromUTF8 (w.c_str()));

    auto* root = new juce::DynamicObject();
    root->setProperty ("formatVersion", kFormatVersion);
    root->setProperty ("name", juce::String::fromUTF8 (inst.name.c_str()));
    root->setProperty ("sampleRate", inst.sampleRate);
    root->setProperty ("plan", planToVar (inst.plan));
    root->setProperty ("zones", zones);
    root->setProperty ("warnings", warnings);
    const auto json = juce::JSON::toString (juce::var (root), true).toStdString();

    const juce::File file (juce::String::fromUTF8 (path.c_str()));
    const auto temp = file.getSiblingFile (file.getFileName() + ".tmp");
    {
        juce::FileOutputStream out (temp);
        if (out.failedToOpen())
        {
            error = "Impossible d'écrire : " + path;
            return false;
        }
        out.setPosition (0);
        out.truncate();
        out.write ("TMS1", 4);
        out.writeInt (static_cast<int> (json.size()));
        out.write (json.data(), json.size());
        for (const auto& b : blobs)
        {
            out.writeInt (static_cast<int> (b.getSize()));
            out.write (b.getData(), b.getSize());
        }
        out.flush();
        if (out.getStatus().failed())
        {
            error = out.getStatus().getErrorMessage().toStdString();
            return false;
        }
    }
    // Écriture atomique : un plantage en cours d'écriture ne casse pas l'ancien fichier.
    if (! temp.moveFileTo (file))
    {
        error = "Impossible de remplacer : " + path;
        return false;
    }
    return true;
}

bool loadInstrument (const std::string& path, Instrument& out, std::string& error)
{
    const juce::File file (juce::String::fromUTF8 (path.c_str()));
    juce::MemoryBlock data;
    if (! file.loadFileAsData (data) || data.getSize() < 8)
    {
        error = "Impossible de lire : " + path;
        return false;
    }
    juce::MemoryInputStream in (data, false);
    char magic[4];
    in.read (magic, 4);
    if (std::memcmp (magic, "TMS1", 4) != 0)
    {
        error = "Ce fichier n'est pas un instrument tontonMorphSound.";
        return false;
    }
    const int jsonSize = in.readInt();
    if (jsonSize <= 0 || in.getNumBytesRemaining() < jsonSize)
    {
        error = "Fichier instrument tronqué.";
        return false;
    }
    juce::MemoryBlock jsonData;
    in.readIntoMemoryBlock (jsonData, jsonSize);
    const auto root = juce::JSON::parse (jsonData.toString());
    if (! root.isObject())
    {
        error = "Métadonnées illisibles.";
        return false;
    }
    if (static_cast<int> (root.getProperty ("formatVersion", 0)) > kFormatVersion)
    {
        error = "Instrument créé par une version plus récente de tontonMorphSound.";
        return false;
    }

    // Index des blocs audio (positions dans le fichier).
    std::vector<std::pair<juce::int64, int>> blobs;
    while (in.getNumBytesRemaining() >= 4)
    {
        const int size = in.readInt();
        if (size < 0 || in.getNumBytesRemaining() < size)
        {
            error = "Bloc audio tronqué.";
            return false;
        }
        blobs.emplace_back (in.getPosition(), size);
        in.skipNextBytes (size);
    }

    Instrument inst;
    inst.name = root.getProperty ("name", "").toString().toStdString();
    inst.sampleRate = root.getProperty ("sampleRate", 48000.0);
    inst.plan = planFromVar (root.getProperty ("plan", {}));
    if (const auto* warnings = root.getProperty ("warnings", {}).getArray())
        for (const auto& w : *warnings)
            inst.warnings.push_back (w.toString().toStdString());

    const auto* zones = root.getProperty ("zones", {}).getArray();
    if (zones == nullptr)
    {
        error = "Aucune zone dans l'instrument.";
        return false;
    }

    auto blob = [&] (const juce::var& zone, const char* blobKey, const char* gainKey, SampleBuffer& dest)
    {
        const int index = zone.getProperty (blobKey, -1);
        if (index < 0 || index >= static_cast<int> (blobs.size()))
            return false;
        const auto& [pos, size] = blobs[(size_t) index];
        const auto gain = static_cast<float> (zone.getProperty (gainKey, 1.0));
        return decodeFlac (static_cast<const char*> (data.getData()) + pos, (size_t) size, gain, dest);
    };

    for (const auto& zv : *zones)
    {
        Zone z;
        z.rootNote = zv.getProperty ("rootNote", 60);
        z.velocity = zv.getProperty ("velocity", 100);
        z.morphLayer = zv.getProperty ("morphLayer", 0);
        z.loopStart = static_cast<juce::int64> (zv.getProperty ("loopStart", -1));
        z.loopEnd = static_cast<juce::int64> (zv.getProperty ("loopEnd", -1));
        z.loopScore = static_cast<float> (zv.getProperty ("loopScore", 0.0));
        z.peak = static_cast<float> (zv.getProperty ("peak", 0.0));
        if (! blob (zv, "attackBlob", "attackGain", z.attack) || ! blob (zv, "releaseBlob", "releaseGain", z.release))
        {
            error = "Échantillon illisible dans l'instrument.";
            return false;
        }
        if (z.hasLoop() && z.loopEnd >= static_cast<std::int64_t> (z.attack.size()))
        {
            z.loopStart = z.loopEnd = -1;
        }
        inst.zones.push_back (std::move (z));
    }

    out = std::move (inst);
    return true;
}

} // namespace tms::io
