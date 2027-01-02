#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/Playback/MeterLevel.h"

#include "TestUtils.h"

using namespace audium;
using namespace juce;

namespace
{
constexpr auto kSampleRate = 48000.0;
constexpr auto kBlockSize = 512;

// blocks a peak is kept for, its own block included
constexpr auto kBlocksHeld = 5;   // 0.05 s at 48 kHz are 2400 samples: more than 4 blocks of 512, less than 5
}

SCENARIO("the level a meter reads keeps a peak for a moment", "[engine][meter]")
{
    GIVEN("a meter level at 48 kHz, fed blocks of 512 samples")
    {
        MeterLevel level;
        level.prepare(kSampleRate);

        THEN("it reads nothing before a block came")
        {
            REQUIRE(level.get() == 0.0f);
        }

        WHEN("one block with a click is followed by silent blocks")
        {
            level.push(0.9f, kBlockSize);

            THEN("the click is still read after the blocks a meter lets pass between two readings")
            {
                for (auto block = 1; block < kBlocksHeld; ++block) {
                    level.push(0.0f, kBlockSize);
                    REQUIRE(level.get() == 0.9f);
                }

                AND_THEN("the level is the silence's once the hold time has passed")
                {
                    level.push(0.0f, kBlockSize);
                    REQUIRE(level.get() == 0.0f);
                }
            }
        }

        WHEN("a higher peak follows a kept one")
        {
            level.push(0.3f, kBlockSize);
            level.push(0.8f, kBlockSize);

            THEN("it is read at once, and kept for its own time")
            {
                REQUIRE(level.get() == 0.8f);

                for (auto block = 1; block < kBlocksHeld; ++block)
                    level.push(0.1f, kBlockSize);
                REQUIRE(level.get() == 0.8f);

                level.push(0.1f, kBlockSize);
                REQUIRE(level.get() == 0.1f);
            }
        }

        WHEN("a lower peak follows within the hold time")
        {
            level.push(0.8f, kBlockSize);
            level.push(0.3f, kBlockSize);

            THEN("the kept one is read")
            {
                REQUIRE(level.get() == 0.8f);
            }
        }

        WHEN("it is prepared again")
        {
            level.push(0.8f, kBlockSize);
            level.prepare(kSampleRate);

            THEN("nothing is kept")
            {
                REQUIRE(level.get() == 0.0f);
            }
        }
    }

    GIVEN("a block that only swings below zero")
    {
        THEN("its peak is the magnitude of the lowest sample")
        {
            REQUIRE(MeterLevel::peakOf(-0.7f, -0.1f) == Catch::Approx(0.7f));
            REQUIRE(MeterLevel::peakOf(-0.2f, 0.5f) == Catch::Approx(0.5f));
            REQUIRE(MeterLevel::peakOf(-0.25, 0.125) == Catch::Approx(0.25f));
        }
    }
}

SCENARIO("a click shorter than a block stays on the meters", "[engine][meter]")
{
    GIVEN("a bus channel that monitors a hardware input, rendered in blocks of 512 samples")
    {
        auto engine = AudiumFactory::createAudiumEngine();
        engine->getProjectSerializer()->createNewProject(1);
        auto bus = engine->getPlayListScheduler()->getAudioBusInterface();
        bus->setNumAudioBusChannels(1);

        AudioChannelData d;
        d.channelNumber = 0;
        d.monitor = true;
        d.record = true;
        d.inputChannel = 0;
        bus->setChannelData(0, d);

        bus->prepareToPlay(kBlockSize, kSampleRate);

        AudioBuffer<float> inBuffer(1, kBlockSize);
        AudioBuffer<float> outBuffer(2, kBlockSize);

        auto render = [&]
        {
            outBuffer.clear();
            dsp::AudioBlock<const float> inBlock(inBuffer);
            dsp::AudioBlock<float> outBlock(outBuffer);
            dsp::ProcessContextNonReplacing<float> context(inBlock, outBlock);
            bus->process(context);
        };

        WHEN("one block carries a click that swings below zero, and silence follows")
        {
            inBuffer.clear();
            for (auto s = 100; s < 340; ++s)
                inBuffer.setSample(0, s, -0.5f);
            render();

            inBuffer.clear();

            THEN("channel, recording and main level show it for the next blocks, then fall to silence")
            {
                for (auto block = 1; block < kBlocksHeld; ++block) {
                    render();
                    REQUIRE(bus->getChannelLevel(0) == Catch::Approx(0.5f));
                    REQUIRE(bus->getRecordingLevel(0) == Catch::Approx(0.5f));
                    REQUIRE(bus->getMasterLevel(0) > 0.1f);
                }

                render();
                REQUIRE(bus->getChannelLevel(0) == Catch::Approx(0.0f).margin(1.0e-6));
                REQUIRE(bus->getRecordingLevel(0) == Catch::Approx(0.0f).margin(1.0e-6));
                REQUIRE(bus->getMasterLevel(0) == Catch::Approx(0.0f).margin(1.0e-6));
            }
        }
    }
}
