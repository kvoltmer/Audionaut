#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "Engine/Analysis/AnalysisCache.h"

using namespace audium;

SCENARIO("AnalysisCache stores and retrieves results", "[engine][analysis][cache]")
{
    auto testFilesDirectory = String(CURRENT_SOURCE_DIR) + String("/TestFiles/");
    auto file = File(testFilesDirectory + "_export_TRK-18.wav");
    REQUIRE(file.existsAsFile());

    AnalysisCache cache;
    const auto analysisType = AnalysisType::Segments;

    GIVEN("an empty cache")
    {
        THEN("a lookup misses")
        {
            REQUIRE_FALSE(cache.get(file, analysisType).has_value());
            REQUIRE(cache.size() == 0);
        }

        WHEN("a result is stored")
        {
            const std::vector<float> result{ 0.0f, 1.5f, 3.25f };
            cache.put(file, analysisType, result);

            THEN("it can be retrieved for the same file and type")
            {
                auto cached = cache.get(file, analysisType);
                REQUIRE(cached.has_value());
                REQUIRE(*cached == result);
                REQUIRE(cache.size() == 1);
            }

            THEN("a different analysis type misses")
            {
                REQUIRE_FALSE(cache.get(file, AnalysisType::Onsets).has_value());
            }

            THEN("a different file misses")
            {
                auto other = File(testFilesDirectory + "does-not-exist.wav");
                REQUIRE_FALSE(cache.get(other, analysisType).has_value());
            }

            THEN("clearing removes the entry")
            {
                cache.clear();
                REQUIRE(cache.size() == 0);
                REQUIRE_FALSE(cache.get(file, analysisType).has_value());
            }
        }
    }

    WHEN("a result is stored with a BPM estimate")
    {
        const auto beatType = AnalysisType::Beats;
        cache.put(file, beatType, { 0.5f, 1.0f }, 128.0f);

        THEN("the BPM estimate can be retrieved for the same file and type")
        {
            auto bpm = cache.getBpm(file, beatType);
            REQUIRE(bpm.has_value());
            REQUIRE(*bpm == 128.0f);
        }

        THEN("a different analysis type misses the BPM lookup")
        {
            REQUIRE_FALSE(cache.getBpm(file, AnalysisType::Onsets).has_value());
        }
    }

    WHEN("a result is stored without a BPM estimate")
    {
        cache.put(file, analysisType, { 0.5f, 1.0f });

        THEN("the BPM estimate defaults to zero")
        {
            auto bpm = cache.getBpm(file, analysisType);
            REQUIRE(bpm.has_value());
            REQUIRE(*bpm == 0.0f);
        }
    }

    WHEN("a result is stored twice for the same key")
    {
        cache.put(file, analysisType, { 1.0f });
        cache.put(file, analysisType, { 2.0f, 3.0f });

        THEN("the latest value replaces the previous one without adding an entry")
        {
            auto cached = cache.get(file, analysisType);
            REQUIRE(cached.has_value());
            REQUIRE(*cached == std::vector<float>{ 2.0f, 3.0f });
            REQUIRE(cache.size() == 1);
        }
    }

    WHEN("results of several types are stored for the same and different files")
    {
        auto other = File(testFilesDirectory + "another.wav");
        cache.put(file, AnalysisType::Segments, { 1.0f, 2.0f });
        cache.put(file, AnalysisType::Onsets, { 3.0f });
        cache.put(other, AnalysisType::Segments, { 4.0f });

        THEN("getAll returns only the per-file results for the requested type")
        {
            auto sbic = cache.getAll(AnalysisType::Segments);
            REQUIRE(sbic.size() == 2);
            REQUIRE(sbic.at(file.getFullPathName().toStdString()) == std::vector<float>{ 1.0f, 2.0f });
            REQUIRE(sbic.at(other.getFullPathName().toStdString()) == std::vector<float>{ 4.0f });

            auto onset = cache.getAll(AnalysisType::Onsets);
            REQUIRE(onset.size() == 1);

            REQUIRE(cache.getAll(AnalysisType::Beats).empty());
        }
    }
}

SCENARIO("AnalysisCache persists to and loads from a project folder",
         "[engine][analysis][cache][serialization]")
{
    auto testFilesDirectory = String(CURRENT_SOURCE_DIR) + String("/TestFiles/");
    auto sourceFile = File(testFilesDirectory + "_export_TRK-18.wav");
    REQUIRE(sourceFile.existsAsFile());

    // Work in a throwaway directory that stands in for the .audium package.
    auto projectFolder = File::getSpecialLocation(File::tempDirectory)
                             .getChildFile("AudionautAnalysisCacheTest_"
                                           + String(Time::currentTimeMillis()));
    REQUIRE(projectFolder.createDirectory().wasOk());

    // Analyse a private copy so we can safely mutate its modification time.
    auto audioFile = projectFolder.getChildFile("audio.wav");
    REQUIRE(sourceFile.copyFileTo(audioFile));

    const std::vector<float> sbic { 0.0f, 1.5f, 3.25f };
    const std::vector<float> onset { 0.5f, 2.0f };
    const std::vector<float> beats { 0.4f, 0.9f, 1.4f };
    constexpr float beatsBpm = 128.0f;

    GIVEN("a populated cache")
    {
        AnalysisCache cache;
        cache.put(audioFile, AnalysisType::Segments, sbic);
        cache.put(audioFile, AnalysisType::Onsets, onset);
        cache.put(audioFile, AnalysisType::Beats, beats, beatsBpm);

        WHEN("it is saved to the project folder")
        {
            REQUIRE(cache.saveToFolder(projectFolder));

            THEN("an AnalysisData.json sidecar is written")
            {
                REQUIRE(projectFolder.getChildFile("AnalysisData.json").existsAsFile());
            }

            THEN("a fresh cache loads the same results back")
            {
                AnalysisCache loaded;
                REQUIRE(loaded.loadFromFolder(projectFolder));
                REQUIRE(loaded.size() == 3);
                REQUIRE(loaded.get(audioFile, AnalysisType::Segments) == sbic);
                REQUIRE(loaded.get(audioFile, AnalysisType::Onsets) == onset);
                REQUIRE(loaded.get(audioFile, AnalysisType::Beats) == beats);
            }

            THEN("the BPM estimate round-trips with it")
            {
                AnalysisCache loaded;
                REQUIRE(loaded.loadFromFolder(projectFolder));
                auto bpm = loaded.getBpm(audioFile, AnalysisType::Beats);
                REQUIRE(bpm.has_value());
                REQUIRE(*bpm == beatsBpm);
            }

            THEN("loading discards any pre-existing entries first")
            {
                AnalysisCache loaded;
                const auto stale = File(testFilesDirectory + "stale.wav");
                loaded.put(stale, AnalysisType::Beats, { 9.0f });
                REQUIRE(loaded.loadFromFolder(projectFolder));
                REQUIRE(loaded.size() == 3);
                REQUIRE_FALSE(loaded.get(stale, AnalysisType::Beats).has_value());
            }

            THEN("results are treated as stale once the file is modified")
            {
                audioFile.setLastModificationTime(Time::getCurrentTime() + RelativeTime::hours(1));

                AnalysisCache loaded;
                REQUIRE(loaded.loadFromFolder(projectFolder));
                // The entry is still present, but keyed to the old identity, so
                // a lookup against the now-changed file misses.
                REQUIRE_FALSE(loaded.get(audioFile, AnalysisType::Segments).has_value());
            }
        }
    }

    GIVEN("a project saved with analysis data, then moved on disk")
    {
        // Analyse and save inside 'orig', with the audio under that folder.
        auto origFolder = projectFolder.getChildFile("orig");
        REQUIRE(origFolder.createDirectory().wasOk());
        auto origAudio = origFolder.getChildFile("Media/audio.wav");
        REQUIRE(origAudio.getParentDirectory().createDirectory().wasOk());
        REQUIRE(sourceFile.copyFileTo(origAudio));

        AnalysisCache cache;
        cache.put(origAudio, AnalysisType::Segments, sbic);
        REQUIRE(cache.saveToFolder(origFolder));

        WHEN("the whole project folder is renamed/moved")
        {
            auto movedFolder = projectFolder.getChildFile("moved");
            REQUIRE(origFolder.moveFileTo(movedFolder));

            auto movedAudio = movedFolder.getChildFile("Media/audio.wav");
            REQUIRE(movedAudio.existsAsFile());

            THEN("loading from the new location still resolves the results")
            {
                AnalysisCache loaded;
                REQUIRE(loaded.loadFromFolder(movedFolder));
                REQUIRE(loaded.get(movedAudio, AnalysisType::Segments) == sbic);
            }
        }
    }

    GIVEN("analysis done on audio that is then relocated (Save-As)")
    {
        // Analyse the audio at its original (e.g. temporary) location.
        auto oldFolder = projectFolder.getChildFile("temp/Media/Audio");
        REQUIRE(oldFolder.createDirectory().wasOk());
        auto oldAudio = oldFolder.getChildFile("audio.wav");
        REQUIRE(sourceFile.copyFileTo(oldAudio));

        AnalysisCache cache;
        cache.put(oldAudio, AnalysisType::Segments, sbic);

        WHEN("the audio is copied into the project and the cache is rebased")
        {
            auto newFolder = projectFolder.getChildFile("saved/Media/Audio");
            REQUIRE(newFolder.createDirectory().wasOk());
            auto newAudio = newFolder.getChildFile("audio.wav");
            REQUIRE(oldAudio.copyFileTo(newAudio));

            cache.rebaseAudioFolder(newFolder);

            THEN("results are found under the new path and not the old one")
            {
                REQUIRE(cache.get(newAudio, AnalysisType::Segments) == sbic);
                REQUIRE_FALSE(cache.get(oldAudio, AnalysisType::Segments).has_value());
                REQUIRE(cache.size() == 1);
            }

            THEN("saving then loading resolves against the new project folder")
            {
                auto savedProject = projectFolder.getChildFile("saved");
                REQUIRE(cache.saveToFolder(savedProject));

                AnalysisCache loaded;
                REQUIRE(loaded.loadFromFolder(savedProject));
                REQUIRE(loaded.get(newAudio, AnalysisType::Segments) == sbic);
            }
        }

        WHEN("rebased against a folder that has no matching file")
        {
            auto emptyFolder = projectFolder.getChildFile("nowhere");
            REQUIRE(emptyFolder.createDirectory().wasOk());

            cache.rebaseAudioFolder(emptyFolder);

            THEN("the entry is left pointing at its original file")
            {
                REQUIRE(cache.get(oldAudio, AnalysisType::Segments) == sbic);
            }
        }
    }

    GIVEN("an empty cache")
    {
        AnalysisCache cache;

        THEN("saving writes no sidecar file")
        {
            REQUIRE(cache.saveToFolder(projectFolder));
            REQUIRE_FALSE(projectFolder.getChildFile("AnalysisData.json").existsAsFile());
        }
    }

    GIVEN("a project folder without a sidecar")
    {
        auto emptyFolder = projectFolder.getChildFile("empty");
        REQUIRE(emptyFolder.createDirectory().wasOk());

        THEN("loading is a clean no-op")
        {
            AnalysisCache cache;
            cache.put(File(testFilesDirectory + "x.wav"), AnalysisType::Segments, { 1.0f });
            REQUIRE(cache.loadFromFolder(emptyFolder));
            REQUIRE(cache.size() == 0);
        }
    }

    projectFolder.deleteRecursively();
}

SCENARIO("AnalysisCache discards data written by another version",
         "[engine][analysis][cache]")
{
    // The cache key covers which file was analysed, not how, so a change to the
    // segmenters would otherwise leave every existing project on stale results
    // forever. The version is what forces them to be recomputed.
    auto testFilesDirectory = String(CURRENT_SOURCE_DIR) + String("/TestFiles/");
    auto file = File(testFilesDirectory + "_export_TRK-18.wav");
    REQUIRE(file.existsAsFile());

    auto folder = File::getSpecialLocation(File::tempDirectory)
                      .getChildFile("AnalysisCacheVersionTest");
    folder.deleteRecursively();
    REQUIRE(folder.createDirectory());

    GIVEN("a sidecar this build wrote")
    {
        AnalysisCache cache;
        cache.put(file, AnalysisType::Segments, { 0.0f, 1.5f, 3.25f });
        REQUIRE(cache.saveToFolder(folder));

        WHEN("it is loaded back")
        {
            AnalysisCache reloaded;
            REQUIRE(reloaded.loadFromFolder(folder));

            THEN("the results are kept")
            {
                REQUIRE(reloaded.size() == 1);
                REQUIRE(reloaded.get(file, AnalysisType::Segments).has_value());
            }
        }
    }

    GIVEN("a sidecar carrying a different version")
    {
        AnalysisCache cache;
        cache.put(file, AnalysisType::Segments, { 0.0f, 1.5f, 3.25f });
        REQUIRE(cache.saveToFolder(folder));

        // Rewrite the version as an older build would have left it.
        auto sidecar = folder.getChildFile(AnalysisCache::fileName);
        auto contents = nlohmann::json::parse(sidecar.loadFileAsString().toStdString());
        contents["version"] = AnalysisCache::dataVersion - 1;
        REQUIRE(sidecar.replaceWithText(contents.dump()));

        WHEN("it is loaded back")
        {
            AnalysisCache reloaded;

            THEN("loading still succeeds, but the results are dropped")
            {
                // Not an error: the analyses simply run again.
                REQUIRE(reloaded.loadFromFolder(folder));
                REQUIRE(reloaded.size() == 0);
                REQUIRE_FALSE(reloaded.get(file, AnalysisType::Segments).has_value());
            }
        }
    }

    folder.deleteRecursively();
}

SCENARIO("Analysis type lists round-trip through their string form", "[engine][analysis][cache]")
{
    GIVEN("every analysis type")
    {
        const std::vector<AnalysisType> all { AnalysisType::Segments, AnalysisType::Beats,
                                              AnalysisType::Onsets };

        THEN("the list round-trips unchanged")
        {
            REQUIRE(analysisTypesToString(all) == "segments,beats,onsets");
            REQUIRE(analysisTypesFromString(analysisTypesToString(all)) == all);
        }
    }

    GIVEN("a single type")
    {
        THEN("its string form has no separator")
        {
            REQUIRE(analysisTypesToString({ AnalysisType::Onsets }) == "onsets");
        }
    }

    GIVEN("the names from the Essentia days")
    {
        THEN("they still parse, both beat trackers as the one that remains")
        {
            const std::vector<AnalysisType> expected { AnalysisType::Segments, AnalysisType::Onsets,
                                                       AnalysisType::Beats, AnalysisType::Beats };
            REQUIRE(analysisTypesFromString("sbic,onset,beat_degara,beat") == expected);
        }

        THEN("they are written back under the current names")
        {
            REQUIRE(analysisTypesToString(analysisTypesFromString("sbic,beat_degara")) == "segments,beats");
        }
    }

    GIVEN("an empty list")
    {
        THEN("the string form is empty and parses back to an empty list")
        {
            REQUIRE(analysisTypesToString({}).empty());
            REQUIRE(analysisTypesFromString("").empty());
        }
    }

    GIVEN("a string with whitespace and unknown entries")
    {
        THEN("names are trimmed and unrecognised ones are skipped")
        {
            const std::vector<AnalysisType> expected { AnalysisType::Segments, AnalysisType::Beats };
            REQUIRE(analysisTypesFromString(" segments , from_the_future ,, beats ") == expected);
        }
    }
}

SCENARIO("AnalysisCache survives an unreadable sidecar",
         "[engine][analysis][cache][serialization]")
{
    auto projectFolder = File::getSpecialLocation(File::tempDirectory)
                             .getChildFile("AudionautAnalysisCacheBadSidecar_"
                                           + String(Time::currentTimeMillis()));
    REQUIRE(projectFolder.createDirectory().wasOk());
    auto sidecar = projectFolder.getChildFile(AnalysisCache::fileName);

    GIVEN("a sidecar that is not JSON at all")
    {
        REQUIRE(sidecar.replaceWithText("{ \"version\": 1, \"entries\": [ truncated"));

        THEN("loading reports failure without throwing and leaves the cache empty")
        {
            AnalysisCache cache;
            bool loaded = true;
            REQUIRE_NOTHROW(loaded = cache.loadFromFolder(projectFolder));
            REQUIRE_FALSE(loaded);
            REQUIRE(cache.size() == 0);
        }
    }

    GIVEN("a sidecar whose record has the wrong field types")
    {
        AnalysisCache probe;
        nlohmann::json j;
        probe.writeToJson(j); // current version + framing
        j["entries"] = nlohmann::json::array({
            { { "type", "sbic" }, { "path", "audio.wav" }, { "segments", "not-an-array" } }
        });
        REQUIRE(sidecar.replaceWithText(String(j.dump())));

        THEN("loading reports failure without throwing")
        {
            AnalysisCache cache;
            bool loaded = true;
            REQUIRE_NOTHROW(loaded = cache.loadFromFolder(projectFolder));
            REQUIRE_FALSE(loaded);
            REQUIRE(cache.size() == 0);
        }
    }

    projectFolder.deleteRecursively();
}

SCENARIO("AnalysisCache takes over another cache's contents", "[engine][analysis][cache]")
{
    const auto fileA = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("cache-copy-a.wav");
    const auto fileB = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("cache-copy-b.wav");

    AnalysisCache live;
    live.put(fileA, AnalysisType::Segments, { 1.0f, 2.0f });
    live.put(fileA, AnalysisType::Beats, { 0.5f, 1.0f }, 120.0f);

    AnalysisCache copy;
    copy.put(fileB, AnalysisType::Onsets, { 3.0f });

    WHEN("it copies from the other")
    {
        const auto generationBefore = copy.getGeneration();
        copy.copyFrom(live);

        THEN("it holds exactly what the other holds, and says it changed")
        {
            REQUIRE(copy.size() == 2);
            REQUIRE(copy.get(fileA, AnalysisType::Segments) == std::vector<float> { 1.0f, 2.0f });
            REQUIRE(copy.getBpm(fileA, AnalysisType::Beats) == 120.0f);
            REQUIRE_FALSE(copy.get(fileB, AnalysisType::Onsets).has_value());
            REQUIRE(copy.getGeneration() != generationBefore);
        }

        THEN("the other is untouched, and later changes to either stay apart")
        {
            copy.clear();
            REQUIRE(live.size() == 2);
        }
    }

    WHEN("it merges the other in")
    {
        live.put(fileB, AnalysisType::Onsets, { 9.0f });
        const auto generationBefore = copy.getGeneration();
        copy.mergeFrom(live);

        THEN("it has the other's entries, the other's where both had one, and says it changed")
        {
            REQUIRE(copy.size() == 3);
            REQUIRE(copy.get(fileA, AnalysisType::Segments) == std::vector<float> { 1.0f, 2.0f });
            REQUIRE(copy.get(fileB, AnalysisType::Onsets) == std::vector<float> { 9.0f });
            REQUIRE(copy.getGeneration() != generationBefore);
        }
    }

    WHEN("it merges an empty cache in")
    {
        AnalysisCache empty;
        const auto generationBefore = copy.getGeneration();
        copy.mergeFrom(empty);

        THEN("nothing changes")
        {
            REQUIRE(copy.size() == 1);
            REQUIRE(copy.getGeneration() == generationBefore);
        }
    }
}
