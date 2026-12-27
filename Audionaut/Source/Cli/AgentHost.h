//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <memory>
#include <JuceHeader.h>

namespace audium {

class AudiumEngine;

namespace cli {
namespace agent {

/**
 * @class AgentHost
 * @brief Serves CLI verbs against the document this app has open.
 *
 * The app writes `Project.json` only when the user saves, so a verb that goes
 * to the file works from the last save and writes its result back over a
 * document the user never asked to have written. While this host is up, such
 * a verb is handed here instead: it runs against the live graph, so it reads
 * what the user can see, and nothing reaches the project file.
 *
 * Presence is published as a marker beside `Project.json` (see AgentProtocol),
 * and withdrawn as soon as the project changes or the app goes away. A
 * document that was never saved is hosted too: its marker goes into the
 * session's temp package, under the address of the project file that package
 * does not have yet (`unsavedDocumentFileIn`).
 */
class AgentHost
{
public:
    /**
     * @param engine_ The live engine; verbs are run against this graph.
     * @param messageThreadExecutor_ Runs a task on the message thread and
     *        waits for it. Injectable because the default blocks on a running
     *        dispatch loop, which a test process does not have.
     * @param registryDirectory_ Where the hosted document is listed for
     *        clients that do not know its path (see AgentProtocol). Invalid:
     *        it is listed nowhere and can only be reached by its path.
     */
    using MessageThreadExecutor = std::function<void (std::function<void()>)>;

    explicit AgentHost (std::shared_ptr<AudiumEngine> engine_,
                        MessageThreadExecutor messageThreadExecutor_ = {},
                        juce::File registryDirectory_ = {});
    ~AgentHost();

    /**
     * @brief Starts (or moves) hosting to `projectFile`, or stops it when
     *        there is no package to publish in.
     *
     * For a never-saved document pass `unsavedDocumentFileIn` of the
     * session's temp package. Call again once the document has been saved,
     * also when its address stayed the same: what is published says whether
     * there is a file.
     */
    void setProject (const juce::File& projectFile);

    /** @brief Called after a hosted verb changed the document, so the app can
        refresh its title and views. */
    std::function<void()> onProjectMutated;

    /** @brief Reported when a port could not be bound, so the app can say that
        agent access is unavailable rather than leave it silently broken. */
    std::function<void (const juce::File& projectFile)> onBindFailed;

    /** @brief The project currently served, if any. */
    juce::File hostedProject() const;

    /** @brief The bound port, or 0 when not hosting. */
    int boundPort() const;

    bool isHosting() const { return boundPort() != 0; }

private:
    class Server;
    class Connection;

    void stop();

    /** @brief Why a verb cannot run right now: an error code for the client
        and a message for whoever asked. An empty message means it can. */
    struct Refusal
    {
        std::string code;
        std::string message;
    };

    /**
     * @brief Why this verb cannot run right now, or an empty refusal when it
     *        can.
     *
     * Message thread. Recording is refused outright - applying a state stops
     * the take. Everything is refused while the app renders an export or a
     * stem separation, whose worker thread walks the graph a verb would
     * rebuild. Export is refused while the transport plays, because the
     * offline-render flag it sets is process-wide and would stretch the live
     * engine's read-ahead timeout underneath the user.
     */
    Refusal refusalFor (const juce::String& verb) const;

    /**
     * @brief The part of refusalFor() that is about the document and the
     *        transport, without the one-verb-at-a-time check.
     *
     * Message thread. Asked again by the verb that is running: it may have
     * waited for a plugin with the message thread serving, and the user may
     * have started a take, an export or the transport in that time.
     */
    Refusal documentRefusalFor (const juce::String& verb) const;

    std::atomic<bool> busy { false };

    std::shared_ptr<AudiumEngine> engine;
    MessageThreadExecutor messageThreadExecutor;
    juce::File registryDirectory;
    std::unique_ptr<Server> server;
    juce::File projectFile;
    bool publishedAsSaved = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AgentHost)
};

} // namespace agent
} // namespace cli
} // namespace audium
