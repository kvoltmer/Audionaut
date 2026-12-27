//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "PlayListScheduler.h"
#include "Engine/PlayList/ClipSpeed.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/ActionMessages.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/AudioSources/VoiceSource.h"
#include "Engine/AudioSources/StretchAudioSource.h"
#include "Engine/AudioSources/ClipFadeSpec.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Link/LinkEngine.hpp"
#include "Engine/Core/AudioClipContainer.h"
#include "Engine/Core/DspClip.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/Playback/Playback.h"
#include "Engine/Playback/AudioBusRenderer.h"
#include "Engine/Core/LockFreeContainer.h"
#include "Engine/Core/LockFreeCommander.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Effects/MixerPlanner.h"
#include "Engine/Undo/UndoableEdit.h"


using namespace::std::chrono;

using namespace::juce;

namespace audium {

namespace {

/** Calls renderBlock(numSamples) over totalSamples in blocks of blockSize,
    the last block shorter. afterFullBlock(index, numFullBlocks) runs after
    every full-size block; once stop() returns true no further block is
    rendered, the shorter one included. Returns the samples rendered. */
template <typename RenderBlock, typename AfterFullBlock, typename Stop>
int64 renderInBlocks (int64 totalSamples, int blockSize,
                      RenderBlock&& renderBlock, AfterFullBlock&& afterFullBlock, Stop&& stop)
{
    const auto numFullBlocks = totalSamples / blockSize;
    const auto remainder = static_cast<int>(totalSamples - numFullBlocks * blockSize);
    int64 rendered = 0;

    for (int64 i = 0; i < numFullBlocks; ++i) {
        renderBlock(blockSize);
        rendered += blockSize;
        afterFullBlock(i, numFullBlocks);

        if (stop())
            return rendered;
    }

    if (remainder > 0 && !stop()) {
        renderBlock(remainder);
        rendered += remainder;
    }

    return rendered;
}

} // namespace

void PlayListScheduler::prepareToPlay (int samplesPerBlockExpected, double sampleRate)
{
    externalSampleRate = sampleRate;
    bufferSize = samplesPerBlockExpected;
    voiceSourceContainer->prepareToPlay(samplesPerBlockExpected, sampleRate);
    playback->prepareToPlay(samplesPerBlockExpected, sampleRate);
    // the inserts' format, published as a plan before the bus renders with it
    if (auto* planner = audioTrackContainer->getMixerPlanner())
        planner->prepare(sampleRate, samplesPerBlockExpected);
    audioBusInterface->prepareToPlay(samplesPerBlockExpected, sampleRate);
    transportLoop->prepareToPlay(samplesPerBlockExpected, sampleRate);
}

double PlayListScheduler::restartFilePosition(const audium::DspClip &dspClip,
                                              const ClipFadeSpec &spec,
                                              double transportPosition)
{
    // the voice covers the audible span: the region window widened by the
    // fade extensions (head clamped at the file start)
    const auto voiceAbsStart = dspClip.getAbsolutePosition(audium::seconds) - dspClip.getHeadExtension(audium::seconds);
    const auto offset = voiceAbsStart - transportPosition;

    // the clip already started: seek the speed-scaled distance into the
    // file - one timeline second covers speedRatio seconds of source
    if (offset < 0.0)
        return spec.voiceFileStart() - offset * dspClip.getSpeedRatio();

    return spec.voiceFileStart();
}

bool PlayListScheduler::scheduleClip(const audium::DspClip &dspClip,
                                     VoiceSource* voiceSource,
                                     double transportPosition,
                                     int sampleOffset,
                                     int numSamples)
{
    const auto spec = ClipFadeSpec::fromDspClip(dspClip, *tempoProvider);

    // the voice covers the audible span: the region window widened by the
    // fade extensions (head clamped at the file start)
    auto voiceAbsStart = dspClip.getAbsolutePosition(audium::seconds) - dspClip.getHeadExtension(audium::seconds);
    auto offset = voiceAbsStart - transportPosition;
    auto position = 0.0;
    auto startSample = 0;

    // one timeline second covers speedRatio seconds of source material
    const auto speedRatio = dspClip.getSpeedRatio();

    // the voice's first output sample, relative to the loop offset
    auto startSampleInRange = 0;

    position = restartFilePosition(dspClip, spec, transportPosition);

    if (offset < 0.0) {
        // the clip already started - sample offset (loop)
        startSample = sampleOffset;
    }
    else {
        startSampleInRange = static_cast<int>(std::round(offset * externalSampleRate));
        startSample = startSampleInRange + sampleOffset;
    }
    jassert(position >= 0.0);

    // a start that rounds onto the next block boundary (the range test
    // passed on float noise) belongs to the next block, where it lands
    // on sample 0 - starting the voice now would play a block early
    if (startSample >= numSamples)
        return false;

    // source seconds left to play; the voice renders them in
    // duration / speedRatio timeline seconds
    auto duration = spec.voiceFileEnd() - position;
    jassert(duration >= 0.0);

    const auto secondsThisBuffer = static_cast<double>(numSamples) / externalSampleRate;
    if (duration / speedRatio < secondsThisBuffer) {
        DBG("PlayListScheduler: duration samples " << int(duration / speedRatio * externalSampleRate) << " too small");
        return false;
    }

    // the voice ends on the output sample the clip's absolute end maps
    // to - derived from the end position, not from a truncated length,
    // so adjacent clips meet without a gap and the last sample survives
    const auto voiceAbsEnd = voiceAbsStart + (spec.voiceFileEnd() - spec.voiceFileStart()) / speedRatio;
    const auto endSampleInRange = static_cast<int>(std::round((voiceAbsEnd - transportPosition) * externalSampleRate));
    const auto durationSamples = std::max(0, endSampleInRange - startSampleInRange);

    voiceSource->setSpeedRatio(speedRatio);
    voiceSource->setStretchMode(spec.stretchMode);
    voiceSource->schedulePosition(position, startSample);
    voiceSource->scheduleDurationSamples(durationSamples);

    voiceSource->configureClipFades(spec, position, true);

    voiceSource->setGain(dspClip.dspClipData.clipGain);
    voiceSource->resetClipGain();

    // a snapshot change compares against this; any schedule supersedes a
    // deferred restart (the loop wrap, a clip start, the restart itself)
    voiceSource->setScheduledClipData(dspClip.dspClipData);
    voiceSource->clearPendingRestart();

    return true;
}

void PlayListScheduler::pullSnapshots() noexcept
{
    // same order as process(): voices first, then the clips indexing them
    voiceSourceContainer->pull();
    audioClipContainer->pull();
}

void PlayListScheduler::process(double transportPositionClocks,
                                int numSamples,
                                const TransportLoop::LoopResult loopResult)
{
    // convert to seconds
    auto transportPosition = tempoProvider->clocksToSeconds(transportPositionClocks);
    
    if (loopResult.context == audium::clocks) {
        transportPosition = tempoProvider->clocksToSeconds(loopResult.positionResult);
    }
    else if (loopResult.context == audium::seconds) {
        transportPosition = loopResult.positionResult;
    }
    
    const auto secondsThisBuffer = static_cast<double>(numSamples) / externalSampleRate;
    auto transportRange = juce::Range<double> (transportPosition, transportPosition + secondsThisBuffer);
    
    // voices first: the clip snapshot's voiceSourceIndex values refer to the
    // voice generation committed right before it (commitPlayListData)
    voiceSourceContainer->pull();
    auto clipsChanged = audioClipContainer->pull();
    // a reference: the copy this used to make was a heap allocation per
    // audio callback
    const auto& dspClips = audioClipContainer->getConsumerObjects();
    
    for (const auto& clipData : dspClips) {
        
        const audium::DspClip dspClip(*tempoProvider, clipData);
        
        if (dspClip.getRegionData(audium::seconds).isEmpty())
            continue;
        
        auto* voiceSource = voiceSourceContainer->getVoiceSourceAtIndex(dspClip.dspClipData.voiceSourceIndex);
        if (voiceSource == nullptr)
            continue;
        
        primeStandbyForUpcomingStart(dspClip, voiceSource, transportPosition, loopResult, numSamples);

        // the audible range includes the fade extensions - a head extension
        // must start the voice early, a tail extension must not be stopped
        // at the region end by the else branch below
        if (dspClip.getAudibleRange(audium::seconds).intersects(transportRange)) {
            
            
            if (clipsChanged && voiceSource->isPlaying())
                onClipSnapshotChanged(dspClip, voiceSource, loopResult, transportPosition, numSamples);

            // a deferred restart lands in the block holding its position
            if (voiceSource->getPendingRestartAt() >= 0.0 && voiceSource->isPlaying() && ! loopResult.loopEvent)
                restartAtPendingPosition(dspClip, voiceSource, transportPosition, numSamples);

            if (loopResult.loopEvent) {
                // re-schedule clip
                if (not scheduleClip(dspClip,
                                     voiceSource,
                                     transportPosition,
                                     loopResult.numSamplesUntilLoop,
                                     numSamples)) {
                    continue;
                }
                
                // clip might start at loop start
                if (!voiceSource->isPlaying()) {
                    voiceSource->start();
                    playback->startVoice(voiceSource);
                }
            }
            
            // a tempo-locked clip follows the tempo while it plays: the
            // ratio glides (both modes take it per block) and the scheduled
            // end moves with it - no restart. Skipped at the clamp bounds,
            // where the timeline extent and the voice would disagree anyway;
            // the range check below then ends the voice.
            if (voiceSource->isPlaying() && clipData.clipTempoLocked) {
                const auto wanted  = dspClip.getSpeedRatio();
                const auto current = voiceSource->getSpeedRatio();
                const auto atBound = [] (double ratio) {
                    return ratio <= ClipSpeed::minSpeedRatio || ratio >= ClipSpeed::maxSpeedRatio;
                };

                if (wanted != current && current > 0.0 && ! atBound (wanted) && ! atBound (current)) {
                    voiceSource->setSpeedRatio(wanted);
                    voiceSource->rescaleRemainingDuration(current / wanted);
                }
            }

            if (not voiceSource->isPlaying()) {
                
                if (not scheduleClip(dspClip,
                                     voiceSource,
                                     transportPosition,
                                     0,
                                     numSamples)) {
                    continue;
                }
                
                // TODO: why? please investigate
                if (not loopResult.loopEvent) {
                    voiceSource->setGain(dspClip.dspClipData.clipGain);
                }
                
                voiceSource->start();
                playback->startVoice(voiceSource);
            }
        }
        else {
            playback->stopVoice(voiceSource, false);
        }
    }
}

void PlayListScheduler::primeStandbyForUpcomingStart(const audium::DspClip &dspClip,
                                                     VoiceSource* voiceSource,
                                                     double transportPosition,
                                                     const TransportLoop::LoopResult &loopResult,
                                                     int numSamples)
{
    // A stretched voice re-primes its stretcher on every position jump:
    // its clip's start, and the loop wrap, which jumps every audible clip
    // at once - several callbacks' worth of Rubber Band work inside one
    // block. Both are known ahead, so over the last quarter second before
    // the nearer one the voice primes a standby lane for the exact restart
    // position, one slice per block, and the block itself only swaps lanes.
    // A voice reading through a read-ahead buffer (no memory-mapped
    // reader: FLAC, MP3) has the same problem in either mode - the jump
    // empties its buffer and the block waits for the reader - and gets its
    // lane pre-seeked the same way.
    if (! standbyPrimingEnabled.load() || loopResult.loopEvent)
        return;

    if (dspClip.dspClipData.clipStretchMode != StretchMode::Stretch && ! voiceSource->hasBufferedStandby())
        return;

    const auto audible = dspClip.getAudibleRange(audium::seconds);
    const auto secondsThisBuffer = static_cast<double>(numSamples) / externalSampleRate;
    const auto insideLoop = loopResult.numSamplesUntilLoopEnd >= 0;

    // the clip's own start, if it lies ahead (a start inside this block is
    // being scheduled right now) and, inside the loop, before the wrap
    auto samplesUntilStart = -1;
    auto restartAt = 0.0;
    if (! voiceSource->isPlaying() && audible.getStart() >= transportPosition + secondsThisBuffer) {
        const auto samples = static_cast<int>(std::round((audible.getStart() - transportPosition) * externalSampleRate));
        if (! insideLoop || samples < loopResult.numSamplesUntilLoopEnd) {
            samplesUntilStart = samples;
            restartAt = audible.getStart();
        }
    }

    // a deferred restart (see onClipSnapshotChanged): the voice plays on to
    // the position it was aimed at, which is primed like a clip start
    const auto pendingRestartAt = voiceSource->getPendingRestartAt();
    if (samplesUntilStart < 0 && voiceSource->isPlaying()
        && pendingRestartAt >= transportPosition + secondsThisBuffer) {
        const auto samples = static_cast<int>(std::round((pendingRestartAt - transportPosition) * externalSampleRate));
        if (! insideLoop || samples < loopResult.numSamplesUntilLoopEnd) {
            samplesUntilStart = samples;
            restartAt = pendingRestartAt;
        }
    }

    // the loop wrap, if the wrap block will schedule this clip (it is
    // audible in the wrap block's first block) and nothing comes sooner.
    // The range this block's loop result was computed with, not the one
    // the message thread may be changing right now.
    if (insideLoop && samplesUntilStart < 0) {
        const auto loopStart = transportLoop->getProcessedLoopPositionRange(audium::seconds).getStart();
        if (audible.intersects({loopStart, loopStart + secondsThisBuffer})) {
            samplesUntilStart = loopResult.numSamplesUntilLoopEnd;
            restartAt = loopStart;
        }
    }

    if (samplesUntilStart < 0)
        return;

    const auto blocksUntilStart = std::max(1, samplesUntilStart / numSamples);
    const auto horizonBlocks = std::max(1, static_cast<int>(standbyPrimeHorizonSeconds * externalSampleRate / numSamples));
    if (blocksUntilStart > horizonBlocks)
        return;

    const auto spec = ClipFadeSpec::fromDspClip(dspClip, *tempoProvider);
    voiceSource->primeStandby(restartFilePosition(dspClip, spec, restartAt),
                              dspClip.getSpeedRatio(),
                              blocksUntilStart);
}

namespace {

// Whether a clip snapshot change has to re-seek the voice: everything but
// the gain (applied live) and the bookkeeping fields.
bool restartNeeded(const audium::DspClipData& scheduled, const audium::DspClipData& current) noexcept
{
    return scheduled.clipData.absolutePositionClocks != current.clipData.absolutePositionClocks
        || scheduled.clipData.regionData != current.clipData.regionData
        || scheduled.clipFadeInClocks != current.clipFadeInClocks
        || scheduled.clipFadeOutClocks != current.clipFadeOutClocks
        || scheduled.clipFadeInStartClocks != current.clipFadeInStartClocks
        || scheduled.clipFadeOutEndClocks != current.clipFadeOutEndClocks
        || scheduled.clipFadeInCurve != current.clipFadeInCurve
        || scheduled.clipFadeOutCurve != current.clipFadeOutCurve
        || scheduled.clipSpeedRatio != current.clipSpeedRatio
        || scheduled.clipStretchMode != current.clipStretchMode
        || scheduled.clipTempoLocked != current.clipTempoLocked
        || scheduled.clipTempo != current.clipTempo;
}

} // namespace

void PlayListScheduler::onClipSnapshotChanged(const audium::DspClip& dspClip,
                                              VoiceSource* voiceSource,
                                              const TransportLoop::LoopResult& loopResult,
                                              double transportPosition,
                                              int numSamples)
{
    const auto& current = dspClip.dspClipData;
    const auto& scheduled = voiceSource->getScheduledClipData();

    // every snapshot change used to restart every audible voice - another
    // clip's edit re-primed this one's stretcher for nothing
    if (! restartNeeded(scheduled, current)) {
        if (current.clipGain != scheduled.clipGain) {
            voiceSource->setGain(current.clipGain);
            voiceSource->setScheduledClipData(current);
        }
        return;
    }

    const auto* stretch = voiceSource->getClipTransportSource().getStretchSource();
    const auto canDefer = standbyPrimingEnabled.load()
                       && ! loopResult.loopEvent
                       && current.clipStretchMode == StretchMode::Stretch
                       && stretch != nullptr && stretch->hasStandbyLane();

    if (! canDefer) {
        // the restart below seeks in this block: free for RePitch, the
        // in-block prime for a Stretch clip without a standby lane
        voiceSource->stop(true);
        return;
    }

    // aim at a block boundary a few blocks out (at least two: this block
    // sets it up, the next primes) and keep playing until then - the old
    // alignment for a few dozen milliseconds beats a prime inside one block
    const auto secondsThisBuffer = static_cast<double>(numSamples) / externalSampleRate;
    const auto blocks = std::max<juce::int64>(2, std::llround(snapshotRestartDeferSeconds / secondsThisBuffer));
    voiceSource->deferRestart(transportPosition + static_cast<double>(blocks) * secondsThisBuffer);
}

void PlayListScheduler::restartAtPendingPosition(const audium::DspClip& dspClip,
                                                 VoiceSource* voiceSource,
                                                 double transportPosition,
                                                 int numSamples)
{
    const auto pendingRestartAt = voiceSource->getPendingRestartAt();
    const auto sampleOffset = static_cast<int>(std::llround((pendingRestartAt - transportPosition) * externalSampleRate));

    // a later block
    if (sampleOffset >= numSamples)
        return;

    voiceSource->clearPendingRestart();

    // scheduled from the primed position itself, mid-block like a loop
    // wrap: the seek hits the standby's key and adopts the lane. A block
    // that slipped past the position (jitter) or a refused schedule falls
    // back to a plain restart from this block's position below.
    if (sampleOffset < 0 || ! scheduleClip(dspClip, voiceSource, pendingRestartAt, sampleOffset, numSamples))
        voiceSource->stop(true);
}

void PlayListScheduler::primeStandbyAtPlayStart()
{
    // Play starts inside stretched clips prime them all in the first
    // block. The transport is stopped here, so the primes can run now,
    // whole, on this thread; the first block then finds its standbys
    // ready. Its position is the start position exactly (the Link engine
    // maps that callback's buffer start to the start beat), which is what
    // scheduleClip will seek from.
    if (! standbyPrimingEnabled.load() || externalSampleRate <= 0.0 || bufferSize <= 0)
        return;

    const auto startPosition = tempoProvider->clocksToSeconds(data.startPositionClocks);
    const auto secondsFirstBlock = static_cast<double>(bufferSize) / externalSampleRate;
    const juce::Range<double> firstBlock(startPosition, startPosition + secondsFirstBlock);

    for (auto track : audioTrackContainer->getAudioTracks()) {
        for (const auto& clipData : track->getDspClipVector()) {
            const audium::DspClip dspClip(*tempoProvider, clipData);
            if (dspClip.getRegionData(audium::seconds).isEmpty()
                || ! dspClip.getAudibleRange(audium::seconds).intersects(firstBlock))
                continue;

            auto* voiceSource = voiceSourceContainer->getOwnedVoiceSourceAtIndex(clipData.voiceSourceIndex);
            if (voiceSource == nullptr)
                continue;

            // stretched voices, and buffered ones in either mode (see
            // primeStandbyForUpcomingStart)
            if (clipData.clipStretchMode != StretchMode::Stretch && ! voiceSource->hasBufferedStandby())
                continue;

            const auto spec = ClipFadeSpec::fromDspClip(dspClip, *tempoProvider);
            voiceSource->primeStandby(restartFilePosition(dspClip, spec, startPosition),
                                      dspClip.getSpeedRatio(),
                                      1);
        }
    }
}

double PlayListScheduler::getTotalLength(audium::TimeContextType context, bool addOverhead) const
{
    auto totalLength = totalLengthClocks.load();
    
    if (addOverhead) {
        // in case transport is ahead
        totalLength = std::max(totalLength, getAbsolutePosition(audium::clocks));
        
        // add overhead to fit entire arrangement arrangement
        auto minimumLength = tempoProvider->secondsToClocks(60.0);
        totalLength = std::max(minimumLength, totalLength * 1.25);
    }
    
    if (context == audium::seconds)
        totalLength = tempoProvider->clocksToSeconds(totalLength);
    
    return totalLength;
}

void PlayListScheduler::startPlaying()
{
    if (linkEngine != nullptr) {
        commitPlayListData();
        primeStandbyAtPlayStart();
        linkEngine->setStartPlayingTime(tempoProvider->clocksToBeats(data.startPositionClocks));
        linkEngine->startPlaying();
        playRequest = PlayRequest { true, juce::Time::getMillisecondCounter() };
        transportLoop->reset();
        transportLoop->setAbsoluteStartPosition(data.startPositionClocks, audium::clocks);
        audioBusInterface->resetGains();
    }
}

void PlayListScheduler::stopPlaying()
{
    if (linkEngine != nullptr) {
        linkEngine->stopPlaying();
        playRequest = PlayRequest { false, juce::Time::getMillisecondCounter() };
    }
    
    // a take ends with the transport, armed or not: one that was left running
    // disarmed would have nothing left to end it
    if (isRecordingArmed() || isRecording()) {
        stopRecording();
    }
    
    audioBusInterface->stopAllVoices();
}

void PlayListScheduler::stopPlayingAt(double positionClocks)
{
    stopPlaying();

    // a few device blocks at most; without a device nothing plays
    constexpr auto maxWaitMs = 200;
    for (auto waited = 0; waited < maxWaitMs && linkEngine != nullptr && linkEngine->isPlaying(); ++waited)
        juce::Thread::sleep(1);

    moveTransportTo(std::max(0.0, positionClocks));
}

bool PlayListScheduler::isPlayingOrStarting() const
{
    const auto playing = isPlaying();

    if (playRequest.has_value()) {
        // Long enough for any audio block. After it the session speaks for
        // itself again: no device runs, or a Link peer had the last word.
        constexpr juce::uint32 requestLifetimeMs = 1000;

        if (playing != playRequest->playing
            && juce::Time::getMillisecondCounter() - playRequest->askedAt < requestLifetimeMs)
            return playRequest->playing;

        playRequest.reset();
    }

    return playing;
}

bool PlayListScheduler::startTransport()
{
    if (isPlayingOrStarting())
        return false;

    // armed with nothing to record into: plain playback, and no undo step for a take that is none
    if (isRecordingArmed() && anyTrackRecordEnabled())
        startRecordingAsUndoableEdit();

    startPlaying();
    return true;
}

void PlayListScheduler::armRecording()
{
    setRecordingArmed(true);

    if (isPlayingOrStarting() && ! isRecording() && anyTrackRecordEnabled())
        startRecordingAsUndoableEdit();
}

void PlayListScheduler::disarmRecording()
{
    // ending the take disarms as well, and its undo step is the one it started with
    if (isRecording())
        stopRecording();
    else
        setRecordingArmed(false);
}

void PlayListScheduler::startRecordingAsUndoableEdit()
{
    applyAsUndoableEdit(*getAudioTrackContainer(),
                        [this] { startRecording(); return true; },
                        "Record", false);
}

bool PlayListScheduler::isPlaying() const
{
    if (linkEngine != nullptr) {
        return linkEngine->isPlaying();
    }
    jassertfalse;
    return false;
}

void PlayListScheduler::publishRenderTransport(bool playing, const TransportLoop::LoopResult* loopResult) noexcept
{
    if (renderTransport == nullptr)
        return;

    const auto loopRange = transportLoop->getProcessedLoopPositionRange(audium::clocks);

    // The block in which the loop wraps starts before the loop's end, and
    // that is its position. The transport's is the loop's start by then:
    // processLoop() moves it there, where the clips after the wrap are
    // scheduled from.
    auto positionClocks = data.transportPositionClocks;
    if (loopResult != nullptr && loopResult->loopEvent) {
        const auto untilLoopClocks = loopResult->context == audium::seconds
                                   ? tempoProvider->secondsToClocks(loopResult->timeUntilLoop)
                                   : loopResult->timeUntilLoop;
        positionClocks = loopRange.getEnd() - untilLoopClocks;
    }
    const auto positionSeconds = tempoProvider->clocksToSeconds(positionClocks);

    RenderTransport::Block block;
    block.playing = playing;
    block.positionSeconds = positionSeconds;
    block.positionSamples = static_cast<std::int64_t>(std::llround(positionSeconds * externalSampleRate));
    block.positionBeats = TempoProvider::clocksToBeats(positionClocks);
    block.tempo = tempoProvider->getTempo();
    block.looping = transportLoop->isProcessedLoopActive() && ! loopRange.isEmpty();
    block.loopStartBeats = TempoProvider::clocksToBeats(loopRange.getStart());
    block.loopEndBeats = TempoProvider::clocksToBeats(loopRange.getEnd());
    renderTransport->publish(block);
}

double PlayListScheduler::getAbsolutePosition(audium::TimeContextType context) const
{
    if (context == audium::clocks) {
        return data.transportPositionClocks;
    }
    else if (context == audium::seconds) {
        return tempoProvider->clocksToSeconds(data.transportPositionClocks);
    }
    
    jassertfalse;
    return 0.0;
}

void PlayListScheduler::setAbsoluteStartPosition(double newPosition, audium::TimeContextType context)
{
    if (newPosition < 0.0)
        newPosition = 0.0;
    
    auto positionClocks = 0.0;
    if (context == audium::clocks) {
        positionClocks = newPosition;
    }
    else if (context == audium::seconds) {
        positionClocks = tempoProvider->secondsToClocks(newPosition);
    }
    
    data.startPositionClocks = positionClocks;
    
    if (!isPlaying())
        moveTransportTo(positionClocks);
}

void PlayListScheduler::moveTransportTo(double positionClocks)
{
    data.startPositionClocks = positionClocks;
    data.transportPositionClocks = positionClocks;
    transportLoop->setAbsoluteStartPosition(positionClocks, audium::clocks);
}

double PlayListScheduler::getAbsoluteStartPosition(audium::TimeContextType context) const
{
    if (context == audium::clocks)
        return data.startPositionClocks;
    
    if (context == audium::seconds)
        return tempoProvider->clocksToSeconds(data.startPositionClocks);
    
    return 0.0;
}


int PlayListScheduler::getPlayListItemIndexAtCurrentPosition(std::shared_ptr<AudioTrack> track)
{
    auto item = track->getPlayListContainer()->itemAtAbsolutePosition(getAbsolutePosition(audium::clocks), audium::clocks);
    if (item != nullptr) {
        return track->getPlayListContainer()->getPlayListItemIndex(item);
    }
    return -1;
}

void PlayListScheduler::setCurrentPositionAtPlayListItemIndex(std::shared_ptr<AudioTrack> track, int playListItemIndex)
{
    const auto item = track->getPlayListContainer()->getPlayListItem(playListItemIndex);
    if (item != nullptr) {
        data.startPositionClocks = item->getAbsolutePosition(audium::clocks);
        
        if (!isPlaying()) {
            data.transportPositionClocks = data.startPositionClocks;
        }
    }
}

double PlayListScheduler::getPlayListItemProgress(std::shared_ptr<AudioTrack> track, int playListItemIndex) const
{
    const auto item = track->getPlayListContainer()->getPlayListItem(playListItemIndex);
    if (item != nullptr &&
        not item->isRecording()) {
        auto context = audium::clocks;
        auto localPosition = item->absoluteToLocalPosition(getAbsolutePosition(context), context);
        auto progress = ((localPosition - item->getRegionData(context).getStart()) / item->getRegionData(context).getLength());
        // fade extensions place the transport outside the region window
        return juce::jlimit(0.0, 1.0, progress);
    }
    return 0.0;
}

bool PlayListScheduler::bouncePlayListItem(juce::AudioFormatWriter* writer,
                                           std::shared_ptr<ExportAudioConfig> config,
                                           std::function<void ()> callback)
{
    jassert(config->playListItem != nullptr);
    jassert((int)config->sampleRate == (int)externalSampleRate);

    // same guard as the live callback: the offline render runs the same
    // voices, whose fades and filters decay into denormal territory
    juce::ScopedNoDenormals noDenormals;

    config->numChannels = config->playListItem->getPlayListContainer().getAudioTrack().getNumAudioTrackChannels();
    std::cout << "bounce channels: " << config->numChannels << std::endl;
    
    auto item = config->playListItem;

    // the exported span is the audible length: region window plus the fade
    // extensions; the portion of a head extension before the source file's
    // first sample is written as leading silence
    const auto spec = ClipFadeSpec::fromPlayListItem(*item);

    // audibleLength/preFileSilence are source seconds; the render happens at
    // the clip's speed
    auto totalSamples          = static_cast<int64>(std::round(spec.audibleLength() / spec.speedRatio * externalSampleRate));
    auto leadingSilenceSamples = static_cast<int64>(std::round(spec.preFileSilence() / spec.speedRatio * externalSampleRate));
    auto voiceSamples          = totalSamples - leadingSilenceSamples;

    AudioBuffer<float> buffer(config->numChannels, config->blockSize);
    AudioSourceChannelInfo info (&buffer, 0, config->blockSize);

    // one channel: a voice renders its channel into channel 0
    // (VoiceSource::getNextAudioBlock), addVoice puts it where it belongs
    AudioBuffer<float> audioBusBuffer(1, config->blockSize);
    juce::AudioSourceChannelInfo audioBusInfo (&audioBusBuffer, info.startSample, info.numSamples);

    const auto addVoice = [&info, &audioBusBuffer] (const VoiceSource& source)
    {
        const auto channel = source.getDestinationChannel();
        if (channel >= 0 && channel < info.buffer->getNumChannels())
            info.buffer->addFrom(channel, info.startSample, audioBusBuffer.getReadPointer(0), info.numSamples);
    };

    for (auto source : config->playListItem->getVoiceSources()) {
        source->prepareToPlay(config->blockSize, config->sampleRate);
        source->setSpeedRatio(spec.speedRatio);
        source->setStretchMode(spec.stretchMode);
        source->schedulePosition(spec.voiceFileStart(), 0);
        source->scheduleDurationSamples(static_cast<int>(voiceSamples));
        source->configureDynamics(config->playListItem);
        // snap the gain smoother - otherwise the export starts with a
        // 10 ms gain swell (the live scheduler does the same)
        source->resetClipGain();
        source->applyChannelMapping(false);
        source->start();
    }

    int64 samplesWritten = 0;
    bool written = true; // stays true only while every write succeeds

    // leading silence for the pre-file part of a head extension
    buffer.clear();
    auto silenceRemaining = leadingSilenceSamples;
    while (silenceRemaining > 0 && !config->userCanceled) {
        auto numSilence = static_cast<int>(juce::jmin(silenceRemaining, static_cast<int64>(config->blockSize)));
        written &= writer->writeFromAudioSampleBuffer(buffer, 0, numSilence);
        samplesWritten += numSilence;
        silenceRemaining -= numSilence;
    }

    auto renderBlock = [&] (int numSamples)
    {
        info.numSamples = numSamples;
        info.clearActiveBufferRegion();

        audioBusInfo.numSamples = numSamples;
        audioBusInfo.clearActiveBufferRegion();
        for (auto source : config->playListItem->getVoiceSources()) {
            source->getNextAudioBlock(audioBusInfo);
            addVoice(*source);
        }

        written &= writer->writeFromAudioSampleBuffer(*info.buffer, info.startSample, info.numSamples);
    };

    samplesWritten += renderInBlocks(voiceSamples, config->blockSize, renderBlock,
                                     [&] (int64 i, int64 numBlocks)
                                     {
                                         config->progress = i / (double)numBlocks;
                                         if (callback)
                                             callback();
                                     },
                                     [&] { return config->userCanceled; });

    jassert(config->userCanceled || samplesWritten == totalSamples);

    return written;
}

bool PlayListScheduler::bounceProject(juce::AudioFormatWriter* writer,
                                     std::shared_ptr<ExportAudioConfig> config,
                                     std::function<void ()> callback)
{
    jassert(config->playListItem == nullptr);

    // same guard as the live callback: the offline render runs the same
    // voices, whose fades and filters decay into denormal territory
    juce::ScopedNoDenormals noDenormals;

    // Run the commands still queued for the audio thread before any voice
    // starts: a stopAllVoices from the previous bounce (or from stopping the
    // transport just before exporting) would otherwise run inside the first
    // rendered block - after process() has started the voices - and fade it
    // out to silence. Safe here: the exporter bypasses the device callback,
    // so this thread is the only one draining the queue.
    audioBusInterface->invokeCommands();

    // the inserts start the bounce from rest, as the voices do: no
    // envelope, delay line or bypass crossfade carried over from live
    // playback or the previous bounce, so two bounces of one project are
    // the same file
    audioBusInterface->resetInserts();

    // remember last position. The bounce bypasses the device, so whether
    // Link reports playing says nothing about it - and right after a Stop
    // Link still does for a moment, which would keep setAbsoluteStartPosition
    // from moving the transport and render from where playback stopped
    auto lastPosition = getAbsolutePosition(audium::clocks);

    // an export is the arrangement from start to end, not what playback
    // would do: with the loop left on, the render wrapped at the loop's end
    // and repeated the loop range for the rest of the file (#346)
    transportLoop->setLoopSuspended(! config->followLoop);

    moveTransportTo(tempoProvider->secondsToClocks(std::max(0.0, config->positionSeconds)));

    // multichannel bounce wants one file channel per bus channel, not the live
    // output routing; mono/stereo bounce renders the routed mix as heard live
    audioBusInterface->setStemExport(config->numChannels > 2);

    startPlaying();
    
    jassert((int)config->sampleRate == (int)externalSampleRate);
    const auto toProjectEnd = config->lengthSeconds <= 0.0;
    auto length         = getTotalLength(audium::seconds) - config->positionSeconds;
    if (! toProjectEnd)
        length = config->lengthSeconds;
    auto totalSamples   = static_cast<int64>(length * externalSampleRate);

    // the tempo as it is now, before the first block publishes it: an effect
    // that keeps time by it (a delay in note values) is asked for its tail next
    publishRenderTransport(false, nullptr);

    // the chains ring out after the last clip (a delay's echoes): a bounce
    // to the project's end runs on for that, an explicit length is kept
    if (toProjectEnd && config->includeEffectTails)
        totalSamples += static_cast<int64>(std::ceil(audioBusInterface->getEffectTailSeconds() * externalSampleRate));

    // the renderer's output is as late as its latency compensation says
    // (the main mix's figure, or the stems' for a stem export): the first
    // samples it hands out belong before the start and are dropped, and the
    // render runs on by as many so the file still ends where it should
    const auto latencySamples = static_cast<int64>(audioBusInterface->getOutputLatencySamples());
    auto samplesToDrop = latencySamples;
    
    auto positionBeats = TempoProvider::clocksToBeats(getAbsolutePosition(audium::clocks));
    
    AudioBuffer<float> outBuffer(config->numChannels, config->blockSize);
    AudioBuffer<float> inBuffer(config->numChannels, config->blockSize);
    
    juce::dsp::AudioBlock<float> outBlock (outBuffer);
    juce::dsp::AudioBlock<float> inBlock (inBuffer);
    
    bool written = true; // stays true only while every write succeeds
    int64 samplesWritten = 0;
    auto renderBlock = [&] (int numSamples)
    {
        const auto clocksThisBuffer = tempoProvider->secondsToClocks(static_cast<double>(numSamples) / externalSampleRate);
        const auto beatsThisBuffer = TempoProvider::clocksToBeats(clocksThisBuffer);
        
        juce::dsp::ProcessContextNonReplacing<float> context (inBlock, outBlock);
        inBlock.clear();
        outBlock.clear();
        process(context, true, positionBeats, numSamples);
        positionBeats += beatsThisBuffer;

        const auto dropped = static_cast<int>(std::min<int64>(samplesToDrop, numSamples));
        samplesToDrop -= dropped;
        if (dropped < numSamples) {
            written &= writer->writeFromAudioSampleBuffer(outBuffer, dropped, numSamples - dropped);
            samplesWritten += numSamples - dropped;
        }
    };

    const auto samplesRendered = renderInBlocks(totalSamples + latencySamples, config->blockSize, renderBlock,
                                                [&] (int64 i, int64 numBlocks)
                                                {
                                                    config->progress = i / (double)numBlocks;
                                                    if (callback)
                                                        callback();
                                                },
                                                [&] { return config->userCanceled; });

    jassert(config->userCanceled || samplesRendered == totalSamples + latencySamples);
    jassert(config->userCanceled || samplesWritten == totalSamples);
    juce::ignoreUnused(samplesRendered, samplesWritten);
    
    audioBusInterface->setStemExport(false);

    // and nothing of the bounce stays behind in the chains: live playback
    // picks up with silent delay lines, not with the bounce's last samples
    audioBusInterface->resetInserts();

    transportLoop->setLoopSuspended(false);

    moveTransportTo(lastPosition);
    stopPlaying();

    // the last block published was the bounce's: playing, at its end. The
    // transport stands where it stood before, and that is what a plugin
    // asking between two renders is told
    publishRenderTransport(false, nullptr);

    return written;
}

std::vector<std::shared_ptr<PlayListItem>> PlayListScheduler::getPlayListItems(bool excludeSelectedItems) const
{
    std::vector<std::shared_ptr<PlayListItem>> result;
    for (auto track : audioTrackContainer->getAudioTracks()) {
        
        for (const auto &item : track->getPlayListContainer()->getPlayListItems()) {
            if (excludeSelectedItems && item->isSelected())
                continue;
            
            result.push_back(item);
        }
    }
    return result;
}

void PlayListScheduler::commitPlayListData()
{
    audioClipContainer->clear();
    
    for (auto track : audioTrackContainer->getAudioTracks()) {
        auto clips = track->getDspClipVector();
        for (auto clip : clips) {
            audioClipContainer->push_back(clip);
        }
    }
    
    // commit data: voices before clips so the indices above resolve against
    // the same generation on the audio thread (which pulls in this order too)
    voiceSourceContainer->commit();
    audioClipContainer->commit();
    
    // update channel mapping
    voiceSourceContainer->applyChannelMapping();
    
    // calc total length
    double totalLength = 0.0;
    for (auto track : audioTrackContainer->getAudioTracks()) {
        totalLength = juce::jmax(totalLength, track->getTotalLength(audium::clocks));
    }
    totalLengthClocks = totalLength;
}

bool PlayListScheduler::anyTrackRecordEnabled() const
{
    for (auto track : getAudioTrackContainer()->getAudioTracks())
        if (track->isRecordEnabled())
            return true;
        
    return false;
}

void PlayListScheduler::startRecording(const int channelNumber)
{
    // only start recording one of the tracks is record-enabled
    if (anyTrackRecordEnabled()) {
        
        // a start or a stop that the audio thread has not taken up yet: the
        // transport position is not where the take begins
        if (not (isPlaying() && isPlayingOrStarting())) {
            // record from start position
            data.recordingStartPositionClocks = data.startPositionClocks;
        }
        else {
            // record on the fly so use the current transport position
            data.recordingStartPositionClocks = data.transportPositionClocks;
        }

        // a block's position is the moment it is heard; what it records was
        // performed to the output of an earlier moment: the device's round
        // trip and the renderer's latency compensation before. The take goes
        // where it was played, as far as the timeline's start allows.
        if (externalSampleRate > 0.0) {
            const auto latencySeconds = audioBusInterface->getRecordingLatencySamples() / externalSampleRate;
            data.recordingStartPositionClocks = std::max(0.0, data.recordingStartPositionClocks - tempoProvider->secondsToClocks(latencySeconds));
        }
        
        NullCheckedInvocation::invoke (onRecordingStartedFunction);
        
        data.isRecording = true;
        audioBusInterface->record(true,
                                  channelNumber,
                                  data.recordingStartPositionClocks);
    }
}

void PlayListScheduler::stopRecording(const int channelNumber)
{
    const auto takeWasRunning = data.isRecording;

    // the recorders first: each flushes and closes its file in here
    audioBusInterface->record(false, channelNumber);

    // before the take is finished below: what updates a running take's clips
    // from the processing thread looks at this flag
    if (channelNumber < 0) {
        data.isRecording = false;
        setRecordingArmed(false);
    }
    else if (not audioBusInterface->anyChannelRecording()) {
        data.isRecording = false;
    }

    // The take is finished now, not when the message below arrives: until
    // then another take could start on the channel, and the transport and
    // the loop move on from where this one stopped. Not for a stop that ended
    // no take (a transport that was only armed), and not off the message
    // thread, where a bounce stops the transport: the model is the message
    // thread's, and the message below finishes the take there.
    if (takeWasRunning && juce::MessageManager::existsAndIsCurrentThread())
        NullCheckedInvocation::invoke (onRecordingStoppedFunction);
    
    // async: the finished take's clips are committed for playback and the views re-read
    audioTrackContainer->sendActionMessage(audium::recordingFinishedAction);

}

bool PlayListScheduler::isRecording() const noexcept
{
    return data.isRecording;
}

#if CATCH2_TESTS
void PlayListScheduler::recordFromAudioBuffer(const AudioBuffer<float> &inputBuffer,
                                              double recLengthSeconds)
{
    auto blockSize = 512;
    auto sampleRate = 44100.0;
    
    prepareToPlay(blockSize, sampleRate);
    setAbsoluteStartPosition(0.0, audium::seconds);
    
    // arm for recording
    setRecordingArmed(true);
    auto track = getAudioTrackContainer()->getAudioTrack(0);
    jassert(track);
    track->setRecordEnabled(0, true);
    
    // sync 
    audioBusInterface->invokeCommands();
    
    // go for it:
    startRecording();
    startPlaying();
    
    jassert((int)sampleRate == (int)externalSampleRate);
    auto totalSamples   = static_cast<int64>(recLengthSeconds * sampleRate);
    jassert(totalSamples <= inputBuffer.getNumSamples());
    
    auto positionBeats = TempoProvider::clocksToBeats(getAbsolutePosition(audium::clocks));
    
    AudioBuffer<float> inBuffer(1, blockSize);
    AudioBuffer<float> outBuffer(1, blockSize);
    juce::dsp::AudioBlock<float> inBlock (inBuffer);
    juce::dsp::AudioBlock<float> outBlock (outBuffer);
    
    
    int64 samplesProcessed = 0;
    auto renderBlock = [&] (int numSamples)
    {
        outBlock.clear();

        // the shorter last block runs at its own block size
        if (numSamples != blockSize) {
            blockSize = numSamples;
            prepareToPlay(blockSize, sampleRate);

            inBuffer.setSize(1, blockSize);
            outBuffer.setSize(1, blockSize);
            // need to re-assign
            inBlock = juce::dsp::AudioBlock<float>(inBuffer);
            outBlock = juce::dsp::AudioBlock<float>(outBuffer);
        }

        const auto clocksThisBuffer = tempoProvider->secondsToClocks(static_cast<double>(blockSize) / externalSampleRate);
        const auto beatsThisBuffer = TempoProvider::clocksToBeats(clocksThisBuffer);

        jassert(samplesProcessed + blockSize <= inputBuffer.getNumSamples());
        inBuffer.copyFrom(0, 0, inputBuffer, 0, (int)samplesProcessed, blockSize);

        juce::dsp::ProcessContextNonReplacing<float> context (inBlock, outBlock);
        process(context, true, positionBeats, blockSize);

        positionBeats += beatsThisBuffer;
        samplesProcessed += blockSize;
    };

    renderInBlocks(totalSamples, blockSize, renderBlock,
                   // the threaded writer needs to catch up
                   [] (int64, int64) { juce::Thread::sleep (1); },
                   [] { return false; });
    
    juce::Thread::sleep (1);
    
    jassert(samplesProcessed == totalSamples);
    
    
    stopRecording();
    stopPlaying();
    
    audioBusInterface->invokeCommands();
}
#endif // CATCH2_TESTS

} // namespace audium
