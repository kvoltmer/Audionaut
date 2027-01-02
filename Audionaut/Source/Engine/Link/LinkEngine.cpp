//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "LinkEngine.hpp"

// Make sure to define this before <cmath> is included for Windows
#ifdef LINK_PLATFORM_WINDOWS
#define _USE_MATH_DEFINES
#endif
#include <cmath>
#include <iostream>

using namespace::ableton;
using namespace::std::chrono;

namespace audium
{

LinkEngine::LinkEngine() :
    mSampleRate(44100.),
    mOutputLatency(std::chrono::microseconds{0}),
    mSharedEngineData({0., false, false, 4., false}),
    mLockfreeEngineData(mSharedEngineData),
    mIsPlaying(false),
    mLink(std::make_unique<ableton::LinkAudio>(100., peerName)),
    sessionState(mLink->captureAudioSessionState()),
    mainMixSend(*mLink, mainMixChannelName)
{
    if (!mOutputLatency.is_lock_free())
    {
        std::cout << "WARNING: LinkEngine::mOutputLatency is not lock free!" << std::endl;
    }
}

void LinkEngine::startPlaying(double beatAtStart)
{
    std::lock_guard<std::mutex> lock(mEngineDataGuard);
    mSharedEngineData.beatAtStartPlayingTime = beatAtStart;
    mSharedEngineData.requestStart = true;
}

void LinkEngine::stopPlaying()
{
    std::lock_guard<std::mutex> lock(mEngineDataGuard);
    mSharedEngineData.requestStop = true;
    

}

bool LinkEngine::isPlaying() const
{
    return mLink->captureAppSessionState().isPlaying();
}

void LinkEngine::setTempo(double tempo)
{
    std::lock_guard<std::mutex> lock(mEngineDataGuard);
    mSharedEngineData.requestedTempo = tempo;
}

double LinkEngine::quantum() const
{
    return mSharedEngineData.quantum;
}

void LinkEngine::setQuantum(double quantum)
{
    std::lock_guard<std::mutex> lock(mEngineDataGuard);
    mSharedEngineData.quantum = quantum;
}

bool LinkEngine::isStartStopSyncEnabled() const
{
    return mLink->isStartStopSyncEnabled();
}

void LinkEngine::setStartStopSyncEnabled(const bool enabled)
{
    mLink->enableStartStopSync(enabled);
}

void LinkEngine::setSampleRate(double sampleRate)
{
    mSampleRate = sampleRate;
}

void LinkEngine::enableLink(bool enabled)
{
    mLink->enable(enabled);
}

bool LinkEngine::isEnabled() const
{
    return mLink->isEnabled();
}

void LinkEngine::setLinkAudioEnabled(bool enabled)
{
    mLink->enableLinkAudio(enabled);
    if (onLinkAudioEnabledChanged != nullptr)
        onLinkAudioEnabledChanged();
}

bool LinkEngine::isLinkAudioEnabled() const
{
    return mLink->isLinkAudioEnabled();
}

int LinkEngine::numPeers() const
{
    return static_cast<int>(mLink->numPeers());
}

LinkEngine::EngineData LinkEngine::pullEngineData()
{
    auto engineData = EngineData{};
    if (mEngineDataGuard.try_lock())
    {
        engineData.requestedTempo = mSharedEngineData.requestedTempo;
        mSharedEngineData.requestedTempo = 0;
        engineData.requestStart = mSharedEngineData.requestStart;
        mSharedEngineData.requestStart = false;
        engineData.requestStop = mSharedEngineData.requestStop;
        mSharedEngineData.requestStop = false;
        engineData.beatAtStartPlayingTime = mSharedEngineData.beatAtStartPlayingTime;
        mSharedEngineData.beatAtStartPlayingTime = -1.0;
        
        mLockfreeEngineData.quantum = mSharedEngineData.quantum;
        mLockfreeEngineData.startStopSyncOn = mSharedEngineData.startStopSyncOn;
        

        mEngineDataGuard.unlock();
    }
    engineData.quantum = mLockfreeEngineData.quantum;

    return engineData;
}

double LinkEngine::beatAtTime(std::chrono::microseconds time, double quantum) const
{
    return sessionState.beatAtTime(time, quantum);
}

bool LinkEngine::audioCallback(const std::chrono::microseconds hostTime,
                                const std::size_t numSamples)
{
    const auto engineData = pullEngineData();

    sessionState = mLink->captureAudioSessionState();

    if (engineData.requestStart)
    {
        sessionState.setIsPlaying(true, hostTime);
    }

    if (engineData.requestStop)
    {
        sessionState.setIsPlaying(false, hostTime);
    }

    if (!mIsPlaying && sessionState.isPlaying())
    {
        // Reset the timeline so that beat 0 corresponds to the time when transport starts
        sessionState.requestBeatAtStartPlayingTime(engineData.beatAtStartPlayingTime, engineData.quantum);
        mIsPlaying = true;
        mStartBeat = engineData.beatAtStartPlayingTime;
        mAwaitingStartBeat = true;
    }
    else if (mIsPlaying && !sessionState.isPlaying())
    {
        mIsPlaying = false;
    }

    if (engineData.requestedTempo > 0)
    {
        // Set the newly requested tempo from the beginning of this buffer
        sessionState.setTempo(engineData.requestedTempo, hostTime);
    }

    // Timeline modifications are complete, commit the results
    mLink->commitAudioSessionState(sessionState);

    if (!mIsPlaying)
    {
        return false;
    }

    if (mAwaitingStartBeat)
    {
        // With peers in the session Link grants the start beat only at the
        // next moment the session is at the same place in its bar. Until
        // then the beat runs up to the start beat, and the transport waits
        // where it is. Once: a session that jumps back later (a peer
        // joining) does not stop a running transport.
        if (sessionState.beatAtTime(hostTime, engineData.quantum) < mStartBeat - startBeatTolerance)
        {
            return false;
        }
        mAwaitingStartBeat = false;
    }

    return true;
}

void LinkEngine::prepareMainMixSend(int maxFramesPerBlock) noexcept
{
    mainMixSend.prepare(maxFramesPerBlock);
}

bool LinkEngine::sendMainMix(const juce::dsp::AudioBlock<const float>& mainMix,
                             double beatsAtBlockBegin,
                             double quantum,
                             double sampleRate) noexcept
{
    return mainMixSend.send(mainMix, sessionState, beatsAtBlockBegin, quantum, sampleRate);
}

bool LinkEngine::send(LinkAudioSend& channel,
                      const juce::dsp::AudioBlock<const float>& block,
                      double beatsAtBlockBegin,
                      double quantum,
                      double sampleRate) noexcept
{
    return channel.send(block, sessionState, beatsAtBlockBegin, quantum, sampleRate);
}

} // namespace audium
