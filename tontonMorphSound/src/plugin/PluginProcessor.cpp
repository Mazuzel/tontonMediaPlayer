#include "plugin/PluginProcessor.h"

#include "core/MidiFileWriter.h"
#include "io/AudioFileIO.h"
#include "io/InstrumentFile.h"
#include "plugin/InstrumentLibrary.h"
#include "plugin/PluginEditor.h"

namespace
{

const juce::Identifier kProfileId ("captureProfile");
const juce::Identifier kMorphId ("captureMorph");
const juce::Identifier kBankId ("BANK");
const juce::Identifier kSlotId ("SLOT");
const juce::Identifier kIndexId ("index");
const juce::Identifier kReferenceId ("reference");
const juce::Identifier kLegacyPathId ("instrumentPath"); // états de la première version

juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    const auto percent = AudioParameterFloatAttributes().withStringFromValueFunction (
        [] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; });

    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "instrument", 1 }, "Instrument",
                                                     1, TontonMorphSoundProcessor::kBankSize, 1));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "gain", 1 }, "Volume",
                                                       NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f,
                                                       AudioParameterFloatAttributes().withStringFromValueFunction (
                                                           [] (float v, int) { return String (v, 1) + " dB"; })));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "morph", 1 }, "Morph",
                                                       NormalisableRange<float> (0.0f, 1.0f), 0.0f, percent));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "velsens", 1 }, "Sensibilite velocite",
                                                       NormalisableRange<float> (0.0f, 1.0f), 1.0f, percent));
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "bendrange", 1 }, "Pitch bend", 0, 12, 2,
                                                     AudioParameterIntAttributes().withStringFromValueFunction (
                                                         [] (int v, int) { return String (v) + " dt"; })));
    return layout;
}

juce::String formatMegabytes (size_t bytes)
{
    return juce::String (static_cast<double> (bytes) / (1024.0 * 1024.0), 1) + " Mo";
}

TontonMorphSoundProcessor::SlotInfo describe (const tms::Instrument& inst, const juce::File& file)
{
    int looped = 0;
    for (const auto& z : inst.zones)
        looped += z.hasLoop() ? 1 : 0;

    TontonMorphSoundProcessor::SlotInfo info;
    info.reference = tms::library::makeReference (file);
    info.name = juce::String::fromUTF8 (inst.name.c_str());
    info.path = file.getFullPathName();
    info.hasMorphLayer = inst.hasMorphLayer();
    info.bytes = inst.memoryBytes();
    info.details << (int) inst.zones.size() << " zones, " << looped << " bouclées"_u8
                 << " - profil " << tms::CapturePlan::profileLabel (inst.plan.profileId)
                 << (inst.hasMorphLayer() ? " + couche mod wheel" : "")
                 << " - " << formatMegabytes (info.bytes) << " en RAM";
    for (const auto& w : inst.warnings)
        info.details << "\n- " << juce::String::fromUTF8 (w.c_str());
    return info;
}

} // namespace

TontonMorphSoundProcessor::TontonMorphSoundProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Sortie", juce::AudioChannelSet::mono(), true)),
      parameters (*this, nullptr, "TontonMorphSound", createLayout())
{
    gainParam = parameters.getRawParameterValue ("gain");
    morphParam = parameters.getRawParameterValue ("morph");
    velSensParam = parameters.getRawParameterValue ("velsens");
    bendRangeParam = parameters.getRawParameterValue ("bendrange");
    instrumentParam = parameters.getRawParameterValue ("instrument");
    parameters.state.setProperty (kProfileId, "orgue", nullptr);
    parameters.state.setProperty (kMorphId, false, nullptr);
    setStatusMessage ("Banque vide : exporte le MIDI de capture, enregistre ton synthé, puis glisse le WAV ici."_u8, false);
    startTimer (1000);
}

TontonMorphSoundProcessor::~TontonMorphSoundProcessor()
{
    stopTimer();
    cancelAnalysis = true;
    workers.removeAllJobs (true, 10000);
}

// --- Audio ----------------------------------------------------------------------

void TontonMorphSoundProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate);
    mono.assign ((size_t) juce::jmax (1, samplesPerBlock), 0.0f);
}

bool TontonMorphSoundProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Mono par conception ; la stéréo est acceptée (signal dupliqué) pour les hôtes
    // qui n'offrent pas d'instrument mono.
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void TontonMorphSoundProcessor::handleMidi (const juce::MidiMessage& m)
{
    if (m.isNoteOn())
        engine.noteOn (m.getNoteNumber(), m.getVelocity());
    else if (m.isNoteOff())
        engine.noteOff (m.getNoteNumber());
    else if (m.isSustainPedalOn())
        engine.setSustain (true);
    else if (m.isSustainPedalOff())
        engine.setSustain (false);
    else if (m.isPitchWheel())
        engine.setPitchBend ((static_cast<float> (m.getPitchWheelValue()) - 8192.0f) / 8192.0f);
    else if (m.isControllerOfType (1))
        modWheel = static_cast<float> (m.getControllerValue()) / 127.0f;
    else if (m.isResetAllControllers())
    {
        // Envoyé par le panic d'ultra_pate : mod wheel, pitch bend et sustain au repos.
        modWheel = 0.0f;
        engine.setPitchBend (0.0f);
        engine.setSustain (false);
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
        engine.allNotesOff();
}

void TontonMorphSoundProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    // L'époque est lue avant les pointeurs : si elle couvre un retrait, les
    // pointeurs lus n'incluent plus l'instrument retiré.
    const auto blockEpoch = epoch.load();
    std::array<const tms::PreparedInstrument*, kBankSize> liveNow;
    for (int k = 0; k < kBankSize; ++k)
        liveNow[(size_t) k] = live[(size_t) k].load();
    engine.fadeOutVoicesNotIn (liveNow.data(), kBankSize);
    const int slot = juce::jlimit (0, kBankSize - 1, juce::roundToInt (instrumentParam->load()) - 1);
    engine.setInstrument (liveNow[(size_t) slot]);

    const int numSamples = buffer.getNumSamples();
    if ((int) mono.size() < numSamples)
    {
        // Ne devrait pas arriver (bloc plus grand qu'annoncé) : on reste silencieux.
        buffer.clear();
        return;
    }

    engine.setGain (juce::Decibels::decibelsToGain (gainParam->load()));
    engine.setVelocitySensitivity (velSensParam->load());
    engine.setBendRange (bendRangeParam->load());

    // Rendu découpé aux positions exactes des événements MIDI.
    int position = 0;
    for (const auto metadata : midi)
    {
        const int eventPos = juce::jlimit (0, numSamples, metadata.samplePosition);
        if (eventPos > position)
        {
            engine.setMorph (juce::jmax (morphParam->load(), modWheel));
            engine.render (mono.data() + position, eventPos - position);
            position = eventPos;
        }
        handleMidi (metadata.getMessage());
    }
    if (position < numSamples)
    {
        engine.setMorph (juce::jmax (morphParam->load(), modWheel));
        engine.render (mono.data() + position, numSamples - position);
    }

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        buffer.copyFrom (ch, 0, mono.data(), numSamples);

    if (engine.onlyUses (liveNow.data(), kBankSize))
        cleanEpoch.store (blockEpoch);
}

// --- Capture ---------------------------------------------------------------------

juce::String TontonMorphSoundProcessor::getCaptureProfile() const
{
    return parameters.state.getProperty (kProfileId, "orgue").toString();
}

bool TontonMorphSoundProcessor::getCaptureMorph() const
{
    return parameters.state.getProperty (kMorphId, false);
}

void TontonMorphSoundProcessor::setCaptureProfile (const juce::String& profileId, bool morphLayer)
{
    if (profileId == getCaptureProfile() && morphLayer == getCaptureMorph())
        return;
    parameters.state.setProperty (kProfileId, profileId, nullptr);
    parameters.state.setProperty (kMorphId, morphLayer, nullptr);
    notifyHostStateChanged();
}

tms::CapturePlan TontonMorphSoundProcessor::currentCapturePlan() const
{
    return tms::CapturePlan::fromProfile (getCaptureProfile().toStdString(), getCaptureMorph());
}

bool TontonMorphSoundProcessor::writeCaptureMidi (const juce::File& destination) const
{
    const auto bytes = tms::writeCaptureMidi (currentCapturePlan());
    return destination.replaceWithData (bytes.data(), bytes.size());
}

// --- Banque ----------------------------------------------------------------------

int TontonMorphSoundProcessor::selectedSlot() const
{
    return juce::jlimit (0, kBankSize - 1, juce::roundToInt (instrumentParam->load()) - 1);
}

void TontonMorphSoundProcessor::selectSlot (int slot)
{
    auto* param = parameters.getParameter ("instrument");
    param->beginChangeGesture();
    param->setValueNotifyingHost (param->convertTo0to1 (static_cast<float> (juce::jlimit (0, kBankSize - 1, slot) + 1)));
    param->endChangeGesture();
}

void TontonMorphSoundProcessor::analyzeWavAsync (const juce::File& wav)
{
    if (getStatus().busy)
        return;

    const int slot = selectedSlot();
    const auto plan = currentCapturePlan();
    cancelAnalysis = false;
    setStatusMessage ("Lecture de " + wav.getFileName() + "...", true);

    workers.addJob ([this, wav, plan, slot]
    {
        std::string error;
        tms::io::MonoAudio audio;
        if (! tms::io::readMonoAudio (wav.getFullPathName().toStdString(), audio, error))
        {
            setStatusMessage (juce::String::fromUTF8 (error.c_str()), false);
            return;
        }

        auto result = tms::analyzeCapture (audio.samples, audio.sampleRate, plan, {},
                                           [this] (float p) { setStatusMessage ("Analyse en cours...", true, p); },
                                           &cancelAnalysis);
        if (! result.ok)
        {
            setStatusMessage ("Analyse impossible : " + juce::String::fromUTF8 (result.error.c_str()), false);
            return;
        }
        result.instrument.name = wav.getFileNameWithoutExtension().toStdString();

        // L'instrument est écrit directement dans la racine active (bundle ou bibliothèque).
        const auto dir = tms::library::activeInstrumentsDir();
        dir.createDirectory();
        const auto target = dir.getChildFile (wav.getFileNameWithoutExtension()).withFileExtension (tms::io::kInstrumentExtension);
        setStatusMessage ("Enregistrement de " + target.getFileName() + "...", true, 1.0f);
        if (! tms::io::saveInstrument (result.instrument, target.getFullPathName().toStdString(), error))
        {
            setStatusMessage (juce::String::fromUTF8 (error.c_str()), false);
            return;
        }

        auto info = describe (result.instrument, target);
        installSlot (slot, std::make_unique<tms::PreparedInstrument> (std::move (result.instrument)), info, target, true);
        setStatusMessage ("Instrument "_u8 + juce::String (slot + 1) + " créé : "_u8 + target.getFullPathName()
                              + " (synchro " + juce::String (result.detectedOffsetSec * 1000.0, 1) + " ms)",
                          false);
    });
}

void TontonMorphSoundProcessor::loadInstrumentAsync (const juce::File& file)
{
    const int slot = selectedSlot();
    setStatusMessage ("Chargement de " + file.getFileName() + "...", true);
    workers.addJob ([this, file, slot]
    {
        loadSlot (slot, file, true);
        setStatusMessage ("Instrument "_u8 + juce::String (slot + 1) + " : " + file.getFileName(), false);
    });
}

void TontonMorphSoundProcessor::clearSelectedSlot()
{
    installSlot (selectedSlot(), nullptr, {}, {}, true);
}

void TontonMorphSoundProcessor::loadSlot (int slot, const juce::File& file, bool notifyHost)
{
    juce::String importError;
    const auto source = tms::library::importIntoActiveRoot (file, importError);
    if (source == juce::File())
    {
        setStatusMessage (importError, false);
        return;
    }

    tms::Instrument inst;
    std::string error;
    if (! tms::io::loadInstrument (source.getFullPathName().toStdString(), inst, error))
    {
        SlotInfo info;
        info.reference = tms::library::makeReference (source);
        info.error = juce::String::fromUTF8 (error.c_str());
        installSlot (slot, nullptr, info, {}, notifyHost);
        return;
    }
    if (inst.name.empty())
        inst.name = source.getFileNameWithoutExtension().toStdString();

    auto info = describe (inst, source);
    installSlot (slot, std::make_unique<tms::PreparedInstrument> (std::move (inst)), info, source, notifyHost);
}

void TontonMorphSoundProcessor::installSlot (int slot, std::unique_ptr<tms::PreparedInstrument> prepared,
                                             SlotInfo info, const juce::File& file, bool notifyHost)
{
    {
        std::lock_guard<std::mutex> lock (bankLock);
        auto& b = bank[(size_t) slot];
        auto old = std::move (b.prepared);
        b.prepared = std::move (prepared);
        b.info = std::move (info);
        b.file = file;
        b.fileTime = file.getLastModificationTime();
        live[(size_t) slot].store (b.prepared.get());
        if (old != nullptr)
            retired.push_back ({ std::move (old), epoch.fetch_add (1) + 1 });
    }
    if (notifyHost)
        notifyHostStateChanged();
}

void TontonMorphSoundProcessor::restoreBankAsync (std::array<juce::String, kBankSize> references)
{
    setStatusMessage ("Chargement de la banque...", true);
    workers.addJob ([this, references]
    {
        juce::StringArray problems;
        for (int k = 0; k < kBankSize; ++k)
        {
            const auto& reference = references[(size_t) k];
            juce::File current;
            juce::Time currentTime;
            {
                std::lock_guard<std::mutex> lock (bankLock);
                current = bank[(size_t) k].file;
                currentTime = bank[(size_t) k].fileTime;
            }

            if (reference.isEmpty())
            {
                if (current != juce::File())
                    installSlot (k, nullptr, {}, {}, false);
                continue;
            }

            const auto file = tms::library::resolve (reference);
            if (file == juce::File())
            {
                SlotInfo info;
                info.reference = reference;
                info.error = "Introuvable : " + reference;
                installSlot (k, nullptr, info, {}, false);
                problems.add (juce::String (k + 1) + " introuvable (" + reference + ")");
                continue;
            }

            // Même fichier, inchangé : rien à recharger (rappel instantané, aucune coupure).
            if (file == current && file.getLastModificationTime() == currentTime)
                continue;

            loadSlot (k, file, false);
        }
        setStatusMessage (problems.isEmpty() ? "Banque prête."_u8
                                             : "Banque : " + problems.joinIntoString (", "),
                          false);
    });
}

void TontonMorphSoundProcessor::timerCallback()
{
    // Libère les instruments retirés que plus aucune voix n'utilise.
    std::lock_guard<std::mutex> lock (bankLock);
    const auto clean = cleanEpoch.load();
    retired.erase (std::remove_if (retired.begin(), retired.end(),
                                   [clean] (const Retired& r) { return r.epoch <= clean; }),
                   retired.end());
}

void TontonMorphSoundProcessor::notifyHostStateChanged()
{
    // ultra_pate marque ainsi l'état de la ligne comme modifié.
    auto notify = [safe = juce::WeakReference<TontonMorphSoundProcessor> (this)]
    {
        if (safe != nullptr)
            safe->updateHostDisplay (ChangeDetails{}.withNonParameterStateChanged (true));
    };
    if (juce::MessageManager::existsAndIsCurrentThread())
        notify();
    else
        juce::MessageManager::callAsync (notify);
}

void TontonMorphSoundProcessor::setStatusMessage (const juce::String& text, bool isBusy, float amount)
{
    std::lock_guard<std::mutex> lock (statusLock);
    message = text;
    busy = isBusy;
    progress = amount;
}

TontonMorphSoundProcessor::Status TontonMorphSoundProcessor::getStatus() const
{
    Status s;
    {
        std::lock_guard<std::mutex> lock (statusLock);
        s.busy = busy;
        s.progress = progress;
        s.message = message;
    }
    std::lock_guard<std::mutex> lock (bankLock);
    for (int k = 0; k < kBankSize; ++k)
    {
        s.slots[(size_t) k] = bank[(size_t) k].info;
        s.totalBytes += bank[(size_t) k].info.bytes;
    }
    return s;
}

// --- État ------------------------------------------------------------------------

void TontonMorphSoundProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = parameters.copyState();
    state.removeChild (state.getChildWithName (kBankId), nullptr);
    state.removeProperty (kLegacyPathId, nullptr);

    juce::ValueTree bankTree (kBankId);
    {
        std::lock_guard<std::mutex> lock (bankLock);
        for (int k = 0; k < kBankSize; ++k)
        {
            const auto& reference = bank[(size_t) k].info.reference;
            if (reference.isEmpty())
                continue;
            juce::ValueTree slot (kSlotId);
            slot.setProperty (kIndexId, k, nullptr);
            slot.setProperty (kReferenceId, reference, nullptr);
            bankTree.appendChild (slot, nullptr);
        }
    }
    state.appendChild (bankTree, nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void TontonMorphSoundProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (parameters.state.getType()))
        return;
    const auto tree = juce::ValueTree::fromXml (*xml);
    parameters.replaceState (tree);

    std::array<juce::String, kBankSize> references;
    const auto bankTree = tree.getChildWithName (kBankId);
    for (const auto& slot : bankTree)
    {
        const int index = slot.getProperty (kIndexId, -1);
        if (index >= 0 && index < kBankSize)
            references[(size_t) index] = slot.getProperty (kReferenceId).toString();
    }
    if (! bankTree.isValid())
        references[0] = tree.getProperty (kLegacyPathId).toString();

    restoreBankAsync (references);
}

juce::AudioProcessorEditor* TontonMorphSoundProcessor::createEditor()
{
    return new TontonMorphSoundEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TontonMorphSoundProcessor();
}
