//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <thread>

#include "LinkAudioDevice.h"
#include "LinkEngine.hpp"
#include "LinkAudioBusSends.h"
#include "CoreAudioDeviceLatency.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Playback/AudioBusInterface.h"

namespace audium {

LinkAudioDevice::LinkAudioDevice(std::shared_ptr<audium::LinkEngine> linkEngine_,
                                 std::shared_ptr<PlayListScheduler> playListScheduler_,
                                 std::shared_ptr<LinkAudioBusSends> busSends_) :
    linkEngine(linkEngine_),
    playListScheduler(playListScheduler_),
    busSends(std::move(busSends_))
{
}

LinkAudioDevice::~LinkAudioDevice()
{
}

void LinkAudioDevice::audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                                        int totalNumInputChannels,
                                                        float* const* outputChannelData,
                                                        int totalNumOutputChannels,
                                                        int numSamples,
                                                        const juce::AudioIODeviceCallbackContext& deviceContext)
{
    // Fade tails, gain ramps and the stretch/resampling filters decay towards
    // zero; flush denormals for the whole block so they cannot slow the
    // callback down (one guard per callback, not per voice).
    juce::ScopedNoDenormals noDenormals;

    dspLoadMeter.begin();
    
    // clear output
    for (int i = 0; i < totalNumOutputChannels; ++i)
        if (outputChannelData[i] != nullptr)
            juce::zeromem (outputChannelData[i], (size_t) numSamples * sizeof (float));
    
    // Announce the render path before reading the bypass (both seq_cst):
    // a bypass request stores its flag and then reads this one, so either
    // this callback sees the bypass and stays out, or the request sees
    // the callback and waits for it to finish.
    inCallback.store (true);

    if (not byPass.load()) {
        // Synchronize host time to reference the point when its output reaches the speaker.
        const auto bufferBeginAtOutput = timeBlockIsHeard(deviceContext);
        const auto isPlaying = linkEngine->audioCallback(bufferBeginAtOutput,
                                                         static_cast<std::size_t>(numSamples));
        const auto quantum = linkEngine->quantum();
        const auto beats = linkEngine->beatAtTime(bufferBeginAtOutput, quantum);
        
        // The blocks refer straight to this callback's channel arrays: no
        // allocation, and nothing outlives the block. In particular an
        // output-only device yields an empty input block, never the last
        // block of a previous device (whose buffers may be gone by now).
        jassert (totalNumOutputChannels > 0);
        juce::dsp::AudioBlock<float> out (outputChannelData,
                                          (size_t) totalNumOutputChannels,
                                          (size_t) numSamples);
        juce::dsp::AudioBlock<const float> in (inputChannelData,
                                               (size_t) totalNumInputChannels,
                                               (size_t) numSamples);

        juce::dsp::ProcessContextNonReplacing<float> context (in, out);
        
        playListScheduler->process(context, isPlaying, beats, numSamples);

        // The main mix of this block for the Link session's listeners, on
        // the beat it is heard at here (nothing happens while nobody
        // listens). That is not the beat the block was rendered for: what
        // was rendered for that beat leaves the renderer only after its
        // latency compensation, and what leaves it now is that much older.
        const auto mainMixBeats = linkEngine->beatAtTime(bufferBeginAtOutput - renderLatency(), quantum);
        linkEngine->sendMainMix(playListScheduler->getAudioBusInterface()->getRenderedMainMix(),
                                mainMixBeats, quantum, sampleRate);
        sendBuses(bufferBeginAtOutput, quantum);
        
        sample_time += static_cast<std::uint64_t>(numSamples);
    }

    inCallback.store (false);
    dspLoadMeter.end (numSamples, sampleRate);
}

void LinkAudioDevice::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    sampleRate = device->getCurrentSampleRate();
    linkEngine->setSampleRate(sampleRate);
    bufferSize = device->getCurrentBufferSizeSamples();
    linkEngine->prepareMainMixSend(bufferSize);
    if (busSends != nullptr)
        busSends->prepare(bufferSize);
    
    if (playListScheduler != nullptr)
    {
        playListScheduler->prepareToPlay(bufferSize, sampleRate);
    }
    
    auto deviceLatency = device->getOutputLatencyInSamples();
    
    std::cout << "OUTPUT DEVICE: " << sampleRate << " Hz, " << bufferSize << " samples buffer, "
              << deviceLatency << " samples latency" << std::endl;
    using namespace std::chrono;
    const double latency = static_cast<double>(deviceLatency) / linkEngine->mSampleRate;
    linkEngine->mOutputLatency.store(duration_cast<microseconds>(duration<double>{latency}));

    // CoreAudio stamps every block with its output time, and of the latency
    // summed up above only the device's own share comes after that time
    latencyAfterOutputTime.reset();
    if (device->getTypeName() == "CoreAudio" && sampleRate > 0.0)
        if (const auto deviceOnly = getCoreAudioOutputDeviceLatency (device->getName()))
            latencyAfterOutputTime = duration_cast<microseconds>(duration<double>{ static_cast<double>(*deviceOnly) / sampleRate });

    // from here on the callback drains the commands posted to the renderer
    if (playListScheduler != nullptr)
    {
        auto bus = playListScheduler->getAudioBusInterface();
        bus->setDeviceLatency (device->getInputLatencyInSamples(), deviceLatency);
        bus->setDeviceRunning (true);
    }

    // the render workers join the device's audio workgroup (CoreAudio; empty
    // elsewhere), so the scheduler runs them as part of the audio deadline
    workgroup = device->getWorkgroup();
    startRenderThreads();
}

void LinkAudioDevice::audioDeviceStopped()
{
    stopRenderThreads();

    // no callback runs any more: what was posted since the last one (a mix
    // plan, channel data) is run here, and later posts are pumped as they
    // come, so a stopped device does not hold edits back from the renderer
    if (playListScheduler != nullptr)
    {
        auto bus = playListScheduler->getAudioBusInterface();
        bus->setDeviceRunning (false);
        bus->invokeCommands();
    }

    // nothing to restart until the next start: a Processing setting changed
    // while the device is stopped waits for it, and the workgroup is the
    // stopped device's
    bufferSize = 0;
    workgroup.reset();
}

void LinkAudioDevice::startRenderThreads()
{
    if (playListScheduler == nullptr || bufferSize <= 0)
        return;

    auto bus = playListScheduler->getAudioBusInterface();
    bus->getRenderThreadPool().start (bus->resolveNumRenderThreads(), bufferSize, sampleRate, workgroup);
}

void LinkAudioDevice::stopRenderThreads()
{
    if (playListScheduler != nullptr)
        playListScheduler->getAudioBusInterface()->getRenderThreadPool().stop();
}

void LinkAudioDevice::restartRenderThreads()
{
    if (bufferSize <= 0)
        return;

    // the callback must not be inside run() while the workers go away;
    // a bypass someone else holds (an export in progress) stays in place
    const auto wasBypassed = byPass.load();
    setBypass (true);
    stopRenderThreads();
    startRenderThreads();
    setBypass (wasBypassed);
}

std::chrono::microseconds LinkAudioDevice::renderLatency() const noexcept
{
    using namespace std::chrono;
    if (playListScheduler == nullptr || sampleRate <= 0.0)
        return microseconds { 0 };

    // the renderer's own latency, on top of the device's: the block is heard
    // this much later still, and the beat it renders has to be the beat of
    // that moment, or every Link peer runs ahead of this engine
    return durationOfSamples (playListScheduler->getAudioBusInterface()->getOutputLatencySamples());
}

std::chrono::microseconds LinkAudioDevice::durationOfSamples(int numSamples) const noexcept
{
    using namespace std::chrono;
    if (sampleRate <= 0.0)
        return microseconds { 0 };
    return microseconds (std::llround (static_cast<double> (numSamples) * 1.0e6 / sampleRate));
}

void LinkAudioDevice::sendBuses(std::chrono::microseconds bufferBeginAtOutput, double quantum) noexcept
{
    if (busSends == nullptr || ! busSends->hasChannels())
        return;

    // Like the main mix, each bus goes out on the beat it is heard at. A
    // track's output and an aux return are taken earlier in the chain than
    // the main mix, so of the latency compensation they carry only the part
    // up to where they are taken, and belong to a later beat than the main
    // mix of the same block.
    const auto bus = playListScheduler->getAudioBusInterface();
    const auto beatsOf = [&] (int latencySamples)
    {
        return linkEngine->beatAtTime(bufferBeginAtOutput - durationOfSamples(latencySamples), quantum);
    };

    if (const auto numTracks = bus->getNumRenderedTracks(); numTracks > 0)
    {
        const auto beats = beatsOf(bus->getTrackOutputLatencySamples());
        for (auto i = 0; i < numTracks; ++i)
        {
            const auto track = bus->getRenderedTrack(i);
            busSends->send(LinkAudioBusSends::Kind::track, track.id, track.block, beats, quantum, sampleRate);
        }
    }

    if (const auto numAuxes = bus->getNumRenderedAuxes(); numAuxes > 0)
    {
        const auto beats = beatsOf(bus->getAuxReturnLatencySamples());
        for (auto i = 0; i < numAuxes; ++i)
        {
            const auto aux = bus->getRenderedAux(i);
            busSends->send(LinkAudioBusSends::Kind::aux, aux.id, aux.block, beats, quantum, sampleRate);
        }
    }
}

std::chrono::microseconds LinkAudioDevice::latencyToOutput() const noexcept
{
    return linkEngine->mOutputLatency.load() + renderLatency();
}

std::chrono::microseconds LinkAudioDevice::timeBlockIsHeard(const juce::AudioIODeviceCallbackContext& deviceContext) noexcept
{
    using namespace std::chrono;

    // The device said when the block starts to leave for it, and what lies
    // behind that moment is known: nothing to estimate.
    if (latencyAfterOutputTime.has_value() && deviceContext.hostTimeNs != nullptr && *deviceContext.hostTimeNs != 0)
        return microseconds (static_cast<microseconds::rep> (*deviceContext.hostTimeNs / 1000))
               + *latencyAfterOutputTime + renderLatency();

    // Otherwise from the time the callback runs at, steadied against the
    // sample count, and the latency the device reports from there on.
    return host_time_filter.sampleTimeToHostTime(sample_time) + latencyToOutput();
}

void LinkAudioDevice::setLatencyAfterOutputTime(std::optional<std::chrono::microseconds> latency) noexcept
{
    latencyAfterOutputTime = latency;
}

void LinkAudioDevice::startPlaying()
{
    linkEngine->startPlaying(0.0);
}

void LinkAudioDevice::stopPlaying()
{
    linkEngine->stopPlaying();
}

void LinkAudioDevice::setBypass(bool isByPass)
{
    byPass.store(isByPass);

    if (! isByPass)
        return;

    // A callback that read the flag before the store may still be
    // rendering; let it drain before the caller touches the render path
    // (it is at most one block, so a short spin is enough).
    while (inCallback.load())
        std::this_thread::yield();
}

} // namespace audium
