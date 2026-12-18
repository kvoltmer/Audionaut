//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/PlayList/TransportLoop.h"

namespace audium
{

/**
 * Says what the transport does, for a screen reader's user.
 *
 * Playback can be heard. Whether a recording has started, or the transport
 * is only armed, cannot: so a change of playing, recording, armed or loop is
 * said once, when it happens - "Playing", "Stopped", "Recording", "Record
 * armed", "Loop on". Undo and redo are not said: who pressed the key knows.
 *
 * The transport is asked a few times a second and compared with what it
 * was. What is said goes to a sink: by default JUCE's announcement, which
 * speaks only while a screen reader (or another accessibility client) is
 * running; the tests give their own. They may also give the state to read,
 * since playing and recording follow the audio thread, which they have none of.
 */
class TransportAnnouncer final : private juce::Timer
{
public:
    using Sink = std::function<void (const juce::String&)>;

    struct State
    {
        bool playing = false;
        bool recording = false;
        bool armed = false;
        bool loop = false;

        bool operator== (const State&) const = default;
    };

    using Reader = std::function<State()>;

    explicit TransportAnnouncer (std::shared_ptr<PlayListScheduler> scheduler, Sink sink_ = {})
        : TransportAnnouncer (readerOf (std::move (scheduler)), std::move (sink_))
    {
    }

    TransportAnnouncer (Reader reader_, Sink sink_)
        : reader (std::move (reader_)), sink (std::move (sink_))
    {
        if (sink == nullptr)
            sink = [] (const juce::String& text)
            {
                juce::AccessibilityHandler::postAnnouncement (text, juce::AccessibilityHandler::AnnouncementPriority::medium);
            };

        last = reader();
    }

    /// The transport's state as the scheduler has it now.
    static Reader readerOf (std::shared_ptr<PlayListScheduler> scheduler)
    {
        return [scheduler = std::move (scheduler)]
        {
            State state;
            state.playing = scheduler->isPlaying();
            state.recording = scheduler->isRecording();
            state.armed = scheduler->isRecordingArmed();
            if (auto loop = scheduler->getTransportLoop())
                state.loop = loop->isLoopActive();
            return state;
        };
    }

    /// Starts asking the transport by itself. Without it poll() is the caller's to call.
    void start() { startTimerHz (pollsPerSecond); }

    /// Compares the transport with what it was at the last call and says what changed, if anything did.
    void poll()
    {
        const auto now = reader();
        const auto text = describeChange (last, now);
        last = now;

        if (text.isNotEmpty())
            say (text);
    }

    /// Says a text of the caller's the same way: the position on request.
    void say (const juce::String& text) const { sink (text); }

    /// What to say for a change from one state to another; empty for none.
    static juce::String describeChange (const State& before, const State& now)
    {
        juce::StringArray parts;

        const auto recordingStarted = now.recording && ! before.recording;

        if (recordingStarted)
            parts.add (TRANS ("Recording"));
        else if (now.playing && ! before.playing && ! now.recording)   // not after "Recording", where playback shows a moment later than the take
            parts.add (TRANS ("Playing"));
        else if (! now.playing && before.playing)
            parts.add (TRANS ("Stopped"));
        else if (! now.recording && before.recording)
            parts.add (TRANS ("Recording stopped"));   // the take ended and playback goes on

        if (now.armed != before.armed && ! recordingStarted)
            parts.add (now.armed ? TRANS ("Record armed") : TRANS ("Record disarmed"));

        if (now.loop != before.loop)
            parts.add (now.loop ? TRANS ("Loop on") : TRANS ("Loop off"));

        return parts.joinIntoString (", ");
    }

private:
    static constexpr int pollsPerSecond = 10;

    void timerCallback() override { poll(); }

    Reader reader;
    Sink sink;
    State last;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransportAnnouncer)
};

} // namespace audium
