#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/AudioSources/VoiceSource.h"
#include "Engine/Export/AudioExporter.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/PlayList/ClipTempo.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Region/AudioRegionContainer.h"

#include "Engine/PlayList/TransportLoop.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Recording/RecordingActionHandler.h"
#include "Engine/Channel/AudioChannel.h"

#include "LiveRenderHarness.h"
#include "TestEngine.h"
#include "TestUtils.h"

using namespace audium;
using namespace juce;


SCENARIO("recording scenario", "[engine][recording]")
{
    
    auto sr = 44100.0;
    // create a slow saw (5 seconds)
    auto inputFile = createSlowSawAudioFile(5, false, false);
    auto inBuffer = audioFileToAudioBuffer(inputFile);
    // remove second at end
    
    auto bounceConfig = std::make_shared<audium::ExportAudioConfig>();
    bounceConfig->fileName = testOutputDirectory().getChildFile("rec-out.wav");
    bounceConfig->sampleRate = sr;
    bounceConfig->blockSize = 1024 * 4;
    bounceConfig->lengthSeconds = (double)inBuffer.getNumSamples() / bounceConfig->sampleRate;
    bounceConfig->numChannels = 1;
    bounceConfig->followLoop = true;   // the bounce stands in for looped playback of the takes



    GIVEN("generated audio file with loop")
    {
        TestEngine engine;
        
        engine->getProjectSerializer()->createNewProject(1);
        auto loop = engine->getPlayListScheduler()->getTransportLoop();
        loop->setLoopActive(true);
        
        // TODO: test loop start pos 0
        loop->setLoopPositionRange(nullptr, {1.0, 2.0}, audium::seconds);
        
        WHEN("recording")
        {
            
            auto recordingLength = 4.25;
            engine->getPlayListScheduler()->recordFromAudioBuffer(inBuffer,
                                                                  recordingLength);
            
            
            // chech if the first 4 seconds are recorded properly
            auto recordedFile = engine->getPlayListScheduler()->getAudioBusInterface()->getRecordedAudioFile(0);
            auto recBuffer = audioFileToAudioBuffer(recordedFile);
            REQUIRE(recBuffer.getNumSamples() == int(recordingLength * sr));

            // The waveform thumbnail is fed through a fifo drained off the
            // audio thread; stopping the take flushes it, so every recorded
            // sample must have reached the thumbnail (rounded up to its
            // 64-sample resolution) and none may have been skipped.
            auto thumbnail = engine->getPlayListScheduler()->getAudioBusInterface()->getRecordingThumbnail(0);
            REQUIRE(thumbnail != nullptr);
            const auto recordedSamples = static_cast<int64>(recordingLength * sr);
            REQUIRE(thumbnail->getNumSamplesFinished() >= recordedSamples);
            REQUIRE(thumbnail->getNumSamplesFinished() < recordedSamples + 64);
            for (auto i = 0; i < (int)recordingLength; i++) {
                auto samplePerPhase = 44100;
                for (auto s = 0; s < samplePerPhase; s++) {
                    auto val0 = genSaw(s, samplePerPhase);
                    auto val1 = recBuffer.getSample(0, s + (samplePerPhase * i));
                    auto margin = 0.000001f;
                    REQUIRE(val0 == Catch::Approx(val1).margin(margin));
                }
            }
            
            engine->getRecordingActionHandler()->onRecordingFinished();
            engine->getPlayListScheduler()->commitPlayListData();

            auto exporter = std::make_unique<AudioExporter>(*engine, bounceConfig);
            exporter->bounce();
            
            THEN("examine bounced audio file")
            {

                
                auto buffer = audioFileToAudioBuffer(bounceConfig->fileName);

                
                for (auto i = 0; i < static_cast<int>(bounceConfig->lengthSeconds); i++) {
                    auto samplePerPhase = 44100;
                    for (auto s = 0; s < samplePerPhase; s++) {
                        auto val0 = genSaw(s, samplePerPhase);
                        auto val1 = buffer.getSample(0, s + (samplePerPhase * i));
                        auto margin = 0.000001f;
                        REQUIRE(val0 == Catch::Approx(val1).margin(margin));
                    }
                }
            }
        }
    }

    if (bounceConfig->fileName.existsAsFile())
        bounceConfig->fileName.deleteFile();
    
    if (inputFile.existsAsFile())
        inputFile.deleteFile();
}


// Opening a legacy single-file project makes its parent folder the project
// directory, which has no Media/Audio package layout. A take then has to go
// where an import would: the session's temp package.
SCENARIO("a take in a project without a package goes to the temp directory", "[engine][recording][legacy]")
{

    auto inputFile = createSlowSawAudioFile(1, false, false);
    auto inBuffer = audioFileToAudioBuffer(inputFile);

    GIVEN("a project whose directory is a plain folder, as a legacy open leaves it")
    {
        TestEngine engine;
        engine->getProjectSerializer()->createNewProject(1);
        auto store = engine->getProjectFileStore();

        auto plainFolder = File::getSpecialLocation(File::tempDirectory)
                               .getChildFile("audionaut-legacy-folder").getNonexistentSibling();
        REQUIRE(plainFolder.createDirectory());
        store->getProjectDirectories()->setProjectDirectory(plainFolder);
        REQUIRE_FALSE(engine->getAudioResourceContainer()->getAudioFileDirectory().exists());

        auto bus = engine->getPlayListScheduler()->getAudioBusInterface();
        // the take count is the engine's own: nothing another engine in this
        // process recorded shows here
        REQUIRE(bus->getCurrentTake() == 0);

        WHEN("a take is recorded")
        {
            const auto recordingLength = 0.5;
            engine->getPlayListScheduler()->recordFromAudioBuffer(inBuffer, recordingLength);
            auto recordedFile = bus->getRecordedAudioFile(0);

            THEN("it lands in the session's temp package, named after the engine's take count")
            {
                REQUIRE(recordedFile.existsAsFile());
                REQUIRE(recordedFile.isAChildOf(store->getTemporaryDirectory()));
                REQUIRE_FALSE(recordedFile.isAChildOf(plainFolder));
                CAPTURE(recordedFile.getFileName().toStdString());
                REQUIRE(bus->getCurrentTake() == 1);
                REQUIRE(recordedFile.getFileName().startsWith("take01-"));
            }
        }

        plainFolder.deleteRecursively();
    }

    if (inputFile.existsAsFile())
        inputFile.deleteFile();
}

// isRecordEnabled/isRecording took channel 0 for "any channel" while
// setRecordEnabled took it for the first channel, so asking about channel
// 0 answered for the whole track.
SCENARIO("record-enable is queried per channel, channel 0 included", "[engine][recording]")
{

    GIVEN("a stereo track with only its second channel armed")
    {
        TestEngine engine;
        engine->getProjectSerializer()->createNewProject(2);
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->getNumAudioTrackChannels() == 2);

        // the headless engine has a single input; route channel 1 to it
        track->getChannel(1)->setInputChannel(0);
        track->setRecordEnabled(1, true);
        // record-enable goes through the lock-free commander, which the
        // audio thread would drain; here the test drains it
        engine->getPlayListScheduler()->getAudioBusInterface()->invokeCommands();

        THEN("channel 0 reports not enabled while channel 1 and the track do")
        {
            REQUIRE_FALSE(track->isRecordEnabled(0));
            REQUIRE(track->isRecordEnabled(1));
            REQUIRE(track->isRecordEnabled());
            REQUIRE_FALSE(track->isRecording(0));
            REQUIRE_FALSE(track->isRecording());
        }
    }
}

// Arming used to hand a freshly made AudioRecorder to the audio thread, which
// inserted it into a std::map inside the callback, and disarming erased it
// there - running the writer flush and the disk thread's join in the audio
// callback while the message thread read the same map. Recorders are now
// built and retired on the message thread; the audio thread is only handed
// a pointer and acknowledges dropping it before the object is freed.
SCENARIO("recorders are never built or torn down inside a processed block", "[engine][recording]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a mono track fed with blocks by hand")
    {
        auto engine = AudiumFactory::createAudiumEngine();
        engine->getProjectSerializer()->createNewProject(1);
        auto scheduler = engine->getPlayListScheduler();
        auto bus = scheduler->getAudioBusInterface();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(AudioRecorder::getNumInstances() == 0);

        // like a running device: channel commands are drained by process()
        // only, not pumped inline by the headless engine
        bus->setPumpsCommandsSynchronously(false);

        const auto blockSize = 512;
        const auto sampleRate = 44100.0;
        scheduler->prepareToPlay(blockSize, sampleRate);
        scheduler->setAbsoluteStartPosition(0.0, audium::seconds);

        AudioBuffer<float> inBuffer(1, blockSize);
        AudioBuffer<float> outBuffer(1, blockSize);
        juce::dsp::AudioBlock<float> inBlock (inBuffer);
        juce::dsp::AudioBlock<float> outBlock (outBuffer);
        juce::dsp::ProcessContextNonReplacing<float> context (inBlock, outBlock);
        for (auto s = 0; s < blockSize; ++s)
            inBuffer.setSample(0, s, 0.5f);

        auto positionBeats = 0.0;
        const auto beatsPerBlock = TempoProvider::clocksToBeats(
            scheduler->getTempoProvider()->secondsToClocks(static_cast<double>(blockSize) / sampleRate));

        // one block through the engine the way the device callback does it,
        // asserting that no recorder appears or disappears while it runs
        auto processBlock = [&] {
            const auto before = AudioRecorder::getNumInstances();
            outBlock.clear();
            scheduler->process(context, true, positionBeats, blockSize);
            REQUIRE(AudioRecorder::getNumInstances() == before);
            positionBeats += beatsPerBlock;
            juce::Thread::sleep (1); // let the disk thread keep up
        };

        WHEN("the channel is armed, recorded and disarmed three times over")
        {
            std::vector<juce::File> takes;
            std::vector<int> takeLengths;

            for (auto cycle = 0; cycle < 3; ++cycle) {
                // arming builds the recorder here, synchronously; the one
                // retired last time has been freed by now - it went as soon
                // as the audio thread had acknowledged dropping it
                track->setRecordEnabled(0, true);
                REQUIRE(AudioRecorder::getNumInstances() == 1);
                REQUIRE(track->isRecordEnabled(0));
                processBlock(); // drains the arm command

                const auto blocks = 20 + 10 * cycle;
                scheduler->setRecordingArmed(true);
                scheduler->startRecording();
                scheduler->startPlaying();
                REQUIRE(track->isRecording(0));
                for (auto b = 0; b < blocks; ++b)
                    processBlock();

                scheduler->stopPlaying(); // stops the take: flush happens here, on this thread
                REQUIRE_FALSE(track->isRecording(0));
                takes.push_back(bus->getRecordedAudioFile(0));
                takeLengths.push_back(blocks * blockSize);

                // disarming retires the recorder but keeps it alive until the
                // audio thread has run the command that drops it
                track->setRecordEnabled(0, false);
                REQUIRE_FALSE(track->isRecordEnabled(0));
                REQUIRE(AudioRecorder::getNumInstances() == 1);
                processBlock(); // drains the disarm command - still no teardown in here
                REQUIRE(AudioRecorder::getNumInstances() == 1);
            }

            THEN("every take holds exactly the blocks fed while it ran")
            {
                REQUIRE(takes.size() == 3);
                for (size_t i = 0; i < takes.size(); ++i) {
                    REQUIRE(takes[i].existsAsFile());
                    auto recorded = audioFileToAudioBuffer(takes[i]);
                    REQUIRE(recorded.getNumSamples() == takeLengths[i]);
                    REQUIRE(recorded.getSample(0, 0) == Catch::Approx(0.5f).margin(0.0001f));
                    REQUIRE(recorded.getSample(0, takeLengths[i] - 1) == Catch::Approx(0.5f).margin(0.0001f));
                }
            }

            THEN("the last retired recorder goes with the engine, never in a block")
            {
                processBlock();
                REQUIRE(AudioRecorder::getNumInstances() == 1);
                track = nullptr;
                bus = nullptr;
                scheduler = nullptr;
                engine = nullptr;
                REQUIRE(AudioRecorder::getNumInstances() == 0);
            }
        }

        // nothing may outlive the engine
        track = nullptr;
        bus = nullptr;
        scheduler = nullptr;
        engine = nullptr;
    }

    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// Switching the record button off while a take runs ends the take and
// leaves the transport playing. It used to start the take a second time and
// leave it running disarmed, where stopping the transport no longer ended it.
SCENARIO("disarming the transport while it records ends the take, not the playback", "[engine][recording]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a mono track with a record-enabled channel, fed with blocks by hand")
    {
        auto engine = AudiumFactory::createAudiumEngine();
        engine->getProjectSerializer()->createNewProject(1);
        auto scheduler = engine->getPlayListScheduler();
        auto bus = scheduler->getAudioBusInterface();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);

        bus->setPumpsCommandsSynchronously(false);

        const auto blockSize = 512;
        const auto sampleRate = 44100.0;
        scheduler->prepareToPlay(blockSize, sampleRate);
        scheduler->setAbsoluteStartPosition(0.0, audium::seconds);

        AudioBuffer<float> inBuffer(1, blockSize);
        AudioBuffer<float> outBuffer(1, blockSize);
        juce::dsp::AudioBlock<float> inBlock (inBuffer);
        juce::dsp::AudioBlock<float> outBlock (outBuffer);
        juce::dsp::ProcessContextNonReplacing<float> context (inBlock, outBlock);
        for (auto s = 0; s < blockSize; ++s)
            inBuffer.setSample(0, s, 0.5f);

        auto positionBeats = 0.0;
        const auto beatsPerBlock = TempoProvider::clocksToBeats(
            scheduler->getTempoProvider()->secondsToClocks(static_cast<double>(blockSize) / sampleRate));

        auto processBlocks = [&] (int numBlocks) {
            for (auto b = 0; b < numBlocks; ++b) {
                outBlock.clear();
                scheduler->process(context, true, positionBeats, blockSize);
                positionBeats += beatsPerBlock;
                juce::Thread::sleep (1); // let the disk thread keep up
            }
        };

        track->setRecordEnabled(0, true);
        processBlocks(1); // drains the arm command

        WHEN("the transport is armed and started, and disarmed twenty blocks in")
        {
            const auto takeBlocks = 20;
            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            REQUIRE(scheduler->isRecording());
            REQUIRE(track->isRecording(0));
            processBlocks(takeBlocks);

            scheduler->disarmRecording();

            THEN("the take has ended with the blocks fed so far")
            {
                REQUIRE_FALSE(scheduler->isRecording());
                REQUIRE_FALSE(scheduler->isRecordingArmed());
                REQUIRE_FALSE(track->isRecording(0));

                const auto take = bus->getRecordedAudioFile(0);
                REQUIRE(take.existsAsFile());
                REQUIRE(audioFileToAudioBuffer(take).getNumSamples() == takeBlocks * blockSize);

                AND_THEN("what plays after it is not recorded, and stopping starts no other take")
                {
                    processBlocks(10);
                    scheduler->stopPlaying();
                    processBlocks(1);

                    REQUIRE_FALSE(scheduler->isRecording());
                    REQUIRE(bus->getRecordedAudioFile(0) == take);
                    REQUIRE(audioFileToAudioBuffer(take).getNumSamples() == takeBlocks * blockSize);
                }
            }
        }

        // what record-enabling a channel does on an armed, running transport
        WHEN("the take was started for the one channel, on a transport already armed and started")
        {
            track->setRecordEnabled(0, false);
            processBlocks(1);
            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            REQUIRE_FALSE(scheduler->isRecording()); // nothing record-enabled: plain playback
            processBlocks(5);

            track->setRecordEnabled(0, true);
            processBlocks(1);
            scheduler->startRecording(track->getChannelOffset());
            REQUIRE(track->isRecording(0));
            processBlocks(10);

            scheduler->disarmRecording();

            THEN("disarming ends it all the same")
            {
                REQUIRE_FALSE(scheduler->isRecording());
                REQUIRE_FALSE(scheduler->isRecordingArmed());
                REQUIRE_FALSE(track->isRecording(0));
                REQUIRE(bus->getRecordedAudioFile(0).existsAsFile());
            }
        }

        // nothing clears the flag mid-take any more, but the flag is not what ends a take
        WHEN("a take is left running on a transport that lost its arming, and the transport stops")
        {
            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            processBlocks(10);
            scheduler->setRecordingArmed(false);
            REQUIRE(scheduler->isRecording());

            scheduler->stopPlaying();

            THEN("the take ends with it")
            {
                REQUIRE_FALSE(scheduler->isRecording());
                REQUIRE_FALSE(track->isRecording(0));
            }
        }

        WHEN("an armed transport that stands still is disarmed")
        {
            scheduler->armRecording();
            REQUIRE(scheduler->isRecordingArmed());
            REQUIRE_FALSE(scheduler->isRecording());

            scheduler->disarmRecording();

            THEN("it is disarmed, and that is all")
            {
                REQUIRE_FALSE(scheduler->isRecordingArmed());
                REQUIRE_FALSE(scheduler->isRecording());
                REQUIRE_FALSE(scheduler->isPlayingOrStarting());
            }
        }

        track = nullptr;
        bus = nullptr;
        scheduler = nullptr;
        engine = nullptr;
    }

    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// A take is finished where it stops: stopRecording() sizes the clip to what
// the recorder wrote and loads the file before it returns. It used to leave
// both to a message handled later - the clip kept the length of its last
// refresh, and a take started on the channel in between took the first
// take's place when the files were loaded.
SCENARIO("a take is complete when it stops", "[engine][recording]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    const auto blockSize = 512;
    const auto sampleRate = 44100.0;

    // what the clip plays of its file, in samples
    auto clipSamples = [sampleRate] (const std::shared_ptr<PlayListItem>& item) {
        return static_cast<int>(std::llround(item->getAbsolutePositionRange(audium::seconds).getLength() * sampleRate));
    };
    auto fileOf = [] (const std::shared_ptr<PlayListItem>& item) {
        return juce::File(item->getRegion()->getAudioResources().front()->getFullPathName());
    };

    GIVEN("a mono track with a record-enabled channel, fed with blocks by hand")
    {
        auto engine = AudiumFactory::createAudiumEngine();
        engine->getProjectSerializer()->createNewProject(1);
        auto scheduler = engine->getPlayListScheduler();
        auto bus = scheduler->getAudioBusInterface();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);

        bus->setPumpsCommandsSynchronously(false);
        scheduler->prepareToPlay(blockSize, sampleRate);
        scheduler->setAbsoluteStartPosition(0.0, audium::seconds);

        AudioBuffer<float> inBuffer(1, blockSize);
        AudioBuffer<float> outBuffer(1, blockSize);
        juce::dsp::AudioBlock<float> inBlock (inBuffer);
        juce::dsp::AudioBlock<float> outBlock (outBuffer);
        juce::dsp::ProcessContextNonReplacing<float> context (inBlock, outBlock);
        for (auto s = 0; s < blockSize; ++s)
            inBuffer.setSample(0, s, 0.5f);

        auto positionBeats = 0.0;
        const auto beatsPerBlock = TempoProvider::clocksToBeats(
            scheduler->getTempoProvider()->secondsToClocks(static_cast<double>(blockSize) / sampleRate));

        auto processBlocks = [&] (int numBlocks) {
            for (auto b = 0; b < numBlocks; ++b) {
                outBlock.clear();
                scheduler->process(context, true, positionBeats, blockSize);
                positionBeats += beatsPerBlock;
                juce::Thread::sleep (1); // let the disk thread keep up
            }
        };

        track->setRecordEnabled(0, true);
        processBlocks(1); // drains the arm command

        WHEN("a take of twenty blocks ends with the transport, and nothing else is called")
        {
            const auto takeBlocks = 20;
            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            processBlocks(takeBlocks);
            scheduler->stopPlaying();

            THEN("its clip is as long as its file, and ready to play")
            {
                auto& items = track->getPlayListContainer()->getPlayListItems();
                REQUIRE(items.size() == 1);
                auto item = items.front();

                REQUIRE_FALSE(item->isRecording());
                REQUIRE_FALSE(item->needsLengthUpdate);
                REQUIRE(item->getVoiceSources().size() > 0);

                // not the count of the blocks fed: a disk thread that falls behind
                // on a loaded machine drops one, and that is not what is asked here
                const auto file = fileOf(item);
                REQUIRE(file.existsAsFile());
                const auto fileSamples = audioFileToAudioBuffer(file).getNumSamples();
                REQUIRE(fileSamples > 0);
                REQUIRE(fileSamples <= takeBlocks * blockSize);
                REQUIRE(clipSamples(item) == fileSamples);
            }
        }

        // the mixer's way of ending a take: the channel's record button goes
        // off, which retires its recorder, and then the channel's take is stopped
        WHEN("a take ends because its channel's record button is switched off")
        {
            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            processBlocks(20);

            track->setRecordEnabled(0, false);
            scheduler->stopRecording(track->getChannelOffset());

            THEN("its clip is as long as its file all the same")
            {
                auto& items = track->getPlayListContainer()->getPlayListItems();
                REQUIRE(items.size() == 1);
                auto item = items.front();

                REQUIRE_FALSE(item->isRecording());
                REQUIRE_FALSE(scheduler->isRecording());

                const auto fileSamples = audioFileToAudioBuffer(fileOf(item)).getNumSamples();
                REQUIRE(fileSamples > 0);
                REQUIRE(clipSamples(item) == fileSamples);
            }

            scheduler->stopPlaying();
        }

        WHEN("a transport that was armed with nothing to record is stopped")
        {
            track->setRecordEnabled(0, false);
            processBlocks(1);

            auto finished = 0;
            const auto finish = scheduler->onRecordingStoppedFunction;
            scheduler->onRecordingStoppedFunction = [&] { ++finished; finish(); };

            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            processBlocks(5);
            scheduler->stopPlaying();

            THEN("no take is finished, as there was none")
            {
                REQUIRE(finished == 0);
                REQUIRE(track->getPlayListContainer()->getPlayListItems().empty());
            }

            scheduler->onRecordingStoppedFunction = finish;
        }

        // a bounce stops the transport from its own thread
        WHEN("a take is stopped from another thread")
        {
            scheduler->armRecording();
            REQUIRE(scheduler->startTransport());
            processBlocks(20);

            juce::Thread::launch([&] { scheduler->stopPlaying(); });
            while (scheduler->isRecording())
                juce::Thread::sleep(1);
            juce::Thread::sleep(20); // stopPlaying() has returned by now

            auto& items = track->getPlayListContainer()->getPlayListItems();
            REQUIRE(items.size() == 1);
            auto item = items.front();

            THEN("it is left for the message thread to finish")
            {
                REQUIRE(item->isRecording());

                // what the handler of the posted message does
                engine->getRecordingActionHandler()->onRecordingFinished();

                REQUIRE_FALSE(item->isRecording());
                const auto fileSamples = audioFileToAudioBuffer(fileOf(item)).getNumSamples();
                REQUIRE(fileSamples > 0);
                REQUIRE(clipSamples(item) == fileSamples);
            }
        }

        track = nullptr;
        bus = nullptr;
        scheduler = nullptr;
        engine = nullptr;
    }

    // two takes need a transport that plays on between them, which is Link's to say
    GIVEN("a mono track with a record-enabled channel on a device driven by hand")
    {
        auto engine = AudiumFactory::createAudiumEngine();
        engine->getProjectSerializer()->createNewProject(1);
        auto scheduler = engine->getPlayListScheduler();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);

        {
            audium::test::FakeAudioIODevice device (sampleRate, blockSize, 1, 2);
            audium::test::LiveBlockDriver driver (*engine, device);
            driver.pumpEveryBlocks = 0; // no message reaches anyone between the takes

            track->setRecordEnabled(0, true);
            driver.idle(2);

            WHEN("a take is ended by disarming and the next one started at once")
            {
                scheduler->armRecording();
                REQUIRE(scheduler->startTransport());
                auto blocksBefore = driver.blocksRendered();
                driver.render(0.2);
                const auto firstBlocks = driver.blocksRendered() - blocksBefore;
                REQUIRE(driver.lastIsPlaying());

                scheduler->disarmRecording();
                scheduler->armRecording();
                REQUIRE(scheduler->isRecording());

                blocksBefore = driver.blocksRendered();
                driver.render(0.4);
                const auto secondBlocks = driver.blocksRendered() - blocksBefore;
                driver.stop();

                THEN("each take has its own clip and its own file")
                {
                    auto& items = track->getPlayListContainer()->getPlayListItems();
                    REQUIRE(items.size() == 2);

                    // by position: the first take starts where the transport did
                    auto first = items[0], second = items[1];
                    if (second->getAbsolutePosition(audium::seconds) < first->getAbsolutePosition(audium::seconds))
                        std::swap(first, second);

                    REQUIRE_FALSE(first->isRecording());
                    REQUIRE_FALSE(second->isRecording());
                    REQUIRE(fileOf(first) != fileOf(second));

                    // each as long as its own file; the second ran for twice as long
                    // (no exact block counts: the disk thread may drop one under load)
                    const auto firstSamples = audioFileToAudioBuffer(fileOf(first)).getNumSamples();
                    const auto secondSamples = audioFileToAudioBuffer(fileOf(second)).getNumSamples();
                    REQUIRE(firstSamples > 0);
                    REQUIRE(firstSamples <= firstBlocks * blockSize);
                    REQUIRE(secondSamples > firstSamples);
                    REQUIRE(secondSamples <= (secondBlocks + 1) * blockSize); // and the block the stop is taken in
                    REQUIRE(clipSamples(first) == firstSamples);
                    REQUIRE(clipSamples(second) == secondSamples);
                }
            }
        }

        track = nullptr;
        scheduler = nullptr;
        engine = nullptr;
    }

    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// The same through the device callback, where Link says whether the transport
// plays: the scheduler's own word for it stands for a second after a start
// and proves nothing about what a disarm did.
SCENARIO("disarming the transport leaves Link playing", "[engine][recording][live]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock(Thread::getCurrentThread());

    GIVEN("a mono track on a device driven by hand")
    {
        auto engine = AudiumFactory::createAudiumEngine();
        engine->getProjectSerializer()->createNewProject(1);
        auto scheduler = engine->getPlayListScheduler();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);

        {
            audium::test::FakeAudioIODevice device (44100.0, 512, 1, 2);
            audium::test::LiveBlockDriver driver (*engine, device);

            WHEN("a take is started and the transport disarmed while it runs")
            {
                track->setRecordEnabled(0, true);
                driver.idle(2);

                scheduler->armRecording();
                REQUIRE(scheduler->startTransport());
                driver.render(0.2);
                REQUIRE(driver.lastIsPlaying());
                REQUIRE(scheduler->isRecording());

                scheduler->disarmRecording();
                driver.render(0.2);

                THEN("the take has ended and the transport still plays")
                {
                    REQUIRE_FALSE(scheduler->isRecording());
                    REQUIRE_FALSE(scheduler->isRecordingArmed());
                    REQUIRE_FALSE(track->isRecording(0));
                    REQUIRE(driver.lastIsPlaying());
                }

                driver.stop();
                REQUIRE_FALSE(driver.lastIsPlaying());
            }

            WHEN("an armed transport plays with nothing record-enabled, and is disarmed")
            {
                scheduler->armRecording();
                REQUIRE(scheduler->startTransport());
                driver.render(0.2);
                REQUIRE(driver.lastIsPlaying());
                REQUIRE_FALSE(scheduler->isRecording());

                scheduler->disarmRecording();
                driver.render(0.2);

                THEN("it is disarmed, starts no take and plays on")
                {
                    REQUIRE_FALSE(scheduler->isRecordingArmed());
                    REQUIRE_FALSE(scheduler->isRecording());
                    REQUIRE_FALSE(track->isRecording(0));
                    REQUIRE(driver.lastIsPlaying());
                }

                driver.stop();
            }
        }

        track = nullptr;
        scheduler = nullptr;
        engine = nullptr;
    }

    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// A clip that is still recording has a resource without a URL. Its path
// getter reports a placeholder that is not an absolute path, and passing
// that to juce::File asserts - which the UI's analysis refresh did on every
// layout pass during a take. The file accessor hands out an empty File for
// that state instead, and the tempo lookup skips such resources.
SCENARIO("a recording resource has no local file yet", "[engine][recording][analysis]")
{

    GIVEN("a clip whose resource is still being recorded")
    {
        TestEngine engine;
        engine->getProjectSerializer()->createNewProject(1);
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);

        // mirrors RecordingActionHandler::onRecordingStarted: no URL, no reader
        auto resourceGroup = track->createNewResourceGroup();
        auto resource = track->getAudioResourceContainer().addAudioResource({}, nullptr, track, resourceGroup, 0, 0);
        auto item = track->createDefaultPlayListItem(resource, resourceGroup, 0.0, audium::seconds);
        REQUIRE(item != nullptr);
        REQUIRE(resource->isRecording());

        THEN("the resource reports an empty file rather than a placeholder path")
        {
            REQUIRE(resource->getLocalFile() == juce::File());
            REQUIRE_FALSE(juce::File::isAbsolutePath(resource->getFullPathName()));
        }

        THEN("the clip tempo lookup finds no source file")
        {
            REQUIRE(ClipTempo::sourceFile(*item) == juce::File());
        }
    }
}
