//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Cli/AgentHost.h"
#include "Cli/AgentClient.h"
#include "Cli/AgentProtocol.h"
#include "Cli/CliContext.h"
#include "Cli/CliDispatch.h"
#include "Cli/CommandSession.h"
#include "Cli/Commands/Commands.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Link/LinkAudioDevice.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/PlayList/PlayListScheduler.h"

#if JUCE_WINDOWS
 #include <windows.h>
#else
 #include <csignal>
 #include <unistd.h>
#endif

namespace audium {
namespace cli {
namespace agent {

namespace {

/** The transport verb works the live transport and nothing of the document:
    it needs no copy of it, and it is what stops a take. */
bool worksTheTransportOnly (const juce::String& verb)
{
    return verb == "transport";
}

int hostProcessId()
{
#if JUCE_WINDOWS
    return (int) GetCurrentProcessId();
#else
    return (int) getpid();
#endif
}

} // namespace

// ============================================================================

/**
 * One client. Greets on connect so the client can check it reached the right
 * app and project, then runs whatever verb arrives and replies.
 */
class AgentHost::Connection final : public juce::InterprocessConnection
{
public:
    Connection (AgentHost& host_) :
        // The work must land on the message thread, but taking callbacks there
        // would deadlock the executor we use to get there; take them on the
        // connection thread and marshal explicitly.
        juce::InterprocessConnection (false),
        host (host_)
    {
    }

    // JUCE requires this before the base destructor, or a pending callback
    // could land on a half-destroyed connection.
    ~Connection() override { disconnect(); }

    void connectionMade() override
    {
        sendMessage (toBlock (makeHello (host.projectFile, hostProcessId())));
    }

    void connectionLost() override {}

    void messageReceived (const juce::MemoryBlock& block) override
    {
        json request;
        if (! decode (block, request))
            return;

        if (stringField (request, "kind") != "command")
            return;

        if (integerField (request, "protocol") > protocolVersion) {
            reply (exitFailure, errorEnvelope ("protocol_mismatch",
                                               "this Audionaut is older than the client; update the app"), {});
            return;
        }

        juce::StringArray argv;
        for (auto& argument : request.value ("argv", json::array()))
            if (argument.is_string())
                argv.add (juce::String (argument.get<std::string>()));

        if (argv.isEmpty()) {
            reply (exitUsage, errorEnvelope ("usage", "no command given"), {});
            return;
        }

        if (! isHostableVerb (argv[0])) {
            // The client only routes verbs it believes are served; reaching
            // here means the two disagree, so say so rather than guess.
            reply (exitFailure, errorEnvelope ("verb_not_hosted",
                                               ("\"" + argv[0] + "\" cannot run against the open document").toStdString()),
                   {});
            return;
        }

        const juce::File workingDirectory (juce::String (stringField (request, "cwd")));

        // One command at a time: a separation runs for minutes, and two verbs
        // interleaving on one document would each undo the other's work.
        if (host.busy.exchange (true)) {
            reply (exitFailure, errorEnvelope ("host_busy",
                                               "Audionaut is already running a command for an agent"), {});
            return;
        }

        // no group field, or one that is not an object (an older client, a
        // hand-written request): the verb belongs to no task and gets its own step
        const auto groupField = request.value ("group", json::object());
        const ProjectFileStore::AgentEditGroup group {
            juce::String (stringField (groupField, "session")),
            juce::String (stringField (groupField, "task")) };

        run (argv, workingDirectory, booleanField (request, "stream"), group);
        host.busy = false;
    }

private:
    // A request is whatever a client sent: a field of the wrong type reads
    // as absent rather than throwing out of the message thread.
    static std::string stringField (const json& object, const char* key)
    {
        if (! object.is_object())
            return {};
        if (auto field = object.find (key); field != object.end() && field->is_string())
            return field->get<std::string>();
        return {};
    }

    static int integerField (const json& object, const char* key)
    {
        if (! object.is_object())
            return 0;
        if (auto field = object.find (key); field != object.end() && field->is_number_integer())
            return field->get<int>();
        return 0;
    }

    static bool booleanField (const json& object, const char* key)
    {
        if (! object.is_object())
            return false;
        if (auto field = object.find (key); field != object.end() && field->is_boolean())
            return field->get<bool>();
        return false;
    }

    static json errorEnvelope (const std::string& code, const std::string& message)
    {
        return { { "ok", false }, { "error", { { "code", code }, { "message", message } } } };
    }

    void reply (int exitCode, const json& envelope, const juce::StringArray& log)
    {
        sendMessage (toBlock (makeResult (exitCode, envelope, log)));
    }

    void run (const juce::StringArray& argv, const juce::File& workingDirectory, bool stream,
              const ProjectFileStore::AgentEditGroup& group)
    {
        json envelope;
        juce::StringArray log;
        auto exitCode = exitFailure;

        // Everything that touches the graph happens on the message thread, so
        // it never runs beside the user's own edits.
        json liveState;
        Refusal refusal;

        host.messageThreadExecutor ([&] {
            refusal = host.refusalFor (argv[0]);
            if (refusal.message.empty() && ! worksTheTransportOnly (argv[0]))
                host.engine->getProjectSerializer()->writeToJson (liveState);
        });

        if (! refusal.message.empty()) {
            reply (exitFailure, errorEnvelope (refusal.code, refusal.message), {});
            return;
        }

        host.messageThreadExecutor ([&] {
            // The message thread was free between the two trips, so the user
            // may have started an export or a take since we looked.
            refusal = host.refusalFor (argv[0]);
            if (! refusal.message.empty())
                return;

            CliContext context;
            // A host always wants the envelope, never the human rendering:
            // the client re-renders it for whoever actually asked.
            context.json = true;
            context.envelopeSink = [&envelope] (const json& produced) { envelope = produced; };

            // A client that went away has given up on the verb: an agent's
            // aborted tool call ends its client, and a separation would
            // otherwise run on for minutes and land on the document.
            clientGone = false;
            context.cancelCheck = [this] { return hasClientGone(); };

            if (stream) {
                // A separation runs for minutes; the client hears about it
                // as it goes rather than all at once at the end.
                context.logSink      = [this] (const juce::String& line) { sendMessage (toBlock (makeLog (line))); };
                context.progressSink = [this] (double fraction, const juce::String& message) {
                    sendMessage (toBlock (makeProgress (fraction, message)));
                };
            }
            else {
                // An older client only reads the log in the result; give it
                // progress the way a local run of its own version printed it.
                context.logSink      = [&log] (const juce::String& line) { log.add (line); };
                context.progressSink = [&log] (double fraction, const juce::String& message) {
                    log.add (message + " " + juce::String (static_cast<int> (fraction * 100.0)) + "%");
                };
            }

            const ScopedWorkingDirectory workingDirectoryScope (workingDirectory);
            const HostedSessionScope hostedScope (host.engine, host.projectFile, liveState,
                                                  [this, verb = argv[0]] {
                                                      const auto standing = host.documentRefusalFor (verb);
                                                      return std::pair { standing.code, standing.message };
                                                  });

            juce::ArgumentList arguments ("audionaut", argv);
            exitCode = performCliCommand (arguments, context);

            if (exitCode == exitOk && HostedSessionScope::hasStagedState()) {
                // Whatever the verb, and however far it got: a change is not
                // put on the document for a client that is no longer there
                // to hear of it. Most verbs have no point to stop at, and one
                // that has may have passed its last before the client left.
                if (hasClientGone()) {
                    exitCode = exitFailure;
                    envelope = errorEnvelope (CliContext::cancelledCode, CliContext::cancelledMessage);
                }
                else {
                    applyStaged (argv[0], liveState, HostedSessionScope::takeStagedState(), group,
                                 exitCode, envelope);
                }
            }
        });

        if (! refusal.message.empty()) {
            reply (exitFailure, errorEnvelope (refusal.code, refusal.message), {});
            return;
        }

        if (envelope.is_null())
            envelope = errorEnvelope ("host_failed", "the command produced no result");

        reply (exitCode, envelope, log);
    }

    /**
     * Whether the client closed the connection while its verb runs.
     *
     * The connection's thread waits in messageReceived for the verb, so
     * nothing reads the socket meanwhile, and a client sends nothing after
     * its command: a socket with something to read - the end of the stream -
     * or one in error is a client that is gone. Once seen, it stays.
     */
    bool hasClientGone()
    {
        if (! clientGone)
            if (auto* socket = getSocket())
                clientGone = socket->waitUntilReady (true, 0) != 0;

        return clientGone;
    }

    std::atomic<bool> clientGone { false };

    /** Message thread. Puts the verb's result on the live document, in the
        undo step of the task it belongs to - unless the user changed the
        document while we worked. */
    void applyStaged (const juce::String& verb, const json& liveStateAtStart, json staged,
                      const ProjectFileStore::AgentEditGroup& group,
                      int& exitCode, json& envelope)
    {
        // A verb that waited for a plugin kept the message thread serving, so the user may have started
        // a take or an export since we looked - neither shows in the document compared below, and
        // applying a state would stop the take or rebuild the graph the export is walking.
        if (const auto standing = host.documentRefusalFor (verb); ! standing.message.empty()) {
            exitCode = exitFailure;
            envelope = errorEnvelope (standing.code, standing.message + "; nothing was applied - run the command again");
            return;
        }

        json liveStateNow;
        host.engine->getProjectSerializer()->writeToJson (liveStateNow);

        if (ProjectFileStore::documentOf (liveStateNow) != ProjectFileStore::documentOf (liveStateAtStart)) {
            // Applying now would take the user's edit with it.
            exitCode = exitFailure;
            envelope = errorEnvelope ("project_changed",
                                      "the project changed in Audionaut while the command was running; "
                                      "nothing was applied - run it again");
            return;
        }

        std::string error;
        const auto applied = host.engine->getProjectFileStore()
            ->applyAgentState (std::move (staged), std::move (liveStateNow), group,
                               [&error] (std::string message) { error = message; });

        if (! applied) {
            exitCode = exitFailure;
            envelope = errorEnvelope ("apply_failed",
                                      error.empty() ? "could not apply the change to the open document" : error);
            return;
        }

        if (host.onProjectMutated != nullptr)
            host.onProjectMutated();
    }

    AgentHost& host;
};

// ============================================================================

class AgentHost::Server final : public juce::InterprocessConnectionServer
{
public:
    Server (AgentHost& host_) : host (host_) {}

    ~Server() override { stop(); }

private:
    juce::InterprocessConnection* createConnectionObject() override
    {
        auto connection = std::make_unique<Connection> (host);
        auto* raw = connection.get();
        connections.push_back (std::move (connection));

        // drop anything the client already closed
        connections.erase (std::remove_if (connections.begin(), connections.end(),
                                           [raw] (const std::unique_ptr<Connection>& c) {
                                               return c.get() != raw && ! c->isConnected();
                                           }),
                           connections.end());
        return raw;
    }

    AgentHost& host;
    std::vector<std::unique_ptr<Connection>> connections;
};

// ============================================================================

AgentHost::AgentHost (std::shared_ptr<AudiumEngine> engine_,
                      MessageThreadExecutor messageThreadExecutor_,
                      juce::File registryDirectory_) :
    engine (std::move (engine_)),
    messageThreadExecutor (std::move (messageThreadExecutor_)),
    registryDirectory (std::move (registryDirectory_))
{
   #if ! JUCE_WINDOWS
    // A client may be gone by the time we answer it - one that gave up on its
    // verb always is. Writing to its closed socket raises SIGPIPE, which ends
    // the process unless it is ignored; the write then fails instead, and a
    // failed send is nothing to us.
    std::signal (SIGPIPE, SIG_IGN);
   #endif

    if (! messageThreadExecutor)
        messageThreadExecutor = [] (std::function<void()> task) {
            if (juce::MessageManager::getInstance()->isThisTheMessageThread())
                task();
            else
                juce::MessageManager::getInstance()->callFunctionOnMessageThread (
                    [] (void* payload) -> void* {
                        (*static_cast<std::function<void()>*> (payload))();
                        return nullptr;
                    },
                    &task);
        };
}

AgentHost::~AgentHost()
{
    stop();
}

void AgentHost::stop()
{
    if (projectFile != juce::File()) {
        removeHostMarker (projectFile);

        if (registryDirectory != juce::File())
            removeRegistryEntry (registryDirectory);
    }

    server.reset();
    projectFile = juce::File();
}

void AgentHost::setProject (const juce::File& newProjectFile)
{
    // a first save into the package the document was hosted in keeps the
    // address, but what is published about it is no longer true
    if (newProjectFile == projectFile && isHosting() && publishedAsSaved == newProjectFile.existsAsFile())
        return;

    stop();

    // No package, nowhere to publish a marker. A never-saved document has
    // one: the session's temp package, which only lacks the project file.
    if (newProjectFile == juce::File() || ! projectPackageFor (newProjectFile).isDirectory())
        return;

    auto candidate = std::make_unique<Server>(*this);

    // port 0 asks the OS for a free one; loopback only, so nothing off this
    // machine can reach it and no firewall prompt is warranted
    if (! candidate->beginWaitingForSocket (0, "127.0.0.1")) {
        if (onBindFailed != nullptr)
            onBindFailed (newProjectFile);
        return;
    }

    const auto port = candidate->getBoundPort();

    std::string error;
    if (port <= 0 || ! writeHostMarker (newProjectFile, port, error)) {
        // Without a published marker no client can find us, and a client that
        // cannot find us writes the file - so this counts as a bind failure.
        if (onBindFailed != nullptr)
            onBindFailed (newProjectFile);
        return;
    }

    // The marker is what keeps a client off the project file; the registry
    // only makes the document findable. Failing to write there costs the
    // listing and nothing else, so hosting goes on.
    if (registryDirectory != juce::File() && ! writeRegistryEntry (registryDirectory, newProjectFile, port, error))
        std::cout << "agent host: " << error << std::endl;

    server = std::move (candidate);
    projectFile = newProjectFile;
    publishedAsSaved = newProjectFile.existsAsFile();
}

AgentHost::Refusal AgentHost::refusalFor (const juce::String& verb) const
{
    // A verb that waits for a plugin keeps the message thread serving while it
    // waits, and the next client's command could arrive through it: one verb
    // at a time has the document.
    if (isHostedExecution())
        return { "busy",
                 "Audionaut is still working on another command; run this one again in a moment" };

    return documentRefusalFor (verb);
}

AgentHost::Refusal AgentHost::documentRefusalFor (const juce::String& verb) const
{
    if (! worksTheTransportOnly (verb) && engine->getAudioBusInterface()->anyChannelRecording())
        return { "recording_in_progress",
                 "Audionaut is recording; applying a change would stop the take" };

    // The app's export and stem separation render on a worker thread while
    // their progress window's modal loop keeps serving us; a verb applied now
    // would rebuild the graph that render is walking (an `export` would even
    // run a second bounce through the same scheduler).
    if (engine->getPlayListScheduler()->isOfflineRendering())
        return { "render_in_progress",
                 "Audionaut is exporting; wait for it to finish, then run the command again" };

    // While Link is on, the tempo is the Link session's: an applied state
    // leaves it alone, so the verb would report a tempo the document never got.
    if (verb == "set-tempo" && engine->getLinkAudioDevice()->getLinkEngine()->isEnabled())
        return { "link_enabled",
                 "Ableton Link sets the tempo; turn Link off in Audionaut to set it here" };

    // RenderTiming's offline flag is process-wide: a bounce would stretch the
    // live engine's read-ahead timeout from milliseconds to seconds while the
    // user is listening.
    if (verb == "export" && engine->getPlayListScheduler()->isPlaying())
        return { "transport_busy",
                 "Audionaut is playing; stop the transport before exporting" };

    return {};
}

juce::File AgentHost::hostedProject() const
{
    return projectFile;
}

int AgentHost::boundPort() const
{
    return server != nullptr ? server->getBoundPort() : 0;
}

} // namespace agent
} // namespace cli
} // namespace audium
