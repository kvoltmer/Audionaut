//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/Resource/AudioResourceContainer.h"

#include "TestUtils.h"
#include "TestEngine.h"

// A project whose audio file is gone still opens: the file's resources are
// missing, its clips stay where they are and play nothing, and the file can
// be located again - the same operation replaces a file that is there.

using namespace audium;

namespace {

/// A sine of the given length and channel count, written to `target`.
File writeTone (const File& target, int numChannels, double lengthInSeconds)
{
    target.getParentDirectory().createDirectory();
    target.deleteFile();

    std::unique_ptr<OutputStream> stream (target.createOutputStream());
    REQUIRE(stream != nullptr);

    WavAudioFormat wav;
    auto options = AudioFormatWriter::Options{}.withSampleRate (44100.0)
                       .withNumChannels (numChannels)
                       .withBitsPerSample (16);
    auto writer = wav.createWriterFor (stream, options);
    REQUIRE(writer != nullptr);

    const auto numSamples = static_cast<int> (44100.0 * lengthInSeconds);
    AudioBuffer<float> buffer (numChannels, numSamples);
    for (auto channel = 0; channel < numChannels; channel++)
        for (auto s = 0; s < numSamples; s++)
            buffer.setSample (channel, s, 0.5f * static_cast<float> (std::sin (MathConstants<double>::twoPi * 220.0 * (channel + 1) * s / 44100.0)));

    REQUIRE(writer->writeFromAudioSampleBuffer (buffer, 0, numSamples));
    writer.reset();
    return target;
}

std::vector<std::shared_ptr<AudioResource>> resourcesOf (const AudioTrackContainer& tracks, const String& fileName)
{
    std::vector<std::shared_ptr<AudioResource>> found;
    for (const auto& track : tracks.getAudioTracks())
        for (const auto& resource : track->getAudioResources())
            if (resource->getLocalFile().getFileName() == fileName)
                found.push_back (resource);
    return found;
}

std::shared_ptr<PlayListItem> clipOf (const AudioTrackContainer& tracks, const String& fileName)
{
    for (const auto& track : tracks.getAudioTracks())
        for (const auto& item : track->getPlayListContainer()->getPlayListItems())
            for (const auto& resource : item->getRegion()->getAudioResources())
                if (resource->getLocalFile().getFileName() == fileName)
                    return item;
    return nullptr;
}

} // namespace

SCENARIO("a project with a missing audio file opens, and the file can be located", "[engine][resource][missing]")
{
    TestEngine engine;
    auto store = engine->getProjectFileStore();
    auto tracks = engine->getAudioTrackContainer();
    auto resources = engine->getAudioResourceContainer();

    const auto workDirectory = testOutputDirectory().getChildFile ("missing-audio-" + Uuid().toString());
    const auto outProject = workDirectory.getChildFile ("missing.audium").getChildFile (ProjectFileStore::projectFileName);
    const auto sources = workDirectory.getChildFile ("sources");
    const auto elsewhere = workDirectory.getChildFile ("elsewhere");

    const auto monoSource = writeTone (sources.getChildFile ("mono.wav"), 1, 2.0);
    const auto pairSource = writeTone (sources.getChildFile ("pair.wav"), 2, 2.0);

    GIVEN("a saved project with a mono file and a stereo file") {
        engine->getProjectSerializer()->createNewProject();
        REQUIRE(tracks->addAudioFiles ({ monoSource.getFullPathName() }, 0.0, nullptr, false));
        REQUIRE(tracks->addAudioFiles ({ pairSource.getFullPathName() }, 0.0, nullptr, false));
        REQUIRE(store->save (outProject, nullptr));

        const auto audioDirectory = AudioResourceContainer::getAudioFileDirectory (outProject.getParentDirectory());
        const auto packagedMono = audioDirectory.getChildFile ("mono.wav");
        const auto packagedPair = audioDirectory.getChildFile ("pair.wav");
        REQUIRE(packagedMono.existsAsFile());
        REQUIRE(packagedPair.existsAsFile());
        REQUIRE(resources->getMissingAudioFiles().empty());

        const auto monoRegion = clipOf (*tracks, "mono.wav")->getRegion()->getRegionData (audium::seconds);
        const auto monoPosition = clipOf (*tracks, "mono.wav")->getAbsolutePosition (audium::seconds);
        REQUIRE(monoRegion.getLength() == Catch::Approx (2.0));

        auto reopen = [&]
        {
            std::string error;
            const auto opened = store->open (outProject.getParentDirectory(), [&error] (std::string e) { error = e; });
            INFO(error);
            return opened;
        };

        WHEN("the mono file is gone and the project is opened again") {
            REQUIRE(packagedMono.deleteFile());
            REQUIRE(reopen());

            THEN("the project is all there, with the file's resource missing") {
                const auto missing = resources->getMissingAudioFiles();
                REQUIRE(missing.size() == 1);
                REQUIRE(missing[0] == packagedMono);

                const auto monoResources = resourcesOf (*tracks, "mono.wav");
                REQUIRE(monoResources.size() == 1);
                REQUIRE(monoResources[0]->isMissing());
                REQUIRE_FALSE(monoResources[0]->isRecording());
                REQUIRE(monoResources[0]->getFileLength (audium::seconds) == Catch::Approx (2.0));

                auto clip = clipOf (*tracks, "mono.wav");
                REQUIRE(clip != nullptr);
                REQUIRE_FALSE(clip->isRecording());
                REQUIRE(clip->getVoiceSources().empty());
                REQUIRE(clip->getRegion()->getRegionData (audium::seconds) == monoRegion);
                REQUIRE(clip->getAbsolutePosition (audium::seconds) == Catch::Approx (monoPosition));

                // the other file plays as before
                for (const auto& resource : resourcesOf (*tracks, "pair.wav"))
                    REQUIRE_FALSE(resource->isMissing());
                REQUIRE(clipOf (*tracks, "pair.wav")->getVoiceSources().size() == 2);
            }

            THEN("saving and opening it once more loses nothing") {
                REQUIRE(store->save (outProject, nullptr));
                REQUIRE(reopen());

                REQUIRE(resources->getMissingAudioFiles().size() == 1);
                auto clip = clipOf (*tracks, "mono.wav");
                REQUIRE(clip != nullptr);
                REQUIRE(clip->getRegion()->getRegionData (audium::seconds) == monoRegion);
                REQUIRE(packagedPair.existsAsFile());
            }

            THEN("a copy of its clip's files on another track is as long as the file was") {
                // moving or copying a clip to another track clones the resources
                auto otherTrack = tracks->createNewAudioTrack (String());
                auto group = otherTrack->createNewResourceGroup (clipOf (*tracks, "mono.wav")->getRegion()->getResourceGroup());
                REQUIRE(group != nullptr);

                const auto cloned = group->getAudioResources();
                REQUIRE(cloned.size() == 1);
                REQUIRE(cloned[0]->isMissing());
                REQUIRE(group->getMaxLength (audium::seconds) == Catch::Approx (2.0));
            }

            AND_WHEN("the file is located under another name") {
                const auto found = writeTone (elsewhere.getChildFile ("found.wav"), 1, 2.0);
                const auto result = tracks->relocateAudioFile (packagedMono, found);
                INFO(result.getErrorMessage());
                REQUIRE(result.wasOk());

                THEN("the clip plays the file, copied into the project") {
                    REQUIRE(resources->getMissingAudioFiles().empty());
                    REQUIRE(audioDirectory.getChildFile ("found.wav").existsAsFile());

                    auto clip = clipOf (*tracks, "found.wav");
                    REQUIRE(clip != nullptr);
                    REQUIRE(clip->getVoiceSources().size() == 1);
                    REQUIRE(clip->getRegion()->getRegionData (audium::seconds) == monoRegion);
                    REQUIRE(clip->getAbsolutePosition (audium::seconds) == Catch::Approx (monoPosition));
                    REQUIRE(clipOf (*tracks, "mono.wav") == nullptr);
                }

                THEN("undo makes it missing again, and redo locates it again") {
                    REQUIRE(engine->getUndoManager()->undo());
                    REQUIRE(resources->getMissingAudioFiles().size() == 1);
                    REQUIRE(clipOf (*tracks, "mono.wav") != nullptr);
                    REQUIRE(clipOf (*tracks, "mono.wav")->getVoiceSources().empty());

                    REQUIRE(engine->getUndoManager()->redo());
                    REQUIRE(resources->getMissingAudioFiles().empty());
                    REQUIRE(clipOf (*tracks, "found.wav")->getVoiceSources().size() == 1);
                }
            }

            AND_WHEN("the file is located under its own name") {
                const auto result = tracks->relocateAudioFile (packagedMono, monoSource);
                INFO(result.getErrorMessage());
                REQUIRE(result.wasOk());

                THEN("it is back where the project expects it") {
                    REQUIRE(packagedMono.existsAsFile());
                    REQUIRE(resources->getMissingAudioFiles().empty());
                    REQUIRE(clipOf (*tracks, "mono.wav")->getVoiceSources().size() == 1);
                }
            }

            AND_WHEN("a file with too few channels, or none, is offered") {
                const auto notAudio = elsewhere.getChildFile ("notes.wav");
                elsewhere.createDirectory();
                REQUIRE(notAudio.replaceWithText ("not audio"));

                THEN("it is refused and the file stays missing") {
                    REQUIRE(tracks->relocateAudioFile (packagedMono, notAudio).failed());
                    REQUIRE(tracks->relocateAudioFile (packagedMono, elsewhere.getChildFile ("nowhere.wav")).failed());
                    REQUIRE(resources->getMissingAudioFiles().size() == 1);
                    REQUIRE_FALSE(engine->getUndoManager()->canUndo());
                }
            }
        }

        WHEN("both files are gone and lie together in another folder") {
            REQUIRE(elsewhere.createDirectory().wasOk());
            REQUIRE(packagedMono.moveFileTo (elsewhere.getChildFile ("mono.wav")));
            REQUIRE(packagedPair.copyFileTo (elsewhere.getChildFile ("pair.wav")));
            REQUIRE(packagedPair.deleteFile());
            REQUIRE(reopen());
            REQUIRE(resources->getMissingAudioFiles().size() == 2);

            THEN("locating one of them finds the other beside it") {
                const auto result = tracks->relocateAudioFile (packagedMono, elsewhere.getChildFile ("mono.wav"));
                INFO(result.getErrorMessage());
                REQUIRE(result.wasOk());

                REQUIRE(resources->getMissingAudioFiles().empty());
                REQUIRE(clipOf (*tracks, "mono.wav")->getVoiceSources().size() == 1);
                REQUIRE(clipOf (*tracks, "pair.wav")->getVoiceSources().size() == 2);
            }
        }

        WHEN("the mono file, which is there, is replaced by a shorter one") {
            const auto shorter = writeTone (elsewhere.getChildFile ("short.wav"), 1, 1.0);
            const auto result = tracks->relocateAudioFile (packagedMono, shorter);
            INFO(result.getErrorMessage());
            REQUIRE(result.wasOk());

            THEN("the clip plays the new file and its region ends with it") {
                auto clip = clipOf (*tracks, "short.wav");
                REQUIRE(clip != nullptr);
                REQUIRE(clip->getVoiceSources().size() == 1);
                REQUIRE(clip->getRegion()->getRegionData (audium::seconds).getEnd() == Catch::Approx (1.0));
                REQUIRE(clip->getAbsolutePosition (audium::seconds) == Catch::Approx (monoPosition));
                REQUIRE(clipOf (*tracks, "mono.wav") == nullptr);
            }

            THEN("undo brings the old file and the old region back") {
                REQUIRE(engine->getUndoManager()->undo());
                auto clip = clipOf (*tracks, "mono.wav");
                REQUIRE(clip != nullptr);
                REQUIRE(clip->getVoiceSources().size() == 1);
                REQUIRE(clip->getRegion()->getRegionData (audium::seconds) == monoRegion);
            }
        }

        WHEN("a region of the mono file starts inside it") {
            clipOf (*tracks, "mono.wav")->getRegion()->setRegionData ({ 0.5, 2.0 }, audium::seconds);

            AND_WHEN("the file is replaced by one that ends inside the region") {
                const auto shorter = writeTone (elsewhere.getChildFile ("short.wav"), 1, 1.0);
                const auto result = tracks->relocateAudioFile (packagedMono, shorter);
                INFO(result.getErrorMessage());
                REQUIRE(result.wasOk());

                THEN("the region is cut at the end and starts where it started") {
                    const auto region = clipOf (*tracks, "short.wav")->getRegion()->getRegionData (audium::seconds);
                    REQUIRE(region.getStart() == Catch::Approx (0.5));
                    REQUIRE(region.getEnd() == Catch::Approx (1.0));
                }
            }

            AND_WHEN("the file is to be replaced by one that ends before the region") {
                const auto tooShort = writeTone (elsewhere.getChildFile ("tooshort.wav"), 1, 0.25);
                const auto result = tracks->relocateAudioFile (packagedMono, tooShort);

                THEN("that is refused and nothing changes") {
                    REQUIRE(result.failed());
                    REQUIRE(result.getErrorMessage().contains ("too short"));
                    REQUIRE(clipOf (*tracks, "mono.wav") != nullptr);
                    REQUIRE_FALSE(engine->getUndoManager()->canUndo());
                }
            }
        }

        WHEN("both files are gone and lie in two other folders") {
            const auto farAway = workDirectory.getChildFile ("far-away");
            REQUIRE(elsewhere.createDirectory().wasOk());
            REQUIRE(farAway.createDirectory().wasOk());
            REQUIRE(packagedMono.moveFileTo (elsewhere.getChildFile ("mono.wav")));
            REQUIRE(packagedPair.moveFileTo (farAway.getChildFile ("pair.wav")));
            REQUIRE(reopen());
            REQUIRE(resources->getMissingAudioFiles().size() == 2);

            THEN("locating one of them with the other handed in finds both") {
                const auto result = tracks->relocateAudioFile (packagedMono, elsewhere.getChildFile ("mono.wav"),
                                                               { farAway.getChildFile ("pair.wav") });
                INFO(result.getErrorMessage());
                REQUIRE(result.wasOk());

                REQUIRE(resources->getMissingAudioFiles().empty());
                REQUIRE(clipOf (*tracks, "pair.wav")->getVoiceSources().size() == 2);

                // one undo step for both
                REQUIRE(engine->getUndoManager()->undo());
                REQUIRE_FALSE(engine->getUndoManager()->canUndo());
            }
        }

        WHEN("the stereo file is to be replaced by a mono one") {
            const auto result = tracks->relocateAudioFile (packagedPair, monoSource);

            THEN("that is refused and nothing changes") {
                REQUIRE(result.failed());
                REQUIRE(result.getErrorMessage().contains ("pair.wav"));
                REQUIRE(clipOf (*tracks, "pair.wav")->getVoiceSources().size() == 2);
                REQUIRE_FALSE(engine->getUndoManager()->canUndo());
            }
        }

        WHEN("a file the project does not use is to be replaced") {
            THEN("that is refused") {
                REQUIRE(tracks->relocateAudioFile (elsewhere.getChildFile ("stranger.wav"), monoSource).failed());
            }
        }
    }

    workDirectory.deleteRecursively();
}

SCENARIO("a resource that names no file is not a missing one", "[engine][resource][missing]")
{
    const auto baseDirectory = testOutputDirectory();

    GIVEN("resource JSON without a path, and with an empty one") {
        json noPath = { { "number_of_channels", 1 } };
        json emptyPath = { { "relative_file_path", "" } };

        THEN("reading its URL fails, so the project is reported unreadable") {
            REQUIRE_THROWS(AudioResource::urlFromJson (noPath, baseDirectory));
            REQUIRE_THROWS(AudioResource::urlFromJson (emptyPath, baseDirectory));
        }
    }

    GIVEN("resource JSON naming a file that is not there") {
        json gone = { { "relative_file_path", "Media/Audio/gone.wav" } };

        THEN("its URL is where the file is expected") {
            REQUIRE(AudioResource::urlFromJson (gone, baseDirectory).getLocalFile()
                    == baseDirectory.getChildFile ("Media/Audio/gone.wav"));
        }
    }
}
