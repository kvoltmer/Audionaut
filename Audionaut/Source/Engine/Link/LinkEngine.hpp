//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

// Make sure to define this before <cmath> is included for Windows
#define _USE_MATH_DEFINES


#include <JuceHeader.h>

#if JUCE_MAC
    #define LINK_PLATFORM_MACOSX 1
#elif JUCE_WINDOWS
    #define LINK_PLATFORM_WINDOWS 1
#elif JUCE_LINUX
    #define LINK_PLATFORM_LINUX 1
#else
    #error "define the LINK_PLATFORM for this platform"
#endif


#include <ableton/Link.hpp>
#include <atomic>
#include <mutex>



namespace audium
{

class LinkEngine
{
public:
    LinkEngine();
    
    ableton::Link* getLink() const { return mLink.get(); }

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
    std::unique_ptr<ableton::Link> mLink;   // before sessionState: it seeds it

    /// Re-captured at the start of every audio callback; a plain value
    /// (seeded in the constructor), since a fresh heap allocation per
    /// callback is not real-time safe. Audio thread only.
    ableton::Link::SessionState sessionState;
  
};


} // namespace audium
