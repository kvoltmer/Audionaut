#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/Resource/ChannelMapping.h"
#include "TestEngine.h"

using namespace audium;

SCENARIO("move channels scenario", "[engine][channels]")
{
    GIVEN("Load session file")
    {
        FixtureSessionCopy session("move-channels.audium");
        TestEngine engine;
        auto store = engine->getProjectFileStore();
        REQUIRE(session.ok());

        auto ok = store->open(session.file(), nullptr);
        REQUIRE(ok);
        
        const int numChannels = 2;
        // gain values for the test (2 channels, 3 gain values)
        double gains[numChannels][3] = {
            { 0.0, 0.0, 0.0 },
            { 0.0, 0.0, 0.0 }
        };
        
        WHEN("copy selected channels to new track")
        {
            auto channelNumber = 1;
            auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
            REQUIRE(track != nullptr);
            REQUIRE(track->getNumAudioTrackChannels() == numChannels);
            
            for (int i = 0; i < numChannels; ++i) {
                gains[i][0] = track->getPlayListContainer()->getPlayListItem(0)->getDynamics().getGain(i);
                gains[i][1] = track->getPlayListContainer()->getPlayListItem(1)->getDynamics().getGain(i);
                gains[i][2] = track->getPlayListContainer()->getPlayListItem(2)->getDynamics().getGain(i);

                // select all channels
                track->audioChannelContainer->objects[(std::size_t)i]->setSelected(true);
            }

            // the session stores the gains on the regions (legacy format) - they
            // must have been migrated into the playlist items on load
            REQUIRE(gains[0][1] == Catch::Approx(1.4125375446227544));
            REQUIRE(gains[1][1] == Catch::Approx(0.7752542528795534));
            REQUIRE(gains[0][2] == Catch::Approx(1.9952623149688797));
            REQUIRE(gains[1][2] == Catch::Approx(0.25118864315095796));
            
            
            // copy selected channels to new track channel 0
            engine->getAudioTrackContainer()->copySelectedChannelsToNewTrack();
            
            THEN("the gain values if the new track must match")
            {
                track = engine->getAudioTrackContainer()->getAudioTrack(1);
                REQUIRE(track != nullptr);
                
                double new_gains[numChannels][3] = {
                    { 0.0, 0.0, 0.0 },
                    { 0.0, 0.0, 0.0 }
                };
                
                for (int i = 0; i < numChannels; ++i) {
                    new_gains[i][0] = track->getPlayListContainer()->getPlayListItem(0)->getDynamics().getGain(i);
                    new_gains[i][1] = track->getPlayListContainer()->getPlayListItem(1)->getDynamics().getGain(i);
                    new_gains[i][2] = track->getPlayListContainer()->getPlayListItem(2)->getDynamics().getGain(i);
                }
                
                
                // check gain values
                for (int i = 0; i < numChannels; ++i) {
                    for (int j = 0; j < 3; ++j) {
                        REQUIRE(gains[i][j] == Catch::Approx(new_gains[i][j]));
                    }
                }
            }
        }
    
    }
}

// A channel dragged onto another track's channel: it moves there with its
// mixer state, its file and its clip, in front of the channel it was dropped on.
SCENARIO("a channel moves to another track", "[engine][channels][move]")
{
    TestEngine engine;
    engine->getProjectSerializer()->createNewProject();

    const auto testFiles = String(CURRENT_SOURCE_DIR) + String("/TestFiles/");
    auto targetFile = File(testFiles + "120-funk-1-sec.wav");
    auto sourceFile = File(testFiles + "sine-0dB.wav");

    auto tracks = engine->getAudioTrackContainer();
    REQUIRE(tracks->addAudioFiles({ targetFile.getFullPathName() }, 0.0, nullptr, false));
    REQUIRE(tracks->addAudioFiles({ sourceFile.getFullPathName() }, 0.0, nullptr, false));

    const auto numTracks = tracks->getNumItems();
    const auto targetIndex = numTracks - 2;
    const auto sourceIndex = numTracks - 1;
    // the undoable move rebuilds the tracks, so they are looked up again afterwards
    auto target = [&] { return tracks->getAudioTrack(targetIndex); };
    auto source = [&] { return tracks->getAudioTrack(sourceIndex); };

    const auto targetChannels = target()->getNumAudioTrackChannels();
    const auto sourceChannels = source()->getNumAudioTrackChannels();
    REQUIRE(targetChannels > 0);
    REQUIRE(sourceChannels > 0);

    // what the channel has to bring along
    source()->setGain(0.5f, 0);
    source()->getPlayListContainer()->getPlayListItem(0)->getDynamics().setGain(0, 0.25);
    // and what has to stay with the target's first channel
    target()->setGain(0.75f, 0);
    target()->getPlayListContainer()->getPlayListItem(0)->getDynamics().setGain(0, 0.125);

    auto fileOnChannel = [] (AudioTrack& track, int channel)
    {
        juce::StringArray names;
        for (auto resource : track.getAudioResources())
            if (resource->getChannelMapping().getDestinationChannel() == channel)
                names.add(resource->getLocalFile().getFileName());
        return names.joinIntoString(",");
    };
    auto clipOfFile = [] (AudioTrack& track, const File& file) -> std::shared_ptr<PlayListItem>
    {
        for (auto item : track.getPlayListContainer()->getPlayListItems())
            for (auto resource : item->getRegion()->getResourceGroup()->getAudioResources())
                if (resource->getLocalFile().getFileName() == file.getFileName())
                    return item;
        return nullptr;
    };

    WHEN("its first channel is dropped in front of the other track's first channel") {
        REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), 0).wasOk());

        THEN("the channel is the target's first one, with its gain, file and clip") {
            REQUIRE(tracks->getNumItems() == numTracks);
            REQUIRE(target()->getNumAudioTrackChannels() == targetChannels + 1);
            REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels - 1);

            REQUIRE(target()->getGain(0) == Catch::Approx(0.5f));
            REQUIRE(target()->getGain(1) == Catch::Approx(0.75f));
            REQUIRE(fileOnChannel(*target(), 0) == sourceFile.getFileName());
            for (auto channel = 1; channel <= targetChannels; ++channel)
                REQUIRE(fileOnChannel(*target(), channel) == targetFile.getFileName());

            REQUIRE(target()->getPlayListContainer()->getPlayListItems().size() == 2);
            auto movedClip = clipOfFile(*target(), sourceFile);
            auto ownClip = clipOfFile(*target(), targetFile);
            REQUIRE(movedClip != nullptr);
            REQUIRE(ownClip != nullptr);
            REQUIRE(movedClip != ownClip);
            REQUIRE(movedClip->getDynamics().getGain(0) == Catch::Approx(0.25));
            REQUIRE(ownClip->getDynamics().getGain(1) == Catch::Approx(0.125));
            REQUIRE(movedClip->getVoiceSources().size() == 1);

            REQUIRE(clipOfFile(*source(), sourceFile) == nullptr);

            AND_THEN("one undo takes it back") {
                REQUIRE(engine->getUndoManager()->undo());
                REQUIRE(target()->getNumAudioTrackChannels() == targetChannels);
                REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels);
                REQUIRE(source()->getGain(0) == Catch::Approx(0.5f));
                REQUIRE(target()->getPlayListContainer()->getPlayListItems().size() == 1);
                REQUIRE(clipOfFile(*source(), sourceFile)->getDynamics().getGain(0) == Catch::Approx(0.25));
            }
        }
    }

    WHEN("it is dropped behind the other track's last channel, as a copy") {
        REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), targetChannels, true).wasOk());

        THEN("the channel is on both tracks") {
            REQUIRE(target()->getNumAudioTrackChannels() == targetChannels + 1);
            REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels);
            REQUIRE(target()->getGain(targetChannels) == Catch::Approx(0.5f));
            REQUIRE(target()->getGain(0) == Catch::Approx(0.75f));
            REQUIRE(fileOnChannel(*target(), targetChannels) == sourceFile.getFileName());
            REQUIRE(clipOfFile(*target(), sourceFile)->getDynamics().getGain(targetChannels) == Catch::Approx(0.25));
            REQUIRE(clipOfFile(*source(), sourceFile) != nullptr);
        }
    }

    WHEN("a channel is moved within its track") {
        REQUIRE(targetChannels >= 2);
        target()->setGain(0.3f, 1);
        target()->getPlayListContainer()->getPlayListItem(0)->getDynamics().setGain(1, 0.6);
        target()->moveChannel(0, targetChannels);

        THEN("mixer state and clip gain go with it") {
            REQUIRE(target()->getGain(0) == Catch::Approx(0.3f));
            REQUIRE(target()->getGain(targetChannels - 1) == Catch::Approx(0.75f));
            auto clip = target()->getPlayListContainer()->getPlayListItem(0);
            REQUIRE(clip->getDynamics().getGain(0) == Catch::Approx(0.6));
            REQUIRE(clip->getDynamics().getGain(targetChannels - 1) == Catch::Approx(0.125));
        }
    }

    WHEN("the other track holds a clip of the same file at the same place") {
        // a third track like the source: the same file, the same region, at 0
        REQUIRE(tracks->addAudioFiles({ sourceFile.getFullPathName() }, 0.0, nullptr, false));
        auto twin = [&] { return tracks->getAudioTrack(numTracks); };
        const auto twinChannels = twin()->getNumAudioTrackChannels();
        twin()->getPlayListContainer()->getPlayListItem(0)->getDynamics().setGain(0, 0.5);

        REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, twin(), twinChannels).wasOk());

        THEN("the channel's clip stays a clip of its own beside it") {
            REQUIRE(twin()->getNumAudioTrackChannels() == twinChannels + 1);
            auto clips = twin()->getPlayListContainer()->getPlayListItems();
            REQUIRE(clips.size() == 2);
            REQUIRE(clips[0]->getRegion()->getResourceGroup() != clips[1]->getRegion()->getResourceGroup());

            // each clip plays its own channel only, with its own gain
            for (auto clip : clips) {
                REQUIRE(clip->getVoiceSources().size() == 1);
                auto channel = clip->getRegion()->getResourceGroup()->getAudioResources()[0]->getChannelMapping().getDestinationChannel();
                REQUIRE(clip->getDynamics().getGain(channel) == Catch::Approx(channel == twinChannels ? 0.25 : 0.5));
            }
        }
    }

    WHEN("the channel's file is gone from the disk") {
        const auto targetClips = target()->getPlayListContainer()->getPlayListItems().size();
        for (auto resource : source()->getAudioResources())
            REQUIRE(resource->getLocalFile().deleteFile());

        THEN("the move is refused and the channel stays where it is, with its file") {
            const auto result = tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), 0);
            REQUIRE(result.failed());
            REQUIRE(result.getErrorMessage().contains(sourceFile.getFileName()));

            REQUIRE(target()->getNumAudioTrackChannels() == targetChannels);
            REQUIRE(target()->getPlayListContainer()->getPlayListItems().size() == targetClips);
            REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels);
            REQUIRE(fileOnChannel(*source(), 0) == sourceFile.getFileName());
            REQUIRE(source()->getGain(0) == Catch::Approx(0.5f));
            REQUIRE(clipOfFile(*source(), sourceFile) != nullptr);
            REQUIRE_FALSE(engine->getUndoManager()->canUndo());
        }
    }

    WHEN("the track is the channel's own") {
        THEN("nothing is moved") {
            REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, source(), 0).failed());
            REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels);
            REQUIRE_FALSE(engine->getUndoManager()->canUndo());
        }
    }

    WHEN("two channels are moved at once, between the other track's channels") {
        // a third track of two channels, each with a gain to tell it by
        REQUIRE(tracks->addAudioFiles({ targetFile.getFullPathName() }, 0.0, nullptr, false));
        auto pair = [&] { return tracks->getAudioTrack(numTracks); };
        REQUIRE(pair()->getNumAudioTrackChannels() == 2);
        REQUIRE(targetChannels == 2);
        pair()->setGain(0.2f, 0);
        pair()->setGain(0.4f, 1);
        target()->setGain(0.9f, 1);

        // handed over in the other order, and with a channel of the target itself
        REQUIRE(tracks->moveChannelsToTrack({ pair()->getChannel(1), target()->getChannel(0), pair()->getChannel(0) },
                                            target(), 1).wasOk());

        THEN("they arrive one behind the other, in the order they had, as one undo step") {
            REQUIRE(target()->getNumAudioTrackChannels() == 4);
            REQUIRE(pair()->getNumAudioTrackChannels() == 0);
            REQUIRE(target()->getGain(0) == Catch::Approx(0.75f));
            REQUIRE(target()->getGain(1) == Catch::Approx(0.2f));
            REQUIRE(target()->getGain(2) == Catch::Approx(0.4f));
            REQUIRE(target()->getGain(3) == Catch::Approx(0.9f));
            for (auto channel = 0; channel < 4; ++channel)
                REQUIRE(fileOnChannel(*target(), channel) == targetFile.getFileName());

            // the two were one clip, and are one clip here: beside the
            // target's own of the same file, not a part of it
            auto clips = target()->getPlayListContainer()->getPlayListItems();
            REQUIRE(clips.size() == 2);
            REQUIRE(target()->getResourceGroups().size() == 2);
            REQUIRE(clips[0]->getRegion()->getResourceGroup() != clips[1]->getRegion()->getResourceGroup());
            for (auto clip : clips) {
                REQUIRE(clip->getVoiceSources().size() == 2);
                juce::StringArray channels;
                for (auto resource : clip->getRegion()->getResourceGroup()->getAudioResources())
                    channels.add(juce::String(resource->getChannelMapping().getDestinationChannel()));
                channels.sort(true);
                const auto joined = channels.joinIntoString(",");
                REQUIRE((joined == "0,3" || joined == "1,2"));
            }

            REQUIRE(engine->getUndoManager()->undo());
            REQUIRE(target()->getNumAudioTrackChannels() == 2);
            REQUIRE(pair()->getNumAudioTrackChannels() == 2);
            REQUIRE(pair()->getGain(1) == Catch::Approx(0.4f));
        }
    }

    WHEN("the other track's clip lies behind the channel's") {
        const auto laterClocks = 4.0 * 960.0;
        auto ownClip = clipOfFile(*target(), targetFile);
        ownClip->setAbsolutePosition(laterClocks, audium::clocks);
        REQUIRE(ownClip->getAbsolutePosition(audium::clocks) > 0.0);

        REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), targetChannels).wasOk());

        THEN("the clips of the track are in the order of their places") {
            auto clips = target()->getPlayListContainer()->getPlayListItems();
            REQUIRE(clips.size() == 2);
            REQUIRE(clips[0] == clipOfFile(*target(), sourceFile));
            REQUIRE(clips[0]->getAbsolutePosition(audium::clocks) < clips[1]->getAbsolutePosition(audium::clocks));
            REQUIRE(target()->getPlayListContainer()->sortedByPosition());
        }
    }

    WHEN("channels that look alike are copied to a new track together") {
        // a channel of the file beside a clip of the same file, at the same place
        REQUIRE(tracks->addAudioFiles({ sourceFile.getFullPathName() }, 0.0, nullptr, false));
        auto twin = [&] { return tracks->getAudioTrack(numTracks); };
        REQUIRE(twin()->getNumAudioTrackChannels() == 1);
        REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, twin(), 1).wasOk());
        REQUIRE(twin()->getPlayListContainer()->getPlayListItems().size() == 2);

        twin()->getChannel(0)->setSelected(true);
        twin()->getChannel(1)->setSelected(true);
        const auto tracksBefore = tracks->getNumItems();
        REQUIRE(tracks->copySelectedChannelsToNewTrack());

        THEN("each is a clip of its own there as well") {
            REQUIRE(tracks->getNumItems() == tracksBefore + 1);
            auto copy = tracks->getAudioTrack(tracksBefore);
            REQUIRE(copy->getNumAudioTrackChannels() == 2);
            auto clips = copy->getPlayListContainer()->getPlayListItems();
            REQUIRE(clips.size() == 2);
            REQUIRE(clips[0]->getRegion()->getResourceGroup() != clips[1]->getRegion()->getResourceGroup());
            for (auto clip : clips)
                REQUIRE(clip->getVoiceSources().size() == 1);
        }
    }

    WHEN("the place to drop it at is past the other track's channels") {
        REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), targetChannels + 5).wasOk());

        THEN("it is the last channel there") {
            REQUIRE(target()->getNumAudioTrackChannels() == targetChannels + 1);
            REQUIRE(target()->getGain(targetChannels) == Catch::Approx(0.5f));
            REQUIRE(fileOnChannel(*target(), targetChannels) == sourceFile.getFileName());
        }
    }

    WHEN("the project has no audio channel left") {
        // empty channels on a track of their own
        auto filler = tracks->createNewAudioTrack("filler");
        filler->ensureNumChannels(MAX_AUDIO_CHANNELS - tracks->getNumAudioTrackChannels());
        REQUIRE(tracks->getNumAudioTrackChannels() == MAX_AUDIO_CHANNELS);

        THEN("a channel still moves, with its file and clip") {
            REQUIRE(tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), 0).wasOk());
            REQUIRE(tracks->getNumAudioTrackChannels() == MAX_AUDIO_CHANNELS);
            REQUIRE(target()->getNumAudioTrackChannels() == targetChannels + 1);
            REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels - 1);
            REQUIRE(target()->getGain(0) == Catch::Approx(0.5f));
            REQUIRE(fileOnChannel(*target(), 0) == sourceFile.getFileName());
            REQUIRE(clipOfFile(*target(), sourceFile)->getDynamics().getGain(0) == Catch::Approx(0.25));
        }

        THEN("a copy is refused, and says why") {
            const auto result = tracks->moveChannelsToTrack({ source()->getChannel(0) }, target(), 0, true);
            REQUIRE(result.failed());
            REQUIRE(result.getErrorMessage().contains(juce::String(MAX_AUDIO_CHANNELS)));
            REQUIRE(target()->getNumAudioTrackChannels() == targetChannels);
            REQUIRE(source()->getNumAudioTrackChannels() == sourceChannels);
        }
    }
}
