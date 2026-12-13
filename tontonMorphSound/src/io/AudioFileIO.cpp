#include "io/AudioFileIO.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace tms::io
{

bool readMonoAudio (const std::string& path, MonoAudio& out, std::string& error)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const juce::File file (juce::String::fromUTF8 (path.c_str()));
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Impossible de lire le fichier audio : " + path;
        return false;
    }
    if (reader->lengthInSamples > static_cast<juce::int64> (std::numeric_limits<int>::max()))
    {
        error = "Fichier audio trop long.";
        return false;
    }

    const auto length = static_cast<int> (reader->lengthInSamples);
    const auto channels = static_cast<int> (reader->numChannels);
    juce::AudioBuffer<float> buffer (channels, length);
    if (! reader->read (&buffer, 0, length, 0, true, true))
    {
        error = "Erreur de lecture du fichier audio.";
        return false;
    }

    out.sampleRate = reader->sampleRate;
    out.sourceChannels = channels;
    out.samples.assign ((size_t) length, 0.0f);
    const float scale = 1.0f / static_cast<float> (juce::jmax (1, channels));
    for (int ch = 0; ch < channels; ++ch)
    {
        const float* src = buffer.getReadPointer (ch);
        for (int i = 0; i < length; ++i)
            out.samples[(size_t) i] += src[i] * scale;
    }
    return true;
}

bool writeMonoWav (const std::string& path, const std::vector<float>& samples, double sampleRate, std::string& error)
{
    const juce::File file (juce::String::fromUTF8 (path.c_str()));
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
    {
        error = "Impossible d'écrire : " + path;
        return false;
    }

    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                   .withSampleRate (sampleRate)
                                                   .withNumChannels (1)
                                                   .withBitsPerSample (24));
    if (writer == nullptr)
    {
        error = "Impossible de créer le WAV.";
        return false;
    }
    const float* channels[] = { samples.data() };
    return writer->writeFromFloatArrays (channels, 1, static_cast<int> (samples.size()));
}

} // namespace tms::io
