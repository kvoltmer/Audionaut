#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/Link/LinkAudioDevice.h"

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
