//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "TestUtils.h"
#include "LiveRenderHarness.h"

#include "Engine/Analysis/AnalysisWorker.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Effects/EffectSlot.h"
#include "Engine/Effects/MixerPlanner.h"
#include "Engine/Effects/PdcDelay.h"
#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Resource/AudioResourceContainer.h"

using namespace audium;
using namespace audium::test;
using Catch::Approx;

// A track that takes another track as its input: what the source plays,
// after its inserts and its fader, is what the taking track monitors and
// records - at the place on the timeline where the source plays it.

namespace
{
constexpr double kSampleRate = 44100.0;
constexpr int kBlockSize = 512;
constexpr double kFileSeconds = 3.0;
constexpr double kStartSeconds = 1.0;
constexpr int kStartSample = 44100;
constexpr double kTakeSeconds = 0.5;
constexpr int kLatency = 480;

/// The ideal latent plugin of the latency tests: its input, `kLatency` samples later, at half the level - so a take shows whether it ran.
class HalvingLatencyEffect final : public Effect
{
public:
    static constexpr const char* typeId = "test:track-input-latency";

    HalvingLatencyEffect() : Effect ({ typeId, "Halving latency" }, noParameters) {}

    void prepare (double, int maxBlockSize, int numChannels) override { line = std::make_unique<PdcDelay> (numChannels, kLatency, maxBlockSize); }
    void reset() noexcept override { if (line != nullptr) line->reset(); }

    void process (juce::dsp::AudioBlock<float>& block) noexcept override
    {
        if (line != nullptr)
            line->process (block);
        block.multiplyBy (0.5f);
    }

    int getLatencySamples() const noexcept override { return kLatency; }

private:
    static constexpr std::array<EffectParameterInfo, 0> noParameters {};
    std::unique_ptr<PdcDelay> line;
};

/// A stereo file, two sines of different pitch, 24-bit.
juce::File writeSourceFile (const juce::File& dir, juce::AudioBuffer<float>& samples)
{
    const auto numSamples = static_cast<int> (kFileSeconds * kSampleRate);
    samples.setSize (2, numSamples);
    for (auto i = 0; i < numSamples; ++i)
    {
        const auto t = i / kSampleRate;
        samples.setSample (0, i, 0.3f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * t)));
        samples.setSample (1, i, 0.2f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 495.0 * t)));
    }

    auto file = dir.getChildFile ("track-input-source.wav");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    REQUIRE (stream != nullptr);
    const auto options = juce::AudioFormatWriterOptions().withSampleRate (kSampleRate).withNumChannels (2).withBitsPerSample (24);
    auto writer = wav.createWriterFor (stream, options);
    REQUIRE (writer != nullptr);
    REQUIRE (writer->writeFromAudioSampleBuffer (samples, 0, numSamples));
    writer = nullptr;

    // as the engine reads it back: rounded to 24 bits
    samples = audioFileToAudioBuffer (file);
    return file;
}

/// The message manager the engines and the planner need, for one scenario.
struct MessageThread
{
    MessageThread()
    {
        juce::MessageManager::getInstance();
        lock = std::make_unique<juce::MessageManagerLock> (juce::Thread::getCurrentThread());
    }
    ~MessageThread()
    {
        lock = nullptr;
        juce::DeletedAtShutdown::deleteAll();
        juce::MessageManager::deleteInstance();
    }
    std::unique_ptr<juce::MessageManagerLock> lock;
};

/**
 * Track 0 ("A") plays a stereo file from the start of the timeline; the
 * tracks after it are empty stereo tracks to record onto.
 */
struct Session
{
    explicit Session (int numEmptyTracks = 1)
    {
        engine = AudiumFactory::createAudiumEngine();
        engine->getAudioResourceContainer()->getAnalysisWorker()->setAutoAnalysisEnabled (false);
        engine->getProjectSerializer()->createNewProject (0);
        auto container = engine->getAudioTrackContainer();
        REQUIRE (container->deleteAudioTrack (container->getAudioTrack (0)));

        const auto file = writeSourceFile (engine->getAudioResourceContainer()->getCurrentAudioFileDirectory(), source);
        REQUIRE (container->addAudioFiles ({ file.getFullPathName() }, 0.0, [] (std::string) {}, false));
        REQUIRE (container->getNumItems() == 1);

        for (auto t = 0; t < numEmptyTracks; ++t)
        {
            auto track = container->createNewAudioTrack (juce::String());
            track->ensureNumChannels (2);
        }

        engine->getPlayListScheduler()->commitPlayListData();
        planner().getRegistry().add ({ HalvingLatencyEffect::typeId, "Halving latency" }, [] { return std::make_unique<HalvingLatencyEffect>(); });
    }

    AudioTrackContainer& tracks() { return *engine->getAudioTrackContainer(); }
    std::shared_ptr<AudioTrack> track (int index) { return tracks().getAudioTrack (index); }
    std::shared_ptr<AudioChannel> channel (int track_, int channel_) { return track (track_)->getChannel (channel_); }
    MixerPlanner& planner() { return *tracks().getMixerPlanner(); }
    int busChannel (int track_, int channel_) { return track (track_)->getChannelOffset() + channel_; }

    std::shared_ptr<AudiumEngine> engine;
    juce::AudioBuffer<float> source;   ///< the file on track 0, as the engine reads it
};

/// What one recording pass left behind.
struct Take
{
    juce::AudioBuffer<float> samples;   ///< the recorded file of the bus channel
    double positionSeconds = 0.0;       ///< where the take goes on the timeline
    juce::AudioBuffer<float> output;    ///< the device output while it ran
};

/**
 * Arms `channel` of `track`, records from kStartSeconds through the live
 * callback with numWorkers pool threads, and returns the take.
 */
Take record (Session& session, int track, int channel, int numWorkers = 0)
{
    auto scheduler = session.engine->getPlayListScheduler();
    auto bus = session.engine->getAudioBusInterface();
    bus->setNumRenderThreads (numWorkers);

    FakeAudioIODevice device (kSampleRate, kBlockSize, 2, 2);
    device.inputLatency = 64;    // a take from a track has no device behind it: these must not show
    device.outputLatency = 128;
    LiveBlockDriver driver (*session.engine, device);

    session.track (track)->setRecordEnabled (channel, true);
    REQUIRE (session.track (track)->isRecordEnabled (channel));
    driver.idle (2);   // the arm command reaches the renderer

    scheduler->setRecordingArmed (true);
    scheduler->setAbsoluteStartPosition (kStartSeconds, audium::seconds);
    scheduler->startRecording();
    scheduler->startPlaying();

    Take take;
    take.output = driver.render (kTakeSeconds);
    REQUIRE (driver.lastIsPlaying());
    driver.stop();

    const auto busChannel = session.busChannel (track, channel);
    take.positionSeconds = scheduler->getTempoProvider()->clocksToSeconds (bus->getRecordingStartPosition (busChannel));
    take.samples = audioFileToAudioBuffer (bus->getRecordedAudioFile (busChannel));

    session.track (track)->setRecordEnabled (channel, false);
    return take;
}

/**
 * The take, placed where it says it goes, is `reference` (a channel of the
 * source file) times `gain`: sample for sample from a little after its
 * start - the voice that plays the source fades in over its first samples.
 */
void requireTakeMatches (const Take& take, const juce::AudioBuffer<float>& reference, int referenceChannel, float gain)
{
    constexpr auto fadeIn = 2048;
    const auto position = static_cast<int> (std::llround (take.positionSeconds * kSampleRate));
    const auto numSamples = take.samples.getNumSamples();
    REQUIRE (numSamples > 4 * fadeIn);
    REQUIRE (position + numSamples <= reference.getNumSamples());

    auto maxDiff = 0.0f;
    auto at = -1;
    for (auto i = fadeIn; i < numSamples; ++i)
    {
        const auto expected = gain * reference.getSample (referenceChannel, position + i);
        const auto diff = std::abs (take.samples.getSample (0, i) - expected);
        if (diff > maxDiff)
        {
            maxDiff = diff;
            at = i;
        }
    }

    CAPTURE (position, maxDiff, at);
    REQUIRE (take.samples.getMagnitude (0, fadeIn, numSamples - fadeIn) > 0.05f * gain);
    REQUIRE (maxDiff < 1.0e-6f);   // a 24-bit file: half a step is 6e-8
}

/// Switches the channel's input monitoring on, as the strip's button does.
void monitor (AudioChannel& channel)
{
    channel.data.monitor = true;
    channel.commitChannelData();
}

void requireSilent (const juce::AudioBuffer<float>& buffer)
{
    REQUIRE (buffer.getNumSamples() > 0);
    REQUIRE (buffer.getMagnitude (0, buffer.getNumSamples()) == 0.0f);
}
}

SCENARIO ("a channel records another track's channel", "[engine][recording][track-input]")
{
    MessageThread messageThread;

    GIVEN ("track B taking channel 0 of track A, whose fader is at one half")
    {
        Session session;
        session.track (0)->setGain (0.5f, 0);
        REQUIRE (session.channel (1, 0)->setInputTrack (0, 0));

        WHEN ("B records from one second")
        {
            const auto take = record (session, 1, 0);

            THEN ("the take is A's channel after its fader, at the position A plays it")
            {
                REQUIRE (take.positionSeconds == Approx (kStartSeconds).epsilon (1.0e-9));
                requireTakeMatches (take, session.source, 0, 0.5f);
            }
        }

        WHEN ("the same is recorded with three render workers")
        {
            const auto serial = record (session, 1, 0, 0);
            const auto pooled = record (session, 1, 0, 3);

            THEN ("the two takes are the same, sample for sample")
            {
                REQUIRE (pooled.positionSeconds == serial.positionSeconds);
                REQUIRE (pooled.samples.getNumSamples() > 0);
                const auto common = std::min (serial.samples.getNumSamples(), pooled.samples.getNumSamples());
                for (auto i = 0; i < common; ++i)
                    if (serial.samples.getSample (0, i) != pooled.samples.getSample (0, i))
                        FAIL ("the takes differ at sample " << i);
                requireTakeMatches (pooled, session.source, 0, 0.5f);
            }
        }

        WHEN ("B is soloed while it records")
        {
            session.track (1)->setSolo (true, 0);
            const auto take = record (session, 1, 0);

            THEN ("the take is the same, and A is not in the mix")
            {
                requireTakeMatches (take, session.source, 0, 0.5f);
                requireSilent (take.output);
            }
        }

        WHEN ("A is muted")
        {
            session.track (0)->setMute (true, 0);
            const auto take = record (session, 1, 0);

            THEN ("the take is silent")
            {
                requireSilent (take.samples);
            }
        }

        WHEN ("A's channel is internal only")
        {
            session.channel (0, 0)->setOutputChannel (AudioChannelData::internalOnly);
            session.channel (0, 1)->setOutputChannel (AudioChannelData::internalOnly);
            const auto take = record (session, 1, 0);

            THEN ("A is out of the mix and the take is intact")
            {
                requireSilent (take.output);
                requireTakeMatches (take, session.source, 0, 0.5f);
            }
        }
    }
}

SCENARIO ("a take recorded from a track includes its inserts and lands where they play", "[engine][recording][track-input][latency]")
{
    MessageThread messageThread;

    GIVEN ("track A with a latent insert that halves the level, and track B taking its channel 1")
    {
        Session session;
        REQUIRE (session.track (0)->getTrackInserts().add (HalvingLatencyEffect::typeId) != nullptr);
        REQUIRE (session.channel (1, 0)->setInputTrack (0, 1));

        // B's own insert is for what B plays and monitors, not for what it records
        REQUIRE (session.track (1)->getTrackInserts().add (HalvingLatencyEffect::typeId) != nullptr);

        WHEN ("B records from one second")
        {
            const auto take = record (session, 1, 0);

            THEN ("the take is placed the latency earlier and holds A through its insert, once")
            {
                REQUIRE (take.positionSeconds == Approx (kStartSeconds - kLatency / kSampleRate).epsilon (1.0e-9));
                requireTakeMatches (take, session.source, 1, 0.5f);
            }
        }
    }
}

SCENARIO ("a channel records a side of another track's stereo output", "[engine][recording][track-input]")
{
    MessageThread messageThread;

    GIVEN ("track A panned hard left and right, track B taking its left and its right")
    {
        Session session;
        session.track (0)->setPan (-1.0f, 0);
        session.track (0)->setPan (1.0f, 1);
        REQUIRE (session.channel (1, 0)->setInputTrack (0, AudioChannelData::trackOutputLeft));
        REQUIRE (session.channel (1, 1)->setInputTrack (0, AudioChannelData::trackOutputRight));

        WHEN ("B records its left channel")
        {
            const auto take = record (session, 1, 0);
            THEN ("the take is A's left side") { requireTakeMatches (take, session.source, 0, 1.0f); }
        }

        WHEN ("B records its right channel")
        {
            const auto take = record (session, 1, 1);
            THEN ("the take is A's right side") { requireTakeMatches (take, session.source, 1, 1.0f); }
        }

        WHEN ("A's right channel goes to a direct out")
        {
            session.channel (0, 1)->setOutputChannel (1);
            const auto take = record (session, 1, 1);
            THEN ("it is not part of the stereo output any more") { requireSilent (take.samples); }
        }
    }
}

SCENARIO ("track inputs chain: a track records a track that monitors a third", "[engine][recording][track-input]")
{
    MessageThread messageThread;

    GIVEN ("A into B, monitored, and B into C")
    {
        Session session (2);
        REQUIRE (session.channel (1, 0)->setInputTrack (0, 0));
        monitor (*session.channel (1, 0));
        session.track (1)->setGain (0.5f, 0);
        REQUIRE (session.channel (2, 0)->setInputTrack (1, 0));

        THEN ("the plan renders them one after the other")
        {
            session.planner().prepare (kSampleRate, kBlockSize);
            const auto& plan = *session.planner().getPlans().getCurrent();
            REQUIRE (plan.numLevels == 3);
            REQUIRE (plan.tracks[0].level == 0);
            REQUIRE (plan.tracks[1].level == 1);
            REQUIRE (plan.tracks[2].level == 2);
        }

        for (const auto numWorkers : { 0, 3 })
        {
            WHEN ("C records with " + std::to_string (numWorkers) + " render workers")
            {
                const auto take = record (session, 2, 0, numWorkers);
                THEN ("the take is A through B's fader") { requireTakeMatches (take, session.source, 0, 0.5f); }
            }
        }
    }
}

SCENARIO ("track inputs cannot form a loop, and follow the tracks they point at", "[engine][track-input]")
{
    MessageThread messageThread;

    GIVEN ("three tracks, B taking A and C taking B")
    {
        Session session (2);
        REQUIRE (session.channel (1, 0)->setInputTrack (0, 0));
        REQUIRE (session.channel (2, 0)->setInputTrack (1, AudioChannelData::trackOutputLeft));

        THEN ("a track cannot take itself, a track it feeds, or a source that is not there")
        {
            REQUIRE_FALSE (session.channel (0, 0)->setInputTrack (0, 0));
            REQUIRE_FALSE (session.channel (0, 0)->setInputTrack (1, 0));
            REQUIRE_FALSE (session.channel (0, 0)->setInputTrack (2, 0));
            REQUIRE_FALSE (session.channel (1, 1)->setInputTrack (7, 0));
            REQUIRE_FALSE (session.channel (1, 1)->setInputTrack (0, 5));
            REQUIRE_FALSE (session.channel (0, 0)->data.hasTrackInput());
        }

        THEN ("a hardware input takes the track's place")
        {
            session.channel (1, 0)->setInputChannel (1);
            REQUIRE_FALSE (session.channel (1, 0)->data.hasTrackInput());
            REQUIRE (session.channel (1, 0)->data.inputChannel == 1);
        }

        WHEN ("the project state is written and read back")
        {
            json state;
            REQUIRE (session.tracks().writeToJson (state));
            session.channel (1, 0)->setInputChannel (-1);
            REQUIRE (session.tracks().restoreFromJson (state, false));

            THEN ("the inputs are back, in the model and in the plan the renderer follows")
            {
                // B's channel tapped on its own, and A's stereo output as a pair
                REQUIRE (session.planner().getPlans().getCurrent()->numTapChannels == 3);
                REQUIRE (session.planner().getPlans().getCurrent()->numLevels == 3);
                REQUIRE (session.channel (1, 0)->data.inputTrack == 0);
                REQUIRE (session.channel (1, 0)->data.inputTrackChannel == 0);
                REQUIRE (session.channel (2, 0)->data.inputTrack == 1);
                REQUIRE (session.channel (2, 0)->data.inputTrackChannel == AudioChannelData::trackOutputLeft);
                REQUIRE_FALSE (session.channel (0, 0)->data.hasTrackInput());
            }
        }

        WHEN ("A is removed")
        {
            REQUIRE (session.tracks().deleteAudioTrack (session.track (0)));

            THEN ("B, now track 0, has lost its source, and C follows B up")
            {
                REQUIRE_FALSE (session.channel (0, 0)->data.hasTrackInput());
                REQUIRE (session.channel (1, 0)->data.inputTrack == 0);
                REQUIRE (session.channel (1, 0)->data.inputTrackChannel == AudioChannelData::trackOutputLeft);
                REQUIRE (session.engine->getAudioBusInterface()->getChannelData (session.busChannel (1, 0)).inputTrack == 0);
            }
        }

        WHEN ("A's channel 0 is removed")
        {
            REQUIRE (session.channel (2, 1)->setInputTrack (0, 1));
            REQUIRE (session.track (0)->deleteChannel (session.channel (0, 0).get()));

            THEN ("the input from it is gone, the one from the channel behind it moves down")
            {
                REQUIRE_FALSE (session.channel (1, 0)->data.hasTrackInput());
                REQUIRE (session.channel (2, 1)->data.inputTrack == 0);
                REQUIRE (session.channel (2, 1)->data.inputTrackChannel == 0);
            }
        }
    }

    GIVEN ("a project state with a loop of inputs, as only a file edited by hand holds")
    {
        Session session;
        REQUIRE (session.channel (1, 0)->setInputTrack (0, 0));
        session.channel (0, 0)->data.inputTrack = 1;   // past the check
        session.channel (0, 0)->data.inputTrackChannel = 0;
        session.channel (0, 0)->commitChannelData();
        session.planner().requestRebuild();

        WHEN ("it plays and records")
        {
            const auto take = record (session, 1, 0);

            THEN ("neither track takes the other: the take is silent, the mix plays on")
            {
                const auto& plan = *session.planner().getPlans().getCurrent();
                REQUIRE (plan.numTapChannels == 0);
                requireSilent (take.samples);
                REQUIRE (take.output.getMagnitude (0, take.output.getNumSamples()) > 0.05f);
            }
        }
    }
}

SCENARIO ("a bounce takes no track input, like no hardware input", "[engine][track-input][export]")
{
    MessageThread messageThread;

    GIVEN ("track B monitoring track A")
    {
        Session session;
        const auto plain = bounceProject (*session.engine, 0.0, kTakeSeconds, kBlockSize, kSampleRate, 2);

        REQUIRE (session.channel (1, 0)->setInputTrack (0, 0));
        monitor (*session.channel (1, 0));

        WHEN ("the project is bounced")
        {
            const auto bounced = bounceProject (*session.engine, 0.0, kTakeSeconds, kBlockSize, kSampleRate, 2);

            THEN ("it is the bounce without the input")
            {
                const auto diff = compareBuffers (bounced, plain, 0.0f);
                CAPTURE (diff.maxAbs, diff.atSample, diff.atChannel);
                REQUIRE (diff.firstOverTolerance == -1);
                REQUIRE (diff.referenceMagnitude > 0.05f);
            }
        }
    }
}
