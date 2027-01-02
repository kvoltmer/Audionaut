//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include "LinkLibrary.h"
#include "LinkAudioSend.h"

#include <atomic>
#include <mutex>



namespace audium
{

class LinkEngine
{
public:
    LinkEngine();
    
    ableton::LinkAudio* getLink() const { return mLink.get(); }

    /**
        Asks for the transport to start at this beat of the arrangement. The
        beat and the request reach the audio thread together: handed over one
        after the other, a block falling between them started the transport
        from no beat at all.
    */
    void startPlaying(double beatAtStart);
    void stopPlaying();
    bool isPlaying() const;
    void setTempo(double tempo);
    double quantum() const;
    void setQuantum(double quantum);
    bool isStartStopSyncEnabled() const;
    void setStartStopSyncEnabled(bool enabled);

    void enableLink(bool enabled);
    bool isEnabled() const;

    /**
        Link Audio: whether this engine offers its audio to the Link session.
        It takes effect while Link itself is on. Message thread.
    */
    void setLinkAudioEnabled(bool enabled);
    bool isLinkAudioEnabled() const;

    /// Called from setLinkAudioEnabled, on its thread: the channels besides the main mix come and go with the switch.
    std::function<void()> onLinkAudioEnabledChanged;

    /// The names this engine goes by in a Link Audio session.
    static constexpr const char* peerName = "Audionaut";
    static constexpr const char* mainMixChannelName = "Main";
    int numPeers() const;
public:
    struct EngineData
    {
        double requestedTempo;
        bool requestStart;
        bool requestStop;
        double quantum;
        bool startStopSyncOn;
        double beatAtStartPlayingTime = 0.0;
    };

    void setSampleRate(double sampleRate);
    EngineData pullEngineData();
    
    double beatAtTime(std::chrono::microseconds time,
                      double quantum) const;
    
    /**
        Once per audio block, with the time its first sample is heard: takes
        the pending requests over and captures the session state the block
        is rendered with.

        @return whether the transport runs in this block. After a start it
                does not before the start beat is reached: alone in the
                session that is at once, with peers at the next moment the
                session is at the start beat's place in its bar.
    */
    bool audioCallback(const std::chrono::microseconds hostTime, std::size_t numSamples);

    /** The longest block sendMainMix will be given. Real-time safe. */
    void prepareMainMixSend(int maxFramesPerBlock) noexcept;

    /**
        Offers a block of the main mix to the Link session's listeners, after
        audioCallback of the same block: it goes out with the session state
        that call captured. beatsAtBlockBegin is the beat at the block's first
        sample and quantum the one it was asked with. Audio thread.

        @return whether it went out (see LinkAudioSend::send).
    */
    bool sendMainMix(const juce::dsp::AudioBlock<const float>& mainMix,
                     double beatsAtBlockBegin,
                     double quantum,
                     double sampleRate) noexcept;

    /**
        Offers a block to the listeners of a channel of this session, after
        audioCallback of the same block: with the session state that call
        captured. beatsAtBlockBegin is the beat the block's first sample is
        heard at. Audio thread.

        @return whether it went out (see LinkAudioSend::send).
    */
    bool send(LinkAudioSend& channel,
              const juce::dsp::AudioBlock<const float>& block,
              double beatsAtBlockBegin,
              double quantum,
              double sampleRate) noexcept;

    double mSampleRate;
    std::atomic<std::chrono::microseconds> mOutputLatency;
    EngineData mSharedEngineData;
    EngineData mLockfreeEngineData;
    bool mIsPlaying;
    double mStartBeat = 0.0;            // the beat the running transport started from; audio thread
    bool mAwaitingStartBeat = false;    // started, the start beat is still ahead; audio thread

    /// Link keeps beats in millionths: a start beat counts as reached this close to it.
    static constexpr double startBeatTolerance = 1.0e-5;
    std::mutex mEngineDataGuard;

    static constexpr double beat_length = 1.;
    
private:
    std::unique_ptr<ableton::LinkAudio> mLink;   // before sessionState: it seeds it

    /// Re-captured at the start of every audio callback; a plain value
    /// (seeded in the constructor), since a fresh heap allocation per
    /// callback is not real-time safe. Audio thread only.
    ableton::LinkAudio::SessionState sessionState;

    LinkAudioSend mainMixSend;   // after mLink: its channel lives in that session
  
};


} // namespace audium
