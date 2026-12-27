//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <optional>

#include "Cli/CommandSession.h"
#include "Cli/HeadlessEngineSession.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Effects/Hosting/PluginHost.h"
#include "Engine/Effects/MixerPlanner.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Analysis/AnalysisProvider.h"
#include "Engine/Analysis/AnalysisCache.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Engine/PlayList/PlayListScheduler.h"

namespace audium {
namespace cli {

namespace {

/** The live engine a host lent us, while a HostedSessionScope stands. */
struct HostedContext
{
    std::shared_ptr<AudiumEngine> engine;
    juce::File projectFile;
    json liveState;
    json stagedState;
    bool staged = false;
    HostedSessionScope::Refusal refusal;
};

HostedContext& hostedContext()
{
    static HostedContext context;
    return context;
}

constexpr auto pluginTimeoutMessage = "a plugin of the project did not finish loading; nothing was done - run the command again";

} // namespace

struct ProjectSession::Impl
{
    /** File mode: owns an engine of its own and opens the project into it. */
    Impl (juce::File projectFile_, CommandAccess access_, std::shared_ptr<PluginHost> pluginHost) :
        projectFile (std::move (projectFile_)),
        access (access_)
    {
        engineSession.emplace (std::move (pluginHost));
        configureRendering (*engineSession->get(), access);
    }

    /** An engine of our own: the plugins that load asynchronously have arrived before the verb reads,
        renders or writes the project. False when one is still on its way after the wait. The live
        engine of a hosted read is the app's: its plugins are not waited for. */
    bool settlePlugins() const
    {
        if (borrowedEngine != nullptr)
            return true;
        // this engine's plugins only: the engine of a hosted verb shares the app's plugin host, and what
        // the app's own document is loading is not this verb's to wait for
        auto* planner = engineSession->get()->getAudioTrackContainer()->getMixerPlanner();
        return planner == nullptr || PluginHost::waitForPendingLoads (planner->getRegistry());
    }

    /** Only an isolated verb (export) renders; every other session edits or
        reads the model, so its clips need no playback chain - building and
        prefilling one per clip was most of a verb's time on a long MP3. */
    static void configureRendering (AudiumEngine& engine, CommandAccess access)
    {
        engine.getAudioResourceContainer()->setTransportSourcesEnabled (access == CommandAccess::isolated);
    }

    /** Hosted read: borrows the live engine; there is nothing to open or save. */
    Impl (std::shared_ptr<AudiumEngine> borrowed, juce::File projectFile_) :
        borrowedEngine (std::move (borrowed)),
        projectFile (std::move (projectFile_)),
        access (CommandAccess::readOnly),
        hosted (true)
    {
    }

    /** Hosted, on an engine of its own, seeded from the live state. */
    Impl (const json& seedState, juce::File projectFile_, const ProjectDirectories& liveDirectories,
          bool& seededOk, CommandAccess access_) :
        projectFile (std::move (projectFile_)),
        access (access_),
        hosted (true),
        scratch (true)
    {
        // The scratch engine lives inside a process that already runs a
        // MessageManager - it must borrow it rather than create and then
        // destroy it. For an edit it gets the live engine's plugins as types
        // only: the project's plugin inserts resolve and keep their state,
        // without a second instance of every plugin for the length of one
        // edit (a verb that needs one plugin's parameters loads that one). A
        // render needs the plugins themselves, or the export would be the
        // project without them.
        HeadlessEngineSession::setUseExternalMessageManager (true);
        engineSession.emplace (hostedContext().engine->getPluginHost(),
                               access == CommandAccess::isolated ? PluginHost::Mode::full : PluginHost::Mode::catalogueOnly);
        HeadlessEngineSession::setUseExternalMessageManager (false);

        auto engineRef = engineSession->get();
        configureRendering (*engineRef, access);

        // Resource paths resolve against the live session's package (or its
        // temp dir for a never-saved project), and an import lands there too.
        // Borrowed: this engine's teardown must not take the live session's
        // temp dir with it.
        engineRef->getProjectFileStore()->getProjectDirectories()->borrowFrom (liveDirectories);

        // No device drains this engine's command fifo, so it pumps its own -
        // the live engine's device is draining as usual and must not.
        engineRef->getAudioBusInterface()->setPumpsCommandsSynchronously (true);

        // The verbs that read analyses get what the live session has: its
        // cache holds everything the app analysed, the sidecar on disk only
        // what the last save wrote - and for a never-saved document nothing.
        engineRef->getAudioTrackContainer()->getAnalysisProvider()->getCache()
                 ->copyFrom (*hostedContext().engine->getAudioTrackContainer()->getAnalysisProvider()->getCache());

        json seed = seedState;
        try {
            seededOk = engineRef->getProjectSerializer()->readFromJson (seed, true);
        }
        catch (const std::exception&) {
            seededOk = false;
        }

        // readFromJson only rebuilds the graph; opening a project also hands
        // the playlist to the scheduler, and without that there is nothing for
        // a render to play - an export would write an empty file.
        if (seededOk)
            engineRef->getPlayListScheduler()->commitPlayListData();
    }

    std::shared_ptr<AudiumEngine> engine() const
    {
        return borrowedEngine != nullptr ? borrowedEngine : engineSession->get();
    }

    std::optional<HeadlessEngineSession> engineSession;
    std::shared_ptr<AudiumEngine> borrowedEngine;
    juce::File projectFile;
    CommandAccess access;
    bool hosted = false;
    bool scratch = false;
};

HostedSessionScope::HostedSessionScope (std::shared_ptr<AudiumEngine> liveEngine,
                                        juce::File projectFile,
                                        json liveState,
                                        Refusal refusal)
{
    hostedContext() = { std::move (liveEngine), std::move (projectFile), std::move (liveState), {}, false, std::move (refusal) };
}

bool HostedSessionScope::hasStagedState()
{
    return hostedContext().staged;
}

json HostedSessionScope::takeStagedState()
{
    auto state = std::move (hostedContext().stagedState);
    hostedContext().stagedState = {};
    hostedContext().staged = false;
    return state;
}

HostedSessionScope::~HostedSessionScope()
{
    hostedContext() = {};
}

bool isHostedExecution()
{
    return hostedContext().engine != nullptr;
}

juce::File hostedProjectFile()
{
    return hostedContext().projectFile;
}

ProjectSession::ProjectSession() noexcept = default;
ProjectSession::ProjectSession (ProjectSession&&) noexcept = default;
ProjectSession& ProjectSession::operator= (ProjectSession&&) noexcept = default;
ProjectSession::~ProjectSession() = default;

ProjectSession::ProjectSession (std::unique_ptr<Impl> impl_) noexcept :
    impl (std::move (impl_))
{
}

AudiumEngine& ProjectSession::operator*() const
{
    jassert (impl != nullptr);
    return *impl->engine();
}

AudiumEngine* ProjectSession::operator->() const
{
    jassert (impl != nullptr);
    return impl->engine().get();
}

std::shared_ptr<AudiumEngine> ProjectSession::get() const
{
    jassert (impl != nullptr);
    return impl->engine();
}

bool ProjectSession::commit (std::string& error)
{
    jassert (impl != nullptr);

    // a plugin the verb added or loaded writes its own state, not its placeholder's
    if (impl->access == CommandAccess::mutating && ! impl->settlePlugins()) {
        error = pluginTimeoutMessage;
        return false;
    }

    if (impl->scratch && impl->access == CommandAccess::mutating) {
        // Hand the result to the host, which applies it to the live document
        // as one undoable step. Nothing of ours reaches the project file - the
        // user still decides when their document is written.
        json after;
        impl->engine()->getProjectSerializer()->writeToJson (after);

        // what the verb analysed on the way (a tempo lock runs the beat
        // tracker) is the live session's to keep: the next verb starts from
        // its cache, and a never-saved document has no sidecar to find it in
        hostedContext().engine->getAudioTrackContainer()->getAnalysisProvider()->getCache()
            ->mergeFrom (*impl->engine()->getAudioTrackContainer()->getAnalysisProvider()->getCache());
        hostedContext().stagedState = std::move (after);
        hostedContext().staged = true;
        return true;
    }

    if (impl->hosted) {
        // the document belongs to the app that lent us the engine; only the
        // user saves it
        error = "the project is open in Audionaut and is the user's to save";
        return false;
    }

    if (impl->access != CommandAccess::mutating) {
        // a read-only verb reaching this line is a programming error, but
        // refusing beats writing the project by accident
        error = "this command is not allowed to change the project";
        return false;
    }

    return (*impl->engineSession)->getProjectFileStore()
               ->save (impl->projectFile, [&error] (std::string message) { error = message; });
}

bool ProjectSession::settlePlugins() const
{
    return impl == nullptr || impl->settlePlugins();
}

bool ProjectSession::isHosted() const noexcept
{
    return impl != nullptr && impl->hosted;
}

juce::File ProjectSession::projectFile() const
{
    jassert (impl != nullptr);
    return impl->projectFile;
}

ProjectSession openProjectSession (const juce::File& projectFile,
                                   CommandAccess access,
                                   CliContext& context,
                                   int& failureExitCode,
                                   const std::function<void (AudiumEngine&)>& configure)
{
    // A host running this verb lends us the document the user has open, so
    // there is nothing to read from disk.
    if (isHostedExecution()) {
        // Only a plain read may touch the live graph. A bounce prepares the
        // scheduler and flips the process-wide offline-render flag, so it gets
        // its own engine even though it changes nothing.
        if (access == CommandAccess::readOnly)
            return ProjectSession (std::make_unique<ProjectSession::Impl> (hostedContext().engine,
                                                                           hostedContext().projectFile));

        auto seeded = false;
        auto scratchImpl = std::make_unique<ProjectSession::Impl> (
            hostedContext().liveState, hostedContext().projectFile,
            *hostedContext().engine->getProjectFileStore()->getProjectDirectories(), seeded, access);
        if (! seeded) {
            failureExitCode = context.fail (exitFailure, "host_failed",
                                            "could not copy the open document to work on");
            return {};
        }

        if (configure)
            configure (*scratchImpl->engine());

        // a render's plugins are there before it starts
        if (access == CommandAccess::isolated && ! scratchImpl->settlePlugins()) {
            failureExitCode = context.fail (exitFailure, "plugin_timeout", pluginTimeoutMessage);
            return {};
        }

        // The wait kept the message thread serving: the user may have started the transport or a take
        // since the host looked, and the render would run beside it.
        if (access == CommandAccess::isolated && hostedContext().refusal) {
            if (const auto [code, message] = hostedContext().refusal(); ! message.empty()) {
                failureExitCode = context.fail (exitFailure, code, message);
                return {};
            }
        }

        return ProjectSession (std::move (scratchImpl));
    }

    auto impl = std::make_unique<ProjectSession::Impl> (projectFile, access, context.pluginHost);

    if (configure)
        configure (*impl->engineSession->get());

    std::string error;
    if (! (*impl->engineSession)->getProjectFileStore()
              ->open (projectFile, [&error] (std::string message) { error = message; })) {
        failureExitCode = context.fail (exitFailure, "open_failed",
                                        error.empty() ? "failed to open project" : error);
        return {};
    }

    // the project's plugins are there when the verb looks at them
    if (! impl->settlePlugins()) {
        failureExitCode = context.fail (exitFailure, "plugin_timeout", pluginTimeoutMessage);
        return {};
    }
    return ProjectSession (std::move (impl));
}

ProjectSession openEngineSession (CliContext& context)
{
    return ProjectSession (std::make_unique<ProjectSession::Impl> (juce::File(), CommandAccess::readOnly, context.pluginHost));
}

} // namespace cli
} // namespace audium
