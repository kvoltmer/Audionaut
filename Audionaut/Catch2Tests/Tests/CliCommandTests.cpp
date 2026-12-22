#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <iostream>
#include <sstream>
#include <nlohmann/json.hpp>

#include "Cli/Commands/Commands.h"
#include "Engine/Effects/Hosting/PluginHost.h"
#include "Engine/Project/ProjectFileStore.h"
#include "TestPluginInstance.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Playback/PlaybackDefines.h"

using namespace audium;

// The run* functions own the whole headless lifecycle (MessageManager,
// engine, teardown) per invocation, so these tests must not hold their own
// MessageManager or engine across calls - they drive the commands exactly
// like main() does and inspect the results on disk.

namespace {

juce::ArgumentList makeArgs (const juce::String& commandLine)
{
    return juce::ArgumentList ("audionaut-cli", commandLine);
}

juce::File makeWorkDirectory()
{
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("audionaut-cli-tests");
    dir.deleteRecursively();
    REQUIRE (dir.createDirectory());
    return dir;
}

const auto testFilesDir = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/";

// Parses a saved Project.json (tolerating the trailing NUL that versions
// before 1.6.6 wrote, which strict parsers reject).
nlohmann::json readProjectJson (const juce::File& project)
{
    auto text = project.getChildFile ("Project.json").loadFileAsString().toStdString();
    while (! text.empty() && (text.back() == '\0' || text.back() == '\n'))
        text.pop_back();
    return nlohmann::json::parse (text);
}

// Empty containers are omitted from the persisted JSON, hence the .value()
// fallbacks for tracks without clips or resource groups.
int countPlayListItems (const nlohmann::json& projectJson)
{
    int count = 0;
    for (auto& track : projectJson["audium"]["audio_tracks"])
        count += (int) track.value ("play_list_vector", nlohmann::json::array()).size();
    return count;
}

std::vector<std::string> allRegionNames (const nlohmann::json& projectJson)
{
    std::vector<std::string> names;
    for (auto& track : projectJson["audium"]["audio_tracks"])
        for (auto& group : track.value ("resource_groups", nlohmann::json::array()))
            for (auto& region : group.value ("regions", nlohmann::json::array()))
                names.push_back (region["name"].get<std::string>());
    return names;
}

std::vector<double> clipPositionsClocks (const nlohmann::json& projectJson)
{
    std::vector<double> positions;
    for (auto& track : projectJson["audium"]["audio_tracks"])
        for (auto& item : track.value ("play_list_vector", nlohmann::json::array()))
            positions.push_back (item["position_clocks"].get<double>());
    return positions;
}

// start/end (source-relative seconds) of the region with the given name
std::pair<double, double> regionRangeSeconds (const nlohmann::json& projectJson,
                                              const std::string& name)
{
    for (auto& track : projectJson["audium"]["audio_tracks"])
        for (auto& group : track.value ("resource_groups", nlohmann::json::array()))
            for (auto& region : group.value ("regions", nlohmann::json::array()))
                if (region["name"] == name)
                    return { region["start"].get<double>(), region["end"].get<double>() };
    return { -1.0, -1.0 };
}

} // namespace

SCENARIO ("cli option parsing", "[cli]")
{
    GIVEN ("a command line with = and space separated option values") {
        auto args = makeArgs ("create /tmp/foo.audium --channels 4 --mode=random rest");

        WHEN ("the options are taken") {
            auto channels = cli::takeOptionValue (args, "--channels");
            auto mode = cli::takeOptionValue (args, "--mode");

            THEN ("both forms yield their value and only plain args remain") {
                REQUIRE (channels == "4");
                REQUIRE (mode == "random");

                auto plain = cli::getPlainArguments (args);
                REQUIRE (plain.size() == 2);
                REQUIRE (plain[0] == "/tmp/foo.audium");
                REQUIRE (plain[1] == "rest");
            }
        }
    }
}

SCENARIO ("cli create and info", "[cli]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("created.audium");

    cli::CliContext context;
    context.quiet = true;

    GIVEN ("a create invocation") {
        auto exitCode = cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context);

        THEN ("a valid project package exists") {
            REQUIRE (exitCode == cli::exitOk);
            REQUIRE (ProjectFileStore::isValidProjectStructure (project));
        }

        WHEN ("info runs on it") {
            REQUIRE (cli::runInfo (makeArgs ("info " + project.getFullPathName()), context) == cli::exitOk);
        }

        THEN ("Project.json is plain JSON without a trailing NUL (#84)") {
            auto text = project.getChildFile ("Project.json").loadFileAsString().toStdString();
            REQUIRE_FALSE (text.empty());
            REQUIRE (text.back() == '}');
            REQUIRE_NOTHROW (nlohmann::json::parse (text));
        }

        WHEN ("Project.json ends with the NUL terminator older versions wrote") {
            auto projectJson = project.getChildFile ("Project.json");
            REQUIRE (projectJson.appendData ("", 1));

            THEN ("it still loads") {
                REQUIRE (cli::runInfo (makeArgs ("info " + project.getFullPathName()), context) == cli::exitOk);
            }
        }

        WHEN ("create runs again on the same path") {
            THEN ("it refuses to overwrite") {
                REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName()), context)
                         == cli::exitFailure);
            }
        }
    }

    GIVEN ("a missing project") {
        THEN ("info fails with a usage error") {
            REQUIRE (cli::runInfo (makeArgs ("info " + workDir.getChildFile ("nope.audium").getFullPathName()),
                                   context)
                     == cli::exitUsage);
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli split and create-region", "[cli][region]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("regions.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    GIVEN ("a project with a one-second clip at the timeline start") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        auto baselineItems = countPlayListItems (readProjectJson (project));

        WHEN ("split runs at 0.5 seconds") {
            REQUIRE (cli::runSplit (makeArgs ("split " + project.getFullPathName()
                                              + " --at 0.5 --unit seconds"),
                                    context)
                     == cli::exitOk);

            THEN ("the clip became two and both pieces have derived region names") {
                auto json = readProjectJson (project);
                REQUIRE (countPlayListItems (json) == baselineItems + 1);

                auto names = allRegionNames (json);
                REQUIRE (std::count (names.begin(), names.end(), "sine-0dB-01") == 1);
                REQUIRE (std::count (names.begin(), names.end(), "sine-0dB-02") == 1);
            }
        }

        WHEN ("split runs at beat 2 (1-based, half a second at 120 BPM)") {
            REQUIRE (cli::runSplit (makeArgs ("split " + project.getFullPathName()
                                              + " --at 2 --unit beats"),
                                    context)
                     == cli::exitOk);

            THEN ("the clip became two") {
                REQUIRE (countPlayListItems (readProjectJson (project)) == baselineItems + 1);
            }
        }

        WHEN ("split targets a position outside every clip") {
            nlohmann::json envelope;
            context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };
            auto exitCode = cli::runSplit (makeArgs ("split " + project.getFullPathName()
                                                     + " --at 10 --unit seconds"),
                                           context);
            context.envelopeSink = nullptr;

            THEN ("it fails without touching the project") {
                REQUIRE (exitCode == cli::exitFailure);
                REQUIRE (countPlayListItems (readProjectJson (project)) == baselineItems);
            }

            THEN ("the error names the position as given and in the other units") {
                REQUIRE (envelope["error"]["code"] == "nothing_to_split");
                auto message = envelope["error"]["message"].get<std::string>();
                REQUIRE (message.find ("10 seconds") != std::string::npos);
                REQUIRE (message.find ("10 s") != std::string::npos);
                REQUIRE (message.find ("bar 6") != std::string::npos); // 10 s at 120 BPM = 5 bars past bar 1
            }
        }

        WHEN ("split targets the clip's exact start") {
            nlohmann::json envelope;
            context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };
            auto exitCode = cli::runSplit (makeArgs ("split " + project.getFullPathName() + " --at 1"),
                                           context);
            context.envelopeSink = nullptr;

            THEN ("there is nothing to cut, and the error says so") {
                REQUIRE (exitCode == cli::exitFailure);
                REQUIRE (countPlayListItems (readProjectJson (project)) == baselineItems);
                auto message = envelope["error"]["message"].get<std::string>();
                REQUIRE (message.find ("1 bars (0 s, bar 1)") != std::string::npos);
                REQUIRE (message.find ("start or end") != std::string::npos);
            }
        }

        WHEN ("split is missing --at") {
            REQUIRE (cli::runSplit (makeArgs ("split " + project.getFullPathName()), context)
                     == cli::exitUsage);
        }

        WHEN ("create-region covers the middle of the clip") {
            REQUIRE (cli::runCreateRegion (makeArgs ("create-region " + project.getFullPathName()
                                                     + " --name chorus --start 0.25 --end 0.75 --unit seconds"),
                                           context)
                     == cli::exitOk);

            THEN ("a region with that name exists and the arrangement is unchanged") {
                auto json = readProjectJson (project);
                auto names = allRegionNames (json);
                REQUIRE (std::count (names.begin(), names.end(), "chorus") == 1);
                REQUIRE (countPlayListItems (json) == baselineItems);
            }
        }

        WHEN ("create-region is given the name of an existing region") {
            THEN ("it fails as name_taken with nothing created (#186)") {
                nlohmann::json envelope;
                cli::CliContext capturing;
                capturing.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

                REQUIRE (cli::runCreateRegion (makeArgs ("create-region " + project.getFullPathName()
                                                         + " --name sine-0dB --start 0.25 --end 0.75 --unit seconds"),
                                               capturing)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "name_taken");
                auto names = allRegionNames (readProjectJson (project));
                REQUIRE (std::count (names.begin(), names.end(), "sine-0dB") == 1);
            }
        }

        WHEN ("create-region's range reaches beyond the clip") {
            REQUIRE (cli::runCreateRegion (makeArgs ("create-region " + project.getFullPathName()
                                                     + " --name tail --start 0.5 --end 2.0 --unit seconds"),
                                           context)
                     == cli::exitFailure);
        }

        WHEN ("create-region covers a late clip exactly, up to just inside its end (#186)") {
            // the reported case: a short clip far into the timeline, range from
            // its start to one microsecond before its end
            REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                               + audioFile.getFullPathName()
                                               + " --position 950.4206349206352"),
                                     context)
                     == cli::exitOk);
            REQUIRE (cli::runCreateRegion (makeArgs ("create-region " + project.getFullPathName()
                                                     + " --name late --start 950.4206349206352"
                                                     + " --end 951.4206339206352 --unit seconds"),
                                           context)
                     == cli::exitOk);

            THEN ("the region exists") {
                auto names = allRegionNames (readProjectJson (project));
                REQUIRE (std::count (names.begin(), names.end(), "late") == 1);
            }
        }

        WHEN ("create-region is missing its name or range") {
            REQUIRE (cli::runCreateRegion (makeArgs ("create-region " + project.getFullPathName()
                                                     + " --start 1 --end 2"),
                                           context)
                     == cli::exitUsage);
            REQUIRE (cli::runCreateRegion (makeArgs ("create-region " + project.getFullPathName()
                                                     + " --name x --start 2 --end 1"),
                                           context)
                     == cli::exitUsage);
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli clip editing and set-region", "[cli][region]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("clips.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    auto projectArg = project.getFullPathName();

    GIVEN ("a project with a one-second clip (region \"sine-0dB\") at the start") {
        REQUIRE (cli::runCreate (makeArgs ("create " + projectArg + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + projectArg + " " + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);

        WHEN ("the clip is moved to 2 seconds (96 clocks at 120 BPM)") {
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --region sine-0dB --to 2 --unit seconds"),
                                       context)
                     == cli::exitOk);

            THEN ("its persisted position moved") {
                auto positions = clipPositionsClocks (readProjectJson (project));
                REQUIRE (positions.size() == 1);
                REQUIRE (positions[0] == 96.0);
            }
        }

        // track ids are indices, so a track created now gets the old count as id
        const auto baselineTracks = readProjectJson (project)["audium"]["audio_tracks"].size();
        auto clipsOnTrack = [] (const nlohmann::json& track) {
            return track.value ("play_list_vector", nlohmann::json::array());
        };

        WHEN ("the clip is moved to a new track without --to") {
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --region sine-0dB --to-track new"),
                                       context)
                     == cli::exitOk);

            THEN ("the new track holds the only clip, at the same position") {
                auto json = readProjectJson (project);
                auto tracks = json["audium"]["audio_tracks"];
                REQUIRE (tracks.size() == baselineTracks + 1);
                REQUIRE (countPlayListItems (json) == 1);
                auto moved = clipsOnTrack (tracks.back());
                REQUIRE (moved.size() == 1);
                REQUIRE (moved[0]["position_clocks"].get<double>() == 0.0);
            }

            THEN ("the new track got a track colour, not the pink default") {
                auto tracks = readProjectJson (project)["audium"]["audio_tracks"];
                REQUIRE (tracks.back()["colour"].get<std::string>()
                         != juce::Colours::pink.toString().toStdString());
            }
        }

        WHEN ("two placements are moved to the same other track one by one") {
            REQUIRE (cli::runPlaceClip (makeArgs ("place-clip " + projectArg
                                                  + " --region sine-0dB --at 5 --unit seconds"),
                                        context)
                     == cli::exitOk);
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --at 5 --unit seconds --to-track new"),
                                       context)
                     == cli::exitOk);
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --at 0.5 --unit seconds --to 2 --to-track "
                                                 + juce::String ((int) baselineTracks)),
                                       context)
                     == cli::exitOk);

            THEN ("both land on the new track and share one resource group there") {
                auto json = readProjectJson (project);
                auto tracks = json["audium"]["audio_tracks"];
                REQUIRE (tracks.size() == baselineTracks + 1);
                REQUIRE (countPlayListItems (json) == 2);
                REQUIRE (clipsOnTrack (tracks.back()).size() == 2);
                auto groups = tracks.back().value ("resource_groups", nlohmann::json::array());
                auto groupsWithResources = std::count_if (groups.begin(), groups.end(), [] (auto& group) {
                    return ! group.value ("resources", nlohmann::json::array()).empty();
                });
                REQUIRE (groupsWithResources == 1);
            }
        }

        WHEN ("a clip is moved to a track that does not exist") {
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --region sine-0dB --to-track 7"),
                                       context)
                     == cli::exitFailure);
        }

        WHEN ("the region is placed a second time at 5 seconds") {
            REQUIRE (cli::runPlaceClip (makeArgs ("place-clip " + projectArg
                                                  + " --region sine-0dB --at 5 --unit seconds"),
                                        context)
                     == cli::exitOk);

            THEN ("two clips of the same region exist") {
                REQUIRE (clipPositionsClocks (readProjectJson (project)).size() == 2);
            }

            AND_WHEN ("all placements are removed by region name") {
                REQUIRE (cli::runRemoveClip (makeArgs ("remove-clip " + projectArg
                                                       + " --region sine-0dB"),
                                             context)
                         == cli::exitOk);

                THEN ("the timeline is empty but the region survives") {
                    auto json = readProjectJson (project);
                    REQUIRE (clipPositionsClocks (json).empty());
                    auto names = allRegionNames (json);
                    REQUIRE (std::count (names.begin(), names.end(), "sine-0dB") == 1);
                }

                AND_WHEN ("unused regions are cleaned up") {
                    REQUIRE (cli::runCleanupRegions (makeArgs ("cleanup-regions " + projectArg),
                                                     context)
                             == cli::exitOk);

                    THEN ("the orphaned region is gone") {
                        REQUIRE (allRegionNames (readProjectJson (project)).empty());
                    }
                }
            }

            AND_WHEN ("--delete-region is asked for while another clip still uses the region") {
                REQUIRE (cli::runRemoveClip (makeArgs ("remove-clip " + projectArg
                                                       + " --at 5 --unit seconds --delete-region"),
                                             context)
                         == cli::exitFailure);
            }
        }

        WHEN ("a clip is removed by position") {
            REQUIRE (cli::runRemoveClip (makeArgs ("remove-clip " + projectArg
                                                   + " --at 0.5 --unit seconds"),
                                         context)
                     == cli::exitOk);

            THEN ("the timeline is empty") {
                REQUIRE (clipPositionsClocks (readProjectJson (project)).empty());
            }
        }

        WHEN ("nothing matches the clip address") {
            REQUIRE (cli::runRemoveClip (makeArgs ("remove-clip " + projectArg
                                                   + " --at 30 --unit seconds"),
                                         context)
                     == cli::exitFailure);
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --region nope --to 1"),
                                       context)
                     == cli::exitFailure);
        }

        WHEN ("the region is retrimmed to its first half and renamed") {
            REQUIRE (cli::runSetRegion (makeArgs ("set-region " + projectArg
                                                  + " --region sine-0dB --length 0.5 --unit seconds"
                                                  + " --rename lead"),
                                        context)
                     == cli::exitOk);

            THEN ("the persisted range and name changed") {
                auto json = readProjectJson (project);
                auto range = regionRangeSeconds (json, "lead");
                REQUIRE (range.first == 0.0);
                REQUIRE (range.second == 0.5);
            }
        }

        WHEN ("a retrim reaches past the source audio") {
            REQUIRE (cli::runSetRegion (makeArgs ("set-region " + projectArg
                                                  + " --region sine-0dB --end 30 --unit seconds"),
                                        context)
                     == cli::exitOk);

            THEN ("the range is clamped to the one-second source") {
                auto range = regionRangeSeconds (readProjectJson (project), "sine-0dB");
                REQUIRE (range.first == 0.0);
                REQUIRE (range.second == 1.0);
            }
        }

        WHEN ("a retrim from the start asks for more than the source holds (#189)") {
            REQUIRE (cli::runSetRegion (makeArgs ("set-region " + projectArg
                                                  + " --region sine-0dB --start 0 --length 1.5 --unit seconds"),
                                        context)
                     == cli::exitOk);

            THEN ("the region is the whole source and never starts below zero") {
                auto range = regionRangeSeconds (readProjectJson (project), "sine-0dB");
                REQUIRE (range.first == 0.0);
                REQUIRE (range.second == 1.0);
            }
        }

        WHEN ("clip gain is set in dB on one channel and linear on all") {
            REQUIRE (cli::runClipGain (makeArgs ("clip-gain " + projectArg
                                                 + " --region sine-0dB --gain -6 --db --channel 0"),
                                       context)
                     == cli::exitOk);

            THEN ("the persisted gain vector holds -6 dB") {
                auto json = readProjectJson (project);
                bool found = false;
                for (auto& track : json["audium"]["audio_tracks"])
                    for (auto& item : track.value ("play_list_vector", nlohmann::json::array()))
                        if (item.contains ("gain_vector")) {
                            REQUIRE (item["gain_vector"].size() == 1);
                            REQUIRE (item["gain_vector"][0].get<double>()
                                     == Catch::Approx (0.5011872336272722));
                            found = true;
                        }
                REQUIRE (found);
            }
        }

        WHEN ("clip fades are set in seconds with a linear fade-in curve") {
            REQUIRE (cli::runClipFades (makeArgs ("clip-fades " + projectArg
                                                  + " --region sine-0dB --unit seconds"
                                                  + " --fade-in 0.25 --fade-out 0.1 --fade-in-curve 1"),
                                        context)
                     == cli::exitOk);

            THEN ("the persisted fades hold the clock equivalents") {
                auto json = readProjectJson (project);
                bool found = false;
                for (auto& track : json["audium"]["audio_tracks"])
                    for (auto& item : track.value ("play_list_vector", nlohmann::json::array()))
                        if (item.contains ("fade_in_clocks")) {
                            // 0.25 s / 0.1 s at 120 BPM = 12 / 4.8 clocks
                            REQUIRE (item["fade_in_clocks"].get<double>() == Catch::Approx (12.0));
                            REQUIRE (item["fade_out_clocks"].get<double>() == Catch::Approx (4.8));
                            REQUIRE (item["fade_in_curve"].get<double>() == Catch::Approx (1.0));
                            REQUIRE (! item.contains ("fade_out_curve")); // still the default
                            found = true;
                        }
                REQUIRE (found);
            }
        }

        WHEN ("clip-gain and clip-fades get unusable options") {
            REQUIRE (cli::runClipGain (makeArgs ("clip-gain " + projectArg + " --region sine-0dB"),
                                       context)
                     == cli::exitUsage);
            REQUIRE (cli::runClipGain (makeArgs ("clip-gain " + projectArg
                                                 + " --region sine-0dB --gain 1 --channel 7"),
                                       context)
                     == cli::exitUsage);
            REQUIRE (cli::runClipFades (makeArgs ("clip-fades " + projectArg + " --region sine-0dB"),
                                        context)
                     == cli::exitUsage);
            REQUIRE (cli::runClipFades (makeArgs ("clip-fades " + projectArg
                                                  + " --region sine-0dB --fade-in -1"),
                                        context)
                     == cli::exitUsage);
        }

        WHEN ("set-region gets contradictory or missing options") {
            REQUIRE (cli::runSetRegion (makeArgs ("set-region " + projectArg
                                                  + " --region sine-0dB --end 2 --length 1"),
                                        context)
                     == cli::exitUsage);
            REQUIRE (cli::runSetRegion (makeArgs ("set-region " + projectArg + " --region sine-0dB"),
                                        context)
                     == cli::exitUsage);
            REQUIRE (cli::runSetRegion (makeArgs ("set-region " + projectArg
                                                  + " --region nope --length 1"),
                                        context)
                     == cli::exitFailure);
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli import and export round trip", "[cli]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("roundtrip.audium");
    auto outputFile = workDir.getChildFile ("bounce.wav");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    GIVEN ("a project with an imported sine file") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);

        WHEN ("one region is exported while its clip carries a fade-in") {
            auto clipFile = workDir.getChildFile ("clip.wav");
            REQUIRE (cli::runClipFades (makeArgs ("clip-fades " + project.getFullPathName()
                                                  + " --region sine-0dB --fade-in 0.4 --unit seconds"),
                                        context)
                     == cli::exitOk);
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + clipFile.getFullPathName() + " --region sine-0dB"
                                               + " --channels 1"),
                                     context)
                     == cli::exitOk);

            THEN ("the bounce is the region's length and dry - the clip's fade is not rendered") {
                REQUIRE (clipFile.existsAsFile());

                juce::AudioFormatManager formatManager;
                formatManager.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (clipFile));
                REQUIRE (reader != nullptr);

                // the one-second region, within a block of tolerance
                REQUIRE (reader->lengthInSamples
                         == Catch::Approx (reader->sampleRate).margin (reader->sampleRate * 0.05));

                juce::AudioBuffer<float> buffer (1, (int) reader->lengthInSamples);
                reader->read (&buffer, 0, (int) reader->lengthInSamples, 0, true, false);

                auto samples = buffer.getNumSamples();
                auto headMagnitude = buffer.getMagnitude (0, 0, samples / 10);
                auto tailMagnitude = buffer.getMagnitude (0, samples / 2, samples / 2);

                REQUIRE (tailMagnitude > 0.9f); // the 0 dB sine
                REQUIRE (headMagnitude > 0.9f); // full scale from the first samples: no fade
            }
        }

        WHEN ("an unknown region is exported") {
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + outputFile.getFullPathName() + " --region nope"),
                                     context)
                     == cli::exitFailure);
        }

        WHEN ("the project is exported at a bit depth the WAV writer rejects") {
            nlohmann::json envelope;
            context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };
            auto exitCode = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                      + outputFile.getFullPathName()
                                                      + " --channels 1 --bit-depth 12"),
                                            context);
            context.envelopeSink = nullptr;

            THEN ("the verb fails, says why, and leaves no file behind") {
                REQUIRE (exitCode != cli::exitOk);
                REQUIRE (envelope["ok"] == false);
                auto message = envelope["error"]["message"].get<std::string>();
                REQUIRE (message.find ("12") != std::string::npos);
                REQUIRE_FALSE (outputFile.existsAsFile());
            }
        }

        WHEN ("a failing export targets a file left over from an earlier run") {
            REQUIRE (outputFile.replaceWithText ("stale"));
            nlohmann::json envelope;
            context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };
            auto exitCode = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                      + outputFile.getFullPathName()
                                                      + " --channels 1 --bit-depth 12"),
                                            context);
            context.envelopeSink = nullptr;

            THEN ("the leftover is not passed off as the result") {
                REQUIRE (exitCode != cli::exitOk);
                REQUIRE (envelope["ok"] == false);
                REQUIRE (outputFile.loadFileAsString() == "stale");
            }
        }

        WHEN ("the project is exported") {
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + outputFile.getFullPathName() + " --channels 1"),
                                     context)
                     == cli::exitOk);

            THEN ("the bounce contains the (non-silent) sine") {
                REQUIRE (outputFile.existsAsFile());

                juce::AudioFormatManager formatManager;
                formatManager.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (outputFile));
                REQUIRE (reader != nullptr);
                REQUIRE (reader->lengthInSamples > 0);

                juce::AudioBuffer<float> buffer (1, (int) reader->lengthInSamples);
                reader->read (&buffer, 0, (int) reader->lengthInSamples, 0, true, false);
                REQUIRE (buffer.getMagnitude (0, 0, buffer.getNumSamples()) > 0.5f);
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli export picks the format from the output extension", "[cli][export][flac]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("formats.audium");

    cli::CliContext context;
    context.quiet = true;

    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    auto readerFor = [] (const juce::File& file) {
        juce::AudioFormatManager formatManager;
        formatManager.registerBasicFormats();
        return std::unique_ptr<juce::AudioFormatReader> (formatManager.createReaderFor (file));
    };

    GIVEN ("a project with a 32-bit float file imported") {
        // one second of a quiet constant, written as 32-bit float
        auto source = workDir.getChildFile ("float-source.wav");
        {
            std::unique_ptr<juce::OutputStream> stream (source.createOutputStream());
            REQUIRE (stream != nullptr);
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options{}
                                                           .withSampleRate (44100.0)
                                                           .withNumChannels (1)
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            REQUIRE (writer != nullptr);
            juce::AudioBuffer<float> buffer (1, 44100);
            for (auto s = 0; s < buffer.getNumSamples(); s++)
                buffer.setSample (0, s, 0.25f);
            REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
        }
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " " + source.getFullPathName()),
                                 context)
                 == cli::exitOk);
        auto regionName = source.getFileNameWithoutExtension();

        WHEN ("the project is exported to a .flac file") {
            auto output = workDir.getChildFile ("mix.flac");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + output.getFullPathName() + " --channels 1"),
                                     context)
                     == cli::exitOk);

            THEN ("a FLAC file is written and the result says so") {
                REQUIRE (envelope["result"]["format"] == "flac");
                auto reader = readerFor (output);
                REQUIRE (reader != nullptr);
                REQUIRE (reader->getFormatName() == "FLAC file");
                REQUIRE (reader->lengthInSamples > 0);
            }
        }

        WHEN ("the float region is exported to FLAC without a bit depth") {
            auto output = workDir.getChildFile ("region.flac");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + output.getFullPathName() + " --region " + regionName),
                                     context)
                     == cli::exitOk);

            THEN ("it is written as deep as FLAC goes: 24 bits") {
                REQUIRE (envelope["result"]["bitDepth"] == 24);
                auto reader = readerFor (output);
                REQUIRE (reader != nullptr);
                REQUIRE (reader->bitsPerSample == 24);
            }
        }

        WHEN ("a 32-bit FLAC is asked for explicitly") {
            auto output = workDir.getChildFile ("deep.flac");
            auto exitCode = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                      + output.getFullPathName() + " --channels 1 --bit-depth 32"),
                                            context);

            THEN ("the verb refuses instead of quietly writing 24 bits") {
                REQUIRE (exitCode == cli::exitUsage);
                REQUIRE_FALSE (output.existsAsFile());
            }
        }

        WHEN ("the project is exported multi-mono to FLAC") {
            auto output = workDir.getChildFile ("stems.flac");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + output.getFullPathName() + " --multi-mono"),
                                     context)
                     == cli::exitOk);

            THEN ("the result names the first FLAC mono file") {
                auto first = workDir.getChildFile ("stems-01.flac");
                REQUIRE (envelope["result"]["outputFile"] == first.getFullPathName().toStdString());
                REQUIRE (first.existsAsFile());
                REQUIRE_FALSE (output.existsAsFile());
            }
        }

        WHEN ("the project is exported to .aiff and to .ogg") {
            auto aiff = workDir.getChildFile ("mix.aiff");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + aiff.getFullPathName() + " --channels 1 --bit-depth 16"),
                                     context)
                     == cli::exitOk);
            auto aiffResult = envelope["result"];

            auto ogg = workDir.getChildFile ("mix.ogg");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + ogg.getFullPathName() + " --channels 1"),
                                     context)
                     == cli::exitOk);
            auto oggResult = envelope["result"];

            THEN ("each is written in its format; the Ogg reports its bit rate instead of a bit depth") {
                REQUIRE (aiffResult["format"] == "aiff");
                REQUIRE (aiffResult["bitDepth"] == 16);
                REQUIRE (readerFor (aiff)->getFormatName() == "AIFF file");

                REQUIRE (oggResult["format"] == "ogg");
                REQUIRE (oggResult["bitrateKbps"] == 192);
                REQUIRE_FALSE (oggResult.contains ("bitDepth"));
                REQUIRE (readerFor (ogg)->getFormatName() == "Ogg-Vorbis file");
            }
        }

        WHEN ("an Ogg export is given a bit rate") {
            auto ogg = workDir.getChildFile ("small.ogg");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + ogg.getFullPathName() + " --channels 1 --bitrate 96"),
                                     context)
                     == cli::exitOk);

            THEN ("the result reports it") {
                REQUIRE (envelope["result"]["bitrateKbps"] == 96);
                REQUIRE (ogg.existsAsFile());
            }
        }

        WHEN ("bit rate and bit depth are given to the wrong kind of format") {
            auto depthForOgg = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                         + workDir.getChildFile ("a.ogg").getFullPathName()
                                                         + " --bit-depth 24"),
                                               context);
            auto depthMessage = envelope["error"]["message"].get<std::string>();
            auto bitRateForWav = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                           + workDir.getChildFile ("b.wav").getFullPathName()
                                                           + " --bitrate 192"),
                                                 context);
            auto bitRateOffScale = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                             + workDir.getChildFile ("c.ogg").getFullPathName()
                                                             + " --bitrate 100"),
                                                   context);

            THEN ("each is a usage error and nothing is written") {
                REQUIRE (depthForOgg == cli::exitUsage);
                REQUIRE (depthMessage.find ("--bitrate") != std::string::npos);
                REQUIRE (bitRateForWav == cli::exitUsage);
                REQUIRE (bitRateOffScale == cli::exitUsage);
                for (auto name : { "a.ogg", "b.wav", "c.ogg" })
                    REQUIRE_FALSE (workDir.getChildFile (name).existsAsFile());
            }
        }

        WHEN ("the project is exported to .mp3") {
            auto mp3 = workDir.getChildFile ("mix.mp3");
            REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                               + mp3.getFullPathName() + " --channels 1 --bitrate 320"),
                                     context)
                     == cli::exitOk);
            auto result = envelope["result"];

            auto offered = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                     + workDir.getChildFile ("d.mp3").getFullPathName()
                                                     + " --bitrate 500"),
                                           context);
            auto offeredMessage = envelope["error"]["message"].get<std::string>();
            auto wide = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                  + workDir.getChildFile ("e.mp3").getFullPathName()
                                                  + " --channels 3"),
                                        context);

            THEN ("an MP3 is written at the asked bit rate; other rates and channel counts are refused") {
                REQUIRE (result["format"] == "mp3");
                REQUIRE (result["bitrateKbps"] == 320);
                REQUIRE_FALSE (result.contains ("bitDepth"));
                juce::MP3AudioFormat decoder;
                std::unique_ptr<juce::AudioFormatReader> reader (decoder.createReaderFor (mp3.createInputStream().release(), true));
                REQUIRE (reader != nullptr);
                REQUIRE (reader->lengthInSamples > 0);

                // 500 kbps is an Ogg rate, not an MP3 one; the message lists MP3's
                REQUIRE (offered == cli::exitUsage);
                REQUIRE (offeredMessage.find ("320") != std::string::npos);
                REQUIRE (wide == cli::exitUsage);
                for (auto name : { "d.mp3", "e.mp3" })
                    REQUIRE_FALSE (workDir.getChildFile (name).existsAsFile());
            }
        }

        WHEN ("the output has an extension no export writes") {
            auto output = workDir.getChildFile ("mix.wma");
            auto exitCode = cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                                      + output.getFullPathName()),
                                            context);

            THEN ("it is a usage error naming the formats") {
                REQUIRE (exitCode == cli::exitUsage);
                auto message = envelope["error"]["message"].get<std::string>();
                REQUIRE (message.find (".flac") != std::string::npos);
                REQUIRE_FALSE (output.existsAsFile());
            }
        }

    }

    context.envelopeSink = nullptr;
    workDir.deleteRecursively();
}

SCENARIO ("cli separate adds four stem tracks with the fake backend", "[cli][separation]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("separate.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    GIVEN ("a project with an imported sine file on track 1") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName() + " --position 2"),
                                 context)
                 == cli::exitOk);

        const auto before = readProjectJson (project);
        const auto tracksBefore = before["audium"]["audio_tracks"].size();
        const auto clipsBefore = countPlayListItems (before);

        WHEN ("the clip is separated with the fake backend") {
            REQUIRE (cli::runSeparate (makeArgs ("separate " + project.getFullPathName()
                                                 + " --track 1 --backend fake --threads 2"),
                                       context)
                     == cli::exitOk);

            THEN ("the saved project has four more tracks, one clip each, named after the stems") {
                const auto after = readProjectJson (project);
                const auto tracks = after["audium"]["audio_tracks"];
                REQUIRE (tracks.size() == tracksBefore + 4);
                REQUIRE (countPlayListItems (after) == clipsBefore + 4);

                const auto lastName = tracks.back().value ("name", std::string());
                REQUIRE (lastName.find ("Vocals") != std::string::npos);
            }

            THEN ("the source track's channels are muted in the saved project") {
                const auto after = readProjectJson (project);
                const auto& source = after["audium"]["audio_tracks"][1];

                for (const auto& channel : source.value ("channels", nlohmann::json::array()))
                    REQUIRE (channel.value ("mute", false));
            }

            THEN ("the stem files live in the package's audio folder") {
                auto audioDir = project.getChildFile ("Media").getChildFile ("Audio");
                REQUIRE (audioDir.getChildFile ("sine-0dB - Vocals.wav").existsAsFile());
                REQUIRE (audioDir.getChildFile ("sine-0dB - Drums.wav").existsAsFile());
            }
        }

        WHEN ("an unknown backend is asked for") {
            REQUIRE (cli::runSeparate (makeArgs ("separate " + project.getFullPathName() + " --backend nope"), context)
                     == cli::exitUsage);
        }

        WHEN ("the model file is missing") {
            const auto result = cli::runSeparate (makeArgs ("separate " + project.getFullPathName()
                                                            + " --model " + workDir.getChildFile ("nope.bin").getFullPathName()),
                                                  context);

            THEN ("it fails before touching the project") {
                // model_missing when Demucs is compiled in, demucs_unavailable otherwise
                REQUIRE ((result == cli::exitFailure || result == cli::exitUnavailable));
                REQUIRE (readProjectJson (project)["audium"]["audio_tracks"].size() == tracksBefore);
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli progress reaches a wrapper as JSON lines on stderr", "[cli][progress]")
{
    // Swap stderr for a buffer for the scope of one THEN.
    struct CapturedStderr
    {
        CapturedStderr() : saved (std::cerr.rdbuf (buffer.rdbuf())) {}
        ~CapturedStderr() { std::cerr.rdbuf (saved); }
        std::vector<std::string> lines()
        {
            std::vector<std::string> result;
            std::istringstream in (buffer.str());
            for (std::string line; std::getline (in, line);)
                result.push_back (line);
            return result;
        }
        std::ostringstream buffer;
        std::streambuf* saved;
    };

    GIVEN ("a quiet --json run that asked for --progress-json") {
        cli::CliContext context;
        context.json = true;
        context.quiet = true;
        context.progressJson = true;

        THEN ("progress is one parseable object per line, and plain logs stay quiet") {
            CapturedStderr captured;
            context.log ("chatter");
            context.progress (0.35, "Separating stems");

            const auto lines = captured.lines();
            REQUIRE (lines.size() == 1);

            const auto parsed = nlohmann::json::parse (lines[0]);
            REQUIRE (parsed["progress"].get<double>() == Catch::Approx (0.35));
            REQUIRE (parsed["message"] == "Separating stems");
        }
    }

    GIVEN ("a human run") {
        cli::CliContext context;

        THEN ("progress is the familiar percentage line") {
            CapturedStderr captured;
            context.progress (0.35, "Separating stems");
            REQUIRE (captured.lines() == std::vector<std::string> { "Separating stems 35%" });
        }
    }
}

SCENARIO ("cli progress steps", "[cli][progress]")
{
    cli::CliContext context;
    std::vector<double> fractions;
    context.progressSink = [&fractions] (double fraction, const juce::String&) { fractions.push_back (fraction); };

    cli::ProgressSteps steps (context);

    WHEN ("a callback reports finely, repeats itself and runs backwards") {
        for (auto fraction : { 0.0, 0.01, 0.049, 0.05, 0.05, 0.12, 0.08, 0.5, 1.0, 1.0 })
            steps (fraction, "Working");

        THEN ("one report per new 5% step reaches the context, starting at 0") {
            REQUIRE (fractions == std::vector<double> { 0.0, 0.05, 0.12, 0.5, 1.0 });
        }
    }
}

SCENARIO ("cli long verbs report progress from 0 to 1, once per 5% step", "[cli][progress]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("progress.audium");

    cli::CliContext context;
    context.quiet = true;

    REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 1"), context)
             == cli::exitOk);
    REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                       + juce::File (testFilesDir + "sine-0dB.wav").getFullPathName()),
                             context)
             == cli::exitOk);

    std::vector<double> fractions;
    context.progressSink = [&fractions] (double fraction, const juce::String&) { fractions.push_back (fraction); };

    auto requireSteppedFromZeroToOne = [&fractions]
    {
        REQUIRE_FALSE (fractions.empty());
        REQUIRE (fractions.front() == Catch::Approx (0.0));
        REQUIRE (fractions.back() == Catch::Approx (1.0));

        for (size_t index = 1; index < fractions.size(); ++index)
            REQUIRE (static_cast<int> (fractions[index] * 100.0) / 5
                     > static_cast<int> (fractions[index - 1] * 100.0) / 5);
    };

    WHEN ("a clip is separated") {
        REQUIRE (cli::runSeparate (makeArgs ("separate " + project.getFullPathName()
                                             + " --track 1 --backend fake --threads 1"),
                                   context)
                 == cli::exitOk);
        requireSteppedFromZeroToOne();
    }

    WHEN ("the project is exported") {
        REQUIRE (cli::runExport (makeArgs ("export " + project.getFullPathName() + " -o "
                                           + workDir.getChildFile ("mix.wav").getFullPathName()),
                                 context)
                 == cli::exitOk);
        requireSteppedFromZeroToOne();
    }

    WHEN ("the project is analyzed") {
        REQUIRE (cli::runAnalyze (makeArgs ("analyze " + project.getFullPathName() + " --types segments"),
                                  context)
                 == cli::exitOk);
        requireSteppedFromZeroToOne();
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli remove-track and remove-channel", "[cli]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("tracks.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    // channel count of one track in the persisted JSON (empty tracks omit the key)
    auto numChannels = [] (const nlohmann::json& projectJson, size_t trackIndex) {
        auto& track = projectJson["audium"]["audio_tracks"][trackIndex];
        return (int) track.value ("channels", nlohmann::json::array()).size();
    };
    auto numTracks = [] (const nlohmann::json& projectJson) {
        return (int) projectJson["audium"]["audio_tracks"].size();
    };

    GIVEN ("a project with a two-channel track 0 and an imported clip on track 1") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        REQUIRE (numTracks (readProjectJson (project)) == 2);

        WHEN ("a channel is removed from track 0") {
            REQUIRE (cli::runRemoveChannel (makeArgs ("remove-channel " + project.getFullPathName()
                                                      + " --track 0 --channel 1"),
                                            context)
                     == cli::exitOk);

            THEN ("one channel remains and the arrangement is untouched") {
                auto json = readProjectJson (project);
                REQUIRE (numChannels (json, 0) == 1);
                REQUIRE (countPlayListItems (json) == 1);
            }
        }

        WHEN ("the imported track's only channel is removed") {
            REQUIRE (cli::runRemoveChannel (makeArgs ("remove-channel " + project.getFullPathName()
                                                      + " --track 1 --channel 0"),
                                            context)
                     == cli::exitOk);

            THEN ("the empty track survives and the project still opens") {
                REQUIRE (numChannels (readProjectJson (project), 1) == 0);
                REQUIRE (cli::runInfo (makeArgs ("info " + project.getFullPathName()), context)
                         == cli::exitOk);
            }
        }

        WHEN ("the channel index is out of range") {
            REQUIRE (cli::runRemoveChannel (makeArgs ("remove-channel " + project.getFullPathName()
                                                      + " --track 0 --channel 2"),
                                            context)
                     == cli::exitUsage);
        }

        WHEN ("the track does not exist") {
            REQUIRE (cli::runRemoveChannel (makeArgs ("remove-channel " + project.getFullPathName()
                                                      + " --track 7 --channel 0"),
                                            context)
                     == cli::exitFailure);
            REQUIRE (cli::runRemoveTrack (makeArgs ("remove-track " + project.getFullPathName()
                                                    + " --track 7"),
                                          context)
                     == cli::exitFailure);
        }

        WHEN ("the imported track is removed") {
            REQUIRE (cli::runRemoveTrack (makeArgs ("remove-track " + project.getFullPathName()
                                                    + " --track 1"),
                                          context)
                     == cli::exitOk);

            THEN ("only the empty track remains and its clips are gone") {
                auto json = readProjectJson (project);
                REQUIRE (numTracks (json) == 1);
                REQUIRE (countPlayListItems (json) == 0);
                REQUIRE (cli::runInfo (makeArgs ("info " + project.getFullPathName()), context)
                         == cli::exitOk);

                AND_THEN ("the now-unreferenced audio file is still in the package") {
                    // headless opens must never trash files behind the agent's back
                    auto packaged = project.getChildFile ("Media").getChildFile ("Audio")
                                           .getChildFile (audioFile.getFileName());
                    REQUIRE (packaged.existsAsFile());
                }
            }
        }

        WHEN ("--track is missing") {
            REQUIRE (cli::runRemoveTrack (makeArgs ("remove-track " + project.getFullPathName()), context)
                     == cli::exitUsage);
            REQUIRE (cli::runRemoveChannel (makeArgs ("remove-channel " + project.getFullPathName()
                                                      + " --channel 0"),
                                            context)
                     == cli::exitUsage);
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli clip-speed re-pitches a clip", "[cli][clipspeed]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("speed.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    GIVEN ("a project with an imported one-second sine") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);

        WHEN ("the clip is set to half speed by ratio") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --ratio 0.5"),
                                        context)
                     == cli::exitOk);

            THEN ("the saved project carries the speed ratio") {
                const auto after = readProjectJson (project);
                const auto& item = after["audium"]["audio_tracks"][1]["play_list_vector"][0];
                REQUIRE (item.value ("speed_ratio", 1.0) == Catch::Approx (0.5));
            }
        }

        WHEN ("the clip is shifted down an octave in semitones") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --semitones -12"),
                                        context)
                     == cli::exitOk);

            const auto after = readProjectJson (project);
            const auto& item = after["audium"]["audio_tracks"][1]["play_list_vector"][0];
            REQUIRE (item.value ("speed_ratio", 1.0) == Catch::Approx (0.5));
        }

        WHEN ("an out-of-range ratio is asked for") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --ratio 8"),
                                        context)
                     == cli::exitUsage);
        }

        WHEN ("no value option is given") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB"),
                                        context)
                     == cli::exitUsage);
        }

        WHEN ("the clip is locked to the project tempo with its own tempo given") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --tempo 60"),
                                        context)
                     == cli::exitOk);

            THEN ("the saved clip is locked at that tempo") {
                const auto after = readProjectJson (project);
                const auto& item = after["audium"]["audio_tracks"][1]["play_list_vector"][0];
                REQUIRE (item.value ("tempo_locked", false));
                REQUIRE (item.value ("clip_tempo", 0.0) == Catch::Approx (60.0));
            }

            THEN ("a ratio is refused while locked, and accepted once released") {
                REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                      + " --region sine-0dB --ratio 0.5"),
                                            context)
                         == cli::exitUsage);
                REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                      + " --region sine-0dB --lock-tempo off --ratio 0.5"),
                                            context)
                         == cli::exitOk);

                const auto after = readProjectJson (project);
                const auto& item = after["audium"]["audio_tracks"][1]["play_list_vector"][0];
                REQUIRE_FALSE (item.value ("tempo_locked", false));
                REQUIRE (item.value ("speed_ratio", 1.0) == Catch::Approx (0.5));
            }
        }

        WHEN ("the lock is asked for without a tempo") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --lock-tempo on"),
                                        context)
                     == cli::exitOk);

            THEN ("the clip is locked (its tempo detected when the build can)") {
                const auto after = readProjectJson (project);
                const auto& item = after["audium"]["audio_tracks"][1]["play_list_vector"][0];
                REQUIRE (item.value ("tempo_locked", false));
            }
        }

        WHEN ("--tempo is combined with a ratio, or the lock value is garbage") {
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --tempo 60 --ratio 0.5"),
                                        context)
                     == cli::exitUsage);
            REQUIRE (cli::runClipSpeed (makeArgs ("clip-speed " + project.getFullPathName()
                                                  + " --region sine-0dB --lock-tempo maybe"),
                                        context)
                     == cli::exitUsage);
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli move-clip to a new track keeps the source panning", "[cli][region]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("pan.audium");

    // Written here rather than borrowed from TestFiles/, where the stem
    // separation tests generate a file of this name - relying on that made
    // this scenario depend on test order.
    auto audioFile = workDir.getChildFile ("stereo-saw.wav");
    {
        std::unique_ptr<juce::OutputStream> stream (audioFile.createOutputStream());
        REQUIRE (stream != nullptr);
        auto writer = juce::WavAudioFormat().createWriterFor (stream,
                                                              juce::AudioFormatWriter::Options{}
                                                                  .withSampleRate (44100.0)
                                                                  .withNumChannels (2)
                                                                  .withBitsPerSample (16));
        REQUIRE (writer != nullptr);
        juce::AudioBuffer<float> buffer (2, 44100);
        for (auto i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, (float) (i % 100) / 50.f - 1.f);
        buffer.copyFrom (1, 0, buffer, 0, 0, buffer.getNumSamples());
        REQUIRE (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()));
    }
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    auto projectArg = project.getFullPathName();
    auto pans = [] (const nlohmann::json& track) {
        std::vector<float> result;
        for (auto& channel : track.value ("channels", nlohmann::json::array()))
            result.push_back (channel.value ("pan", 0.f));
        return result;
    };

    GIVEN ("a stereo import, which is panned hard left and right") {
        REQUIRE (cli::runCreate (makeArgs ("create " + projectArg + " --channels 1"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + projectArg + " " + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        auto source = readProjectJson (project)["audium"]["audio_tracks"].back();
        REQUIRE (pans (source) == std::vector<float> { -1.f, 1.f });

        WHEN ("its clip is moved to a new track") {
            REQUIRE (cli::runMoveClip (makeArgs ("move-clip " + projectArg
                                                 + " --region stereo-saw --to-track new"),
                                       context)
                     == cli::exitOk);

            THEN ("the new track is panned the same way") {
                auto created = readProjectJson (project)["audium"]["audio_tracks"].back();
                REQUIRE (pans (created) == std::vector<float> { -1.f, 1.f });
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli rejects out-of-range numeric options", "[cli][validation]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("validation.audium");
    auto outputFile = workDir.getChildFile ("bounce.wav");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    const auto projectArg = project.getFullPathName();

    cli::CliContext context;
    context.quiet = true;

    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& e) { envelope = e; };

    GIVEN ("a project with one imported clip") {
        REQUIRE (cli::runCreate (makeArgs ("create " + projectArg + " --channels 1"), context) == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + projectArg + " " + audioFile.getFullPathName()), context)
                 == cli::exitOk);
        const auto before = readProjectJson (project);

        // each invocation must be a usage error in the standard envelope,
        // naming the option, and leave the project untouched
        auto requireUsageError = [&] (int exitCode, const std::string& option) {
            REQUIRE (exitCode == cli::exitUsage);
            REQUIRE (envelope["ok"] == false);
            REQUIRE (envelope["error"]["code"] == "usage");
            REQUIRE (envelope["error"]["message"].get<std::string>().find (option) != std::string::npos);
            REQUIRE (readProjectJson (project) == before);
        };

        WHEN ("import gets a negative or non-numeric --position") {
            const auto file = " " + audioFile.getFullPathName();
            requireUsageError (cli::runImport (makeArgs ("import " + projectArg + file + " --position -2"), context),
                               "--position");
            requireUsageError (cli::runImport (makeArgs ("import " + projectArg + file + " --position=abc"), context),
                               "--position");
            requireUsageError (cli::runImport (makeArgs ("import " + projectArg + file + " --position 1e"), context),
                               "--position");
            requireUsageError (cli::runImport (makeArgs ("import " + projectArg + file + " --position --1"), context),
                               "--position");
            requireUsageError (cli::runImport (makeArgs ("import " + projectArg + file + " --position +."), context),
                               "--position");
        }

        WHEN ("export gets a negative --start or a non-positive --length") {
            const auto out = " -o " + outputFile.getFullPathName();
            requireUsageError (cli::runExport (makeArgs ("export " + projectArg + out + " --start -1"), context),
                               "--start");
            requireUsageError (cli::runExport (makeArgs ("export " + projectArg + out + " --length 0"), context),
                               "--length");
            requireUsageError (cli::runExport (makeArgs ("export " + projectArg + out + " --length -3"), context),
                               "--length");
            REQUIRE_FALSE (outputFile.existsAsFile());
        }

        WHEN ("auto-edit and assemble get out-of-range values") {
            requireUsageError (cli::runAutoEdit (makeArgs ("auto-edit " + projectArg + " --duration -5"), context),
                               "--duration");
            requireUsageError (cli::runAutoEdit (makeArgs ("auto-edit " + projectArg + " --segments 0"), context),
                               "--segments");
            requireUsageError (cli::runAutoEdit (makeArgs ("auto-edit " + projectArg + " --measures -1"), context),
                               "--measures");
            requireUsageError (cli::runAssemble (makeArgs ("assemble " + projectArg + " --duration 0"), context),
                               "--duration");
        }

        WHEN ("export gets a valid zero --start") {
            REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + outputFile.getFullPathName()
                                               + " --start 0 --length 0.5 --channels 1"),
                                     context)
                     == cli::exitOk);
            THEN ("it renders") {
                REQUIRE (envelope["ok"] == true);
                REQUIRE (outputFile.existsAsFile());
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli import stops at the project's channel limit", "[cli][channels]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("channel-limit.audium");
    auto stereoFile = juce::File (testFilesDir + "120-funk-1-sec.wav");
    REQUIRE (stereoFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;

    const auto projectArg = project.getFullPathName();
    auto totalChannels = [] (const nlohmann::json& projectJson) {
        std::size_t total = 0;
        for (auto& track : projectJson["audium"]["audio_tracks"])
            total += track.value ("channels", nlohmann::json::array()).size();
        return total;
    };

    GIVEN ("a mono project that stereo imports fill up to one channel below the limit") {
        REQUIRE (cli::runCreate (makeArgs ("create " + projectArg + " --channels 1"), context) == cli::exitOk);

        const int fitting = (MAX_AUDIO_CHANNELS - 1) / 2;
        for (int i = 0; i < fitting; ++i)
            REQUIRE (cli::runImport (makeArgs ("import " + projectArg + " " + stereoFile.getFullPathName()),
                                     context)
                     == cli::exitOk);

        const auto before = readProjectJson (project);
        REQUIRE (totalChannels (before) == static_cast<std::size_t> (MAX_AUDIO_CHANNELS - 1));

        WHEN ("one more stereo file is imported (#190)") {
            nlohmann::json envelope;
            cli::CliContext capturing;
            capturing.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

            THEN ("the import fails and adds no track without channels") {
                REQUIRE (cli::runImport (makeArgs ("import " + projectArg + " " + stereoFile.getFullPathName()),
                                         capturing)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "import_failed");
                REQUIRE (envelope["error"]["message"].get<std::string>().find ("channel") != std::string::npos);

                auto after = readProjectJson (project);
                REQUIRE (after["audium"]["audio_tracks"].size() == before["audium"]["audio_tracks"].size());
                for (auto& track : after["audium"]["audio_tracks"])
                    REQUIRE_FALSE (track.value ("channels", nlohmann::json::array()).empty());
            }
        }

        WHEN ("a project from before the check has a track without channels") {
            // what older versions left behind once the limit was hit
            auto projectJson = readProjectJson (project);
            auto& tracks = projectJson["audium"]["audio_tracks"];
            const auto lastTrack = static_cast<int> (tracks.size()) - 1;
            tracks[static_cast<std::size_t> (lastTrack)].erase ("channels");
            REQUIRE (project.getChildFile ("Project.json").replaceWithText (projectJson.dump (2)));

            THEN ("clip-gain on its clip fails instead of reporting an empty success") {
                nlohmann::json envelope;
                cli::CliContext capturing;
                capturing.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

                REQUIRE (cli::runClipGain (makeArgs ("clip-gain " + projectArg + " --at 0.5 --unit seconds"
                                                     + " --track " + juce::String (lastTrack) + " --gain -6 --db"),
                                           capturing)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "no_channels");
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli analyze reports results under the requested names and refuses what it cannot decode", "[cli][analysis]")
{
    const auto testFiles = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/";
    const auto audioFile = juce::File (testFiles + "120-funk-export.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.json = true;
    context.quiet = true;
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& e) { envelope = e; };

    WHEN ("the types are given by their old names")
    {
        const auto exitCode = cli::runAnalyze (makeArgs ("analyze " + audioFile.getFullPathName()
                                                         + " --types sbic,beat_degara,onsets --json"),
                                               context);

        THEN ("each result sits under the name it was asked for")
        {
            REQUIRE (exitCode == cli::exitOk);
            const auto& analyses = envelope["result"]["files"][0]["analyses"];
            REQUIRE (analyses.contains ("sbic"));
            REQUIRE (analyses.contains ("beat_degara"));
            REQUIRE (analyses.contains ("onsets"));
            CHECK (analyses["sbic"]["segments"].size() >= 2);
            CHECK (analyses["beat_degara"]["bpm"].get<float>() > 0.0f);
            CHECK_FALSE (analyses.contains ("segments"));
        }
    }

    WHEN ("the file is not audio")
    {
        const auto bogus = juce::File::getSpecialLocation (juce::File::tempDirectory)
                               .getChildFile ("AudionautTests").getChildFile ("not-audio.wav");
        bogus.getParentDirectory().createDirectory();
        bogus.replaceWithText ("this is not a wav file");

        const auto exitCode = cli::runAnalyze (makeArgs ("analyze " + bogus.getFullPathName() + " --json"), context);

        THEN ("it fails with decode_failed instead of reporting empty analyses")
        {
            REQUIRE (exitCode == cli::exitFailure);
            REQUIRE (envelope["ok"] == false);
            CHECK (envelope["error"]["code"] == "decode_failed");
        }

        bogus.deleteFile();
    }
}

SCENARIO ("cli track-input and track-output", "[cli][track][track-input]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("track-input.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;
    context.json = true;
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    // track 0: the empty two-channel track of `create`; track 1: the imported mono stem
    GIVEN ("a project with an empty stereo track 0 and a mono stem on track 1") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        THEN ("the summary shows the strips on their default input and the main mix") {
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            const auto strip = envelope["result"]["tracks"][0]["channels"][1];
            REQUIRE (strip["input"] == nlohmann::json ({ { "kind", "device" }, { "channel", 1 }, { "default", true } }));
            REQUIRE (strip["output"] == nlohmann::json ({ { "kind", "main" } }));
        }

        WHEN ("track 0 takes the stem's channel and the left side of its output") {
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --from-track 1 --from-channel 0"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["input"] == nlohmann::json ({ { "kind", "track" }, { "track", 1 }, { "channel", 0 } }));
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 1 --from-track 1 --left"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["input"] == nlohmann::json ({ { "kind", "track" }, { "track", 1 }, { "side", "left" } }));

            THEN ("the saved project and the summary carry both") {
                auto json = readProjectJson (project);
                const auto channels = json["audium"]["audio_tracks"][0]["channels"];
                REQUIRE (channels[0]["input_track"] == 1);
                REQUIRE (channels[0]["input_track_channel"] == 0);
                REQUIRE (channels[1]["input_track"] == 1);
                REQUIRE (channels[1]["input_track_channel"] == -1);
                REQUIRE_FALSE (json["audium"]["audio_tracks"][1]["channels"][0].contains ("input_track"));

                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["tracks"][0]["channels"][1]["input"]["side"] == "left");
            }

            THEN ("the stem cannot take track 0 in turn, nor a track itself") {
                REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 1 --channel 0 --from-track 0 --left"), context)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "input_loop");
                REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --from-track 0 --right"), context)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "input_loop");
            }

            THEN ("a hardware input, or the default, takes the track's place") {
                REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --device 3"), context)
                         == cli::exitOk);
                REQUIRE (envelope["result"]["input"] == nlohmann::json ({ { "kind", "device" }, { "channel", 3 } }));
                REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 1 --default"), context)
                         == cli::exitOk);
                REQUIRE (envelope["result"]["input"] == nlohmann::json ({ { "kind", "device" }, { "channel", 1 }, { "default", true } }));
                REQUIRE_FALSE (readProjectJson (project)["audium"]["audio_tracks"][0]["channels"][0].contains ("input_track"));
            }

            THEN ("removing the stem leaves track 0 on its hardware inputs") {
                REQUIRE (cli::runRemoveTrack (makeArgs ("remove-track " + projectArg + " --track 1"), context) == cli::exitOk);
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["tracks"][0]["channels"][0]["input"]["kind"] == "device");
                REQUIRE (envelope["result"]["tracks"][0]["channels"][1]["input"]["kind"] == "device");
            }
        }

        WHEN ("the stem's output is set to internal, a device output and back to main") {
            REQUIRE (cli::runTrackOutput (makeArgs ("track-output " + projectArg + " --track 1 --channel 0 --internal"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["output"] == nlohmann::json ({ { "kind", "internal" } }));
            REQUIRE (readProjectJson (project)["audium"]["audio_tracks"][1]["channels"][0]["output_channel"] == -2);

            THEN ("an export of the main mix is silent while it is internal") {
                auto output = workDir.getChildFile ("internal.wav");
                REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + output.getFullPathName() + " --channels 2"), context)
                         == cli::exitOk);
                juce::AudioFormatManager formatManager;
                formatManager.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (output));
                REQUIRE (reader != nullptr);
                juce::AudioBuffer<float> buffer (2, static_cast<int> (reader->lengthInSamples));
                reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
                REQUIRE (buffer.getNumSamples() > 0);
                REQUIRE (buffer.getMagnitude (0, buffer.getNumSamples()) == 0.0f);
            }

            REQUIRE (cli::runTrackOutput (makeArgs ("track-output " + projectArg + " --track 1 --channel 0 --device 2"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["output"] == nlohmann::json ({ { "kind", "device" }, { "channel", 2 } }));
            REQUIRE (cli::runTrackOutput (makeArgs ("track-output " + projectArg + " --track 1 --channel 0 --main"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["output"] == nlohmann::json ({ { "kind", "main" } }));
        }

        THEN ("the options are checked before the project is touched") {
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --from-track 1"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --from-track 1 --left --right"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --device 1 --default"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 0 --from-track 1 --from-channel 4"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 0 --channel 5 --default"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackInput (makeArgs ("track-input " + projectArg + " --track 9 --channel 0 --default"), context) == cli::exitFailure);
            REQUIRE (cli::runTrackOutput (makeArgs ("track-output " + projectArg + " --track 1 --channel 0"), context) == cli::exitUsage);
            REQUIRE (cli::runTrackOutput (makeArgs ("track-output " + projectArg + " --track 1 --channel 0 --main --internal"), context) == cli::exitUsage);
        }
    }
}

SCENARIO ("cli track-pan", "[cli][track][pan]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("pan.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;
    context.json = true; // info only hands its summary to the envelope sink in --json mode
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    // `create` makes an empty two-channel track 0; the import lands the mono
    // clip on a one-strip track 1 - the "mono stem" of the agent's request
    GIVEN ("a project whose track 1 is a mono stem holding a one-second clip") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        THEN ("the summary shows the strip centred") {
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            auto tracks = envelope["result"]["tracks"];
            REQUIRE (tracks.size() == 2);
            REQUIRE (tracks[1]["channels"].size() == 1);
            REQUIRE (tracks[1]["channels"][0]["pan"].get<double>() == Catch::Approx (0.0));
        }

        WHEN ("the stem is panned hard left") {
            REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 1 --pan -1"), context)
                     == cli::exitOk);

            THEN ("the result, the summary and the saved project carry the pan") {
                REQUIRE (envelope["result"]["track"] == 1);
                REQUIRE (envelope["result"]["pans"].size() == 1);
                REQUIRE (envelope["result"]["pans"][0].get<double>() == Catch::Approx (-1.0));

                auto json = readProjectJson (project);
                REQUIRE (json["audium"]["audio_tracks"][1]["channels"][0]["pan"].get<double>()
                         == Catch::Approx (-1.0));

                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["tracks"][1]["channels"][0]["pan"].get<double>()
                         == Catch::Approx (-1.0));
            }

            THEN ("a stereo export puts the clip on the left only") {
                auto output = workDir.getChildFile ("left.wav");
                REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + output.getFullPathName()
                                                   + " --channels 2"),
                                         context)
                         == cli::exitOk);

                juce::AudioFormatManager formatManager;
                formatManager.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (output));
                REQUIRE (reader != nullptr);
                REQUIRE (reader->numChannels == 2);
                juce::AudioBuffer<float> buffer (2, static_cast<int> (reader->lengthInSamples));
                reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
                REQUIRE (buffer.getMagnitude (0, 0, buffer.getNumSamples()) > 0.5f);
                REQUIRE (buffer.getMagnitude (1, 0, buffer.getNumSamples()) == Catch::Approx (0.0).margin (1.0e-4));
            }
        }

        WHEN ("one strip is addressed") {
            REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 1 --pan 0.25 --channel 0"),
                                       context)
                     == cli::exitOk);

            THEN ("that strip moves") {
                REQUIRE (envelope["result"]["pans"][0].get<double>() == Catch::Approx (0.25));
            }
        }

        WHEN ("the options are unusable") {
            THEN ("each call fails without touching the project") {
                REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 0"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --pan 0.5"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 0 --pan 1.5"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 0 --pan left"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 0 --pan 0 --channel 3"),
                                           context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackPan (makeArgs ("track-pan " + projectArg + " --track 7 --pan 0"), context)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "track_not_found");

                auto json = readProjectJson (project);
                REQUIRE (json["audium"]["audio_tracks"][1]["channels"][0]["pan"].get<double>()
                         == Catch::Approx (0.0));
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli track-volume", "[cli][track][volume]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("volume.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;
    context.json = true; // info only hands its summary to the envelope sink in --json mode
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    // `create` makes an empty two-channel track 0; the import lands the mono clip on track 1
    GIVEN ("a project with an empty two-strip track and a mono track, all at unity") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();
        const auto minus18 = std::pow (10.0, -18.0 / 20.0);

        auto stripGain = [&] (int track, int channel)
        {
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            return envelope["result"]["tracks"][static_cast<size_t> (track)]["channels"][static_cast<size_t> (channel)]["gain"].get<double>();
        };

        THEN ("the summary shows the strips at unity") {
            REQUIRE (stripGain (0, 0) == Catch::Approx (1.0));
            REQUIRE (stripGain (1, 0) == Catch::Approx (1.0));
        }

        WHEN ("all strips are turned down by 18 dB") {
            REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --gain -18 --db --relative"), context)
                     == cli::exitOk);

            THEN ("the result names every track and every strip carries the gain") {
                REQUIRE (envelope["result"]["tracks"].size() == 2);
                REQUIRE (envelope["result"]["tracks"][0]["gains"].size() == 2);
                REQUIRE (envelope["result"]["tracks"][1]["gains"][0].get<double>() == Catch::Approx (minus18));

                REQUIRE (stripGain (0, 0) == Catch::Approx (minus18));
                REQUIRE (stripGain (0, 1) == Catch::Approx (minus18));
                REQUIRE (stripGain (1, 0) == Catch::Approx (minus18));
            }

            AND_WHEN ("they are turned down by 18 dB again") {
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --gain -18 --db --relative"), context)
                         == cli::exitOk);

                THEN ("that adds up") {
                    REQUIRE (stripGain (1, 0) == Catch::Approx (minus18 * minus18));
                }
            }

            THEN ("an export is quieter by that much") {
                auto output = workDir.getChildFile ("quiet.wav");
                REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + output.getFullPathName()
                                                   + " --channels 2"),
                                         context)
                         == cli::exitOk);

                juce::AudioFormatManager formatManager;
                formatManager.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (output));
                REQUIRE (reader != nullptr);
                juce::AudioBuffer<float> buffer (2, static_cast<int> (reader->lengthInSamples));
                reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
                const auto peak = buffer.getMagnitude (0, buffer.getNumSamples());
                REQUIRE (peak > 0.0f);
                REQUIRE (peak <= static_cast<float> (minus18) * 1.05f);
            }
        }

        WHEN ("one track is set in decibels and one strip linearly") {
            REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --track 1 --gain -6 --db"), context)
                     == cli::exitOk);
            REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --track 0 --channel 1 --gain 0.5"),
                                          context)
                     == cli::exitOk);

            THEN ("only those strips move") {
                REQUIRE (stripGain (1, 0) == Catch::Approx (std::pow (10.0, -6.0 / 20.0)));
                REQUIRE (stripGain (0, 1) == Catch::Approx (0.5));
                REQUIRE (stripGain (0, 0) == Catch::Approx (1.0));
            }
        }

        WHEN ("the options are unusable") {
            THEN ("each call fails without touching the project") {
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --track 0"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --gain loud"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --gain -1"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --gain 1 --channel 0"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --track 0 --gain 1 --channel 3"),
                                              context)
                         == cli::exitUsage);
                REQUIRE (cli::runTrackVolume (makeArgs ("track-volume " + projectArg + " --track 7 --gain 1"), context)
                         == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "track_not_found");

                REQUIRE (stripGain (1, 0) == Catch::Approx (1.0));
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli insert effects", "[cli][effects][inserts]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("inserts.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;
    context.json = true;
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    THEN ("list-effects names the built-ins with their parameters, without a project")
    {
        REQUIRE (cli::runListEffects (makeArgs ("list-effects"), context) == cli::exitOk);
        auto effects = envelope["result"]["effects"];
        REQUIRE (effects.size() == 4);
        REQUIRE (effects[0]["type"] == "builtin:trim");
        REQUIRE (effects[0]["category"] == "Utility");
        REQUIRE (effects[0]["parameters"][0]["id"] == "gain_db");
        REQUIRE (effects[0]["parameters"][0]["min"].get<double>() == Catch::Approx (-24.0));
        REQUIRE (effects[0]["parameters"][0]["stepped"] == false);

        // a stepped parameter says what its values are called
        REQUIRE (effects[3]["type"] == "builtin:delay");
        const auto mode = effects[3]["parameters"][2];
        REQUIRE (mode["id"] == "mode");
        REQUIRE (mode["stepped"] == true);
        REQUIRE (mode["steps"] == nlohmann::json::array ({ "Dotted", "Straight", "Triplets", "ms" }));
        REQUIRE (mode["default_text"] == "Dotted");
        REQUIRE (effects[3]["parameters"][1]["default_text"] == "1/8.");
    }

    GIVEN ("a project whose track 1 is a mono stem holding a 0 dB sine")
    {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        const auto exportPeak = [&] (const juce::String& name)
        {
            auto output = workDir.getChildFile (name);
            REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + output.getFullPathName() + " --channels 1"), context)
                     == cli::exitOk);
            juce::AudioFormatManager formatManager;
            formatManager.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (output));
            REQUIRE (reader != nullptr);
            juce::AudioBuffer<float> buffer (1, static_cast<int> (reader->lengthInSamples));
            REQUIRE (reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, false));
            // past the first tenth: the trim's ramp and the clip's own fade-in
            const auto from = buffer.getNumSamples() / 10;
            return buffer.getMagnitude (0, from, buffer.getNumSamples() - from);
        };
        const auto plainPeak = exportPeak ("plain.wav");
        REQUIRE (plainPeak > 0.5f);

        WHEN ("a trim is added to the stem's track and set to -6 dB")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 1 --type builtin:trim"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["type"] == "builtin:trim");
            REQUIRE (envelope["result"]["track"] == 1);
            REQUIRE (envelope["result"]["index"] == 0);
            REQUIRE (envelope["result"]["inserts"][0]["state"]["gain_db"].get<double>() == Catch::Approx (0.0));

            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --track 1 --index 0 --param gain_db --value -6"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["insert"]["state"]["gain_db"].get<double>() == Catch::Approx (-6.0));

            THEN ("the summary, the saved project and the export carry it")
            {
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                auto track = envelope["result"]["tracks"][1];
                REQUIRE (track["inserts"].size() == 1);
                REQUIRE (track["inserts"][0]["type"] == "builtin:trim");
                REQUIRE (track["inserts"][0]["enabled"] == true);
                REQUIRE_FALSE (track["channels"][0].contains ("inserts"));
                REQUIRE (envelope["result"]["mainInserts"].size() == 0);

                auto json = readProjectJson (project);
                auto stored = json["audium"]["audio_tracks"][1]["inserts"];
                REQUIRE (stored.size() == 1);
                REQUIRE (stored[0]["state"]["gain_db"].get<double>() == Catch::Approx (-6.0));

                REQUIRE (exportPeak ("trimmed.wav") == Catch::Approx (plainPeak * juce::Decibels::decibelsToGain (-6.0f)).margin (0.01f));
            }

            THEN ("disabled, the export is as before; removed, the chain is empty")
            {
                REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --track 1 --index 0 --enabled off"), context)
                         == cli::exitOk);
                REQUIRE (envelope["result"]["insert"]["enabled"] == false);
                REQUIRE (exportPeak ("bypassed.wav") == Catch::Approx (plainPeak).margin (0.01f));

                REQUIRE (cli::runRemoveInsert (makeArgs ("remove-insert " + projectArg + " --track 1 --index 0"), context)
                         == cli::exitOk);
                REQUIRE (envelope["result"]["removed"]["type"] == "builtin:trim");
                REQUIRE (envelope["result"]["inserts"].size() == 0);
                REQUIRE_FALSE (readProjectJson (project)["audium"]["audio_tracks"][1].contains ("inserts"));
            }
        }

        WHEN ("an insert on the main mix and a track insert are added")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --main --type builtin:eq3"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["main"] == true);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 1 --type builtin:compressor"), context)
                     == cli::exitOk);

            THEN ("the summary lists them where they sit")
            {
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["mainInserts"][0]["type"] == "builtin:eq3");
                REQUIRE (envelope["result"]["tracks"][1]["inserts"][0]["type"] == "builtin:compressor");
            }
        }

        // the flag's name before it became --main: an MCP server older than the app still sends it
        WHEN ("the main mix is named with --master")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --master --type builtin:trim"), context)
                     == cli::exitOk);
            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --master --index 0 --param gain_db --value -3"), context)
                     == cli::exitOk);

            THEN ("the insert is on the main mix all the same")
            {
                REQUIRE (envelope["result"]["main"] == true);
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["mainInserts"].size() == 1);
                REQUIRE (envelope["result"]["mainInserts"][0]["state"]["gain_db"].get<double>() == Catch::Approx (-3.0));
                REQUIRE (cli::runRemoveInsert (makeArgs ("remove-insert " + projectArg + " --master --index 0"), context)
                         == cli::exitOk);
            }
        }

        THEN ("the usage errors name what is missing")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 1"), context) == cli::exitUsage);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 1 --type builtin:nothing"), context) == cli::exitFailure);
            REQUIRE (envelope["error"]["code"] == "unknown_effect");
            REQUIRE (cli::runRemoveInsert (makeArgs ("remove-insert " + projectArg + " --main --index 0"), context) == cli::exitUsage);
            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --main --index 0 --param x"), context) == cli::exitUsage);
        }

        THEN ("an index or position that is not a number is a usage error, not slot 0")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --main --type builtin:trim"), context) == cli::exitOk);
            REQUIRE (cli::runRemoveInsert (makeArgs ("remove-insert " + projectArg + " --main --index foo"), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["message"].get<std::string>().find ("--index") != std::string::npos);
            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --main --index x --param gain_db --value -6"), context) == cli::exitUsage);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --main --type builtin:trim --at first"), context) == cli::exitUsage);
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            REQUIRE (envelope["result"]["mainInserts"].size() == 1);
            REQUIRE (envelope["result"]["mainInserts"][0]["state"]["gain_db"].get<double>() == Catch::Approx (0.0));
        }

        THEN ("a track or value that is not a number is a usage error, not 0; a channel is no chain")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --main --type builtin:trim"), context) == cli::exitOk);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track one --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["message"].get<std::string>().find ("--track") != std::string::npos);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 1 --channel 0 --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["message"].get<std::string>().find ("--channel") != std::string::npos);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 1 --all-channels --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --track 1 --channel 0 --index 0 --enabled off"), context) == cli::exitUsage);
            REQUIRE (cli::runRemoveInsert (makeArgs ("remove-insert " + projectArg + " --track 1 --channel 0 --index 0"), context) == cli::exitUsage);
            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --main --index 0 --param gain_db --value x4"), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["message"].get<std::string>().find ("--value") != std::string::npos);
            REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --main --index 0 --param gain_db --value -6.5"), context) == cli::exitOk);
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            REQUIRE (envelope["result"]["tracks"][1]["inserts"].size() == 0);
            REQUIRE (envelope["result"]["tracks"][0]["inserts"].size() == 0);
            REQUIRE (envelope["result"]["mainInserts"].size() == 1);
            REQUIRE (envelope["result"]["mainInserts"][0]["state"]["gain_db"].get<double>() == Catch::Approx (-6.5));
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli plugin effects", "[cli][effects][hosting]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("plugins.audium");

    cli::CliContext context;
    context.quiet = true;
    context.json = true;
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    // the machine's plugins: one test format with one gain plugin, listed
    auto plugin = TestPluginInstance::Options {};
    plugin.format = "TestA";
    plugin.uid = 0x1111;
    context.pluginHost = std::make_shared<PluginHost> (workDir.getChildFile ("data"), false);
    context.pluginHost->getFormats().addFormat (std::make_unique<TestPluginFormat> ("TestA", std::vector { plugin }));
    context.pluginHost->getList().addType (TestPluginInstance::describe (plugin));
    const auto instancesBefore = TestPluginInstance::instances().load();

    THEN ("list-effects names the plugin with its format, without loading it")
    {
        REQUIRE (cli::runListEffects (makeArgs ("list-effects"), context) == cli::exitOk);
        auto effects = envelope["result"]["effects"];
        REQUIRE (effects.size() == 5);
        REQUIRE (effects[0]["type"] == "builtin:trim");
        REQUIRE (effects[0].contains ("parameters"));
        REQUIRE (effects[4]["type"] == "testa:00001111");
        REQUIRE (effects[4]["name"] == "Test Gain");
        REQUIRE (effects[4]["category"] == "Audionaut Tests");
        REQUIRE (effects[4]["format"] == "TestA");
        REQUIRE (effects[4]["manufacturer"] == "Audionaut Tests");
        REQUIRE_FALSE (effects[4].contains ("parameters"));
        REQUIRE (TestPluginInstance::instances().load() == instancesBefore);
    }

    THEN ("list-effects --type loads the one plugin and lists its parameters, normalised")
    {
        REQUIRE (cli::runListEffects (makeArgs ("list-effects --type testa:00001111"), context) == cli::exitOk);
        auto effects = envelope["result"]["effects"];
        REQUIRE (effects.size() == 1);
        REQUIRE (effects[0]["type"] == "testa:00001111");
        REQUIRE (effects[0]["parameters"].size() == 2);
        REQUIRE (effects[0]["parameters"][0]["id"] == "gain");
        REQUIRE (effects[0]["parameters"][0]["min"].get<double>() == Catch::Approx (0.0));
        REQUIRE (effects[0]["parameters"][0]["max"].get<double>() == Catch::Approx (1.0));
        REQUIRE (effects[0]["parameters"][1]["boolean"] == true);
        REQUIRE (TestPluginInstance::instances().load() == instancesBefore);   // let go with the engine

        REQUIRE (cli::runListEffects (makeArgs ("list-effects --type builtin:trim"), context) == cli::exitOk);
        REQUIRE (envelope["result"]["effects"].size() == 1);
        REQUIRE (envelope["result"]["effects"][0]["parameters"][0]["id"] == "gain_db");

        REQUIRE (cli::runListEffects (makeArgs ("list-effects --type nope:0"), context) == cli::exitFailure);
        REQUIRE (envelope["error"]["code"] == "unknown_effect");
    }

    GIVEN ("a project")
    {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context) == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        WHEN ("the plugin is inserted on the track")
        {
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 0 --type testa:00001111"), context)
                     == cli::exitOk);

            THEN ("the summary and the file carry the plugin block, the state as a blob")
            {
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                auto inserts = envelope["result"]["tracks"][0]["inserts"];
                REQUIRE (inserts.size() == 1);
                REQUIRE (inserts[0]["type"] == "testa:00001111");
                REQUIRE (inserts[0]["plugin"]["manufacturer"] == "Audionaut Tests");
                REQUIRE (inserts[0]["loaded"] == true);
                REQUIRE (inserts[0]["status"] == "loaded");
                REQUIRE_FALSE (inserts[0].contains ("state"));

                auto json = readProjectJson (project);
                auto stored = json["audium"]["audio_tracks"][0]["inserts"][0];
                REQUIRE (stored["type"] == "testa:00001111");
                REQUIRE (stored["plugin"]["format"] == "TestA");
                REQUIRE (stored["state"]["blob"].is_string());
            }

            THEN ("set-insert takes the plugin's parameter id and a normalised value")
            {
                REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --track 0 --index 0 --param gain --value 0.25"), context)
                         == cli::exitOk);
                REQUIRE (envelope["result"]["insert"]["plugin"]["name"] == "Test Gain");
                REQUIRE (cli::runListEffects (makeArgs ("list-effects --type testa:00001111"), context) == cli::exitOk);

                auto json = readProjectJson (project);
                juce::MemoryBlock chunk;
                REQUIRE (chunk.fromBase64Encoding (json["audium"]["audio_tracks"][0]["inserts"][0]["state"]["blob"].get<std::string>()));
                REQUIRE (chunk.toString().startsWith ("0.5"));   // gain 0.25 of 0..2
            }
        }

        WHEN ("the file names a plugin nobody here has")
        {
            auto json = readProjectJson (project);
            auto missing = TestPluginInstance::Options {};
            missing.name = "Nope";
            missing.uid = 0x9999;
            json["audium"]["audio_tracks"][0]["inserts"] = nlohmann::json::array ({
                { { "type", "testa:00009999" }, { "enabled", true },
                  { "plugin", { { "name", "Nope" }, { "manufacturer", "Nobody" }, { "format", "TestA" }, { "file", "/test/nope.testa" }, { "version", "1.0" } } },
                  { "state", { { "blob", "QUJD" } } } } });
            REQUIRE (project.getChildFile ("Project.json").replaceWithText (juce::String (json.dump (2))));

            THEN ("info lists it as missing, without a slot index, and an edit keeps it in the file")
            {
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                auto inserts = envelope["result"]["tracks"][0]["inserts"];
                REQUIRE (inserts.size() == 1);
                REQUIRE (inserts[0]["missing"] == true);
                REQUIRE (inserts[0]["position"] == 0);
                REQUIRE (inserts[0]["plugin"]["name"] == "Nope");
                REQUIRE_FALSE (inserts[0].contains ("index"));

                REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --track 0 --type builtin:trim"), context)
                         == cli::exitOk);
                auto stored = readProjectJson (project)["audium"]["audio_tracks"][0]["inserts"];
                REQUIRE (stored.size() == 2);
                REQUIRE (stored[0]["type"] == "testa:00009999");
                REQUIRE (stored[0]["state"]["blob"] == "QUJD");
                REQUIRE (stored[1]["type"] == "builtin:trim");
            }
        }
    }
}

SCENARIO ("cli aux buses and sends", "[cli][effects][sends]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("sends.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;
    context.json = true;
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    GIVEN ("a project whose track 1 is a mono stem holding a 0 dB sine")
    {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName()),
                                 context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        // the main mix's left channel of a stereo float export (the return
        // takes a 0 dB stem over full scale), past the ramps and the clip's fade-in
        const auto exportPeak = [&] (const juce::String& name)
        {
            auto output = workDir.getChildFile (name);
            REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + output.getFullPathName() + " --channels 2 --bit-depth 32"), context)
                     == cli::exitOk);
            juce::AudioFormatManager formatManager;
            formatManager.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (output));
            REQUIRE (reader != nullptr);
            juce::AudioBuffer<float> buffer (2, static_cast<int> (reader->lengthInSamples));
            REQUIRE (reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true));
            const auto from = buffer.getNumSamples() / 10;
            return buffer.getMagnitude (0, from, buffer.getNumSamples() - from);
        };
        const auto plainPeak = exportPeak ("plain.wav");
        REQUIRE (plainPeak > 0.5f);

        THEN ("the project has Aux 1 and Aux 2 and no sends")
        {
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            auto auxes = envelope["result"]["auxBuses"];
            REQUIRE (auxes.size() == 2);
            REQUIRE (auxes[0]["id"] == 1);
            REQUIRE (auxes[0]["name"] == "Aux 1");
            REQUIRE (auxes[0]["gain"].get<double>() == Catch::Approx (1.0));
            REQUIRE (auxes[0]["inserts"].size() == 0);
            REQUIRE (auxes[1]["id"] == 2);
            REQUIRE (envelope["result"]["tracks"][1]["channels"][0]["sends"].size() == 0);
            REQUIRE (readProjectJson (project)["audium"]["aux_buses"].size() == 2);
        }

        WHEN ("the stem's strip sends into Aux 1 at half level")
        {
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --channel 0 --aux 1 --level 0.5"), context)
                     == cli::exitOk);
            REQUIRE (envelope["result"]["aux"] == 1);
            REQUIRE (envelope["result"]["sends"].size() == 1);
            REQUIRE (envelope["result"]["sends"][0]["level"].get<double>() == Catch::Approx (0.5));
            REQUIRE (envelope["result"]["sends"][0]["preFader"] == false);

            THEN ("the summary, the saved project and the export carry it: the return adds half the stem")
            {
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                auto sends = envelope["result"]["tracks"][1]["channels"][0]["sends"];
                REQUIRE (sends.size() == 1);
                REQUIRE (sends[0]["aux"] == 1);
                REQUIRE (sends[0]["level"].get<double>() == Catch::Approx (0.5));

                auto stored = readProjectJson (project)["audium"]["audio_tracks"][1]["channels"][0]["sends"];
                REQUIRE (stored.size() == 1);
                REQUIRE (stored[0]["aux"] == 1);
                REQUIRE (stored[0]["pre_fader"] == false);

                REQUIRE (exportPeak ("sent.wav") == Catch::Approx (plainPeak * 1.5f).margin (0.01f));
            }

            THEN ("the aux return, the send's mute and a trim on the aux shape what comes back")
            {
                REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux 1 --gain 0.5 --name Room"), context) == cli::exitOk);
                REQUIRE (envelope["result"]["aux"]["name"] == "Room");
                REQUIRE (envelope["result"]["aux"]["gain"].get<double>() == Catch::Approx (0.5));
                REQUIRE (exportPeak ("half-return.wav") == Catch::Approx (plainPeak * 1.25f).margin (0.01f));

                REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux 1 --gain 1 --mute on"), context) == cli::exitOk);
                REQUIRE (envelope["result"]["aux"]["mute"] == true);
                REQUIRE (exportPeak ("muted-return.wav") == Catch::Approx (plainPeak).margin (0.01f));
                REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux 1 --mute off"), context) == cli::exitOk);

                REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --channel 0 --aux 1 --mute on"), context) == cli::exitOk);
                REQUIRE (envelope["result"]["sends"][0]["mute"] == true);
                REQUIRE (envelope["result"]["sends"][0]["level"].get<double>() == Catch::Approx (0.5));
                REQUIRE (exportPeak ("muted-send.wav") == Catch::Approx (plainPeak).margin (0.01f));
                REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --channel 0 --aux 1 --mute off"), context) == cli::exitOk);

                REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --aux 1 --type builtin:trim"), context) == cli::exitOk);
                REQUIRE (envelope["result"]["aux"] == 1);
                REQUIRE (cli::runSetInsert (makeArgs ("set-insert " + projectArg + " --aux 1 --index 0 --param gain_db --value -6"), context) == cli::exitOk);
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["auxBuses"][0]["inserts"][0]["type"] == "builtin:trim");
                REQUIRE (exportPeak ("trimmed-return.wav")
                         == Catch::Approx (plainPeak * (1.0f + 0.5f * juce::Decibels::decibelsToGain (-6.0f))).margin (0.01f));
            }

            THEN ("removing the send, or the bus, takes the return away")
            {
                REQUIRE (cli::runRemoveSend (makeArgs ("remove-send " + projectArg + " --track 1 --channel 0 --aux 1"), context) == cli::exitOk);
                REQUIRE (envelope["result"]["removed"].size() == 1);
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["tracks"][1]["channels"][0]["sends"].size() == 0);
                REQUIRE_FALSE (readProjectJson (project)["audium"]["audio_tracks"][1]["channels"][0].contains ("sends"));
                REQUIRE (exportPeak ("unsent.wav") == Catch::Approx (plainPeak).margin (0.01f));

                REQUIRE (cli::runRemoveSend (makeArgs ("remove-send " + projectArg + " --track 1 --channel 0 --aux 1"), context) == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "send_not_found");

                REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --aux 1 --level 0.5"), context) == cli::exitOk);
                REQUIRE (cli::runRemoveAux (makeArgs ("remove-aux " + projectArg + " --aux 1"), context) == cli::exitOk);
                REQUIRE (envelope["result"]["removed"]["id"] == 1);
                REQUIRE (envelope["result"]["auxBuses"].size() == 1);
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["auxBuses"][0]["id"] == 2);
                REQUIRE (envelope["result"]["tracks"][1]["channels"][0]["sends"].size() == 0);
                REQUIRE (exportPeak ("no-bus.wav") == Catch::Approx (plainPeak).margin (0.01f));
            }
        }

        WHEN ("a bus is added and both strips of track 0 send into it")
        {
            REQUIRE (cli::runAddAux (makeArgs ("add-aux " + projectArg + " --name Verb"), context) == cli::exitOk);
            REQUIRE (envelope["result"]["aux"]["id"] == 3);
            REQUIRE (envelope["result"]["aux"]["name"] == "Verb");
            REQUIRE (envelope["result"]["auxBuses"].size() == 3);
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 0 --aux 3 --level 0.25 --pre-fader on"), context) == cli::exitOk);
            REQUIRE (envelope["result"]["sends"].size() == 2);
            REQUIRE (envelope["result"]["sends"][1]["channel"] == 1);
            REQUIRE (envelope["result"]["sends"][1]["preFader"] == true);

            THEN ("the summary lists them, and an unnamed bus takes the next id")
            {
                REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["auxBuses"][2]["name"] == "Verb");
                REQUIRE (envelope["result"]["tracks"][0]["channels"][0]["sends"][0]["aux"] == 3);
                REQUIRE (envelope["result"]["tracks"][0]["channels"][1]["sends"][0]["preFader"] == true);
                REQUIRE (cli::runAddAux (makeArgs ("add-aux " + projectArg), context) == cli::exitOk);
                REQUIRE (envelope["result"]["aux"]["id"] == 4);
                REQUIRE (envelope["result"]["aux"]["name"] == "Aux 4");
            }
        }

        THEN ("the usage and lookup errors name what is wrong")
        {
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --aux 1"), context) == cli::exitUsage);
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --aux 1 --level loud"), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["message"].get<std::string>().find ("--level") != std::string::npos);
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --aux 9 --level 0.5"), context) == cli::exitFailure);
            REQUIRE (envelope["error"]["code"] == "aux_not_found");
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --channel 5 --aux 1 --level 0.5"), context) == cli::exitUsage);
            REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux 1"), context) == cli::exitUsage);
            REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux 1 --pan 2"), context) == cli::exitUsage);
            REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux one --gain 1"), context) == cli::exitUsage);
            REQUIRE (cli::runRemoveAux (makeArgs ("remove-aux " + projectArg), context) == cli::exitUsage);
            REQUIRE (cli::runRemoveAux (makeArgs ("remove-aux " + projectArg + " --aux 7"), context) == cli::exitFailure);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --aux 7 --type builtin:trim"), context) == cli::exitFailure);
            REQUIRE (envelope["error"]["code"] == "aux_not_found");
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --aux 1 --main --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --aux 1 --channel 0 --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (envelope["error"]["message"].get<std::string>().find ("--channel") != std::string::npos);
            REQUIRE (cli::runAddInsert (makeArgs ("add-insert " + projectArg + " --main --channel 0 --type builtin:trim"), context) == cli::exitUsage);
            REQUIRE (cli::runSetAux (makeArgs ("set-aux " + projectArg + " --aux 1 --gain 0x10"), context) == cli::exitUsage);   // hex is not a number here: strtod read 16, getDoubleValue 0
            REQUIRE (cli::runSetSend (makeArgs ("set-send " + projectArg + " --track 1 --aux 1 --level 0x10"), context) == cli::exitUsage);
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli create-track and set-track", "[cli][track][create-track][set-track]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("tracks.audium");

    cli::CliContext context;
    context.quiet = true;
    context.json = true; // info only hands its summary to the envelope sink in --json mode
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    GIVEN ("a new project with its one two-channel track") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        auto summary = [&] {
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            return envelope["result"];
        };
        const auto firstColour = summary()["tracks"][0]["colour"].get<std::string>();

        WHEN ("a four-channel track named Drums is created") {
            REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --channels 4 --name Drums"),
                                          context)
                     == cli::exitOk);

            THEN ("the result, the summary and the saved project have it, empty and in a colour of its own") {
                REQUIRE (envelope["result"]["track"] == 1);
                REQUIRE (envelope["result"]["name"] == "Drums");
                REQUIRE (envelope["result"]["numChannels"] == 4);

                auto json = readProjectJson (project);
                REQUIRE (json["audium"]["audio_tracks"].size() == 2);
                REQUIRE (json["audium"]["audio_tracks"][1]["name"] == "Drums");
                REQUIRE (json["audium"]["audio_tracks"][1]["channels"].size() == 4);

                auto tracks = summary()["tracks"];
                REQUIRE (tracks.size() == 2);
                REQUIRE (tracks[1]["name"] == "Drums");
                REQUIRE (tracks[1]["numChannels"] == 4);
                REQUIRE (tracks[1]["clips"].empty());
                REQUIRE (tracks[1]["colour"].get<std::string>() != firstColour);
                for (auto& channel : tracks[1]["channels"]) {
                    REQUIRE (channel["gain"].get<double>() == Catch::Approx (1.0));
                    REQUIRE (channel["pan"].get<double>() == Catch::Approx (0.0));
                    REQUIRE_FALSE (channel["mute"].get<bool>());
                    REQUIRE_FALSE (channel["solo"].get<bool>());
                }
            }
        }

        WHEN ("a track is created without options") {
            REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg), context) == cli::exitOk);

            THEN ("it is a stereo track with the name the app would give it") {
                REQUIRE (envelope["result"]["track"] == 1);
                REQUIRE (envelope["result"]["name"] == "Track 2");
                REQUIRE (envelope["result"]["numChannels"] == 2);
            }
        }

        WHEN ("a track would take the project past its channel limit") {
            const auto tooMany = MAX_AUDIO_CHANNELS - 1; // two are taken
            const auto exitCode = cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --channels "
                                                                 + juce::String (tooMany)),
                                                       context);

            THEN ("it is refused and no track is left behind") {
                REQUIRE (exitCode == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "too_many_channels");
                REQUIRE (summary()["tracks"].size() == 1);
            }

            AND_WHEN ("it asks for exactly what is free") {
                REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --channels "
                                                        + juce::String (tooMany - 1)),
                                              context)
                         == cli::exitOk);

                THEN ("the track has all of its channels") {
                    REQUIRE (envelope["result"]["numChannels"] == tooMany - 1);
                }
            }
        }

        WHEN ("create-track gets unusable options") {
            THEN ("each call fails without adding a track") {
                REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --channels 0"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --channels two"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --channels -2"), context)
                         == cli::exitUsage);
                REQUIRE (cli::runCreateTrack (makeArgs ("create-track " + projectArg + " --name \"  \""), context)
                         == cli::exitUsage);
                REQUIRE (summary()["tracks"].size() == 1);
            }
        }

        WHEN ("the track is renamed, coloured and muted in one call") {
            REQUIRE (cli::runSetTrack (makeArgs ("set-track " + projectArg
                                                 + " --track 0 --name \"Lead Vox\" --colour #FF8800 --mute on"),
                                       context)
                     == cli::exitOk);

            THEN ("the result, the summary and the saved project carry all three") {
                REQUIRE (envelope["result"]["track"] == 0);
                REQUIRE (envelope["result"]["name"] == "Lead Vox");
                REQUIRE (envelope["result"]["colour"] == "ff8800");
                REQUIRE (envelope["result"]["channels"].size() == 2);
                REQUIRE (envelope["result"]["channels"][0]["mute"].get<bool>());
                REQUIRE (envelope["result"]["channels"][1]["mute"].get<bool>());
                REQUIRE_FALSE (envelope["result"]["channels"][0]["solo"].get<bool>());

                auto saved = readProjectJson (project)["audium"]["audio_tracks"][0];
                REQUIRE (saved["name"] == "Lead Vox");
                REQUIRE (saved["colour"] == "ffff8800");
                REQUIRE (saved["channels"][0]["mute"].get<bool>());
                REQUIRE (saved["channels"][1]["mute"].get<bool>());

                auto track = summary()["tracks"][0];
                REQUIRE (track["name"] == "Lead Vox");
                REQUIRE (track["colour"] == "ff8800");
                REQUIRE (track["channels"][0]["mute"].get<bool>());
                REQUIRE (track["channels"][1]["mute"].get<bool>());
            }

            AND_WHEN ("one strip is unmuted and soloed") {
                REQUIRE (cli::runSetTrack (makeArgs ("set-track " + projectArg
                                                     + " --track 0 --channel 1 --mute off --solo on"),
                                           context)
                         == cli::exitOk);

                THEN ("only that strip changes, and the name and colour stay") {
                    auto track = summary()["tracks"][0];
                    REQUIRE (track["channels"][0]["mute"].get<bool>());
                    REQUIRE_FALSE (track["channels"][0]["solo"].get<bool>());
                    REQUIRE_FALSE (track["channels"][1]["mute"].get<bool>());
                    REQUIRE (track["channels"][1]["solo"].get<bool>());
                    REQUIRE (track["name"] == "Lead Vox");
                    REQUIRE (track["colour"] == "ff8800");
                }
            }
        }

        WHEN ("set-track gets unusable options") {
            const auto before = readProjectJson (project);

            THEN ("each call fails without touching the project") {
                auto run = [&] (const juce::String& options) {
                    return cli::runSetTrack (makeArgs ("set-track " + projectArg + " " + options), context);
                };

                REQUIRE (run ("--name Solo") == cli::exitUsage);                    // no track
                REQUIRE (run ("--track 0") == cli::exitUsage);                      // nothing to set
                REQUIRE (run ("--track 0 --mute yes") == cli::exitUsage);
                REQUIRE (run ("--track 0 --solo 1") == cli::exitUsage);
                REQUIRE (run ("--track 0 --colour orange") == cli::exitUsage);
                REQUIRE (run ("--track 0 --colour ff88") == cli::exitUsage);
                REQUIRE (run ("--track 0 --name \"  \"") == cli::exitUsage);
                REQUIRE (run ("--track 0 --channel 0 --name Vox") == cli::exitUsage); // a strip has no name
                REQUIRE (run ("--track 0 --channel 2 --mute on") == cli::exitUsage);
                REQUIRE (run ("--track 0 --channel x --mute on") == cli::exitUsage);
                REQUIRE (run ("--track 7 --mute on") == cli::exitFailure);
                REQUIRE (envelope["error"]["code"] == "track_not_found");

                REQUIRE (readProjectJson (project) == before);
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli transport", "[cli][transport]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("transport.audium");

    cli::CliContext context;
    context.quiet = true;
    context.json = true;
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    GIVEN ("a new project at 120 bpm") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName()), context) == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        auto transport = [&] (const juce::String& options = {}) {
            return cli::runTransport (makeArgs ("transport " + projectArg + " " + options), context);
        };

        THEN ("the transport is at the start") {
            juce::StringArray log;
            context.quiet = false;
            context.logSink = [&log] (const juce::String& line) { log.add (line); };
            REQUIRE (transport() == cli::exitOk);
            context.logSink = nullptr;
            context.quiet = true;

            // the state as a line as well, for a run without --json
            REQUIRE (log.joinIntoString ("\n").contains ("transport: position 0.000 s (bar 1.000), playhead 0.000 s, stopped"));

            REQUIRE (envelope["result"]["positionSeconds"].get<double>() == Catch::Approx (0.0));
            REQUIRE (envelope["result"]["positionBars"].get<double>() == Catch::Approx (1.0));
            REQUIRE (envelope["result"]["playing"] == false);
        }

        WHEN ("it is set to one minute") {
            REQUIRE (transport ("--to 60 --unit seconds") == cli::exitOk);

            THEN ("the result has it, in seconds and bars, and the playhead with it") {
                REQUIRE (envelope["result"]["positionSeconds"].get<double>() == Catch::Approx (60.0));
                REQUIRE (envelope["result"]["positionBars"].get<double>() == Catch::Approx (31.0));
                REQUIRE (envelope["result"]["playheadSeconds"].get<double>() == Catch::Approx (60.0));
            }

            THEN ("the project file keeps it") {
                REQUIRE (transport() == cli::exitOk);
                REQUIRE (envelope["result"]["positionSeconds"].get<double>() == Catch::Approx (60.0));
                REQUIRE (envelope["result"]["playheadSeconds"].get<double>() == Catch::Approx (60.0));
            }
        }

        WHEN ("it is set without a unit") {
            REQUIRE (transport ("--to 3") == cli::exitOk);

            THEN ("the position is a bar, counted from 1") {
                REQUIRE (envelope["result"]["positionBars"].get<double>() == Catch::Approx (3.0));
                REQUIRE (envelope["result"]["positionSeconds"].get<double>() == Catch::Approx (4.0));
            }
        }

        WHEN ("it is asked to play, stop or record a project no app has open") {
            THEN ("each is refused: a project file has no transport to run") {
                for (auto option : { "--play", "--stop", "--record", "--to 2 --play" }) {
                    REQUIRE (transport (option) == cli::exitFailure);
                    REQUIRE (envelope["error"]["code"] == "not_open");
                }

                REQUIRE (transport() == cli::exitOk);
                REQUIRE (envelope["result"]["positionBars"].get<double>() == Catch::Approx (1.0));
                REQUIRE (envelope["result"]["recording"] == false);
                REQUIRE (envelope["result"]["recordArmed"] == false);
            }
        }

        WHEN ("transport gets unusable options") {
            REQUIRE (transport ("--to 2") == cli::exitOk);

            THEN ("each call fails and the position stays") {
                REQUIRE (transport ("--to") == cli::exitUsage);
                REQUIRE (transport ("--to there") == cli::exitUsage);
                REQUIRE (transport ("--to 0") == cli::exitUsage); // bar 0: before the start
                REQUIRE (transport ("--to -1 --unit seconds") == cli::exitUsage);
                REQUIRE (transport ("--to 1 --unit miles") == cli::exitUsage);
                REQUIRE (cli::runTransport (makeArgs ("transport --to 1"), context) == cli::exitUsage);
                REQUIRE (transport ("--play --stop") == cli::exitUsage);

                // a position that is only partly a number, and a unit nothing reads
                REQUIRE (transport ("--to 1:30 --unit seconds") == cli::exitUsage);
                REQUIRE (transport ("--to x9 --unit seconds") == cli::exitUsage);
                REQUIRE (transport ("--unit miles") == cli::exitUsage);
                REQUIRE (transport ("--unit miles --play") == cli::exitUsage);

                REQUIRE (transport() == cli::exitOk);
                REQUIRE (envelope["result"]["positionBars"].get<double>() == Catch::Approx (2.0));
            }
        }
    }

    workDir.deleteRecursively();
}

SCENARIO ("cli set-tempo and set-main-gain", "[cli][set-tempo][set-main-gain]")
{
    auto workDir = makeWorkDirectory();
    auto project = workDir.getChildFile ("project-values.audium");
    auto audioFile = juce::File (testFilesDir + "sine-0dB.wav");
    REQUIRE (audioFile.existsAsFile());

    cli::CliContext context;
    context.quiet = true;
    context.json = true; // info only hands its summary to the envelope sink in --json mode
    nlohmann::json envelope;
    context.envelopeSink = [&envelope] (const nlohmann::json& produced) { envelope = produced; };

    GIVEN ("a project at 120 bpm with a one-second clip one second in") {
        REQUIRE (cli::runCreate (makeArgs ("create " + project.getFullPathName() + " --channels 2"), context)
                 == cli::exitOk);
        REQUIRE (cli::runImport (makeArgs ("import " + project.getFullPathName() + " "
                                           + audioFile.getFullPathName() + " --position 1"),
                                 context)
                 == cli::exitOk);
        const auto projectArg = project.getFullPathName();

        auto summary = [&] {
            REQUIRE (cli::runInfo (makeArgs ("info " + projectArg), context) == cli::exitOk);
            return envelope["result"];
        };
        REQUIRE (summary()["tempoBpm"].get<double>() == Catch::Approx (120.0));
        REQUIRE (summary()["tracks"][1]["clips"][0]["positionSeconds"].get<double>() == Catch::Approx (1.0));

        WHEN ("the tempo is set to 60") {
            REQUIRE (cli::runSetTempo (makeArgs ("set-tempo " + projectArg + " --bpm 60"), context) == cli::exitOk);

            THEN ("the result, the summary and the saved project carry it") {
                REQUIRE (envelope["result"]["tempoBpm"].get<double>() == Catch::Approx (60.0));
                REQUIRE (envelope["result"]["previousTempoBpm"].get<double>() == Catch::Approx (120.0));
                REQUIRE (readProjectJson (project)["audium"]["tempo"].get<double>() == Catch::Approx (60.0));
                REQUIRE (summary()["tempoBpm"].get<double>() == Catch::Approx (60.0));
            }

            THEN ("the clip keeps its bar position, so it starts twice as late and is as long as before") {
                auto clip = summary()["tracks"][1]["clips"][0];
                REQUIRE (clip["positionSeconds"].get<double>() == Catch::Approx (2.0));
                REQUIRE (clip["durationSeconds"].get<double>() == Catch::Approx (1.0).margin (0.001));
            }
        }

        WHEN ("set-tempo gets unusable options") {
            THEN ("each call fails and the tempo stays") {
                auto run = [&] (const juce::String& options) {
                    return cli::runSetTempo (makeArgs ("set-tempo " + projectArg + " " + options), context);
                };

                REQUIRE (run ("") == cli::exitUsage);
                REQUIRE (run ("--bpm fast") == cli::exitUsage);
                REQUIRE (run ("--bpm 29.9") == cli::exitUsage);
                REQUIRE (run ("--bpm 1000") == cli::exitUsage);
                REQUIRE (run ("--bpm -120") == cli::exitUsage);

                REQUIRE (summary()["tempoBpm"].get<double>() == Catch::Approx (120.0));
            }
        }

        WHEN ("the edges of the tempo range are set") {
            THEN ("both are taken") {
                REQUIRE (cli::runSetTempo (makeArgs ("set-tempo " + projectArg + " --bpm 30"), context) == cli::exitOk);
                REQUIRE (summary()["tempoBpm"].get<double>() == Catch::Approx (30.0));
                REQUIRE (cli::runSetTempo (makeArgs ("set-tempo " + projectArg + " --bpm 999"), context) == cli::exitOk);
                REQUIRE (summary()["tempoBpm"].get<double>() == Catch::Approx (999.0));
            }
        }

        WHEN ("the main gain is set to -6 dB") {
            REQUIRE (cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " --gain -6 --db"), context)
                     == cli::exitOk);
            const auto minus6 = std::pow (10.0, -6.0 / 20.0);

            THEN ("the result, the summary and the saved project carry it") {
                REQUIRE (envelope["result"]["mainGain"].get<double>() == Catch::Approx (minus6));
                REQUIRE (readProjectJson (project)["audium"]["master_gain"].get<double>() == Catch::Approx (minus6));
                REQUIRE (summary()["mainGain"].get<double>() == Catch::Approx (minus6));
            }

            THEN ("an export is that much quieter than one at unity") {
                auto exportedPeak = [&] (const juce::String& name) {
                    auto output = workDir.getChildFile (name);
                    REQUIRE (cli::runExport (makeArgs ("export " + projectArg + " -o " + output.getFullPathName()
                                                       + " --channels 2"),
                                             context)
                             == cli::exitOk);

                    juce::AudioFormatManager formats;
                    formats.registerBasicFormats();
                    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (output));
                    REQUIRE (reader != nullptr);
                    juce::AudioBuffer<float> buffer (static_cast<int> (reader->numChannels),
                                                     static_cast<int> (reader->lengthInSamples));
                    reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
                    return static_cast<double> (buffer.getMagnitude (0, buffer.getNumSamples()));
                };

                const auto quiet = exportedPeak ("quiet.wav");
                REQUIRE (cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " --gain 1"), context)
                         == cli::exitOk);
                const auto unity = exportedPeak ("unity.wav");

                REQUIRE (unity > 0.0);
                REQUIRE (quiet / unity == Catch::Approx (minus6).epsilon (0.01));
            }

            AND_WHEN ("it is raised by 6 dB from there, then halved") {
                REQUIRE (cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " --gain 6 --db --relative"),
                                              context)
                         == cli::exitOk);

                THEN ("it is back at unity, then at one half") {
                    REQUIRE (envelope["result"]["mainGain"].get<double>() == Catch::Approx (1.0));
                    REQUIRE (cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " --gain 0.5 --relative"),
                                                  context)
                             == cli::exitOk);
                    REQUIRE (summary()["mainGain"].get<double>() == Catch::Approx (0.5));
                }
            }
        }

        WHEN ("the main gain is set to the top of the fader and to silence") {
            THEN ("both are taken") {
                REQUIRE (cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " --gain 12 --db"), context)
                         == cli::exitOk);
                REQUIRE (summary()["mainGain"].get<double>() == Catch::Approx (std::pow (10.0, 12.0 / 20.0)));
                REQUIRE (cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " --gain 0"), context)
                         == cli::exitOk);
                REQUIRE (summary()["mainGain"].get<double>() == Catch::Approx (0.0));
            }
        }

        WHEN ("set-main-gain gets unusable options") {
            THEN ("each call fails and the gain stays") {
                auto run = [&] (const juce::String& options) {
                    return cli::runSetMainGain (makeArgs ("set-main-gain " + projectArg + " " + options), context);
                };

                REQUIRE (run ("") == cli::exitUsage);
                REQUIRE (run ("--gain loud") == cli::exitUsage);
                REQUIRE (run ("--gain -1") == cli::exitUsage);
                REQUIRE (run ("--gain 13 --db") == cli::exitUsage);
                REQUIRE (run ("--gain 4.5") == cli::exitUsage);
                REQUIRE (run ("--gain 8 --relative") == cli::exitUsage);

                REQUIRE (summary()["mainGain"].get<double>() == Catch::Approx (1.0));
            }
        }
    }

    workDir.deleteRecursively();
}
