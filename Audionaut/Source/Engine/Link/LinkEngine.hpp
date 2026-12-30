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

    void startPlaying();
    void stopPlaying();
    bool isPlaying() const;
    void setTempo(double tempo);
    double quantum() const;
    void setQuantum(double quantum);
    bool isStartStopSyncEnabled() const;
    void setStartStopSyncEnabled(bool enabled);
    void setStartPlayingTime(double beats);

    void enableLink(bool enabled);
    bool isEnabled() const;

    /**
        Link Audio: whether this engine offers its audio to the Link session.
        It takes effect while Link itself is on. Message thread.
    */
    void setLinkAudioEnabled(bool enabled);
    bool isLinkAudioEnabled() const;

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

    
    double mSampleRate;
    std::atomic<std::chrono::microseconds> mOutputLatency;
    EngineData mSharedEngineData;
    EngineData mLockfreeEngineData;
    bool mIsPlaying;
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
