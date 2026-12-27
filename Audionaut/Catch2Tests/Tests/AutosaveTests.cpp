#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "TestEngine.h"

#if !JUCE_WINDOWS
 #include <unistd.h>
#endif

using namespace audium;

static int currentTestProcessId()
{
#if JUCE_WINDOWS
    return (int) GetCurrentProcessId();
#else
    return (int) getpid();
#endif
}

static const auto autosaveTestFilesDirectory = String(CURRENT_SOURCE_DIR) + String("/TestFiles/");

SCENARIO("autosave writes a snapshot without touching the project file", "[engine][autosave]")
{
    TestEngine engine;
    auto store = engine->getProjectFileStore();

    auto outProject = File(autosaveTestFilesDirectory + "Sessions/autosave-test.audium/" + ProjectFileStore::projectFileName);

    GIVEN("a never-saved project") {
        engine->getProjectSerializer()->createNewProject();

        THEN("the snapshot goes to the session's temp directory, with a pid file") {
            REQUIRE(store->writeAutosave());

            const auto tempAutosave = store->getTemporaryDirectory().getChildFile(ProjectFileStore::autosaveFileName);
            const auto tempPidFile = store->getTemporaryDirectory().getChildFile(ProjectFileStore::autosavePidFileName);
            REQUIRE(tempAutosave.existsAsFile());
            REQUIRE(tempPidFile.existsAsFile());

            AND_THEN("deleteAutosave removes both") {
                store->deleteAutosave();
                REQUIRE_FALSE(tempAutosave.existsAsFile());
                REQUIRE_FALSE(tempPidFile.existsAsFile());
            }
        }

        store->deleteAutosave();
    }

    GIVEN("a saved project") {
        engine->getProjectSerializer()->createNewProject();
        REQUIRE(store->save(outProject, nullptr));

        const auto autosaveFile = outProject.getSiblingFile(ProjectFileStore::autosaveFileName);
        const auto projectMtimeBefore = outProject.getLastModificationTime();

        WHEN("an autosave is written") {
            engine->getAudioTrackContainer()->setMasterGain(0.8f);
            REQUIRE(store->writeAutosave());

            THEN("the snapshot exists and Project.json, stamps and undo are untouched") {
                REQUIRE(autosaveFile.existsAsFile());
                REQUIRE(outProject.getLastModificationTime() == projectMtimeBefore);
                REQUIRE_FALSE(store->projectChangedOnDisk());
                REQUIRE_FALSE(engine->getUndoManager()->canUndo());
            }

            AND_WHEN("the project is saved cleanly") {
                REQUIRE(store->save(outProject, nullptr));

                THEN("the stale snapshot is deleted") {
                    REQUIRE_FALSE(autosaveFile.existsAsFile());
                }
            }

            AND_WHEN("the project is saved-as to another package") {
                auto otherProject = File(autosaveTestFilesDirectory
                                         + "Sessions/autosave-saveas-test.audium/"
                                         + ProjectFileStore::projectFileName);
                REQUIRE(store->save(otherProject, nullptr));

                THEN("the original package's snapshot is gone too") {
                    REQUIRE_FALSE(autosaveFile.existsAsFile());
                }

                otherProject.getParentDirectory().deleteRecursively();
            }
        }
    }

    // cleanup ... comment out in case you need to isolate an issue
    outProject.getParentDirectory().deleteRecursively();
}

SCENARIO("empty temp packages of ended sessions are removed, anything holding a file is kept", "[engine][autosave][orphan][cleanup]")
{
    // a root of its own: the shared temp location holds the packages of
    // whatever other test process is running
    const auto tempRoot = File::getSpecialLocation(File::tempDirectory)
                              .getChildFile("audionaut-cleanup-tests-" + String::toHexString(Random::getSystemRandom().nextInt()));
    REQUIRE(tempRoot.createDirectory());

    const auto longAgo = Time::getCurrentTime() - RelativeTime::days(3.0);

    auto makePackage = [&] (const String& name, bool old) {
        auto package = tempRoot.getChildFile("temp-" + name + String(ProjectFileStore::projectFileExtension));
        package.deleteRecursively();
        REQUIRE(AudioResourceContainer::getAudioFileDirectory(package).createDirectory());
        if (old)
            REQUIRE(package.setLastModificationTime(longAgo));
        return package;
    };

    // a file put in afterwards bumps the directory's time again
    auto age = [&] (const File& package) { REQUIRE(package.setLastModificationTime(longAgo)); };

    GIVEN("old and new leftovers, empty and not") {
        const auto emptyOld = makePackage("cleanup-empty-old", true);
        const auto emptyNew = makePackage("cleanup-empty-new", false);

        const auto withAudio = makePackage("cleanup-audio", true);
        REQUIRE(AudioResourceContainer::getAudioFileDirectory(withAudio).getChildFile("take.wav").replaceWithText("x"));
        age(withAudio);

        const auto withAutosave = makePackage("cleanup-autosave", true);
        REQUIRE(withAutosave.getChildFile(ProjectFileStore::autosaveFileName).replaceWithText("{}"));
        age(withAutosave);

        const auto withMarkerOnly = makePackage("cleanup-marker", true);
        REQUIRE(withMarkerOnly.getChildFile("Host.json").replaceWithText("{}"));
        age(withMarkerOnly);

        // an instance left open on an empty document: old, empty, and somebody's
        const auto heldOld = makePackage("cleanup-held", true);
        REQUIRE(heldOld.getChildFile("Host.json").replaceWithText("{}"));
        age(heldOld);

        const auto own = makePackage("cleanup-own", true);

        WHEN("the leftovers are cleaned up") {
            const auto removed = ProjectFileStore::removeEmptyOrphanedTempDirectories(
                tempRoot, own, { "Host.json" },
                [&heldOld] (const File& package) { return package == heldOld; });

            THEN("the old empty ones go, also one holding a dead host's marker only") {
                REQUIRE(removed == 2);
                REQUIRE_FALSE(emptyOld.exists());
                REQUIRE_FALSE(withMarkerOnly.exists());
            }

            THEN("a young one, this session's own, a held one, and any with audio or a snapshot stay") {
                REQUIRE(emptyNew.isDirectory());
                REQUIRE(own.isDirectory());
                REQUIRE(heldOld.isDirectory());
                REQUIRE(withAudio.isDirectory());
                REQUIRE(withAutosave.isDirectory());
            }
        }
    }

    tempRoot.deleteRecursively();
}

SCENARIO("orphaned temp autosaves are found, live sessions are left alone", "[engine][autosave][orphan]")
{
    TestEngine engine;
    auto store = engine->getProjectFileStore();
    engine->getProjectSerializer()->createNewProject();

    // leftovers from previous test runs must not leak into the assertions
    for (auto stale = store->findOrphanedTempAutosave(); stale != File();
         stale = store->findOrphanedTempAutosave())
        stale.deleteRecursively();

    const auto tempRoot = File::getSpecialLocation(File::tempDirectory);
    const auto orphan = tempRoot.getChildFile("temp-orphantest" + String(ProjectFileStore::projectFileExtension));
    REQUIRE(orphan.createDirectory());

    GIVEN("a temp package with an autosave and no owning process") {
        REQUIRE(orphan.getChildFile(ProjectFileStore::autosaveFileName).replaceWithText("{}"));

        THEN("the scan finds it") {
            REQUIRE(store->findOrphanedTempAutosave() == orphan);
        }

        WHEN("its pid file names a live process (this one)") {
            orphan.getChildFile(ProjectFileStore::autosavePidFileName)
                  .replaceWithText(String(currentTestProcessId()));

            THEN("the scan leaves it alone") {
                REQUIRE(store->findOrphanedTempAutosave() == File());
            }
        }

        WHEN("its pid file names a dead process") {
            // pid_max on macOS is 99998, so this can never be alive
            orphan.getChildFile(ProjectFileStore::autosavePidFileName).replaceWithText("999999");

            THEN("the scan claims it") {
                REQUIRE(store->findOrphanedTempAutosave() == orphan);
            }
        }

        WHEN("its Project.json is newer than the autosave (already restored)") {
            orphan.getChildFile(ProjectFileStore::projectFileName).replaceWithText("{}");

            THEN("the scan leaves it alone") {
                REQUIRE(store->findOrphanedTempAutosave() == File());
            }
        }
    }

    GIVEN("the session's own temp directory holds an autosave") {
        REQUIRE(store->writeAutosave());

        THEN("the scan skips it - a pid file of a live process guards it, and it is the current session") {
            const auto found = store->findOrphanedTempAutosave();
            REQUIRE(found != store->getTemporaryDirectory());
        }

        store->deleteAutosave();
    }

    orphan.deleteRecursively();
}

SCENARIO("a never-saved project with audio restores from its temp package", "[engine][autosave][orphan][restore]")
{
    TestEngine engine;
    auto store = engine->getProjectFileStore();

    const auto audioFile = File(autosaveTestFilesDirectory + "silence-fade.aiff");
    REQUIRE(audioFile.existsAsFile());

    GIVEN("a never-saved project with an audio file, autosaved to the temp directory") {
        engine->getProjectSerializer()->createNewProject();
        REQUIRE(store->open(audioFile, nullptr));
        REQUIRE(store->writeAutosave());

        const auto orphanDir = store->getTemporaryDirectory();

        THEN("resource paths are relative to the temp package, not garbage") {
            FileInputStream in(orphanDir.getChildFile(ProjectFileStore::autosaveFileName));
            REQUIRE(in.openedOk());
            auto j = json::parse(in.readString().toStdString());
            const auto relPath = String(j["audium"]["audio_tracks"][1]["resource_groups"][0]["resources"][0]
                                            ["relative_file_path"].template get<std::string>())
                                     .replaceCharacter('\\', '/'); // Windows writes native separators
            REQUIRE(relPath == "Media/Audio/" + audioFile.getFileName());
        }

        WHEN("the session crashes and a fresh one finds and restores the orphan") {
            // simulate the crash + relaunch: the temp directory is no longer
            // this session's, and its owning process is gone
            store->getProjectDirectories()->setTemporaryDirectory(File());
            orphanDir.getChildFile(ProjectFileStore::autosavePidFileName).replaceWithText("999999");

            REQUIRE(store->findOrphanedTempAutosave() == orphanDir);

            // promote the snapshot and open the temp package, as the app does
            REQUIRE(orphanDir.getChildFile(ProjectFileStore::autosaveFileName)
                        .copyFileTo(orphanDir.getChildFile(ProjectFileStore::projectFileName)));
            REQUIRE(store->open(orphanDir, nullptr));

            THEN("the audio track is back") {
                REQUIRE(engine->getAudioTrackContainer()->getNumItems() == 2);
            }

            orphanDir.deleteRecursively();
        }

        // cleanup for the non-crash branch
        if (orphanDir.exists() && orphanDir == store->getTemporaryDirectory())
            store->deleteAutosave();
    }
}

SCENARIO("a crash-recovery snapshot restores as a dirty, undoable session", "[engine][autosave][restore][undo]")
{
    TestEngine engine;
    auto store = engine->getProjectFileStore();

    auto outProject = File(autosaveTestFilesDirectory + "Sessions/autosave-restore-test.audium/" + ProjectFileStore::projectFileName);

    GIVEN("a project whose last session autosaved unsaved changes and then crashed") {
        engine->getProjectSerializer()->createNewProject();
        REQUIRE(store->save(outProject, nullptr));

        engine->getAudioTrackContainer()->setMasterGain(0.8f);
        REQUIRE(store->writeAutosave());

        // "crash": reopen the project from disk - the unsaved edit is gone
        REQUIRE(store->open(outProject.getParentDirectory(), nullptr));
        REQUIRE(engine->getAudioTrackContainer()->getMasterGain() == Catch::Approx(1.0));
        REQUIRE_FALSE(engine->getUndoManager()->canUndo());

        WHEN("the snapshot is restored") {
            REQUIRE(store->restoreAutosave(nullptr));

            THEN("the session is dirty and undo returns to the saved state") {
                REQUIRE(engine->getAudioTrackContainer()->getMasterGain() == Catch::Approx(0.8));
                REQUIRE(engine->getUndoManager()->canUndo());

                REQUIRE(engine->getUndoManager()->undo());
                REQUIRE(engine->getAudioTrackContainer()->getMasterGain() == Catch::Approx(1.0));
            }
        }
    }

    // cleanup ... comment out in case you need to isolate an issue
    outProject.getParentDirectory().deleteRecursively();
}
