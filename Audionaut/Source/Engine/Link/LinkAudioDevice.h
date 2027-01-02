//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "LinkEngine.hpp"
#include "Engine/Core/DspLoadMeter.h"

#include <chrono>
#include <optional>

namespace audium {

class PlayListScheduler;
class LinkAudioBusSends;
class AudioResourceContainer;
class VoiceSourceContainer;

class LinkAudioDevice : public juce::AudioIODeviceCallback {
    
public:
    /// @param busSends the Link Audio channels of the tracks and aux returns; nullptr = the main mix alone is sent
    LinkAudioDevice(std::shared_ptr<audium::LinkEngine> linkEngine,
                    std::shared_ptr<PlayListScheduler> playListScheduler,
                    std::shared_ptr<LinkAudioBusSends> busSends = nullptr);
    ~LinkAudioDevice() override;
    
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           int totalNumInputChannels,
                                           float* const* outputChannelData,
                                           int totalNumOutputChannels,
                                           int numSamples,
                                           const juce::AudioIODeviceCallbackContext& context) override;
    
    
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    
    void startPlaying();
    void stopPlaying();
    
    /**
        Bypassed, the callback only clears its output. Setting the bypass
        returns only once no callback is still inside the render path, so
        the caller may then touch what the audio thread uses (re-prepare,
        rebuild the project). Call from any thread but the audio thread.
    */
    void setBypass(bool isByPass);

    /**
        Restarts the render thread pool with the bus interface's current
        worker count, for the device this callback runs with. A no-op while
        no device has started. Message thread.
    */
    void restartRenderThreads();
    
    audium::LinkEngine* getLinkEngine() const { return linkEngine.get(); }
    LinkAudioBusSends* getBusSends() const { return busSends.get(); }

    /**
        How long after a callback its first sample is heard: the device's
        output latency plus the renderer's latency compensation (what the
        inserts of the running plan cost, see MixPlan::Latency). The
        callback asks Link for the beat at that moment, so what plays is
        the beat that is heard, in time with every peer. Read on the audio
        thread; the test harness asks it for the same term.
    */
    std::chrono::microseconds latencyToOutput() const noexcept;

    /**
        For a device that says when each block starts to leave for it (the
        callback context's host time): how long after that moment the block
        is heard, the renderer's latency compensation apart. With it the
        callback takes the block's time from the device and not from
        latencyToOutput(). Found out when a device starts, where that is
        known (see getCoreAudioOutputDeviceLatency); nothing otherwise. Not
        while a device runs.
    */
    void setLatencyAfterOutputTime(std::optional<std::chrono::microseconds> latency) noexcept;

    /**
        The moment the first sample of the block a callback with this
        context renders is heard, on Link's clock: the beat the block is
        rendered for is the session's beat of that moment. Audio thread.
    */
    std::chrono::microseconds timeBlockIsHeard(const juce::AudioIODeviceCallbackContext& deviceContext) noexcept;

    /// Load measured across the whole audio callback; polled by the UI.
    DspLoadMeter& getDspLoadMeter() noexcept { return dspLoadMeter; }
    
private:
    std::shared_ptr<audium::LinkEngine> linkEngine;
    std::shared_ptr<PlayListScheduler> playListScheduler;
    std::shared_ptr<LinkAudioBusSends> busSends;
    
    ableton::link::HostTimeFilter<ableton::link::platform::Clock> host_time_filter;
    std::uint64_t sample_time = 0;
    double sampleRate = 0.0;
    int bufferSize = 0;
    juce::AudioWorkgroup workgroup;      // the started device's, for the render workers

    /// What the plan's latency compensation adds between a block's output and the moment it is heard. Audio thread.
    std::chrono::microseconds renderLatency() const noexcept;

    /// As long as this many samples take at the device's rate.
    std::chrono::microseconds durationOfSamples(int numSamples) const noexcept;

    /// The tracks and aux returns of the block just rendered to their Link Audio channels. Audio thread.
    void sendBuses(std::chrono::microseconds bufferBeginAtOutput, double quantum) noexcept;

    /// See setLatencyAfterOutputTime. Written while no device runs, read by the callback.
    std::optional<std::chrono::microseconds> latencyAfterOutputTime;

    void startRenderThreads();
    void stopRenderThreads();
    std::atomic<bool> byPass { false };
    std::atomic<bool> inCallback { false };   // the render path is running
    DspLoadMeter dspLoadMeter;
    
};

} // namespace audium
