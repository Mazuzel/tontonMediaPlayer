#include "engine/ParallelRack.h"

#include <algorithm>

#if ! JUCE_WINDOWS
 #include <pthread.h>
 #include <sched.h>
#endif

namespace up::engine {

namespace {

constexpr uint64_t kIndexMask = 0xffff;
constexpr int      kMidiBytes = 4096;  // Réservés par ligne : le MIDI d'un bloc tient dedans

// Priorité temps réel (SCHED_FIFO / SCHED_RR) du thread appelant, 0 sinon.
int currentRealtimePriority() {
#if ! JUCE_WINDOWS
    int         policy = 0;
    sched_param param{};
    if (pthread_getschedparam(pthread_self(), &policy, &param) == 0 && (policy == SCHED_FIFO || policy == SCHED_RR))
        return param.sched_priority;
#endif
    return 0;
}

void setRealtimePriority(int priority) {
#if ! JUCE_WINDOWS
    sched_param param{};
    param.sched_priority = priority;
    pthread_setschedparam(pthread_self(), priority > 0 ? SCHED_FIFO : SCHED_OTHER, &param);
#else
    juce::ignoreUnused(priority);
#endif
}

} // namespace

ParallelRack::ParallelRack() {
    for (int i = 0; i < kWorkers; ++i)
        workers.emplace_back([this] { workerLoop(); });
}

ParallelRack::~ParallelRack() {
    quit.store(true);
    wake.release(kWorkers);
    for (auto& worker : workers)
        worker.join();
}

// --- Lignes ---------------------------------------------------------------------

void ParallelRack::prepareLane(Lane& lane) {
    const int numIn  = getTotalNumInputChannels();
    const int numOut = getTotalNumOutputChannels();
    lane.graph->setPlayConfigDetails(numIn, numOut, getSampleRate(), getBlockSize());
    lane.graph->prepareToPlay(getSampleRate(), getBlockSize());
    lane.buffer.setSize(std::max({numIn, numOut, 1}), std::max(getBlockSize(), 1));
    lane.midi.ensureSize(kMidiBytes);
}

void ParallelRack::setRows(const std::vector<juce::AudioProcessorGraph*>& graphs) {
    bool isPrepared = false;
    {
        const juce::SpinLock::ScopedLockType lock(lanesLock);
        isPrepared = prepared;
    }

    // Les lignes déjà rendues gardent leurs tampons ; les nouvelles sont
    // préparées ici, avant que le thread audio ne les voie.
    std::vector<std::unique_ptr<Lane>> next;
    std::vector<std::unique_ptr<Lane>> previous;
    {
        const juce::SpinLock::ScopedLockType lock(lanesLock);
        previous = std::move(lanes);
        lanes.clear();
    }
    for (auto* graph : graphs) {
        auto found = std::find_if(previous.begin(), previous.end(),
                                  [graph](const std::unique_ptr<Lane>& lane) { return lane != nullptr && lane->graph == graph; });
        if (found != previous.end()) {
            next.push_back(std::move(*found));
            continue;
        }
        auto lane   = std::make_unique<Lane>();
        lane->graph = graph;
        if (isPrepared)
            prepareLane(*lane);
        next.push_back(std::move(lane));
    }

    const juce::SpinLock::ScopedLockType lock(lanesLock);
    lanes = std::move(next);
    // `previous` (les lignes retirées) est libéré au retour, hors du verrou.
}

// --- AudioProcessor -------------------------------------------------------------

void ParallelRack::prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) {
    setRateAndBufferSizeDetails(sampleRate, maximumExpectedSamplesPerBlock);
    const juce::SpinLock::ScopedLockType lock(lanesLock);
    for (auto& lane : lanes)
        prepareLane(*lane);
    prepared      = true;
    priorityKnown = false;  // Un device rouvert peut avoir un autre thread
}

void ParallelRack::releaseResources() {
    const juce::SpinLock::ScopedLockType lock(lanesLock);
    prepared = false;
    for (auto& lane : lanes)
        lane->graph->releaseResources();
}

void ParallelRack::renderLane(Lane& lane) {
    const juce::ScopedNoDenormals noDenormals;
    juce::AudioBuffer<float> view(lane.buffer.getArrayOfWritePointers(), lane.buffer.getNumChannels(), lane.numSamples);
    lane.graph->processBlock(view, lane.midi);
}

ParallelRack::Rendered ParallelRack::renderNext() {
    uint64_t current = ticket.load(std::memory_order_acquire);
    for (;;) {
        const auto index = current & kIndexMask;
        const auto count = (current >> 16) & kIndexMask;
        if (index >= count)
            return Rendered::none;
        if (ticket.compare_exchange_weak(current, current + 1, std::memory_order_acq_rel, std::memory_order_acquire))
            break;
    }
    renderLane(*lanes[static_cast<size_t>(current & kIndexMask)]);
    const auto count = static_cast<int>((current >> 16) & kIndexMask);
    // Un seul thread voit le compte atteindre le nombre de lignes : celui-là a fini le bloc.
    return done.fetch_add(1, std::memory_order_acq_rel) + 1 == count ? Rendered::last : Rendered::one;
}

void ParallelRack::workerLoop() {
    int priority = 0;
    for (;;) {
        wake.acquire();
        if (quit.load())
            return;
        if (const int wanted = audioPriority.load(std::memory_order_relaxed); wanted != priority) {
            setRealtimePriority(wanted);
            priority = wanted;
        }
        for (auto r = renderNext(); r != Rendered::none; r = renderNext())
            if (r == Rendered::last)
                finished.release();
    }
}

void ParallelRack::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    const juce::ScopedNoDenormals noDenormals;
    if (! priorityKnown) {
        audioPriority.store(currentRealtimePriority(), std::memory_order_relaxed);
        priorityKnown = true;
    }

    const int numSamples = buffer.getNumSamples();
    const int numIn      = std::min(getTotalNumInputChannels(), buffer.getNumChannels());
    const int numOut     = std::min(getTotalNumOutputChannels(), buffer.getNumChannels());

    const juce::SpinLock::ScopedTryLockType lock(lanesLock);
    const bool ready = lock.isLocked() && prepared
                       && std::all_of(lanes.begin(), lanes.end(), [numSamples](const std::unique_ptr<Lane>& lane) {
                              return lane->buffer.getNumSamples() >= numSamples;
                          });
    if (! ready) {
        buffer.clear();
        midi.clear();
        return;
    }

    // 1. Chaque ligne part des entrées et du MIDI du device.
    for (auto& lane : lanes) {
        lane->numSamples = numSamples;
        for (int ch = 0; ch < lane->buffer.getNumChannels(); ++ch)
            if (ch < numIn)
                lane->buffer.copyFrom(ch, 0, buffer, ch, 0, numSamples);
            else
                lane->buffer.clear(ch, 0, numSamples);
        lane->midi.clear();
        lane->midi.addEvents(midi, 0, numSamples, 0);
    }

    // 2. Rendu partagé : le thread audio prend sa part, les threads de travail le reste.
    const int count = static_cast<int>(lanes.size());
    done.store(0, std::memory_order_relaxed);
    ++generation;
    ticket.store((static_cast<uint64_t>(generation) << 32) | (static_cast<uint64_t>(count) << 16),
                 std::memory_order_release);
    if (count > 1)
        wake.release(std::min(count - 1, kWorkers));
    // Le thread audio attend les lignes des autres endormi (sémaphore), et non en
    // tournant : il laissait le cœur (et son hyperthread jumeau) occupé pour rien
    // jusqu'à la fin de la ligne la plus lourde.
    bool finishedBlock = false;
    for (auto r = renderNext(); r != Rendered::none; r = renderNext())
        finishedBlock |= r == Rendered::last;
    if (count > 0 && ! finishedBlock)
        finished.acquire();

    // 3. Somme des sorties.
    buffer.clear();
    for (auto& lane : lanes)
        for (int ch = 0; ch < numOut; ++ch)
            buffer.addFrom(ch, 0, lane->buffer, ch, 0, numSamples);
    midi.clear();
}

} // namespace up::engine
