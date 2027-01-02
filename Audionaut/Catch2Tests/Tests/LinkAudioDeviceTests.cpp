#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/Link/LinkAudioDevice.h"
#include "Engine/Link/LinkAudioBusSends.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Effects/AuxBus.h"
#include "Engine/Link/CoreAudioDeviceLatency.h"

#include "TestUtils.h"

#include <chrono>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

using namespace audium;
using namespace juce;

namespace
{
constexpr auto kBlockSize = 64;
constexpr auto kSampleRate = 48000.0;
constexpr auto kInputValue = 0.5f;

// Just enough of an AudioIODevice for audioDeviceAboutToStart: the callback
// itself is driven by hand, the device never runs.
struct FakeDevice : public AudioIODevice
{
    explicit FakeDevice(int numInputs_) :
        AudioIODevice("fake", "fake"), numInputs(numInputs_) {}

    StringArray getOutputChannelNames() override { return { "L", "R" }; }
    StringArray getInputChannelNames() override
    {
        StringArray names;
        for (auto i = 0; i < numInputs; ++i)
            names.add("in " + String(i + 1));
        return names;
    }
    Array<double> getAvailableSampleRates() override { return { kSampleRate }; }
    Array<int> getAvailableBufferSizes() override { return { kBlockSize }; }
    int getDefaultBufferSize() override { return kBlockSize; }
    String open(const BigInteger&, const BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start(AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return false; }
    String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return kBlockSize; }
    double getCurrentSampleRate() override { return kSampleRate; }
    int getCurrentBitDepth() override { return 32; }
    BigInteger getActiveOutputChannels() const override
    {
        BigInteger b; b.setRange(0, 2, true); return b;
    }
    BigInteger getActiveInputChannels() const override
    {
        BigInteger b; b.setRange(0, numInputs, true); return b;
    }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

    int numInputs;
};

struct DeviceHarness
{
    DeviceHarness() :
        engine(AudiumFactory::createAudiumEngine()),
        inBuffer(2, kBlockSize),
        outBuffer(2, kBlockSize)
    {
        engine->getProjectSerializer()->createNewProject(1);
        audioBusInterface = engine->getPlayListScheduler()->getAudioBusInterface();
        device = engine->getLinkAudioDevice();

        // bus channel 0 monitors hardware input 0 (channel data reaches the
        // renderer through the lock-free fifo, pumped synchronously here)
        AudioChannelData d;
        d.channelNumber = 0;
        d.trackId = engine->getAudioTrackContainer()->getAudioTrack(0)->getId();   // as the channel's own data says
        d.monitor = true;
        d.inputChannel = 0;
        audioBusInterface->setChannelData(0, d);

        for (auto c = 0; c < inBuffer.getNumChannels(); ++c)
            for (auto s = 0; s < kBlockSize; ++s)
                inBuffer.setSample(c, s, kInputValue);
    }

    ~DeviceHarness()
    {
        device = nullptr;
        audioBusInterface = nullptr;
        engine = nullptr;
    }

    void runCallback(const float* const* inputs, int numInputs)
    {
        outBuffer.clear();
        device->audioDeviceIOCallbackWithContext(inputs, numInputs,
                                                 outBuffer.getArrayOfWritePointers(),
                                                 outBuffer.getNumChannels(),
                                                 kBlockSize, {});
    }

    float outputLevel() const
    {
        return std::max(outBuffer.getMagnitude(0, 0, kBlockSize),
                        outBuffer.getMagnitude(1, 0, kBlockSize));
    }

    std::shared_ptr<AudiumEngine> engine;
    std::shared_ptr<AudioBusInterface> audioBusInterface;
    std::shared_ptr<LinkAudioDevice> device;
    AudioBuffer<float> inBuffer;
    AudioBuffer<float> outBuffer;
};
} // namespace

// Needs a second Link peer on this machine's network, hence hidden: with
// nobody else in the session a start is never held back.
SCENARIO("playing from a position inside the arrangement in a Link session", "[engine][link][.network]")
{
    using namespace std::chrono_literals;

    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("an engine in a Link session with another peer, the transport at bar 3")
    {
        DeviceHarness harness;
        FakeDevice twoInputs(2);
        harness.device->audioDeviceAboutToStart(&twoInputs);

        auto linkEngine = harness.device->getLinkEngine();
        auto scheduler = harness.engine->getPlayListScheduler();
        auto tempoProvider = scheduler->getTempoProvider();

        const auto blockDuration = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::duration<double>(kBlockSize / kSampleRate));
        auto nextBlock = std::chrono::steady_clock::now();
        auto renderBlock = [&]
        {
            harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);
            nextBlock += blockDuration;
            std::this_thread::sleep_until(nextBlock);
        };

        ableton::Link peer(120.);
        peer.enable(true);
        linkEngine->enableLink(true);

        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (linkEngine->numPeers() == 0 && std::chrono::steady_clock::now() < deadline)
            renderBlock();
        REQUIRE(linkEngine->numPeers() > 0);

        const auto quantum = linkEngine->quantum();
        const auto startBeats = 2.0 * quantum;
        const auto startClocks = tempoProvider->beatsToClocks(startBeats);
        scheduler->setAbsoluteStartPosition(startClocks, audium::clocks);

        WHEN("play is pressed somewhere inside the session's bar")
        {
            // not on the bar line: a quarter of a bar after it at the latest
            while (true)
            {
                renderBlock();
                const auto phase = peer.captureAppSessionState().phaseAtTime(peer.clock().micros(), quantum);
                if (phase > 0.25 * quantum && phase < 0.5 * quantum)
                    break;
            }

            scheduler->startPlaying();

            auto earliest = std::numeric_limits<double>::max();
            auto heldBlocks = 0;
            auto started = false;
            for (auto block = 0; block < 4000 && ! started; ++block)
            {
                renderBlock();
                const auto position = scheduler->getAbsolutePosition(audium::clocks);
                earliest = std::min(earliest, position);
                if (position > startClocks + 1.0)
                    started = true;
                else if (juce::approximatelyEqual(position, startClocks))
                    ++heldBlocks;
            }

            THEN("the transport waits at its position for the session's bar line and goes on from there")
            {
                REQUIRE(started);
                REQUIRE(earliest >= startClocks - 0.01);

                // half a bar at least was left to wait
                const auto halfBarBlocks = 0.5 * quantum * 60.0 / tempoProvider->getTempo() * kSampleRate / kBlockSize;
                REQUIRE(heldBlocks > static_cast<int>(0.9 * halfBarBlocks));

                // ... and the position is on the session's beat: bar 3 fell on a bar line
                const auto beats = tempoProvider->clocksToBeats(scheduler->getAbsolutePosition(audium::clocks));
                const auto phase = peer.captureAppSessionState().phaseAtTime(peer.clock().micros(), quantum);
                auto difference = std::fmod(beats - phase, quantum);
                if (difference > 0.5 * quantum) difference -= quantum;
                if (difference < -0.5 * quantum) difference += quantum;
                REQUIRE(std::abs(difference) < 0.05);
            }
        }
    }
}

SCENARIO("a start alone in the Link session", "[engine][link]")
{
    GIVEN("a Link engine without peers, asked to play from beat 8")
    {
        LinkEngine linkEngine;
        const auto blockDuration = std::chrono::microseconds(1333);
        auto hostTime = linkEngine.getLink()->clock().micros();

        REQUIRE_FALSE(linkEngine.audioCallback(hostTime, kBlockSize));

        linkEngine.startPlaying(8.0);

        THEN("the transport runs from the first block on, at the start beat")
        {
            hostTime += blockDuration;
            REQUIRE(linkEngine.audioCallback(hostTime, kBlockSize));
            REQUIRE(linkEngine.beatAtTime(hostTime, linkEngine.quantum()) == Catch::Approx(8.0).margin(1.0e-5));

            hostTime += blockDuration;
            REQUIRE(linkEngine.audioCallback(hostTime, kBlockSize));
            REQUIRE(linkEngine.beatAtTime(hostTime, linkEngine.quantum()) > 8.0);

            AND_WHEN("it is stopped")
            {
                linkEngine.stopPlaying();
                hostTime += blockDuration;

                THEN("it does not run any more")
                {
                    REQUIRE_FALSE(linkEngine.audioCallback(hostTime, kBlockSize));
                }
            }
        }
    }
}

SCENARIO("switching to an output-only device", "[engine][link][routing]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a monitoring channel fed by a 2-input device")
    {
        DeviceHarness harness;

        FakeDevice twoInputs(2);
        harness.device->audioDeviceAboutToStart(&twoInputs);
        harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

        REQUIRE(harness.audioBusInterface->getChannelLevel(0) == Catch::Approx(kInputValue));
        REQUIRE(harness.outputLevel() > 0.f);

        WHEN("the device changes to one without inputs")
        {
            FakeDevice noInputs(0);
            harness.device->audioDeviceAboutToStart(&noInputs);
            harness.runCallback(nullptr, 0);

            THEN("the monitored channel and the output fall silent instead of "
                 "replaying the previous device's last block")
            {
                REQUIRE(harness.audioBusInterface->getChannelLevel(0) == Catch::Approx(0.f));
                REQUIRE(harness.outputLevel() == Catch::Approx(0.f));
            }
        }
    }
}

SCENARIO("when a block of the device callback is heard", "[engine][link]")
{
    using namespace std::chrono;

    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a started device and a block that leaves for it a second from now")
    {
        DeviceHarness harness;
        FakeDevice device(2);
        harness.device->audioDeviceAboutToStart(&device);

        const auto now = harness.device->getLinkEngine()->getLink()->clock().micros();

        const auto outputTime = now + std::chrono::seconds(1);
        const auto outputTimeNs = static_cast<uint64_t>(duration_cast<nanoseconds>(outputTime).count());
        AudioIODeviceCallbackContext stamped;
        stamped.hostTimeNs = &outputTimeNs;

        WHEN("the device stamps the block with its output time and what comes after that time is known")
        {
            harness.device->setLatencyAfterOutputTime(microseconds(1250));

            THEN("the block is heard that much after its output time, whenever the callback runs")
            {
                REQUIRE(harness.device->timeBlockIsHeard(stamped) == outputTime + microseconds(1250));
            }
        }

        WHEN("what comes after the output time is not known")
        {
            THEN("the block is taken to be heard when the callback runs, plus the latency the device reports")
            {
                const auto heard = harness.device->timeBlockIsHeard(stamped);
                REQUIRE(heard >= now);
                REQUIRE(heard < now + milliseconds(500));
            }
        }

        WHEN("the device gives no output time")
        {
            harness.device->setLatencyAfterOutputTime(microseconds(1250));

            THEN("the time the callback runs at is what there is")
            {
                const auto heard = harness.device->timeBlockIsHeard({});
                REQUIRE(heard >= now);
                REQUIRE(heard < now + milliseconds(500));
            }
        }
    }
}

SCENARIO("the latency of a CoreAudio output device", "[engine][link]")
{
    THEN("a device that does not exist has none to report")
    {
        REQUIRE_FALSE(getCoreAudioOutputDeviceLatency("no such device 7f3a").has_value());
        REQUIRE_FALSE(getCoreAudioOutputDeviceLatency({}).has_value());
    }
}

SCENARIO("converting the mix to Link Audio's 16-bit samples", "[engine][link][linkaudio]")
{
    THEN("full scale maps to the 16-bit range and anything beyond it clips")
    {
        REQUIRE(LinkAudioSend::toInt16(0.f) == 0);
        REQUIRE(LinkAudioSend::toInt16(0.5f) == 16384);
        REQUIRE(LinkAudioSend::toInt16(-0.5f) == -16384);
        REQUIRE(LinkAudioSend::toInt16(1.f) == 32767);
        REQUIRE(LinkAudioSend::toInt16(-1.f) == -32768);
        REQUIRE(LinkAudioSend::toInt16(4.f) == 32767);
        REQUIRE(LinkAudioSend::toInt16(-4.f) == -32768);
        REQUIRE(LinkAudioSend::toInt16(std::numeric_limits<float>::infinity()) == 32767);
        REQUIRE(LinkAudioSend::toInt16(-std::numeric_limits<float>::infinity()) == -32768);
    }

    THEN("a NaN is silence")
    {
        REQUIRE(LinkAudioSend::toInt16(std::numeric_limits<float>::quiet_NaN()) == 0);
    }

    THEN("two channels are interleaved frame by frame")
    {
        const float left[] = { 0.25f, -0.25f, 1.f };
        const float right[] = { 0.f, 0.5f, -1.f };
        int16_t out[6] = {};
        LinkAudioSend::interleaveToInt16(left, right, out, 3);

        REQUIRE(out[0] == 8192);
        REQUIRE(out[1] == 0);
        REQUIRE(out[2] == -8192);
        REQUIRE(out[3] == 16384);
        REQUIRE(out[4] == 32767);
        REQUIRE(out[5] == -32768);
    }
}

SCENARIO("the main mix a block rendered", "[engine][link][linkaudio]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a monitoring channel fed by a 2-input device")
    {
        DeviceHarness harness;

        THEN("there is none before a block was rendered")
        {
            REQUIRE(harness.audioBusInterface->getRenderedMainMix().getNumSamples() == 0);
        }

        WHEN("the device callback rendered a block")
        {
            FakeDevice twoInputs(2);
            harness.device->audioDeviceAboutToStart(&twoInputs);
            harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

            THEN("it is the block's two sides as they went to the main outputs")
            {
                const auto mainMix = harness.audioBusInterface->getRenderedMainMix();
                REQUIRE(mainMix.getNumChannels() == 2);
                REQUIRE(mainMix.getNumSamples() == static_cast<size_t>(kBlockSize));
                REQUIRE(harness.outputLevel() > 0.f);

                for (auto c = 0; c < 2; ++c)
                    for (auto s = 0; s < kBlockSize; ++s)
                        REQUIRE(mainMix.getSample(c, s) == harness.outBuffer.getSample(c, s));
            }

            AND_WHEN("the main mix is muted")
            {
                harness.audioBusInterface->setMasterMute(true);

                // more than the mute's fade
                for (auto block = 0; block < 20; ++block)
                    harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

                THEN("the outputs are silent and the main mix still carries the signal")
                {
                    REQUIRE(harness.outputLevel() == 0.f);

                    const auto mainMix = harness.audioBusInterface->getRenderedMainMix();
                    REQUIRE(mainMix.getNumSamples() == static_cast<size_t>(kBlockSize));
                    for (auto c = 0; c < 2; ++c)
                        REQUIRE(mainMix.getSingleChannelBlock(static_cast<size_t>(c)).findMinAndMax().getEnd() > 0.f);
                }
            }
        }
    }
}

SCENARIO("the tracks and aux returns a block rendered", "[engine][link][linkaudio]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a track with a monitoring channel fed by a 2-input device")
    {
        DeviceHarness harness;
        const auto container = harness.engine->getAudioTrackContainer();
        const auto track = container->getAudioTrack(0);

        THEN("there are none before a block was rendered")
        {
            REQUIRE(harness.audioBusInterface->getNumRenderedTracks() == 0);
            REQUIRE(harness.audioBusInterface->getNumRenderedAuxes() == 0);
        }

        WHEN("the device callback rendered a block")
        {
            FakeDevice twoInputs(2);
            harness.device->audioDeviceAboutToStart(&twoInputs);
            harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

            THEN("the track is there with what it gave to the main mix")
            {
                REQUIRE(harness.audioBusInterface->getNumRenderedTracks() == 1);
                const auto rendered = harness.audioBusInterface->getRenderedTrack(0);
                REQUIRE(rendered.id == track->getId());
                REQUIRE(rendered.block.getNumChannels() == 2);
                REQUIRE(rendered.block.getNumSamples() == static_cast<size_t>(kBlockSize));
                REQUIRE(harness.outputLevel() > 0.f);

                // the only track, no aux, no main inserts, main gain at unity: the main mix is the track
                for (auto c = 0; c < 2; ++c)
                    for (auto s = 0; s < kBlockSize; ++s)
                        REQUIRE(rendered.block.getSample(c, s) == harness.outBuffer.getSample(c, s));

            }

            AND_WHEN("the channel is muted")
            {
                const auto unmuted = harness.outputLevel();
                auto data = harness.audioBusInterface->getChannelData(0);
                data.mute = true;
                harness.audioBusInterface->setChannelData(0, data);

                // more than the mute's fade and the meter's fall
                for (auto block = 0; block < 3000; ++block)
                    harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

                THEN("the outputs and the channel's meter are silent and the track still carries its signal")
                {
                    REQUIRE(harness.outputLevel() == 0.f);
                    REQUIRE(harness.audioBusInterface->getChannelLevel(0) == 0.f);

                    const auto rendered = harness.audioBusInterface->getRenderedTrack(0);
                    for (auto c = 0; c < 2; ++c)
                        REQUIRE(rendered.block.getSingleChannelBlock(static_cast<size_t>(c)).findMinAndMax().getEnd() == unmuted);
                }

                AND_WHEN("it is unmuted again")
                {
                    data.mute = false;
                    harness.audioBusInterface->setChannelData(0, data);
                    for (auto block = 0; block < 20; ++block)
                        harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

                    THEN("the track is what goes to the outputs again")
                    {
                        const auto rendered = harness.audioBusInterface->getRenderedTrack(0);
                        for (auto c = 0; c < 2; ++c)
                            for (auto s = 0; s < kBlockSize; ++s)
                                REQUIRE(rendered.block.getSample(c, s) == harness.outBuffer.getSample(c, s));
                    }
                }
            }
        }

        WHEN("the channel sends into an aux bus and a block is rendered")
        {
            const auto aux = container->addAuxBus("Reverb");
            REQUIRE(aux != nullptr);
            track->getChannel(0)->sends.getOrAdd(aux->getId())->level.store(1.0f);

            FakeDevice twoInputs(2);
            harness.device->audioDeviceAboutToStart(&twoInputs);

            // the send's level ramps up from nothing
            for (auto block = 0; block < 20; ++block)
                harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

            THEN("the aux return is there with the signal the send gave it")
            {
                // the last of the returns: a new project comes with aux buses of its own
                const auto numAuxes = harness.audioBusInterface->getNumRenderedAuxes();
                REQUIRE(numAuxes == container->getAuxBuses().size());
                const auto rendered = harness.audioBusInterface->getRenderedAux(numAuxes - 1);
                REQUIRE(rendered.id == aux->getId());
                REQUIRE(rendered.block.getNumChannels() == 2);
                REQUIRE(rendered.block.getNumSamples() == static_cast<size_t>(kBlockSize));

                const auto trackBlock = harness.audioBusInterface->getRenderedTrack(0).block;
                for (auto c = 0; c < 2; ++c)
                {
                    REQUIRE(rendered.block.getSample(c, kBlockSize - 1) > 0.f);

                    // the main mix is the track and the return, and neither alone
                    REQUIRE(harness.outBuffer.getSample(c, kBlockSize - 1)
                            == Catch::Approx(trackBlock.getSample(c, kBlockSize - 1) + rendered.block.getSample(c, kBlockSize - 1)));
                }
            }
        }
    }
}

SCENARIO("the Link Audio channels follow the tracks and aux buses", "[engine][link][linkaudio]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("an engine with one track, Link Audio off")
    {
        DeviceHarness harness;
        const auto container = harness.engine->getAudioTrackContainer();
        const auto track = container->getAudioTrack(0);
        auto* sends = harness.device->getBusSends();
        REQUIRE(sends != nullptr);
        auto* linkEngine = harness.device->getLinkEngine();

        using Kind = LinkAudioBusSends::Kind;

        // a new project comes with aux buses of its own
        const auto numAuxesAtStart = container->getAuxBuses().size();
        const auto numOf = [sends] (Kind kind)
        {
            auto count = 0;
            for (const auto& channel : sends->getChannels())
                count += channel.kind == kind ? 1 : 0;
            return count;
        };

        THEN("there is no channel")
        {
            sends->refresh();
            REQUIRE(sends->getChannels().empty());
            REQUIRE_FALSE(sends->hasChannels());
        }

        WHEN("Link Audio is switched on")
        {
            linkEngine->setLinkAudioEnabled(true);

            THEN("the track has a channel under its name, and every aux bus one after it")
            {
                REQUIRE(numOf(Kind::track) == 1);
                REQUIRE(numOf(Kind::aux) == numAuxesAtStart);
                REQUIRE(sends->getChannels()[0].kind == Kind::track);
                REQUIRE(sends->getChannels()[0].id == track->getId());
                REQUIRE(sends->getChannels()[0].name == track->getAudioTrackName().toStdString());
                REQUIRE(sends->hasChannels());
            }

            AND_WHEN("an aux bus is added")
            {
                const auto aux = container->addAuxBus("Reverb");
                sends->refresh();

                THEN("it has a channel too, the last one")
                {
                    REQUIRE(numOf(Kind::aux) == numAuxesAtStart + 1);
                    REQUIRE(sends->getChannels().back().kind == Kind::aux);
                    REQUIRE(sends->getChannels().back().id == aux->getId());
                    REQUIRE(sends->getChannels().back().name == "Reverb");
                }

                AND_WHEN("it is removed again")
                {
                    REQUIRE(container->removeAuxBus(aux->getId()));
                    sends->refresh();

                    THEN("its channel is gone, and no table is left behind")
                    {
                        REQUIRE(numOf(Kind::aux) == numAuxesAtStart);
                        for (const auto& channel : sends->getChannels())
                            REQUIRE_FALSE((channel.kind == Kind::aux && channel.id == aux->getId()));
                        sends->releaseRetired();
                        REQUIRE(sends->getNumRetired() == 0);
                    }
                }
            }

            AND_WHEN("the track is renamed")
            {
                track->setAudioTrackName("Drums");
                sends->refresh();

                THEN("its channel goes by the new name")
                {
                    REQUIRE(numOf(Kind::track) == 1);
                    REQUIRE(sends->getChannels()[0].id == track->getId());
                    REQUIRE(sends->getChannels()[0].name == "Drums");
                }
            }

            AND_WHEN("Link Audio is switched off again")
            {
                linkEngine->setLinkAudioEnabled(false);

                THEN("the channels are gone")
                {
                    REQUIRE(sends->getChannels().empty());
                    REQUIRE_FALSE(sends->hasChannels());
                    sends->releaseRetired();
                    REQUIRE(sends->getNumRetired() == 0);
                }
            }

            AND_WHEN("a block is rendered with nobody listening")
            {
                FakeDevice twoInputs(2);
                harness.device->audioDeviceAboutToStart(&twoInputs);
                harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);

                THEN("nothing of the track goes out")
                {
                    const auto rendered = harness.audioBusInterface->getRenderedTrack(0);
                    REQUIRE_FALSE(sends->send(Kind::track, rendered.id, rendered.block, 0.0, 4.0, kSampleRate));
                }
            }
        }
    }
}

// Two Link peers in one process find each other over the machine's network
// interfaces, which a build machine may not offer: hidden, run by tag.
SCENARIO("a Link Audio peer receives the main mix", "[engine][link][linkaudio][.network]")
{
    using namespace std::chrono_literals;

    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("an engine with Link and Link Audio on, rendering a monitored input")
    {
        DeviceHarness harness;
        FakeDevice twoInputs(2);
        harness.device->audioDeviceAboutToStart(&twoInputs);

        auto linkEngine = harness.device->getLinkEngine();
        linkEngine->enableLink(true);
        linkEngine->setLinkAudioEnabled(true);

        // a block takes as long as it does on a device: the callback maps its
        // sample count to the clock
        const auto blockDuration = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::duration<double>(kBlockSize / kSampleRate));
        auto renderFor = [&](std::chrono::milliseconds duration, const std::function<bool()>& done)
        {
            const auto deadline = std::chrono::steady_clock::now() + duration;
            while (std::chrono::steady_clock::now() < deadline && ! done())
            {
                harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);
                std::this_thread::sleep_for(blockDuration);
            }
            return done();
        };

        AND_GIVEN("a second peer in the session")
        {
            ableton::LinkAudio receiver(120., "Receiver");
            receiver.enable(true);
            receiver.enableLinkAudio(true);

            auto findMain = [&]() -> std::optional<ableton::ChannelId>
            {
                for (const auto& channel : receiver.channels())
                    if (channel.peerName == LinkEngine::peerName && channel.name == LinkEngine::mainMixChannelName)
                        return channel.id;
                return std::nullopt;
            };

            THEN("it finds the main mix as the channel \"Main\" of \"Audionaut\"")
            {
                REQUIRE(renderFor(10s, [&] { return findMain().has_value(); }));

                AND_WHEN("it listens to the channel")
                {
                    struct Received
                    {
                        std::mutex mutex;
                        std::vector<int16_t> samples;
                        size_t numChannels = 0;
                        uint32_t sampleRate = 0;
                        size_t buffers = 0;
                    } received;

                    {
                        ableton::LinkAudioSource source(receiver, *findMain(),
                            [&received](ableton::LinkAudioSource::BufferHandle buffer)
                            {
                                const std::lock_guard<std::mutex> lock(received.mutex);
                                received.numChannels = buffer.info.numChannels;
                                received.sampleRate = buffer.info.sampleRate;
                                ++received.buffers;
                                received.samples.insert(received.samples.end(),
                                                        buffer.samples,
                                                        buffer.samples + buffer.info.numFrames * buffer.info.numChannels);
                            });

                        const auto enough = static_cast<size_t>(4 * kBlockSize * 2);
                        const auto arrived = renderFor(10s, [&]
                        {
                            const std::lock_guard<std::mutex> lock(received.mutex);
                            return received.samples.size() >= enough;
                        });
                        REQUIRE(arrived);
                    }   // the source is gone: no callback runs any more

                    THEN("the mix arrives as stereo 16-bit audio at the device's rate")
                    {
                        REQUIRE(received.numChannels == 2);
                        REQUIRE(received.sampleRate == static_cast<uint32_t>(kSampleRate));

                        const auto expectedLeft = LinkAudioSend::toInt16(harness.outBuffer.getSample(0, 0));
                        const auto expectedRight = LinkAudioSend::toInt16(harness.outBuffer.getSample(1, 0));
                        REQUIRE(expectedLeft != 0);

                        // the monitored input is a constant, so every frame is the same
                        for (size_t i = 0; i + 1 < received.samples.size(); i += 2)
                        {
                            REQUIRE(received.samples[i] == expectedLeft);
                            REQUIRE(received.samples[i + 1] == expectedRight);
                        }
                    }
                }
            }
        }
    }
}

// As the scenario above, for a track's channel.
SCENARIO("a Link Audio peer receives a track", "[engine][link][linkaudio][.network]")
{
    using namespace std::chrono_literals;

    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("an engine with Link and Link Audio on, rendering a monitored input on a track named \"Drums\"")
    {
        DeviceHarness harness;
        harness.engine->getAudioTrackContainer()->getAudioTrack(0)->setAudioTrackName("Drums");

        FakeDevice twoInputs(2);
        harness.device->audioDeviceAboutToStart(&twoInputs);

        auto linkEngine = harness.device->getLinkEngine();
        linkEngine->enableLink(true);
        linkEngine->setLinkAudioEnabled(true);

        const auto blockDuration = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::duration<double>(kBlockSize / kSampleRate));
        auto renderFor = [&](std::chrono::milliseconds duration, const std::function<bool()>& done)
        {
            const auto deadline = std::chrono::steady_clock::now() + duration;
            while (std::chrono::steady_clock::now() < deadline && ! done())
            {
                harness.runCallback(harness.inBuffer.getArrayOfReadPointers(), 2);
                std::this_thread::sleep_for(blockDuration);
            }
            return done();
        };

        AND_GIVEN("a second peer in the session")
        {
            ableton::LinkAudio receiver(120., "Receiver");
            receiver.enable(true);
            receiver.enableLinkAudio(true);

            auto findTrack = [&]() -> std::optional<ableton::ChannelId>
            {
                for (const auto& channel : receiver.channels())
                    if (channel.peerName == LinkEngine::peerName && channel.name == "Drums")
                        return channel.id;
                return std::nullopt;
            };

            THEN("it finds the track as the channel \"Drums\" of \"Audionaut\" and receives its audio")
            {
                REQUIRE(renderFor(10s, [&] { return findTrack().has_value(); }));

                struct Received
                {
                    std::mutex mutex;
                    std::vector<int16_t> samples;
                    size_t numChannels = 0;
                } received;

                {
                    ableton::LinkAudioSource source(receiver, *findTrack(),
                        [&received](ableton::LinkAudioSource::BufferHandle buffer)
                        {
                            const std::lock_guard<std::mutex> lock(received.mutex);
                            received.numChannels = buffer.info.numChannels;
                            received.samples.insert(received.samples.end(),
                                                    buffer.samples,
                                                    buffer.samples + buffer.info.numFrames * buffer.info.numChannels);
                        });

                    const auto enough = static_cast<size_t>(4 * kBlockSize * 2);
                    REQUIRE(renderFor(10s, [&]
                    {
                        const std::lock_guard<std::mutex> lock(received.mutex);
                        return received.samples.size() >= enough;
                    }));
                }   // the source is gone: no callback runs any more

                REQUIRE(received.numChannels == 2);

                const auto rendered = harness.audioBusInterface->getRenderedTrack(0).block;
                const auto expectedLeft = LinkAudioSend::toInt16(rendered.getSample(0, 0));
                const auto expectedRight = LinkAudioSend::toInt16(rendered.getSample(1, 0));
                REQUIRE(expectedLeft != 0);

                // the monitored input is a constant, so every frame is the same
                for (size_t i = 0; i + 1 < received.samples.size(); i += 2)
                {
                    REQUIRE(received.samples[i] == expectedLeft);
                    REQUIRE(received.samples[i + 1] == expectedRight);
                }
            }
        }
    }
}
