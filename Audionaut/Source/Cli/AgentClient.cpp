//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Cli/AgentClient.h"
#include "Cli/AgentProtocol.h"
#include "Cli/Commands/Commands.h"

namespace audium {
namespace cli {
namespace agent {

namespace {

constexpr int connectTimeoutMs = 2000;
constexpr int helloTimeoutMs   = 2000;

/** No reply timeout: a hosted verb may legitimately take minutes. A host that
    dies takes the connection with it, which is what we wait on instead. */
class ClientConnection final : public juce::InterprocessConnection
{
public:
    explicit ClientConnection (CliContext& context_) :
        juce::InterprocessConnection (false),
        context (context_)
    {
    }

    ~ClientConnection() override { disconnect(); }

    void connectionMade() override {}

    void connectionLost() override
    {
        lost = true;
        helloArrived.signal();
        resultArrived.signal();
    }

    void messageReceived (const juce::MemoryBlock& block) override
    {
        json message;
        if (! decode (block, message))
            return;

        const auto kind = message.value ("kind", std::string());

        if (kind == "hello") {
            hello = message;
            helloArrived.signal();
        }
        else if (kind == "result") {
            result = message;
            resultArrived.signal();
        }
        // Streamed while the verb runs. Rendered from this connection thread:
        // the caller's thread is parked in waitForResult, and the one socket
        // delivers these in order, all before the result.
        else if (kind == "log") {
            context.log (juce::String (message.value ("line", std::string())));
        }
        else if (kind == "progress") {
            context.progress (message.value ("fraction", 0.0),
                              juce::String (message.value ("message", std::string())));
        }
    }

    bool waitForHello()  { return helloArrived.wait (helloTimeoutMs) && ! lost; }
    bool waitForResult() { resultArrived.wait(); return ! result.is_null(); }

    json hello;
    json result;

private:
    CliContext& context;
    juce::WaitableEvent helloArrived;
    juce::WaitableEvent resultArrived;
    std::atomic<bool> lost { false };
};

/** Renders an envelope the host produced through our own context, so the
    caller cannot tell a hosted run from a local one. */
int renderEnvelope (const json& envelope, int exitCode, CliContext& context)
{
    if (envelope.value ("ok", false)) {
        context.ok (envelope.value ("result", json::object()));
        return exitCode;
    }

    const auto error = envelope.value ("error", json::object());
    return context.fail (exitCode != exitOk ? exitCode : exitFailure,
                         error.value ("code", std::string ("host_failed")),
                         error.value ("message", std::string ("the command failed")));
}

int refuse (CliContext& context, const std::string& message)
{
    return context.fail (exitFailure, "host_unavailable", message);
}

} // namespace

bool isHostableVerb (const juce::String& verb)
{
    // `create` has no project to hold, `open-documents`, `list-effects` and
    // the plugin scans take none, and `analyze` may be given a bare audio file
    // rather than a project at all; everything else that addresses a project
    // can run against the open document.
    return verb != "create" && verb != "open-documents" && verb != "list-effects"
        && verb != "scan-plugins" && verb != "scan-plugin";
}

RouteOutcome routeCommand (const juce::ArgumentList& args,
                           const juce::String& verb,
                           bool verbIsHostable,
                           CliContext& context)
{
    if (routingDisabled() || ! verbIsHostable)
        return {};

    const auto projectFile = resolveProjectFile (args);
    if (projectFile == juce::File())
        return {};

    const auto marker = readHostMarker (projectFile);
    if (! marker.has_value()) {
        // A document that was never saved has no file to fall back on. It was
        // held when its address was resolved, a moment ago; the app has closed
        // it since.
        if (! projectFile.existsAsFile() && projectFile == unsavedDocumentFileIn (projectPackageFor (projectFile)))
            return { true, refuse (context, "this document was never saved and is no longer open in Audionaut.") };

        return {}; // nobody holds it - the file is ours to read
    }

    // The marker must be the one of the package that was addressed. One that
    // names another place is the trace of a package renamed or moved while
    // open: the app holds it under a path that is gone, and nothing says
    // whether its document is still this one.
    if (! isSameDirectory (marker->project, projectPackageFor (projectFile)))
        return { true, refuse (context, "Audionaut is holding this project under another path - it was "
                                        "moved or renamed while open. Refusing to use the project file.") };

    // From here the app holds this project, so every path must end in an
    // answer. Returning "not handled" would send the verb to the file.
    ClientConnection connection (context);

    if (! connection.connectToSocket ("127.0.0.1", marker->port, connectTimeoutMs))
        return { true, refuse (context, "Audionaut is holding this project but did not answer on its "
                                        "published port. Refusing to use the project file, which would "
                                        "discard whatever is unsaved.") };

    if (! connection.waitForHello())
        return { true, refuse (context, "Audionaut is holding this project but did not identify itself. "
                                        "Refusing to use the project file.") };

    // Compared with what the marker says, not with the path as it was typed:
    // the two are the same directory (see above), and the host has never
    // heard of a symlinked spelling of it.
    if (! helloMatches (connection.hello, marker->project))
        return { true, refuse (context, "the process holding this project is not an Audionaut this "
                                        "version can talk to. Refusing to use the project file.") };

    juce::StringArray argv;
    for (auto& argument : args.arguments)
        argv.add (argument.text);

    // Set by audionaut-mcp for every CLI it spawns: the session for the
    // server's lifetime, the task from the tool call. The host groups the
    // edits of one task into one undo step.
    const json group = { { "session", juce::SystemStats::getEnvironmentVariable ("AUDIONAUT_AGENT_SESSION", {}).toStdString() },
                         { "task",    juce::SystemStats::getEnvironmentVariable ("AUDIONAUT_AGENT_TASK", {}).toStdString() } };

    connection.sendMessage (toBlock (makeCommand (projectFile, workingDirectory(), argv, true, group)));

    if (! connection.waitForResult())
        return { true, refuse (context, "Audionaut stopped responding while running the command. "
                                        "Refusing to use the project file.") };

    const auto envelope = connection.result.value ("envelope", json());
    const auto exitCode = connection.result.value ("exitCode", exitFailure);

    // Empty from a host that streamed it; filled by one that predates streaming.
    for (auto& line : connection.result.value ("log", json::array()))
        if (line.is_string())
            context.log (juce::String (line.get<std::string>()));

    if (! envelope.is_object())
        return { true, refuse (context, "Audionaut sent a reply this version could not read.") };

    return { true, renderEnvelope (envelope, exitCode, context) };
}

} // namespace agent
} // namespace cli
} // namespace audium
