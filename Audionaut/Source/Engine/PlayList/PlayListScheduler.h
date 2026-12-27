//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once
#include <optional>

#include <JuceHeader.h>
#include <farbot/fifo.hpp>

#include "Engine/TimeContext.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Link/LinkEngine.hpp"
#include "Engine/PlayList/PlayListSchedulerData.h"
#include "Engine/Core/AudioClipContainer.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Export/ExportAudioConfig.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/PlayList/TransportLoop.h"
#include "Engine/Playback/RenderTransport.h"

namespace audium {

class PlayListContainer;
class PlayListItem;
class VoiceSourceContainer;
struct ClipFadeSpec;
class AudioResourceContainer;
class Playback;
class DspClip;

/**
 * \class PlayListScheduler
 * \brief Manages the scheduling and playback of playlist items in an audio application.
 *
 * The `PlayListScheduler` class is responsible for handling the sequencing, playback,
 * and management of playlist items across multiple audio tracks. It integrates with
 * various components such as tempo providers, transport sources, and playback engines
 * to ensure synchronized audio playback. The class also supports editing modes,
 * transport following, and exporting audio to files.
 */
class PlayListScheduler : public juce::ChangeListener
{
    
    
public:
    PlayListScheduler(std::shared_ptr<AudioTrackContainer> audioTrackContainer_,
                      std::shared_ptr<AudioResourceContainer> audioResourceContainer_,
                      std::shared_ptr<TempoProvider> tempoProvider_,
                      std::shared_ptr<audium::LinkEngine> linkEngine_,
                      std::shared_ptr<audium::AudioClipContainer> audioClipContainer_,
                      std::shared_ptr<VoiceSourceContainer> voiceSourceContainer_,
                      std::shared_ptr<audium::Playback> playback_,
                      std::shared_ptr<AudioBusInterface> audioBusInterface_,
                      std::shared_ptr<TransportLoop> transportLoop_,
                      std::shared_ptr<RenderTransport> renderTransport_) :
        audioTrackContainer(audioTrackContainer_),
        audioResourceContainer(audioResourceContainer_),
        tempoProvider(tempoProvider_),
        linkEngine(linkEngine_),
        audioClipContainer(audioClipContainer_),
        voiceSourceContainer(voiceSourceContainer_),
        playback(playback_),
        audioBusInterface(audioBusInterface_),
        transportLoop(transportLoop_),
        renderTransport(renderTransport_)
    {        
        audioTrackContainer->addChangeListener(this);
    }
    
    ~PlayListScheduler() override
    {
        audioTrackContainer->removeChangeListener(this);
    }
    
    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        commitPlayListData();
    }
    
    void prepareToPlay(int samplesPerBlockExpected, double sampleRate);
    
    /// The file position (seconds) a voice for the clip starts from when
    /// the transport is at transportPosition - what scheduleClip seeks to,
    /// and what the standby prime targets ahead of a loop wrap.
    static double restartFilePosition(const audium::DspClip &clip,
                                      const ClipFadeSpec &spec,
                                      double transportPosition);

    /// Runs the standby prime of a stretched voice over the blocks before
    /// its next start - the clip's start or the loop wrap, whichever is
    /// nearer; a no-op outside that window or for other clips.
    void primeStandbyForUpcomingStart(const audium::DspClip &clip,
                                      VoiceSource* voiceSource,
                                      double transportPosition,
                                      const TransportLoop::LoopResult &loopResult,
                                      int numSamples);

    /// Primes, whole and on the calling (message) thread, the standbys of
    /// the stretched clips the first block after play start will schedule.
    void primeStandbyAtPlayStart();

    bool scheduleClip(const audium::DspClip &clip,
                      VoiceSource* voiceSource,
                      double transportPosition,
                      int sampleOffset,
                      int numSamples);
    
    void startPlaying();
    void stopPlaying();
    bool isPlaying() const;

    /// Stops the transport, and a take with it, and puts it at positionClocks.
    /// The stop reaches the audio thread with its next block and that thread
    /// writes the play position until then, so this waits for it (briefly,
    /// and not at all when nothing plays) before it moves the transport.
    /// Message thread.
    void stopPlayingAt(double positionClocks);

    /// Whether the transport plays or is about to. A start or a stop asked
    /// for here reaches Link's session with the audio thread's next block;
    /// until then isPlaying() still says what was, and this what was asked.
    /// Message thread.
    bool isPlayingOrStarting() const;

    /// The play button: starts the transport, and with it the take when the
    /// transport is armed and a channel is record-enabled - as one undo step.
    /// @return False when it plays already.
    bool startTransport();
    void setFollowTransport(bool enable) { data.followTransport = enable; }
    bool getFollowTransport() const { return data.followTransport; }
    
    void setCurrentPositionAtPlayListItemIndex(std::shared_ptr<AudioTrack> track, int playListItemIndex);
    int getPlayListItemIndexAtCurrentPosition(std::shared_ptr<AudioTrack> track);
    double getPlayListItemProgress(std::shared_ptr<AudioTrack> track, int playListItemIndex) const;
    
    void setAbsoluteStartPosition(double newPosition, audium::TimeContextType context);
    double getAbsoluteStartPosition(audium::TimeContextType context) const;
    double getAbsolutePosition(audium::TimeContextType context) const;
    
    template <typename ProcessContext>
    void process (const ProcessContext& context, bool isPlaying, double beats, int numSamples) noexcept
    {
        // the published count, never the track/channel vectors: the message
        // thread grows and shrinks those underneath this callback
        audioBusInterface->setNumAudioBusChannels(audioTrackContainer->getPublishedNumAudioTrackChannels());

        if (isPlaying &&
            beats >= 0.0) {
            
            auto pos = tempoProvider->beatsToSeconds(beats);
            
            auto loopResult = transportLoop->processLoop(pos, numSamples, audium::seconds);
            
            if (loopResult.context == audium::seconds)
                data.transportPositionClocks = tempoProvider->secondsToClocks(loopResult.positionResult);
            else
                data.transportPositionClocks = loopResult.positionResult;
            
            process(data.transportPositionClocks, numSamples, loopResult);

            // what the block's effects are told about the transport: a
            // plugin asks for it from inside the render
            publishRenderTransport(true, &loopResult);
        }
        else {
            // Stopped, nothing renders - but take the snapshots over anyway.
            // Every edit retires the voice sources of the clips it rebuilt,
            // and they are released only once this thread has pulled a
            // snapshot without them. Left to the next play, a stopped
            // editing session kept every retired chain alive (#204).
            pullSnapshots();

            // ... and the loop as it is now: processLoop() takes it over
            // only while playing
            transportLoop->takeOverLoopData();
            publishRenderTransport(false, nullptr);
        }
        
        audioBusInterface->process(context);
    }
        
    double getTotalLength(audium::TimeContextType context, bool addOverhead = false) const;
    
    /** Renders the config's playlist item into the writer.
        @return False when a write to the file failed. */
    bool bouncePlayListItem(juce::AudioFormatWriter* writer,
                            std::shared_ptr<ExportAudioConfig> config,
                            std::function<void ()> callback);

    /** Renders the project (from the config's position) into the writer.
        @return False when a write to the file failed. */
    bool bounceProject(juce::AudioFormatWriter* writer,
                      std::shared_ptr<ExportAudioConfig> config,
                      std::function<void ()> callback);
    
    std::shared_ptr<audium::LinkEngine> getLinkEngine() const { return linkEngine; }

    /// Message thread: tells the effects the tempo as it is now, without waiting for a render to
    /// publish it (see RenderTransport::publishTempo). Called where a project's tempo is read.
    void publishTempo() noexcept
    {
        if (renderTransport != nullptr)
            renderTransport->publishTempo(tempoProvider->getTempo());
    }

    std::shared_ptr<TempoProvider> getTempoProvider() const { return tempoProvider; }
    std::shared_ptr<Playback> getPlayback() const { return playback; }
    const std::shared_ptr<AudioBusInterface>& getAudioBusInterface() const noexcept { return audioBusInterface; }   ///< by reference: read on the audio thread too
    std::shared_ptr<TransportLoop> getTransportLoop() const { return transportLoop; }
    std::shared_ptr<AudioTrackContainer> getAudioTrackContainer() const { return audioTrackContainer; } 
    
    std::vector<std::shared_ptr<PlayListItem>> getPlayListItems(bool excludeSelectedItems = true) const;
    
    void commitPlayListData();
    
    // recording
    bool anyTrackRecordEnabled() const;
    void startRecording(const int channelNumber = -1);
    void stopRecording(const int channelNumber = -1);
    bool isRecordingArmed() const noexcept { return data.isRecordingArmed; }
    void setRecordingArmed(bool bArmed) { data.isRecordingArmed = bArmed; }

    /// The record button switched on: arms the transport, and on a running
    /// one starts the take at once, as one undo step.
    void armRecording();

    /// The record button switched off: disarms the transport, and ends a
    /// running take where it is - the transport plays on.
    void disarmRecording();
    
    bool isRecording() const noexcept;
    
#if CATCH2_TESTS
    void recordFromAudioBuffer(const AudioBuffer<float> &inBuffer,
                               double recLengthSeconds);
#endif
    
    PlayListSchedulerData data;

    /// Stretched clips prime a standby stretcher over the blocks before
    /// their start (clip start, loop wrap, play start) instead of inside
    /// that block (see StretchAudioSource::primeStandby). Tests flip it
    /// off to compare.
    std::atomic<bool> standbyPrimingEnabled { true };

    /// How far ahead of a start the standby prime begins, in seconds.
    static constexpr double standbyPrimeHorizonSeconds = 0.25;

    /// Whether an offline render (export, stem separation) is walking the
    /// play list and voice sources right now. The app runs those on a worker
    /// thread behind a modal progress window whose loop keeps dispatching
    /// timers and agent requests, so whatever would rebuild the graph - an
    /// external reload, a hosted agent edit - checks this first and waits
    /// for the render to end.
    bool isOfflineRendering() const noexcept { return offlineRenders.load() > 0; }

    /// Marks an offline render for its lifetime. Nests: the app takes one on
    /// the message thread before it starts the worker, so no reload can slip
    /// in between, and AudioExporter takes one around every bounce.
    class ScopedOfflineRender
    {
    public:
        explicit ScopedOfflineRender (PlayListScheduler& scheduler_) noexcept : scheduler (scheduler_)
        {
            ++scheduler.offlineRenders;
        }

        ~ScopedOfflineRender() noexcept { --scheduler.offlineRenders; }

    private:
        PlayListScheduler& scheduler;

        JUCE_DECLARE_NON_COPYABLE (ScopedOfflineRender)
    };
    
    std::function<void()> onRecordingStartedFunction;

    /// Called by stopRecording() on the message thread, when it ended a
    /// take: once the recorders have closed their files and before it
    /// returns. What finishes the take - its clips' lengths, its files -
    /// does so here, at the position the take stopped at.
    std::function<void()> onRecordingStoppedFunction;
    
private:
    /// Starts the take as the undo step "Record".
    void startRecordingAsUndoableEdit();

    /// The last start or stop asked for, until Link's session shows it.
    struct PlayRequest
    {
        bool playing = false;
        juce::uint32 askedAt = 0;
    };
    mutable std::optional<PlayRequest> playRequest;

    
    /** Puts the transport, its start and the loop's notion of being inside
        it at positionClocks, whatever Link reports about playing. */
    void moveTransportTo(double positionClocks);

    /** Audio thread, stopped transport: takes over the committed voice and
        clip snapshots without rendering, so retired voice sources can be
        released at the next commit (see VoiceSourceContainer::commit). */
    void pullSnapshots() noexcept;

    /// Render thread: publishes where the transport is for the block about
    /// to be rendered (position, tempo, loop) to renderTransport. loopResult
    /// is the playing block's, nullptr while the transport stands.
    void publishRenderTransport(bool playing, const TransportLoop::LoopResult* loopResult) noexcept;

    // process sequencing
    void process(double absolutePosition,
                 int numSamples,
                 const TransportLoop::LoopResult loopResult);
    
    
    /// A fresh clip snapshot reached a playing voice. Only the gain moved:
    /// applied live. A RePitch clip: restarts now (cheap). A Stretch clip
    /// with a standby lane: keeps playing its old alignment until a position
    /// snapshotRestartDeferSeconds ahead while the lane primes for it, so
    /// the restart there only swaps lanes instead of priming in the block.
    void onClipSnapshotChanged(const audium::DspClip& dspClip,
                               VoiceSource* voiceSource,
                               const TransportLoop::LoopResult& loopResult,
                               double transportPosition,
                               int numSamples);
    /// Lands a deferred restart in the block holding its position: the
    /// voice re-seeks mid-block at exactly the primed position (like a loop
    /// wrap), so timing jitter between blocks cannot miss the standby key.
    void restartAtPendingPosition(const audium::DspClip& dspClip,
                                  VoiceSource* voiceSource,
                                  double transportPosition,
                                  int numSamples);
    /// How long a playing Stretch clip keeps its old alignment after its
    /// clip changed while the standby lane primes for the restart.
    static constexpr double snapshotRestartDeferSeconds = 0.05;

    std::shared_ptr<AudioTrackContainer> audioTrackContainer;
    std::shared_ptr<AudioResourceContainer> audioResourceContainer;
    std::shared_ptr<TempoProvider> tempoProvider;
    std::shared_ptr<LinkEngine> linkEngine;
    std::shared_ptr<AudioClipContainer> audioClipContainer;
    std::shared_ptr<VoiceSourceContainer> voiceSourceContainer;
    std::shared_ptr<Playback> playback;
    std::shared_ptr<AudioBusInterface> audioBusInterface;
    std::shared_ptr<TransportLoop> transportLoop;
    std::shared_ptr<RenderTransport> renderTransport;
    
    double externalSampleRate = 0.0;
    
    int bufferSize = 0;
    
    std::atomic<double> totalLengthClocks = 0.0;

    std::atomic<int> offlineRenders { 0 };
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListScheduler)
};

} // namespace audium
