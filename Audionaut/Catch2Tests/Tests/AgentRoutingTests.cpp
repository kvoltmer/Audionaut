#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <thread>

#include "Cli/AgentClient.h"
#include "Cli/AgentHost.h"
#include "Cli/AgentProtocol.h"
#include "Cli/CommandSession.h"
#include "Cli/Commands/Commands.h"
#include "Engine/Analysis/AnalysisCache.h"
#include "Engine/Analysis/AnalysisProvider.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Effects/Hosting/HostedEffect.h"
#include "Engine/Effects/Hosting/PluginHost.h"
#include "Engine/Effects/InsertChain.h"
#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Analysis/AnalysisWorker.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Link/LinkAudioDevice.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Provider/TempoProvider.h"
#include "TestPluginInstance.h"

using namespace audium;
using namespace audium::cli;

namespace {

juce::File makeRoutingWorkDirectory()
{
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("audionaut-routing-tests");
    dir.deleteRecursively();
    REQUIRE (dir.createDirectory());
    return dir;
}

/** The host marshals work to the message thread; a test process has no
    dispatch loop to marshal to, so run it where we are. */
agent::AgentHost::MessageThreadExecutor inlineExecutor()
{
    return [] (std::function<void()> task) { task(); };
}

juce::ArgumentList argsFor (const juce::String& commandLine)
{
    return juce::ArgumentList ("audionaut-cli", commandLine);
}

/** setenv is POSIX; MSVC has _putenv_s, where an empty value removes it. */
void setEnvironmentVariable (const char* name, const char* value)
{
#if JUCE_WINDOWS
    _putenv_s (name, value != nullptr ? value : "");
#else
    if (value == nullptr || *value == '\0')
        ::unsetenv (name);
    else
        ::setenv (name, value, 1);
#endif
}

/** Sets a variable for the scope and unsets it on the way out - also past a
    failed REQUIRE, so no later scenario inherits it. */
struct ScopedEnvironmentVariable
{
    ScopedEnvironmentVariable (const char* name_, const char* value) : name (name_)
    {
        setEnvironmentVariable (name, value);
    }

    ~ScopedEnvironmentVariable() { setEnvironmentVariable (name, nullptr); }

    const char* name;
};

} // namespace

// The point of routing: when the app holds a project, a verb must see what the
// user sees - not the last save - and must not write their file.
SCENARIO("a verb addressed at a held project is answered by its host",
         "[cli][agent][routing]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("routed.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    // a "live" app: an engine holding a saved project
    auto engine = AudiumFactory::createAudiumEngine();
    engine->getProjectSerializer()->createNewProject();
    engine->getAudioTrackContainer()->setMasterGain (1.0f);
    REQUIRE (engine->getProjectFileStore()->save (projectJson, nullptr));

    CliContext context;
    context.quiet = true;
    context.json = true;

    GIVEN("no host for the project") {
        THEN("the verb is left to run against the file") {
            auto outcome = agent::routeCommand (argsFor ("info " + package.getFullPathName()),
                                                "info", true, context);
            REQUIRE_FALSE (outcome.handled);
            REQUIRE_FALSE (agent::markerFileFor (projectJson).existsAsFile());
        }
    }

    GIVEN("the app hosting that project") {
        agent::AgentHost host (engine, inlineExecutor());
        host.setProject (projectJson);

        REQUIRE (host.isHosting());
        REQUIRE (agent::markerFileFor (projectJson).existsAsFile());

        const auto marker = agent::readHostMarker (projectJson);
        REQUIRE (marker.has_value());
        REQUIRE (marker->port == host.boundPort());

        WHEN("the document has unsaved changes the file knows nothing about") {
            engine->getAudioTrackContainer()->setMasterGain (0.3f);

            const auto savedAt = projectJson.getLastModificationTime();

            json envelope;
            context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

            auto outcome = agent::routeCommand (argsFor ("info " + package.getFullPathName() + " --raw"),
                                                "info", true, context);

            THEN("the host answers from the live graph, and the file is untouched") {
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope.value ("ok", false));

                const auto result = envelope.value ("result", json::object());
                REQUIRE (result.contains ("audium"));
                REQUIRE (result["audium"]["master_gain"].get<double>() == Catch::Approx (0.3));

                REQUIRE (projectJson.getLastModificationTime() == savedAt);
            }
        }

        WHEN("routing is switched off for the process") {
            THEN("the verb goes back to the file even though a host is there") {
                // the kill switch has to work without stopping the host
                setEnvironmentVariable (agent::routingDisabledEnvVar, "0");
                auto outcome = agent::routeCommand (argsFor ("info " + package.getFullPathName()),
                                                    "info", true, context);
                setEnvironmentVariable (agent::routingDisabledEnvVar, nullptr);

                REQUIRE_FALSE (outcome.handled);
            }
        }

        WHEN("the verb is one the host does not serve") {
            THEN("it is left to the file rather than refused") {
                // `create` has no open document to run against
                auto outcome = agent::routeCommand (argsFor ("create " + package.getFullPathName()),
                                                    "create", agent::isHostableVerb ("create"),
                                                    context);
                REQUIRE_FALSE (outcome.handled);
            }
        }

        WHEN("the host goes away without withdrawing its marker") {
            // stands in for a crash: the marker outlives the process
            const auto stolen = agent::markerFileFor (projectJson).loadFileAsString();
            host.setProject (juce::File());
            REQUIRE_FALSE (agent::markerFileFor (projectJson).existsAsFile());
            agent::markerFileFor (projectJson).replaceWithText (stolen);

            THEN("a marker naming a dead process is ignored") {
                auto dead = json::parse (stolen.toStdString());
                dead["pid"] = 999999; // no such process
                agent::markerFileFor (projectJson).replaceWithText (dead.dump());

                REQUIRE_FALSE (agent::readHostMarker (projectJson).has_value());

                auto outcome = agent::routeCommand (argsFor ("info " + package.getFullPathName()),
                                                    "info", true, context);
                REQUIRE_FALSE (outcome.handled);
            }

            AND_THEN("a marker naming a live process that does not answer is refused") {
                // our own pid is alive, but nothing is listening on this port
                auto unanswered = json::parse (stolen.toStdString());
                unanswered["port"] = 1; // reserved, nothing of ours is there
                agent::markerFileFor (projectJson).replaceWithText (unanswered.dump());

                json envelope;
                context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

                auto outcome = agent::routeCommand (argsFor ("info " + package.getFullPathName()),
                                                    "info", true, context);

                REQUIRE (outcome.handled); // refused, NOT sent to the file
                REQUIRE (outcome.exitCode == exitFailure);
                REQUIRE_FALSE (envelope.value ("ok", true));
                REQUIRE (envelope["error"]["code"] == "host_unavailable");
            }

            // these sections plant markers by hand; do not leave them for the
            // assertions below
            agent::markerFileFor (projectJson).deleteFile();
        }

        host.setProject (juce::File());
        REQUIRE_FALSE (agent::markerFileFor (projectJson).existsAsFile());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// A verb that changes the project is the case the whole design exists for: it
// must reach the open document and leave the file alone.
SCENARIO("a hosted verb changes the open document, not the project file",
         "[cli][agent][routing][mutation]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("mutated.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;

    // a project with one clip, built the ordinary way
    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    // the "app" holding it
    auto engine = AudiumFactory::createAudiumEngine();
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));

    CliContext context;
    context.quiet = true;
    context.json = true;

    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    GIVEN("the app hosting it, with the file as last saved") {
        agent::AgentHost host (engine, inlineExecutor());
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        const auto savedAt = projectJson.getLastModificationTime();
        REQUIRE_FALSE (engine->getUndoManager()->canUndo());

        WHEN("an agent sets a clip gain") {
            auto outcome = agent::routeCommand (
                argsFor ("clip-gain " + package.getFullPathName() + " --at 1 --gain 0.5"),
                "clip-gain", agent::isHostableVerb ("clip-gain"), context);

            THEN("it lands on the open document as one undoable step, and the file is untouched") {
                REQUIRE (outcome.handled);
                REQUIRE (envelope.value ("ok", false));
                REQUIRE (outcome.exitCode == exitOk);

                REQUIRE (projectJson.getLastModificationTime() == savedAt);
                REQUIRE (engine->getProjectFileStore()->wasChangedExternally());
                REQUIRE (engine->getUndoManager()->canUndo());

                json afterState;
                engine->getProjectSerializer()->writeToJson (afterState);

                REQUIRE (engine->getUndoManager()->undo());

                json undoneState;
                engine->getProjectSerializer()->writeToJson (undoneState);
                REQUIRE (undoneState != afterState);
                REQUIRE_FALSE (engine->getProjectFileStore()->wasChangedExternally());
            }
        }

        host.setProject (juce::File());
    }

    GIVEN("the app hosting it while the transport is playing") {
        // The host snapshots the document on its first trip to the message
        // thread and applies on its second; move the playhead in between, as
        // playback does.
        auto scheduler = engine->getPlayListScheduler();
        int trips = 0;
        agent::AgentHost host (engine, [&] (std::function<void()> task) {
            if (++trips == 2)
                scheduler->data.transportPositionClocks = 480.0;
            task();
        });
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        WHEN("an agent sets a clip gain") {
            auto outcome = agent::routeCommand (
                argsFor ("clip-gain " + package.getFullPathName() + " --at 1 --gain 0.5"),
                "clip-gain", agent::isHostableVerb ("clip-gain"), context);

            THEN("the edit applies, and neither it nor its undo moves the playhead") {
                REQUIRE (outcome.handled);
                REQUIRE (envelope.value ("ok", false));
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (scheduler->data.transportPositionClocks == 480.0);

                REQUIRE (engine->getUndoManager()->undo());
                REQUIRE (scheduler->data.transportPositionClocks == 480.0);
            }
        }

        host.setProject (juce::File());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// #354: "Untitled" is a document like any other to the user, so an agent must
// reach it too - although it has no project file and its package is a temp
// directory nobody outside the app can name.
SCENARIO("a document that was never saved is hosted and can be found",
         "[cli][agent][routing][untitled]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto registry = workDir.getChildFile ("registry");

    // the "app" with a new document: nothing saved, the audio goes to the temp package
    auto engine = AudiumFactory::createAudiumEngine();
    engine->getProjectSerializer()->createNewProject();
    engine->getAudioTrackContainer()->setMasterGain (0.3f);

    // what this document has analysed is what the scenario puts there: the
    // app's background analysis of an imported file would finish whenever it
    // likes, before or after the checks below
    engine->getAudioResourceContainer()->getAnalysisWorker()->setAutoAnalysisEnabled (false);

    auto fileStore = engine->getProjectFileStore();
    const auto tempPackage = fileStore->getTemporaryDirectory();
    REQUIRE (tempPackage.isDirectory());
    REQUIRE (fileStore->getCurrentProjectFile() == juce::File());

    const auto address = agent::unsavedDocumentFileIn (tempPackage);
    REQUIRE_FALSE (address.existsAsFile());

    CliContext context;
    context.quiet = true;
    context.json = true;

    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    GIVEN("no host") {
        THEN("its package is no project to anybody") {
            REQUIRE_FALSE (agent::isHeldUnsavedPackage (tempPackage));
            REQUIRE (resolveProjectFile (argsFor ("info " + tempPackage.getFullPathName())) == juce::File());
            REQUIRE (agent::readOpenDocuments ({ registry }).empty());
        }
    }

    GIVEN("the app hosting it") {
        agent::AgentHost host (engine, inlineExecutor(), registry);
        host.setProject (address);

        REQUIRE (host.isHosting());
        REQUIRE (agent::markerFileFor (address).existsAsFile());
        REQUIRE (agent::isHeldUnsavedPackage (tempPackage));

        THEN("it is listed as an open document that was never saved") {
            const auto documents = agent::readOpenDocuments ({ registry });
            REQUIRE (documents.size() == 1);
            REQUIRE (documents[0].package == tempPackage);
            REQUIRE (documents[0].name == "Untitled");
            REQUIRE_FALSE (documents[0].saved);
        }

        THEN("the open-documents verb gives the path to address it by") {
            ScopedEnvironmentVariable registryOverride (agent::hostRegistryEnvVar,
                                                        registry.getFullPathName().toRawUTF8());

            REQUIRE (runOpenDocuments (argsFor ("open-documents"), context) == exitOk);

            const auto listed = envelope["result"]["documents"];
            REQUIRE (listed.size() == 1);
            REQUIRE (juce::File (juce::String (listed[0]["project"].get<std::string>())) == tempPackage);
            REQUIRE (listed[0]["saved"] == false);
        }

        THEN("an entry that disagrees with the marker about the port is nobody's") {
            // a crashed app's entry whose pid went to a new app: that one
            // wrote its own marker, with its own port
            auto entryFile = registry.findChildFiles (juce::File::findFiles, false, "*.json")[0];
            auto entry = json::parse (entryFile.loadFileAsString().toStdString());
            entry["port"] = entry["port"].get<int>() + 1;
            REQUIRE (entryFile.replaceWithText (entry.dump()));

            REQUIRE (agent::readOpenDocuments ({ registry }).empty());
        }

       #if ! JUCE_WINDOWS
        WHEN("a verb is addressed at its temp package through a symlink") {
            auto link = workDir.getChildFile ("linked.audium");
            REQUIRE (tempPackage.createSymbolicLink (link, true));

            auto outcome = agent::routeCommand (argsFor ("info " + link.getFullPathName() + " --raw"),
                                                "info", true, context);

            THEN("the host still answers: the marker in it is what identifies the document") {
                REQUIRE (outcome.handled);
                INFO (envelope.dump());
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope["result"]["audium"]["master_gain"].get<double>() == Catch::Approx (0.3));
            }
        }
       #endif

        WHEN("a verb is addressed at its temp package") {
            auto outcome = agent::routeCommand (argsFor ("info " + tempPackage.getFullPathName() + " --raw"),
                                                "info", true, context);

            THEN("the host answers from the live graph") {
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope.value ("ok", false));
                REQUIRE (envelope["result"]["audium"]["master_gain"].get<double>() == Catch::Approx (0.3));
                REQUIRE_FALSE (address.existsAsFile());
            }
        }

        WHEN("an agent imports audio and edits the clip") {
            const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";

            auto imported = agent::routeCommand (
                argsFor ("import " + tempPackage.getFullPathName() + " " + sourceAudio),
                "import", agent::isHostableVerb ("import"), context);
            REQUIRE (imported.handled);
            INFO (envelope.dump());
            REQUIRE (imported.exitCode == exitOk);

            auto edited = agent::routeCommand (
                argsFor ("clip-gain " + tempPackage.getFullPathName() + " --at 1 --gain 0.5"),
                "clip-gain", agent::isHostableVerb ("clip-gain"), context);

            THEN("both land on the open document, the audio in its temp package, and no file is written") {
                REQUIRE (edited.handled);
                INFO (envelope.dump());
                REQUIRE (edited.exitCode == exitOk);

                REQUIRE (engine->getUndoManager()->canUndo());
                REQUIRE (AudioResourceContainer::getAudioFileDirectory (tempPackage)
                             .getNumberOfChildFiles (juce::File::findFiles) > 0);
                REQUIRE_FALSE (address.existsAsFile());
                REQUIRE (fileStore->getCurrentProjectFile() == juce::File());
            }
        }

        WHEN("the app has analysed the document's audio, which nothing has written to disk") {
            const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";

            auto imported = agent::routeCommand (
                argsFor ("import " + tempPackage.getFullPathName() + " " + sourceAudio),
                "import", agent::isHostableVerb ("import"), context);
            REQUIRE (imported.exitCode == exitOk);

            const auto audio = AudioResourceContainer::getAudioFileDirectory (tempPackage).getChildFile ("120-funk-1-sec.wav");
            REQUIRE (audio.existsAsFile());

            const auto track = static_cast<int> (engine->getAudioTrackContainer()->getAudioTracks().size()) - 1;
            const auto autoEdit = argsFor ("auto-edit " + tempPackage.getFullPathName()
                                           + " --track " + juce::String (track) + " --segments 2");

            // what auto-edit says while an analysis it needs is missing: it names the analysis
            auto namesMissingAnalysis = [&envelope] {
                const auto message = envelope.value ("error", json::object()).value ("message", std::string());
                return message.find (analysisTypeToString (AnalysisType::Beats)) != std::string::npos
                    || message.find (analysisTypeToString (AnalysisType::Segments)) != std::string::npos;
            };

            agent::routeCommand (autoEdit, "auto-edit", agent::isHostableVerb ("auto-edit"), context);
            REQUIRE (namesMissingAnalysis());

            auto cache = engine->getAudioTrackContainer()->getAnalysisProvider()->getCache();
            cache->put (audio, AnalysisType::Segments, { 0.0f, 0.25f, 0.5f, 0.75f });
            cache->put (audio, AnalysisType::Beats, { 0.0f, 0.5f }, 120.0f);
            REQUIRE_FALSE (tempPackage.getChildFile (AnalysisCache::fileName).existsAsFile());

            auto edited = agent::routeCommand (autoEdit, "auto-edit", agent::isHostableVerb ("auto-edit"), context);

            THEN("a hosted auto-edit finds those analyses") {
                // whether these made-up boundaries yield a cut in a one-second
                // file is not the point; that no analysis is missed is
                REQUIRE (edited.handled);
                INFO (envelope.dump());
                REQUIRE_FALSE (namesMissingAnalysis());
            }
        }

        WHEN("routing is switched off for the process") {
            THEN("nobody would answer, so the package is no project") {
                ScopedEnvironmentVariable routingOff (agent::routingDisabledEnvVar, "0");
                REQUIRE (resolveProjectFile (argsFor ("info " + tempPackage.getFullPathName())) == juce::File());
            }
        }

        WHEN("the user saves the document and the host moves with it") {
            auto package = workDir.getChildFile ("first save.audium");
            auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);
            REQUIRE (fileStore->save (projectJson, nullptr));
            host.setProject (projectJson);

            THEN("it is listed as saved, under its own path, and the temp package is nobody's") {
                const auto documents = agent::readOpenDocuments ({ registry });
                REQUIRE (documents.size() == 1);
                REQUIRE (documents[0].package == package);
                REQUIRE (documents[0].name == "first save");
                REQUIRE (documents[0].saved);

                REQUIRE_FALSE (agent::markerFileFor (address).existsAsFile());
                REQUIRE_FALSE (agent::isHeldUnsavedPackage (tempPackage));
            }
        }

        WHEN("its temp package is duplicated while open, marker and all") {
            auto copy = workDir.getChildFile ("temp-c0ffee.audium");
            REQUIRE (tempPackage.copyDirectoryTo (copy));
            REQUIRE (agent::markerFileFor (copy).existsAsFile());

            THEN("the copy is nobody's: the marker in it is the original's") {
                REQUIRE_FALSE (agent::readHostMarker (copy).has_value());
                REQUIRE_FALSE (agent::isHeldUnsavedPackage (copy));

                auto outcome = agent::routeCommand (argsFor ("info " + copy.getFullPathName() + " --raw"),
                                                    "info", true, context);
                REQUIRE_FALSE (outcome.handled);
            }
        }

        WHEN("the marker is lost while the document stays open") {
            REQUIRE (agent::markerFileFor (address).deleteFile());
            REQUIRE_FALSE (agent::isHeldUnsavedPackage (tempPackage));

            host.setProject (address);

            THEN("telling the host its project again publishes it anew") {
                REQUIRE (host.isHosting());
                REQUIRE (agent::isHeldUnsavedPackage (tempPackage));
                REQUIRE (agent::readOpenDocuments ({ registry }).size() == 1);
            }
        }

        WHEN("a hosted verb runs an analysis on the way") {
            const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";

            auto imported = agent::routeCommand (
                argsFor ("import " + tempPackage.getFullPathName() + " " + sourceAudio),
                "import", agent::isHostableVerb ("import"), context);
            REQUIRE (imported.exitCode == exitOk);

            const auto audio = AudioResourceContainer::getAudioFileDirectory (tempPackage).getChildFile ("120-funk-1-sec.wav");
            auto cache = engine->getAudioTrackContainer()->getAnalysisProvider()->getCache();
            REQUIRE_FALSE (cache->get (audio, AnalysisType::Beats).has_value());

            auto locked = agent::routeCommand (
                argsFor ("clip-speed " + tempPackage.getFullPathName() + " --at 1 --lock-tempo on"),
                "clip-speed", agent::isHostableVerb ("clip-speed"), context);

            THEN("the open document keeps the result for the verbs that follow") {
                INFO (envelope.dump());
                REQUIRE (locked.exitCode == exitOk);
                REQUIRE (cache->get (audio, AnalysisType::Beats).has_value());
            }
        }

        WHEN("the user saves the document, and the package is then copied or renamed while open") {
            auto package = workDir.getChildFile ("held.audium");
            auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);
            REQUIRE (fileStore->save (projectJson, nullptr));
            host.setProject (projectJson);

            THEN("a copy is a project of its own, read from its file") {
                auto copy = workDir.getChildFile ("held copy.audium");
                REQUIRE (package.copyDirectoryTo (copy));
                REQUIRE (agent::markerFileFor (copy).existsAsFile());

                REQUIRE_FALSE (agent::readHostMarker (copy).has_value());
                auto outcome = agent::routeCommand (argsFor ("info " + copy.getFullPathName() + " --raw"),
                                                    "info", true, context);
                REQUIRE_FALSE (outcome.handled);
            }

            THEN("under a new name it is refused: the app holds it under a path that is gone") {
                auto renamed = workDir.getChildFile ("renamed.audium");
                REQUIRE (package.moveFileTo (renamed));

                auto outcome = agent::routeCommand (argsFor ("info " + renamed.getFullPathName() + " --raw"),
                                                    "info", true, context);
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode != exitOk);
                REQUIRE (envelope["error"]["code"] == "host_unavailable");

                REQUIRE (renamed.moveFileTo (package));
            }
        }

        host.setProject (juce::File());
        REQUIRE_FALSE (agent::markerFileFor (address).existsAsFile());
        REQUIRE (agent::readOpenDocuments ({ registry }).empty());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

SCENARIO("the hosted verbs of one agent task become one undo step",
         "[cli][agent][routing][undo]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("task.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;
    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    auto engine = AudiumFactory::createAudiumEngine();
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));
    auto undoManager = engine->getUndoManager();

    CliContext context;
    context.quiet = true;
    context.json = true;
    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    auto runHosted = [&] (const juce::String& verb, const juce::String& options) {
        auto outcome = agent::routeCommand (argsFor (verb + " " + package.getFullPathName() + " " + options),
                                            verb, agent::isHostableVerb (verb), context);
        return outcome.handled && outcome.exitCode == exitOk && envelope.value ("ok", false);
    };

    auto numClips = [&] {
        int count = 0;
        for (auto& track : engine->getAudioTrackContainer()->getAudioTracks())
            count += track->getPlayListContainer()->getNumItems();
        return count;
    };

    json original;
    engine->getProjectSerializer()->writeToJson (original);
    REQUIRE (numClips() == 1);

    GIVEN("the app hosting it and an MCP session working on a named task") {
        agent::AgentHost host (engine, inlineExecutor());
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        // what the MCP server sets for every CLI it spawns
        const ScopedEnvironmentVariable session ("AUDIONAUT_AGENT_SESSION", "session-1");
        const ScopedEnvironmentVariable task ("AUDIONAUT_AGENT_TASK", "trim the intro");

        WHEN("it splits a clip and then changes a gain") {
            REQUIRE (runHosted ("split", "--at 0.5 --unit seconds"));
            REQUIRE (runHosted ("clip-gain", "--at 0.25 --unit seconds --gain 0.5"));

            THEN("the document shows both, as one step named after the task") {
                REQUIRE (undoManager->getUndoDescriptions().size() == 1);
                REQUIRE (undoManager->getUndoDescription() == "Agent: trim the intro");
                REQUIRE (numClips() == 2);

                AND_THEN("one undo takes the whole task back") {
                    REQUIRE (undoManager->undo());
                    json undone;
                    engine->getProjectSerializer()->writeToJson (undone);
                    REQUIRE (ProjectFileStore::documentOf (undone) == ProjectFileStore::documentOf (original));
                }
            }

            AND_WHEN("a bare CLI call with no session follows") {
                setEnvironmentVariable ("AUDIONAUT_AGENT_SESSION", nullptr);
                setEnvironmentVariable ("AUDIONAUT_AGENT_TASK", nullptr);
                REQUIRE (runHosted ("clip-gain", "--at 0.75 --unit seconds --gain 0.5"));

                THEN("it is a step of its own") {
                    REQUIRE (undoManager->getUndoDescriptions().size() == 2);
                    REQUIRE (undoManager->getUndoDescription() == "Agent edits");
                }
            }
        }

        host.setProject (juce::File());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// The tempo is not part of the track container, which is what most edits
// change: it has to travel in the applied state like the rest. And while Link
// is on, an applied state leaves the tempo to the Link session - a set-tempo
// that went through would report a tempo the document never got.
SCENARIO("a hosted set-tempo changes the open document's tempo, unless Link has it",
         "[cli][agent][routing][set-tempo]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("tempo.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;
    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);

    auto engine = AudiumFactory::createAudiumEngine();
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));
    auto undoManager = engine->getUndoManager();
    auto tempoProvider = engine->getAudioTrackContainer()->getTempoProvider();
    REQUIRE (tempoProvider->getTempo() == Catch::Approx (120.0));
    const auto savedAt = projectJson.getLastModificationTime();

    CliContext context;
    context.quiet = true;
    context.json = true;
    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    const auto setTempo = argsFor ("set-tempo " + package.getFullPathName() + " --bpm 90");

    GIVEN("the app hosting it") {
        agent::AgentHost host (engine, inlineExecutor());
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        WHEN("an agent sets the tempo") {
            auto outcome = agent::routeCommand (setTempo, "set-tempo", agent::isHostableVerb ("set-tempo"), context);

            THEN("the document has it as one undo step, and the file is untouched") {
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope["result"]["tempoBpm"].get<double>() == Catch::Approx (90.0));
                REQUIRE (envelope["result"]["previousTempoBpm"].get<double>() == Catch::Approx (120.0));
                REQUIRE (tempoProvider->getTempo() == Catch::Approx (90.0));
                REQUIRE (undoManager->getUndoDescriptions().size() == 1);
                REQUIRE (projectJson.getLastModificationTime() == savedAt);

                AND_THEN("undo brings the old tempo back") {
                    REQUIRE (undoManager->undo());
                    REQUIRE (tempoProvider->getTempo() == Catch::Approx (120.0));
                }
            }
        }

        WHEN("Link is on and an agent sets the tempo") {
            auto* link = engine->getLinkAudioDevice()->getLinkEngine();
            link->enableLink (true);
            REQUIRE (link->isEnabled());

            auto outcome = agent::routeCommand (setTempo, "set-tempo", agent::isHostableVerb ("set-tempo"), context);
            link->enableLink (false);

            THEN("it is refused, and the tempo stays") {
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitFailure);
                REQUIRE (envelope["error"]["code"] == "link_enabled");
                REQUIRE (tempoProvider->getTempo() == Catch::Approx (120.0));
                REQUIRE_FALSE (undoManager->canUndo());
            }
        }

        host.setProject (juce::File());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// The transport is no part of the document: a hosted `transport` moves the
// live one, the way a click in the timeline ruler does, and leaves no undo step.
SCENARIO("a hosted transport moves the open document's transport, without an undo step",
         "[cli][agent][routing][transport]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("transport.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;
    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);

    auto engine = AudiumFactory::createAudiumEngine();
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));
    auto undoManager = engine->getUndoManager();
    auto scheduler = engine->getPlayListScheduler();
    REQUIRE (scheduler->getAbsoluteStartPosition (audium::seconds) == Catch::Approx (0.0));
    const auto savedAt = projectJson.getLastModificationTime();

    CliContext context;
    context.quiet = true;
    context.json = true;
    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    GIVEN("the app hosting it") {
        agent::AgentHost host (engine, inlineExecutor());
        auto mutations = 0;
        host.onProjectMutated = [&mutations] { ++mutations; };
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        WHEN("an agent sets the transport to one minute") {
            auto outcome = agent::routeCommand (argsFor ("transport " + package.getFullPathName() + " --to 60 --unit seconds"),
                                                "transport", agent::isHostableVerb ("transport"), context);

            THEN("the live transport is there, and the document and the file are untouched") {
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope["result"]["positionSeconds"].get<double>() == Catch::Approx (60.0));
                REQUIRE (envelope["result"]["playing"] == false);
                REQUIRE (scheduler->getAbsoluteStartPosition (audium::seconds) == Catch::Approx (60.0));
                REQUIRE (scheduler->getAbsolutePosition (audium::seconds) == Catch::Approx (60.0));
                REQUIRE_FALSE (undoManager->canUndo());
                REQUIRE (mutations == 0);
                REQUIRE (projectJson.getLastModificationTime() == savedAt);

                AND_THEN("asking for it reports the same") {
                    envelope = {};
                    outcome = agent::routeCommand (argsFor ("transport " + package.getFullPathName()),
                                                   "transport", agent::isHostableVerb ("transport"), context);
                    REQUIRE (outcome.exitCode == exitOk);
                    REQUIRE (envelope["result"]["positionSeconds"].get<double>() == Catch::Approx (60.0));
                }
            }
        }

        auto run = [&] (const juce::String& options) {
            envelope = {};
            return agent::routeCommand (argsFor ("transport " + package.getFullPathName() + " " + options),
                                        "transport", agent::isHostableVerb ("transport"), context);
        };

        WHEN("an agent sets the loop and switches it on") {
            THEN("the live transport loops there, and the document and the file are untouched") {
                REQUIRE (run ("--loop on --loop-start 3 --loop-end 7 --unit seconds").exitCode == exitOk);
                REQUIRE (envelope["result"]["loopActive"] == true);
                REQUIRE (envelope["result"]["loopStartSeconds"].get<double>() == Catch::Approx (3.0));
                REQUIRE (envelope["result"]["loopEndSeconds"].get<double>() == Catch::Approx (7.0));

                auto loop = scheduler->getTransportLoop();
                REQUIRE (loop->isLoopActive());
                REQUIRE (loop->getLoopPositionRange (audium::seconds).getStart() == Catch::Approx (3.0));
                REQUIRE (loop->getLoopPositionRange (audium::seconds).getEnd() == Catch::Approx (7.0));
                REQUIRE_FALSE (undoManager->canUndo());
                REQUIRE (mutations == 0);
                REQUIRE (projectJson.getLastModificationTime() == savedAt);

                AND_THEN("switching it off leaves the range") {
                    REQUIRE (run ("--loop off").exitCode == exitOk);
                    REQUIRE_FALSE (loop->isLoopActive());
                    REQUIRE (envelope["result"]["loopEndSeconds"].get<double>() == Catch::Approx (7.0));
                    REQUIRE_FALSE (undoManager->canUndo());
                }
            }
        }

        // No audio device runs here, and it is the audio thread that takes a
        // start up: the result says what was asked for.
        WHEN("an agent starts and stops the transport") {
            THEN("both are taken, and neither is an edit") {
                REQUIRE (run ("--play").exitCode == exitOk);
                REQUIRE (envelope["result"]["playing"] == true);
                REQUIRE (envelope["result"]["recording"] == false);

                AND_THEN("asking at once reports the start that was asked for") {
                    REQUIRE (run ("").exitCode == exitOk);
                    REQUIRE (envelope["result"]["playing"] == true);
                }

                REQUIRE (run ("--stop").exitCode == exitOk);
                REQUIRE (envelope["result"]["playing"] == false);

                // a start right behind a stop is a start, whatever Link's session still says
                REQUIRE (run ("--play").exitCode == exitOk);
                REQUIRE (envelope["result"]["playing"] == true);
                REQUIRE (run ("--stop").exitCode == exitOk);

                REQUIRE_FALSE (undoManager->canUndo());
                REQUIRE (mutations == 0);
            }
        }

        WHEN("the transport is armed with no channel record-enabled, and an agent plays") {
            scheduler->setRecordingArmed (true);
            auto outcome = run ("--play");

            THEN("it plays, and no take that is none lands in the undo list") {
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope["result"]["playing"] == true);
                REQUIRE (envelope["result"]["recording"] == false);
                REQUIRE_FALSE (undoManager->canUndo());
            }

            run ("--stop");
        }

        WHEN("an agent records on a transport that already runs") {
            engine->getAudioTrackContainer()->getAudioTrack (0)->setRecordEnabled (0, true);
            REQUIRE (run ("--play").exitCode == exitOk);
            REQUIRE_FALSE (undoManager->canUndo());

            auto outcome = run ("--record");

            THEN("the take it punches in is one undo step") {
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope["result"]["recording"] == true);
                REQUIRE (undoManager->getUndoDescriptions() == juce::StringArray { "Record" });
            }

            run ("--stop");
        }

        WHEN("an agent asks to record with no channel record-enabled") {
            auto outcome = run ("--to 60 --unit seconds --record");

            THEN("it is refused, and the transport is neither armed nor moved") {
                REQUIRE (outcome.exitCode == exitFailure);
                REQUIRE (envelope["error"]["code"] == "nothing_record_enabled");
                REQUIRE_FALSE (scheduler->isRecordingArmed());
                REQUIRE (scheduler->getAbsoluteStartPosition (audium::seconds) == Catch::Approx (0.0));
            }
        }

        WHEN("an agent records with a channel record-enabled") {
            engine->getAudioTrackContainer()->getAudioTrack (0)->setRecordEnabled (0, true);
            auto outcome = run ("--record");

            THEN("the transport is armed and the take runs") {
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope["result"]["playing"] == true);
                REQUIRE (envelope["result"]["recording"] == true);
                REQUIRE (envelope["result"]["recordArmed"] == true);
                REQUIRE (scheduler->isRecording());
                REQUIRE (undoManager->getUndoDescriptions() == juce::StringArray { "Record" });

                AND_THEN("the verb still gets through to report and to stop it") {
                    REQUIRE (run ("").exitCode == exitOk);
                    REQUIRE (envelope["result"]["recording"] == true);

                    REQUIRE (run ("--stop").exitCode == exitOk);
                    REQUIRE (envelope["result"]["recording"] == false);
                    REQUIRE (envelope["result"]["recordArmed"] == false);
                    REQUIRE_FALSE (scheduler->isRecording());
                }
            }
        }

        host.setProject (juce::File());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// A hosted edit works on a copy of the document that lists the plugins without
// loading them. Two verbs need the plugins themselves: one that sets a plugin's
// parameter (the parameters are the plugin's), and an export (without them the
// file would be the project minus its plugins).
SCENARIO("a hosted verb reaches the plugins of the open document",
         "[cli][agent][routing][hosting]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("plugins.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;
    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    // the machine's plugins: one test format with one gain plugin
    TestPluginInstance::Options plugin;
    plugin.format = "TestA";
    plugin.uid = 0x1111;
    auto pluginHost = std::make_shared<PluginHost> (workDir.getChildFile ("data"), false);
    pluginHost->getFormats().addFormat (std::make_unique<TestPluginFormat> ("TestA", std::vector { plugin }));
    pluginHost->getList().addType (TestPluginInstance::describe (plugin));

    auto engine = AudiumFactory::createAudiumEngine (nullptr, pluginHost);
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));

    // the plugin on the track that holds the clip
    std::shared_ptr<AudioTrack> track;
    for (auto& candidate : engine->getAudioTrackContainer()->getAudioTracks())
        if (candidate->getPlayListContainer()->getNumItems() > 0)
            track = candidate;
    REQUIRE (track != nullptr);
    auto slot = track->getTrackInserts().add ("testa:00001111");
    REQUIRE (slot != nullptr);
    auto* live = dynamic_cast<HostedEffect*> (&slot->getEffect());
    REQUIRE (live != nullptr);
    REQUIRE (live->isLoaded());
    const auto trackOption = "--track " + juce::String (track->getId());
    const auto instancesWhileOpen = TestPluginInstance::instances().load();

    CliContext context;
    context.quiet = true;
    context.json = true;
    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    // As in the app: the host runs the verb on the message thread - where a plugin is created - while
    // the client waits on a thread of its own, so this thread serves the message loop meanwhile.
    auto runHosted = [&] (const juce::String& verb, const juce::String& options) {
        std::atomic<bool> done { false };
        auto ok = false;
        std::thread client ([&] {
            auto outcome = agent::routeCommand (argsFor (verb + " " + package.getFullPathName() + " " + options),
                                                verb, agent::isHostableVerb (verb), context);
            ok = outcome.handled && outcome.exitCode == exitOk && envelope.value ("ok", false);
            done = true;
        });
        while (! done)
            MessageManager::getInstance()->runDispatchLoopUntil (10);
        client.join();
        return ok;
    };

    GIVEN("the app hosting the document") {
        agent::AgentHost host (engine);   // the app's own executor: onto the message thread
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        WHEN("an agent sets a parameter of the plugin") {
            const auto set = runHosted ("set-insert", trackOption + " --index 0 --param gain --value 0.25");

            THEN("the plugin of the open document has the value, and the copy's plugin is gone again") {
                INFO (envelope.dump());
                REQUIRE (set);
                REQUIRE (live->getParameter (live->getParameterIndex ("gain")) == Catch::Approx (0.25f));
                REQUIRE (engine->getUndoManager()->canUndo());
                REQUIRE (TestPluginInstance::instances().load() == instancesWhileOpen);
            }
        }

        WHEN("the plugin mutes the track and an agent exports the project") {
            live->setParameter (live->getParameterIndex ("mute"), 1.0f);
            const auto output = workDir.getChildFile ("muted.wav");
            const auto exported = runHosted ("export", "-o " + output.getFullPathName());

            THEN("the file is what the document sounds like: the plugin ran") {
                INFO (envelope.dump());
                REQUIRE (exported);

                juce::AudioFormatManager formatManager;
                formatManager.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (output));
                REQUIRE (reader != nullptr);
                juce::AudioBuffer<float> buffer (static_cast<int> (reader->numChannels), static_cast<int> (reader->lengthInSamples));
                reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
                REQUIRE (buffer.getNumSamples() > 0);
                REQUIRE (buffer.getMagnitude (0, buffer.getNumSamples()) == Catch::Approx (0.0).margin (1.0e-4));
                REQUIRE (TestPluginInstance::instances().load() == instancesWhileOpen);
            }
        }

        host.setProject (juce::File());
    }

    slot = nullptr;
    track = nullptr;
    engine = nullptr;
    pluginHost = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// The app's export and stem separation render on a worker thread behind a
// modal progress window whose loop still serves agents. A verb applied then
// would rebuild the graph the render is walking, so it waits its turn.
SCENARIO("a hosted verb waits for the app's render to finish",
         "[cli][agent][routing][render]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("rendering.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;

    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    auto engine = AudiumFactory::createAudiumEngine();
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));
    auto scheduler = engine->getPlayListScheduler();

    CliContext context;
    context.quiet = true;
    context.json = true;

    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    const auto clipGain = argsFor ("clip-gain " + package.getFullPathName() + " --at 1 --gain 0.5");
    const auto savedAt = projectJson.getLastModificationTime();

    GIVEN("the app hosting it while an export renders") {
        agent::AgentHost host (engine, inlineExecutor());
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        // what the app holds from before the export's worker starts until it
        // has finished
        auto render = std::make_unique<PlayListScheduler::ScopedOfflineRender> (*scheduler);

        WHEN("an agent sets a clip gain") {
            auto outcome = agent::routeCommand (clipGain, "clip-gain", agent::isHostableVerb ("clip-gain"), context);

            THEN("it is refused, and neither the document nor the file changed") {
                REQUIRE (outcome.handled); // refused, NOT sent to the file
                REQUIRE (outcome.exitCode == exitFailure);
                REQUIRE_FALSE (envelope.value ("ok", true));
                REQUIRE (envelope["error"]["code"] == "render_in_progress");
                REQUIRE_FALSE (engine->getUndoManager()->canUndo());
                REQUIRE (projectJson.getLastModificationTime() == savedAt);

                AND_THEN("the same verb goes through once the render is over") {
                    render.reset();
                    envelope = json();

                    auto retry = agent::routeCommand (clipGain, "clip-gain", agent::isHostableVerb ("clip-gain"), context);
                    REQUIRE (retry.handled);
                    REQUIRE (retry.exitCode == exitOk);
                    REQUIRE (envelope.value ("ok", false));
                    REQUIRE (engine->getUndoManager()->canUndo());
                    REQUIRE (projectJson.getLastModificationTime() == savedAt);
                }
            }
        }

        render.reset();
        host.setProject (juce::File());
    }

    GIVEN("the app hosting it, with an export started while the verb was in flight") {
        // The host looks on its first trip to the message thread and applies
        // on its second; the thread is free in between, so the user can start
        // an export there.
        std::unique_ptr<PlayListScheduler::ScopedOfflineRender> render;
        int trips = 0;
        agent::AgentHost host (engine, [&] (std::function<void()> task) {
            if (++trips == 2)
                render = std::make_unique<PlayListScheduler::ScopedOfflineRender> (*scheduler);
            task();
        });
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        WHEN("an agent sets a clip gain") {
            auto outcome = agent::routeCommand (clipGain, "clip-gain", agent::isHostableVerb ("clip-gain"), context);

            THEN("the second look refuses it, and nothing was applied") {
                REQUIRE (trips == 2);
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitFailure);
                REQUIRE (envelope["error"]["code"] == "render_in_progress");
                REQUIRE_FALSE (engine->getUndoManager()->canUndo());
            }
        }

        render.reset();
        host.setProject (juce::File());
    }

    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// A separation runs for minutes. An agent waiting on it must hear progress as
// it happens, not one batch at the end - and an older client that cannot read
// streamed messages must still get the log it always got.
SCENARIO("a hosted verb streams its progress to the client",
         "[cli][agent][routing][progress]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("progress.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;

    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName() + " --channels 1"), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/sine-0dB.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    auto engine = AudiumFactory::createAudiumEngine();
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));

    agent::AgentHost host (engine, inlineExecutor());
    host.setProject (projectJson);
    REQUIRE (host.isHosting());

    const auto separate = "separate " + package.getFullPathName() + " --track 1 --backend fake --threads 1";

    GIVEN("a client that streams") {
        CliContext context;
        context.json = true;

        json envelope;
        std::vector<double> fractions;
        juce::StringArray logLines;
        context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };
        context.progressSink = [&fractions] (double fraction, const juce::String&) { fractions.push_back (fraction); };
        context.logSink      = [&logLines] (const juce::String& line) { logLines.add (line); };

        WHEN("an agent separates a clip") {
            auto outcome = agent::routeCommand (argsFor (separate), "separate",
                                                agent::isHostableVerb ("separate"), context);

            THEN("each step arrives as progress, in order, before the result") {
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitOk);
                REQUIRE (envelope.value ("ok", false));

                REQUIRE (fractions.size() > 2);
                REQUIRE (fractions.front() == Catch::Approx (0.0));
                REQUIRE (fractions.back() == Catch::Approx (1.0));
                REQUIRE (std::is_sorted (fractions.begin(), fractions.end()));

                // ...and none of it is folded into the log as text
                for (auto& line : logLines)
                    REQUIRE_FALSE (line.endsWith ("%"));
                REQUIRE (logLines.contains ("stems added"));
            }
        }
    }

    GIVEN("a client that predates streaming") {
        // Speak the protocol by hand, as an old binary would: no "stream".
        struct OldClient final : juce::InterprocessConnection
        {
            OldClient() : juce::InterprocessConnection (false) {}
            ~OldClient() override { disconnect(); }
            void connectionMade() override {}
            void connectionLost() override { done.signal(); }
            void messageReceived (const juce::MemoryBlock& block) override
            {
                json message;
                if (! agent::decode (block, message))
                    return;
                kinds.add (message.value ("kind", std::string()));
                if (kinds.getReference (kinds.size() - 1) == "result") {
                    result = message;
                    done.signal();
                }
            }
            juce::StringArray kinds;
            json result;
            juce::WaitableEvent done;
        };

        OldClient client;
        REQUIRE (client.connectToSocket ("127.0.0.1", host.boundPort(), 2000));

        juce::StringArray argv;
        for (auto& argument : argsFor (separate).arguments)
            argv.add (argument.text);

        auto command = agent::makeCommand (projectJson, juce::File::getCurrentWorkingDirectory(), argv);
        command.erase ("stream");
        REQUIRE (client.sendMessage (agent::toBlock (command)));
        REQUIRE (client.done.wait (30000));

        THEN("only hello and result come back, with progress as log lines") {
            REQUIRE (client.kinds == juce::StringArray ({ "hello", "result" }));
            REQUIRE (client.result.value ("exitCode", exitFailure) == exitOk);

            juce::StringArray log;
            for (auto& line : client.result.value ("log", json::array()))
                log.add (juce::String (line.get<std::string>()));

            REQUIRE (log.contains ("Rendering clip 0%"));
            REQUIRE (log.contains ("stems added"));
        }
    }

    host.setProject (juce::File());
    engine = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

SCENARIO("a hosted verb that waits for a plugin does not run over what the user started meanwhile",
         "[cli][agent][routing][hosting]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("plugins.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;
    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName()), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/120-funk-1-sec.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    // the setup verbs took their message loop with them: the plugin arrives through one
    MessageManager::getInstance();

    // the machine's plugins: one test format with one gain plugin
    TestPluginInstance::Options plugin;
    plugin.format = "TestA";
    plugin.uid = 0x1111;
    auto pluginHost = std::make_shared<PluginHost> (workDir.getChildFile ("data"), false);
    auto owned = std::make_unique<TestPluginFormat> ("TestA", std::vector { plugin });
    owned->asyncOnly = true;   // as a plugin that runs in a process of its own: it arrives through the message queue
    auto* format = owned.get();
    pluginHost->getFormats().addFormat (std::move (owned));
    pluginHost->getList().addType (TestPluginInstance::describe (plugin));

    auto engine = AudiumFactory::createAudiumEngine (nullptr, pluginHost);
    REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));

    // the plugin on the track that holds the clip
    std::shared_ptr<AudioTrack> track;
    for (auto& candidate : engine->getAudioTrackContainer()->getAudioTracks())
        if (candidate->getPlayListContainer()->getNumItems() > 0)
            track = candidate;
    REQUIRE (track != nullptr);
    auto slot = track->getTrackInserts().add ("testa:00001111");
    REQUIRE (slot != nullptr);
    auto* live = dynamic_cast<HostedEffect*> (&slot->getEffect());
    REQUIRE (live != nullptr);
    REQUIRE (pluginHost->waitForPendingLoads (5000));
    REQUIRE (live->isLoaded());
    const auto trackOption = "--track " + juce::String (track->getId());
    const auto instancesWhileOpen = TestPluginInstance::instances().load();

    CliContext context;
    context.quiet = true;
    context.json = true;
    json envelope;
    context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

    // As in the app: the host runs the verb on the message thread - where a plugin is created - while
    // the client waits on a thread of its own, so this thread serves the message loop meanwhile.
    auto runHosted = [&] (const juce::String& verb, const juce::String& options) {
        std::atomic<bool> done { false };
        auto ok = false;
        std::thread client ([&] {
            auto outcome = agent::routeCommand (argsFor (verb + " " + package.getFullPathName() + " " + options),
                                                verb, agent::isHostableVerb (verb), context);
            ok = outcome.handled && outcome.exitCode == exitOk && envelope.value ("ok", false);
            done = true;
        });
        while (! done)
            MessageManager::getInstance()->runDispatchLoopUntil (10);
        client.join();
        return ok;
    };

    GIVEN("the app hosting the document") {
        agent::AgentHost host (engine);   // the app's own executor: onto the message thread
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        WHEN("an export starts in the app while a set-insert waits for its plugin") {
            // the verb's copy of the document gets the plugin when its parameter is set, and the
            // message thread serves while it is on its way: that is when the user starts the export
            std::unique_ptr<PlayListScheduler::ScopedOfflineRender> render;
            format->onCreate = [&] { render = std::make_unique<PlayListScheduler::ScopedOfflineRender> (*engine->getPlayListScheduler()); };
            const auto before = live->getParameter (live->getParameterIndex ("gain"));
            const auto set = runHosted ("set-insert", trackOption + " --index 0 --param gain --value 0.25");
            format->onCreate = nullptr;

            THEN("the verb is refused when it comes to apply, and the document is as it was") {
                INFO (envelope.dump());
                REQUIRE (render != nullptr);
                REQUIRE_FALSE (set);
                REQUIRE (envelope["error"]["code"] == "render_in_progress");
                REQUIRE (live->getParameter (live->getParameterIndex ("gain")) == Catch::Approx (before));
                REQUIRE_FALSE (engine->getUndoManager()->canUndo());

                AND_THEN("it goes through once the export is over") {
                    render.reset();
                    REQUIRE (runHosted ("set-insert", trackOption + " --index 0 --param gain --value 0.25"));
                    REQUIRE (live->getParameter (live->getParameterIndex ("gain")) == Catch::Approx (0.25f));
                }
            }
            render.reset();
        }

        WHEN("a plugin of the open document is still on its way and an agent edits something else") {
            format->withhold = true;
            auto second = track->getTrackInserts().add ("testa:00001111");
            REQUIRE (second != nullptr);
            REQUIRE (pluginHost->getNumPendingLoads() == 1);

            const auto started = juce::Time::getMillisecondCounter();
            const auto edited = runHosted ("clip-gain", "--at 1 --gain 0.5");
            const auto took = juce::Time::getMillisecondCounter() - started;

            THEN("the verb does not wait for the app's plugin") {
                INFO (envelope.dump());
                REQUIRE (edited);
                REQUIRE (took < 10000);
                REQUIRE (pluginHost->getNumPendingLoads() == 1);
            }
            second = nullptr;
        }

        host.setProject (juce::File());
    }

    slot = nullptr;
    track = nullptr;
    engine = nullptr;
    pluginHost = nullptr;
    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}

// An agent that aborts its tool call ends its client. The host has to notice:
// a separation runs for minutes, would land on the document all the same and
// keeps every other command out meanwhile.
SCENARIO("a hosted verb stops when its client goes away",
         "[cli][agent][routing][cancel]")
{
    MessageManager::getInstance();
    MessageManagerLock mmLock (Thread::getCurrentThread());

    auto workDir = makeRoutingWorkDirectory();
    auto package = workDir.getChildFile ("cancel.audium");
    auto projectJson = package.getChildFile (ProjectFileStore::projectFileName);

    CliContext setup;
    setup.quiet = true;

    REQUIRE (runCreate (argsFor ("create " + package.getFullPathName() + " --channels 1"), setup) == exitOk);
    const auto sourceAudio = juce::String (CURRENT_SOURCE_DIR) + "/TestFiles/sine-0dB.wav";
    REQUIRE (runImport (argsFor ("import " + package.getFullPathName() + " " + sourceAudio), setup) == exitOk);

    const auto separate = "separate " + package.getFullPathName() + " --track 1 --backend fake --threads 1";

    GIVEN("a verb whose caller has given up") {
        CliContext context;
        context.quiet = true;
        context.json = true;

        json envelope;
        context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };
        context.cancelCheck = [] { return true; };

        // by content: a file's time of change is too coarse to tell a write
        // within the same second
        const auto savedProject = projectJson.loadFileAsString();

        WHEN("it separates a clip") {
            const auto exitCode = runSeparate (argsFor (separate), context);

            THEN("it ends as cancelled and the project is not written") {
                REQUIRE (exitCode == exitFailure);
                REQUIRE (envelope["error"]["code"] == "cancelled");
                REQUIRE (projectJson.loadFileAsString() == savedProject);
            }
        }

        WHEN("it exports the project") {
            const auto output = workDir.getChildFile ("cancelled.wav");
            const auto exitCode = runExport (argsFor ("export " + package.getFullPathName()
                                                      + " -o " + output.getFullPathName()), context);

            THEN("it ends as cancelled and leaves no file") {
                REQUIRE (exitCode == exitFailure);
                REQUIRE (envelope["error"]["code"] == "cancelled");
                REQUIRE_FALSE (output.existsAsFile());
            }
        }

        WHEN("it analyzes the project") {
            const auto exitCode = runAnalyze (argsFor ("analyze " + package.getFullPathName()), context);

            THEN("it ends as cancelled") {
                REQUIRE (exitCode == exitFailure);
                REQUIRE (envelope["error"]["code"] == "cancelled");
            }
        }
    }

    GIVEN("a verb that fails of itself, and a caller who gives up only then") {
        CliContext context;
        context.quiet = true;
        context.json = true;

        json envelope;
        context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

        // nobody has given up while the verb looks; whoever asks afterwards
        // would hear otherwise
        auto asked = 0;
        context.cancelCheck = [&asked] { ++asked; return false; };

        WHEN("an export cannot open its output") {
            const auto output = workDir.getChildFile ("no-such-directory").getChildFile ("out.wav");
            const auto exitCode = runExport (argsFor ("export " + package.getFullPathName()
                                                      + " -o " + output.getFullPathName()), context);
            const auto askedByTheVerb = asked;
            context.cancelCheck = [] { return true; };

            THEN("the real error is reported, not a cancel") {
                INFO (envelope.dump());
                REQUIRE (exitCode != exitOk);
                REQUIRE (envelope["error"]["code"] != "cancelled");
                REQUIRE_FALSE (context.wasCancelled());
                REQUIRE (asked == askedByTheVerb);
            }
        }
    }

    GIVEN("the app hosting the project, and a client that leaves as its verb starts") {
        auto engine = AudiumFactory::createAudiumEngine();
        REQUIRE (engine->getProjectFileStore()->open (projectJson, nullptr));
        const auto tracksBefore = engine->getAudioTrackContainer()->getNumItems();

        struct LeavingClient final : juce::InterprocessConnection
        {
            LeavingClient() : juce::InterprocessConnection (false) {}
            ~LeavingClient() override { disconnect(); }
            void connectionMade() override {}
            void connectionLost() override {}
            void messageReceived (const juce::MemoryBlock&) override {}
        };

        LeavingClient client;

        // The host's second trip to the message thread runs the verb: the
        // client is gone by then, so the verb finds out at its first report.
        int trips = 0;
        juce::WaitableEvent verbDone;
        agent::AgentHost host (engine, [&] (std::function<void()> task) {
            if (++trips == 2) {
                client.disconnect();

                // The close has to reach the host's socket, which nothing
                // here can watch. Should it be late for the verb's reports,
                // the host still looks once more before it applies anything.
                juce::Thread::sleep (250);
            }

            task();

            if (trips == 2)
                verbDone.signal();
        });

        auto mutated = false;
        host.onProjectMutated = [&mutated] { mutated = true; };
        host.setProject (projectJson);
        REQUIRE (host.isHosting());

        REQUIRE (client.connectToSocket ("127.0.0.1", host.boundPort(), 2000));

        auto runAndLeave = [&] (const juce::String& commandLine) {
            juce::StringArray argv;
            for (auto& argument : argsFor (commandLine).arguments)
                argv.add (argument.text);

            REQUIRE (client.sendMessage (agent::toBlock (
                agent::makeCommand (projectJson, juce::File::getCurrentWorkingDirectory(), argv))));
            REQUIRE (verbDone.wait (30000));
        };

        WHEN("an agent sets a clip gain, a verb with no point to stop at") {
            runAndLeave ("clip-gain " + package.getFullPathName() + " --at 1 --gain 0.5");

            THEN("it runs to its end and still nothing lands on the document") {
                REQUIRE_FALSE (engine->getUndoManager()->canUndo());
                REQUIRE_FALSE (mutated);
            }
        }

        WHEN("an agent separates a clip") {
            runAndLeave (separate);

            THEN("nothing lands on the document") {
                REQUIRE (engine->getAudioTrackContainer()->getNumItems() == tracksBefore);
                REQUIRE_FALSE (engine->getUndoManager()->canUndo());
                REQUIRE_FALSE (mutated);
            }

            THEN("the host takes the next command") {
                CliContext context;
                context.quiet = true;
                context.json = true;

                json envelope;
                context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

                // the host is free a moment after the verb returned: it
                // still answers the client that left
                agent::RouteOutcome outcome;
                for (auto attempt = 0; attempt < 50; ++attempt) {
                    outcome = agent::routeCommand (argsFor ("info " + package.getFullPathName()),
                                                   "info", true, context);
                    if (outcome.exitCode == exitOk)
                        break;
                    juce::Thread::sleep (100);
                }

                INFO (envelope.dump());
                REQUIRE (outcome.handled);
                REQUIRE (outcome.exitCode == exitOk);
            }
        }

        host.setProject (juce::File());
        engine = nullptr;
    }

    workDir.deleteRecursively();
    DeletedAtShutdown::deleteAll();
    MessageManager::deleteInstance();
}
