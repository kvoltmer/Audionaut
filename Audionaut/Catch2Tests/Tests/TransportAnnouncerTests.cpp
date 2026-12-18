//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <JuceHeader.h>

#include "Engine/Group/AudioTrack.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/PlayList/TransportLoop.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Provider/TempoProvider.h"
#include "Interface/Accessibility/TransportAnnouncer.h"

#include "TestEngine.h"

using namespace juce;
using audium::TempoProvider;
using audium::TransportAnnouncer;

// What a screen reader's user hears of the transport: its changes, said once
// each, and the position on request. The announcer speaks into a list here
// instead of the system's voice.

SCENARIO ("a position is said as time, bar and beat", "[engine][accessibility][announce]")
{
    const auto tempo = 120.0;   // a beat is half a second, a bar of four is two
    const auto at = [tempo] (double seconds) { return TempoProvider::positionToSpokenString (tempo, TempoProvider::secondsToClocks (tempo, seconds)); };

    THEN ("the start is the first beat of the first bar")
    {
        REQUIRE (at (0.0) == "0 seconds, bar 1 beat 1");
    }

    THEN ("bar and beat count from one, as the header shows them")
    {
        REQUIRE (at (2.0) == "2 seconds, bar 2 beat 1");
        REQUIRE (at (3.5) == "3 seconds, bar 2 beat 4");
        REQUIRE (at (22.0) == "22 seconds, bar 12 beat 1");
    }

    THEN ("one of a unit is said in the singular")
    {
        REQUIRE (at (1.0) == "1 second, bar 1 beat 3");
        REQUIRE (at (61.0) == "1 minute 1 second, bar 31 beat 3");
    }

    THEN ("minutes and hours come in from the first one on")
    {
        REQUIRE (at (83.0) == "1 minute 23 seconds, bar 42 beat 3");
        REQUIRE (at (120.0) == "2 minutes 0 seconds, bar 61 beat 1");
        REQUIRE (at (3600.0 + 2.0 * 60.0 + 3.0) == "1 hour 2 minutes 3 seconds, bar 1862 beat 3");
        REQUIRE (at (2.0 * 3600.0) == "2 hours 0 minutes 0 seconds, bar 3601 beat 1");
    }

    THEN ("a position before the start is the start")
    {
        REQUIRE (TempoProvider::positionToSpokenString (tempo, -5.0) == "0 seconds, bar 1 beat 1");
    }

    THEN ("another tempo moves the bar, not the time")
    {
        REQUIRE (TempoProvider::positionToSpokenString (60.0, TempoProvider::secondsToClocks (60.0, 8.0)) == "8 seconds, bar 3 beat 1");
    }
}

SCENARIO ("a change of the transport is put into words", "[interface][accessibility][announce]")
{
    using State = TransportAnnouncer::State;
    const State stopped;

    THEN ("no change says nothing")
    {
        REQUIRE (TransportAnnouncer::describeChange (stopped, stopped).isEmpty());

        State playing;
        playing.playing = true;
        REQUIRE (TransportAnnouncer::describeChange (playing, playing).isEmpty());
    }

    THEN ("playing and stopping are said")
    {
        State playing;
        playing.playing = true;
        REQUIRE (TransportAnnouncer::describeChange (stopped, playing) == "Playing");
        REQUIRE (TransportAnnouncer::describeChange (playing, stopped) == "Stopped");
    }

    THEN ("arming and disarming are said")
    {
        State armed;
        armed.armed = true;
        REQUIRE (TransportAnnouncer::describeChange (stopped, armed) == "Record armed");
        REQUIRE (TransportAnnouncer::describeChange (armed, stopped) == "Record disarmed");
    }

    THEN ("a take that starts is Recording, not Playing")
    {
        State armed, recording;
        armed.armed = true;
        recording.armed = recording.playing = recording.recording = true;
        REQUIRE (TransportAnnouncer::describeChange (armed, recording) == "Recording");

        AND_THEN ("its end says that the transport stopped, and that it is no longer armed where that went with it")
        {
            REQUIRE (TransportAnnouncer::describeChange (recording, armed) == "Stopped");
            REQUIRE (TransportAnnouncer::describeChange (recording, stopped) == "Stopped, Record disarmed");
        }
    }

    THEN ("a take that ends while playback goes on says so")
    {
        State recording, playing;
        recording.playing = recording.recording = true;
        playing.playing = true;
        REQUIRE (TransportAnnouncer::describeChange (recording, playing) == "Recording stopped");
    }

    THEN ("the loop is said on and off, also together with another change")
    {
        State looping, playingLooped;
        looping.loop = true;
        playingLooped.loop = playingLooped.playing = true;
        REQUIRE (TransportAnnouncer::describeChange (stopped, looping) == "Loop on");
        REQUIRE (TransportAnnouncer::describeChange (looping, stopped) == "Loop off");
        REQUIRE (TransportAnnouncer::describeChange (stopped, playingLooped) == "Playing, Loop on");
    }
}

SCENARIO ("the announcer says each change of the engine's transport once", "[interface][accessibility][announce]")
{
    TestEngine engine;
    engine->getProjectSerializer()->createNewProject (1);
    auto scheduler = engine->getPlayListScheduler();
    scheduler->prepareToPlay (512, 44100.0);
    scheduler->setAbsoluteStartPosition (0.0, audium::seconds);

    StringArray said;
    TransportAnnouncer announcer (scheduler, [&said] (const String& text) { said.add (text); });

    GIVEN ("a transport at rest")
    {
        announcer.poll();
        announcer.poll();

        THEN ("nothing is said, however often it is asked")
        {
            REQUIRE (said.isEmpty());
        }
    }

    WHEN ("recording is armed")
    {
        scheduler->armRecording (true);
        announcer.poll();

        THEN ("that is said once")
        {
            REQUIRE (said == StringArray { "Record armed" });
            announcer.poll();
            announcer.poll();
            REQUIRE (said.size() == 1);
        }
    }

    WHEN ("the loop is switched")
    {
        auto loop = scheduler->getTransportLoop();
        const auto wasOn = loop->isLoopActive();
        loop->setLoopActive (! wasOn);
        announcer.poll();
        loop->setLoopActive (wasOn);
        announcer.poll();

        THEN ("each switch is said")
        {
            REQUIRE (said == (wasOn ? StringArray { "Loop off", "Loop on" } : StringArray { "Loop on", "Loop off" }));
        }
    }

    WHEN ("a text of the caller's is said, the position on request")
    {
        announcer.say (scheduler->getTempoProvider()->positionToSpokenString (scheduler->getAbsolutePosition (audium::clocks)));

        THEN ("it goes the same way")
        {
            REQUIRE (said == StringArray { "0 seconds, bar 1 beat 1" });
        }
    }
}

// Playing and recording follow the audio thread, which a test has none of:
// here the announcer is given the state to read.
SCENARIO ("the announcer follows a take from start to end", "[interface][accessibility][announce]")
{
    TransportAnnouncer::State transport;
    StringArray said;

    GIVEN ("an announcer that came while the transport was at rest")
    {
        TransportAnnouncer announcer ([&transport] { return transport; }, [&said] (const String& text) { said.add (text); });

        WHEN ("recording is armed, the transport started, and the take ended")
        {
            transport.armed = true;
            announcer.poll();

            transport.playing = true;   // playback is there a moment before the take
            announcer.poll();
            transport.recording = true;
            announcer.poll();
            announcer.poll();

            transport = {};   // a stop ends the take and disarms
            announcer.poll();
            announcer.poll();

            THEN ("each step is said once, in its order")
            {
                REQUIRE (said == StringArray { "Record armed", "Playing", "Recording", "Stopped, Record disarmed" });
            }
        }

        WHEN ("the take shows a moment before playback does")
        {
            transport.armed = true;
            announcer.poll();
            transport.recording = true;
            announcer.poll();
            transport.playing = true;
            announcer.poll();

            THEN ("it is a recording, and no Playing follows it")
            {
                REQUIRE (said == StringArray { "Record armed", "Recording" });
            }
        }

        WHEN ("the transport plays and stops")
        {
            transport.playing = true;
            announcer.poll();
            announcer.poll();
            transport.playing = false;
            announcer.poll();

            THEN ("playing and stopping are said")
            {
                REQUIRE (said == StringArray { "Playing", "Stopped" });
            }
        }
    }

    GIVEN ("an announcer that came while the transport was playing")
    {
        transport.playing = true;
        TransportAnnouncer announcer ([&transport] { return transport; }, [&said] (const String& text) { said.add (text); });
        announcer.poll();

        THEN ("it starts from what it finds and says nothing")
        {
            REQUIRE (said.isEmpty());
        }
    }
}
