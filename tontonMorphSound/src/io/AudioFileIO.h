#pragma once

#include <string>
#include <vector>

namespace tms::io
{

struct MonoAudio
{
    std::vector<float> samples;
    double sampleRate = 0.0;
    int sourceChannels = 0;
};

// Lit un fichier audio (WAV, AIFF, FLAC…) et le réduit en mono (moyenne des canaux).
bool readMonoAudio (const std::string& path, MonoAudio& out, std::string& error);

// Écrit un WAV mono 24 bits.
bool writeMonoWav (const std::string& path, const std::vector<float>& samples, double sampleRate, std::string& error);

} // namespace tms::io
