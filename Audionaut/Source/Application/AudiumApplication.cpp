//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "AudiumApplication.h"
#include "Cli/CliContext.h"
#include "Cli/CliDispatch.h"
#include "Cli/HeadlessEngineSession.h"
#include "Interface/Components/MainComponent.h"
#include "Engine/Core/HeadlessMode.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/AudiumEngine.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Factory/AudiumFactory.h"
#include "Application/AudiumMenuModel.h"
#include "Application/ProjectMonitor.h"
#include "Application/GuiUserPrompter.h"
#include "Cli/AgentHost.h"
#include "Cli/AgentProtocol.h"
#include "Util/EngineAccess.h"
#include "Util/Preferences.h"
#include "Util/LaunchHistory.h"
#include "CrashReporter.h"
#include "UpdateChecker.h"
#include "UsageAnalytics.h"
#include "AudiumMainWindow.h"
#include "Interface/Dialogs/ProcessingSettingsComponent.h"
#include "Interface/Dialogs/ProjectSettingsComponent.h"
#include "Interface/Dialogs/SettingsDialog.h"
#include "Interface/Dialogs/FloatingToolWindow.h"
#include "Interface/Dialogs/FileBrowserView.h"
#include "Interface/Dialogs/ProcessingLoadComponent.h"
#include "Interface/Dialogs/PluginManagerComponent.h"
#include "Interface/Dialogs/InitialPluginScanComponent.h"
#if JUCE_DEBUG
 #include "Interface/Dialogs/LoadSimulatorComponent.h"
#endif
#include "Interface/Dialogs/AboutWindowComponent.h"
#include "Interface/Handlers/SnapToGridHandler.h"

using namespace audium;

AudiumApplication::AudiumApplication() = default;
AudiumApplication::~AudiumApplication() = default;

/// Counts this launch in the preferences and returns what it says about the
/// installation. Local bookkeeping, kept whatever the answer about usage
/// statistics is: only a later app_launch event carries it anywhere.
static audium::LaunchInfo recordAppLaunch(audium::Preferences& preferences)
{
    const auto consentDecided = UsageAnalytics::isConsentDecided(preferences);

    // any trace of an earlier run: an installation coming from a version
    // that did not count its launches must not pass for a new one. The
    // client id is written on every launch, the window state on every quit.
    const auto usedBefore = consentDecided
                            || preferences.valueExists(PreferenceKeys::analyticsClientId)
                            || preferences.valueExists(PreferenceKeys::mainWindowState);

    LaunchHistory history;
    history.lastVersion = String(preferences.getValue(PreferenceKeys::lastLaunchedVersion));
    history.launchCount = String(preferences.getValue(PreferenceKeys::launchCount)).getIntValue();
    history.firstLaunchSeconds = String(preferences.getValue(PreferenceKeys::firstLaunchTime)).getLargeIntValue();
    history.unreportedPreviousVersion = String(preferences.getValue(PreferenceKeys::unreportedPreviousVersion));

    const auto info = recordLaunch(history,
                                   JUCEApplication::getInstance()->getApplicationVersion(),
                                   Time::currentTimeMillis() / 1000,
                                   usedBefore,
                                   consentDecided);

    preferences.setValue(PreferenceKeys::lastLaunchedVersion, history.lastVersion.toStdString());
    preferences.setValue(PreferenceKeys::launchCount, std::to_string(history.launchCount));
    preferences.setValue(PreferenceKeys::firstLaunchTime, std::to_string(history.firstLaunchSeconds));

    if (history.unreportedPreviousVersion.isNotEmpty())
        preferences.setValue(PreferenceKeys::unreportedPreviousVersion, history.unreportedPreviousVersion.toStdString());
    else
        preferences.removeKey(PreferenceKeys::unreportedPreviousVersion);

    preferences.synchronize();

    return info;
}

static void logAppLaunch(audium::UsageAnalytics& analytics, const audium::LaunchInfo& launch)
{
    StringPairArray params;
    params.set("app_version", JUCEApplication::getInstance()->getApplicationVersion());
    params.set("os", SystemStats::getOperatingSystemName());
    params.set("previous_version", launch.previousVersion);
    params.set("launch_count", String(launch.launchCount));
    params.set("days_since_first_launch", String(launch.daysSinceFirstLaunch));
    analytics.logEvent("app_launch", params);
}

AudiumApplication& AudiumApplication::getApp()
{
    AudiumApplication* const app = dynamic_cast<AudiumApplication*> (JUCEApplication::getInstance());
    jassert (app != nullptr);
    return *app;
}

juce::ApplicationCommandTarget* AudiumApplication::getNextCommandTarget()
{
    return mainWindow.get();
}

juce::ApplicationCommandManager& AudiumApplication::getCommandManager()
{
    auto* cm = AudiumApplication::getApp().commandManager.get();
    jassert (cm != nullptr);
    return *cm;
}

audium::Preferences& AudiumApplication::getPreferences()
{
    auto* prefs = AudiumApplication::getApp().preferences.get();
    jassert (prefs != nullptr);
    return *prefs;
}

#if JUCE_WINDOWS
// True when the stream already leads somewhere - a pipe or file the caller
// set up (an MCP server, a shell redirect) - rather than nowhere.
static bool isConnectedStdHandle (DWORD which)
{
    const auto handle = GetStdHandle (which);
    return handle != nullptr && handle != INVALID_HANDLE_VALUE && GetFileType (handle) != FILE_TYPE_UNKNOWN;
}
#endif

// The app is a GUI-subsystem executable on Windows, so stdout/stderr are
// disconnected when run from a terminal - the CLI output would silently
// vanish without re-attaching to the parent console. Only disconnected
// streams are pointed at the console: a caller that spawned the app with
// pipes (the MCP server via Node's execFile) must get the --json envelope on
// its pipe, and redirecting there too would send it to the console instead.
// Known caveat: the shell prompt returns immediately (shells don't wait on
// GUI processes), so output interleaves with it; audionaut-cli is the clean
// console-subsystem option.
static void attachToParentConsoleForCli()
{
#if JUCE_WINDOWS
    const auto outConnected = isConnectedStdHandle (STD_OUTPUT_HANDLE);
    const auto errConnected = isConnectedStdHandle (STD_ERROR_HANDLE);

    if (outConnected && errConnected)
        return;

    if (AttachConsole (ATTACH_PARENT_PROCESS))
    {
        FILE* unused = nullptr;
        if (! outConnected)
            freopen_s (&unused, "CONOUT$", "w", stdout);
        if (! errConnected)
            freopen_s (&unused, "CONOUT$", "w", stderr);
        std::ios::sync_with_stdio();
    }
#endif
}

void AudiumApplication::initialise (const juce::String& commandLine)
{
    // Preferences first: the CLI path below may need them and they have no
    // window dependency (mirrors Projucer's settings-before-CLI ordering).
    initPreferences();

    // The plugins this machine has, from the list the last scan left: the
    // engine registers them as effect types, so a project's plugin inserts
    // resolve when it opens. A scan runs a worker, a process that loads
    // the plugin files in the app's place: the scan helper in the bundle
    // on macOS, this binary elsewhere.
    pluginHost = std::make_shared<audium::PluginHost> (audium::PluginHost::defaultDataDirectory());
    pluginHost->loadList();
    pluginHost->useChildProcessScanner (audium::PluginHost::scanWorkerExecutable());

    // Plugins are on unless the user turned them off in Manage Plugins, for the app and for the
    // verbs this binary runs headlessly alike.
    const auto pluginsEnabled = getPreferences().getValue (audium::PreferenceKeys::pluginsEnabled, "true") == "true";
    pluginHost->setEnabled (pluginsEnabled);

    // Where the platform has several formats to choose from (Linux: LV2 is on and VST3 is off until
    // the user says otherwise in Manage Plugins), for the app and the headless verbs alike.
    if (audium::PluginHost::formatsAreSwitchable())
        for (auto* format : pluginHost->getFormats().getFormats())
        {
            const auto name = format->getName();
            const auto key = audium::PreferenceKeys::pluginFormatEnabledPrefix + name.toStdString();
            const auto byDefault = audium::PluginHost::isFormatOnByDefault (name) ? "true" : "false";
            pluginHost->setFormatEnabled (name, getPreferences().getValue (key, byDefault) == "true");
        }

    // Projucer-style in-app CLI: a recognised verb runs headlessly and the
    // process quits with its exit code; anything else (a project file, no
    // arguments) falls through to normal GUI startup.
    isRunningCommandLine = commandLine.trim().isNotEmpty()
                            && ! commandLine.startsWith ("-NSDocumentRevisionsDebugMode");

    if (isRunningCommandLine)
    {
        attachToParentConsoleForCli();
        HeadlessMode::set (true);
        cli::HeadlessEngineSession::setUseExternalMessageManager (true);

        juce::ArgumentList args ("Audionaut", commandLine);
        cli::CliContext context; // captures the real stdout before any redirect
        context.json = args.removeOptionIfFound ("--json");
        context.quiet = args.removeOptionIfFound ("--quiet");
        context.progressJson = args.removeOptionIfFound ("--progress-json");
        context.preferences = &getPreferences(); // consent-gated CLI analytics
        context.pluginHost = pluginHost;

        const auto exitCode = cli::performCliCommand (args, context);
        // --json is only ever passed by a CLI caller expecting one envelope
        // on stdout; an unknown verb there must not start the GUI instead.
        const auto result = (exitCode == cli::cliCommandNotPerformed && context.json)
                                ? cli::failUnknownCommand (args, context)
                                : exitCode;

        if (result != cli::cliCommandNotPerformed)
        {
            setApplicationReturnValue (result);
            quit();
            return; // no window, splash, engine or analytics were created
        }

        isRunningCommandLine = false;
        HeadlessMode::set (false);
        cli::HeadlessEngineSession::setUseExternalMessageManager (false);
    }

    // Only now, as the app with its user in front of it: with plugins on, also those macOS asks
    // about before it loads them (it wants the app's security settings lowered). A headless run
    // above never gets here, and nothing is asked of a user who is not there.
    pluginHost->setLoweredSecurityAllowed (pluginsEnabled);
    // And a plugin nobody has loaded yet goes through the scan worker before it is loaded in here: the
    // slot waits for it. A headless run loads its plugins at once, as it waits for them anyway.
    pluginHost->setChecksBeforeFirstLoad (true);

    // Single-instance behavior, handled manually after the CLI block (see
    // moreThanOneInstanceAllowed): a second GUI launch forwards its command
    // line to the running instance and quits.
    if (sendCommandLineToPreexistingInstance())
    {
        quit();
        return;
    }

    // A scan the app did not survive: the file it was on is skipped from now on. Only here, as the
    // one app instance: a verb run above, or a second launch, may sit beside a scan that is still
    // running, and would take the file it is on for one that crashed.
    pluginHost->skipWhatTheLastScanDiedOf();

    // The system's process for Audio Units that run out of process is started here, before the event
    // loop runs and before a project brings the first such plugin: started later, it leaves the
    // plugins' editors with a mouse they barely follow (Native Instruments' knobs). With plugins
    // switched off as well: they may be switched on while the app runs, and that would be too late.
    // The process holds one effect of Apple's until then, and none of the user's plugins.
    pluginHost->startHostingServiceEarly();

    // What the system knows to be installed is listed without a scan (the Audio Units on macOS):
    // none is loaded before it is used.
    if (pluginsEnabled)
        pluginHost->syncWithInstalled();

    // GUI runs only: a CLI verb's crash surfaces to its caller instead
    CrashReporter::install();

    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    splashScreen = std::make_unique<AboutSplashScreen>();

    initCommandManager();

    // before UsageAnalytics exists: its client id is one of the traces of an
    // earlier run that recordAppLaunch looks for
    launchInfo = std::make_unique<LaunchInfo>(recordAppLaunch(getPreferences()));

    usageAnalytics = std::make_unique<UsageAnalytics>(getPreferences());
    if (UsageAnalytics::isConsentDecided(getPreferences()))
        logAppLaunch(*usageAnalytics, *launchInfo);
    // otherwise askForUsageStatisticsConsent logs the launch once the user agrees


    // create audium engine; its questions and messages go through the
    // native dialogs
    audiumEngine = audium::AudiumFactory::createAudiumEngine(std::make_shared<audium::GuiUserPrompter>(), pluginHost);
    fileStore = audiumEngine->getProjectFileStore();
    serializer = audiumEngine->getProjectSerializer();

    // before the device starts: its about-to-start callback starts the render workers
    audiumEngine->getAudioBusInterface()->setNumRenderThreads(ProcessingSettingsComponent::readNumRenderThreads(getPreferences()));

    // takes effect once Link is switched on
    audiumEngine->getPlayListScheduler()->getLinkEngine()->setLinkAudioEnabled(LinkSettingsComponent::readLinkAudioEnabled(getPreferences()));

    std::unique_ptr<XmlElement> savedAudioDeviceState;
    if (getPreferences().valueExists(PreferenceKeys::audioDeviceSettings))
        savedAudioDeviceState = juce::XmlDocument (getPreferences().getValue(PreferenceKeys::audioDeviceSettings)).getDocumentElement();
    audiumEngine->initialise(savedAudioDeviceState.get());
    applyAnalysisPreferences();
    // View -> Snap to Grid, on unless switched off
    SnapToGridHandler::setEnabled(getPreferences().getValue(PreferenceKeys::snapToGridEnabled, "true") == "true");


    initialOpenDirectory = File::getSpecialLocation (File::userMusicDirectory);
    initialSaveDirectory = File(File::getSpecialLocation (File::userMusicDirectory).getFullPathName() +
                                File::getSeparatorString() +
                                getApplicationName());
    if (initialSaveDirectory.exists() == false) {
        initialSaveDirectory.createDirectory();
    }
        
    
    if (getPreferences().valueExists(PreferenceKeys::initialOpenDirectory))
        initialOpenDirectory = juce::File(getPreferences().getValue(PreferenceKeys::initialOpenDirectory));
    
    if (getPreferences().valueExists(PreferenceKeys::initialSaveDirectory))
        initialSaveDirectory = juce::File(getPreferences().getValue(PreferenceKeys::initialSaveDirectory));
    
    
    
    // a project from the command line: opened in finishStartup(), after the
    // first launch's plugin scan
    if (! commandLine.trim().startsWithChar ('-')) {
        ArgumentList list ({}, commandLine);

        for (auto& arg : list.arguments) {
            filesToOpenAtStartup.add (arg.resolveAsFile());
        }
    }
    


    
    // do further initialisation in a moment when the message loop has started
    triggerAsyncUpdate();
}

void AudiumApplication::handleAsyncUpdate()
{
    menuModel = std::make_unique<AudiumMenuModel>();

#if JUCE_MAC
    rebuildAppleMenu();
#endif
    mainWindow.reset (new AudiumMainWindow (getApplicationName(), audiumEngine));

    if (getPreferences().getValue(PreferenceKeys::browserWindowOpen) == "true")
        showFileBrowserWindow();

    // takes the last run's crash report before the startup project can
    // crash this one
    crashReporter = std::make_unique<CrashReporter> ([this] (const juce::String& name, const juce::StringPairArray& params) {
        logUsageEvent (name, params);
    });

    if (splashScreen != nullptr) {
        splashScreen->deleteAfterDelay (RelativeTime::seconds (0.5), true);
        splashScreen.release(); // SplashScreen deletes itself (DeletedAtShutdown) once the delay/click fires
    }

    // The first launch's plugin scan before any project is read, and before
    // agents are served: a project's plugin inserts resolve against what the
    // scan found, and nothing is opened, asked or said while its dialog is up.
    runInitialPluginScan ([this] {
        if (mainWindow != nullptr)
            finishStartup();
    });
}

void AudiumApplication::finishStartup()
{
    startupFinished = true;

    // from the command line, and what other launches forwarded meanwhile
    for (const auto& file : std::exchange (filesToOpenAtStartup, {}))
        openFile (file);

    loadStartupProject();

    updateUI();
    refreshWindowTitle();
    startProjectMonitor();
    startAgentHost();

    updateChecker = std::make_unique<audium::UpdateChecker> (getPreferences());
    updateChecker->checkOnStartupIfDue();

    // last: the prompts belong over the open main window, so wait until the
    // window is mapped and painted and the splash (0.5 s) has gone
    Timer::callAfterDelay (750, [this] {
        if (mainWindow != nullptr)
            showStartupPrompts();
    });
}

void AudiumApplication::showStartupPrompts()
{
    // one prompt at a time: restore first (it is about the user's work),
    // then consent (the crash event is only logged with it decided), then
    // the crash report
    offerOrphanedTempProjectRestore ([this] {
        askForUsageStatisticsConsent ([this] {
            crashReporter->offerPendingReport();
        });
    });
}

void AudiumApplication::runInitialPluginScan(std::function<void ()> then)
{
    auto& prefs = getPreferences();

    // Not where the system lists the plugins by itself (the Audio Units on
    // macOS: no format looks in folders there), and not with plugins off: the
    // scan is then due at the launch after they were turned on.
    if (prefs.getValue (PreferenceKeys::initialPluginScanDone, "false") == "true"
        || ! pluginHost->isEnabled()
        || ! pluginHost->scansFolders()) {
        NullCheckedInvocation::invoke (then);
        return;
    }

    // Once, however it ends: a scan the user cancels, or one the app does not
    // survive, is not started again by the next launch - Manage Plugins scans
    // from then on.
    prefs.setValue (PreferenceKeys::initialPluginScanDone, "true");
    prefs.synchronize();

    // A list from an earlier version: its user has scanned already.
    if (pluginHost->getListFile().existsAsFile()) {
        NullCheckedInvocation::invoke (then);
        return;
    }

    auto dialog = InitialPluginScanComponent::createDialog (pluginHost, mainWindow.get());

    // modal: the main window, its menus and its shortcuts wait for the scan
    dialog->enterModalState (true, ModalCallbackFunction::create ([this, then] (int) {
        initialPluginScanDialog.reset(); // ends a scan the dialog was closed on
        NullCheckedInvocation::invoke (then);
    }), false);

    initialPluginScanDialog = std::move (dialog);
}

void AudiumApplication::loadStartupProject()
{
    // try to load default project from prefs
    if (!fileStore->getCurrentProjectFile().exists() &&
        getPreferences().valueExists(PreferenceKeys::defaultFile))
        openFile(juce::File(getPreferences().getValue(PreferenceKeys::defaultFile)));

    // no pinned default (or it failed)? -> reopen the last project
    if (!fileStore->getCurrentProjectFile().exists() &&
        ProjectSettingsComponent::readOpenLastProjectEnabled(getPreferences()) &&
        getPreferences().valueExists(PreferenceKeys::lastProjectFile)) {
        const juce::File last(getPreferences().getValue(PreferenceKeys::lastProjectFile));
        if (ProjectFileStore::isValidProjectStructure(last))
            openFile(last);
        else
            getPreferences().removeKey(PreferenceKeys::lastProjectFile); // moved/deleted - forget it silently
    }

    // still nothing loaded? -> create new project
    if (!fileStore->getCurrentProjectFile().exists())
        serializer->createNewProject();
}

void AudiumApplication::offerOrphanedTempProjectRestore(std::function<void ()> then)
{
    // a session that was killed leaves its temp package behind; the empty ones
    // are nobody's work, and the marker of a dead host does not make one worth
    // keeping - the marker of a live one does
    ProjectFileStore::removeEmptyOrphanedTempDirectories (
        File::getSpecialLocation (File::tempDirectory),
        audiumEngine->getProjectFileStore()->getTemporaryDirectory(),
        { cli::agent::hostMarkerFileName },
        [] (const File& package) { return cli::agent::readHostMarker (package).has_value(); });

    // crash recovery for never-saved projects: a leftover temp package with an
    // autosave means a previous session died with unsaved work
    const auto orphanedTempProject = audiumEngine->getProjectFileStore()->findOrphanedTempAutosave();
    if (orphanedTempProject == File()) {
        NullCheckedInvocation::invoke (then);
        return;
    }

    auto options = MessageBoxOptions::makeOptionsYesNo (MessageBoxIconType::QuestionIcon,
                                                        TRANS ("Restore unsaved project?"),
                                                        TRANS ("A previous session ended unexpectedly with an "
                                                               "unsaved project.\n\nDo you want to restore it?"),
                                                        TRANS ("Restore"),
                                                        TRANS ("Discard"));

    NativeMessageBox::showAsync(options, [this, orphanedTempProject, then] (int result) {
        if (result != 0) {
            orphanedTempProject.deleteRecursively();
            NullCheckedInvocation::invoke (then);
            return;
        }

        // the user may have recorded or edited while the dialog was up, and
        // opening replaces the session (and deletes its temp directory) -
        // go through the usual dirty check first. A cancel there ends the
        // chain: what was to follow is offered again on the next launch.
        askToSaveIfDirtyAndInvoke([this, orphanedTempProject, then] {
            restoreOrphanedTempProject(orphanedTempProject);
            NullCheckedInvocation::invoke (then);
        });
    });
}

void AudiumApplication::restoreOrphanedTempProject(juce::File packageDirectory)
{
    // promote the snapshot to a project file (atomically, and only continue
    // on success) and open the temp package like any other project
    const auto autosave = packageDirectory.getChildFile(ProjectFileStore::autosaveFileName);
    juce::TemporaryFile promoted (packageDirectory.getChildFile(ProjectFileStore::projectFileName));

    if (! (autosave.copyFileTo(promoted.getFile()) &&
           promoted.overwriteTargetFileWithTemporary())) {
        NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                              "Error",
                                              "Failed to restore the project from:\n"
                                                  + autosave.getFullPathName());
        return;
    }

    packageDirectory.getChildFile(ProjectFileStore::autosavePidFileName).deleteFile();

    openFile(packageDirectory);

    // offer to save it to a real location - but let the user look at what
    // was recovered first before committing
    auto saveOptions = MessageBoxOptions::makeOptionsYesNo (MessageBoxIconType::InfoIcon,
                                                            TRANS ("Project restored"),
                                                            TRANS ("Check that everything was recovered, "
                                                                   "then choose where to save the project.\n\n"
                                                                   "Until it is saved it remains in a "
                                                                   "temporary location."),
                                                            TRANS ("Save As..."),
                                                            TRANS ("Later"));

    NativeMessageBox::showAsync(saveOptions, [this] (int saveResult) {
        if (saveResult == 0)
            saveProjectAs();
    });
}

void AudiumApplication::startProjectMonitor()
{
    // watch the open package for external (agent) writes and drive the
    // autosave cadence
    projectMonitor = std::make_unique<ProjectMonitor>(audiumEngine);

    projectMonitor->onExternalChange = [this] {
        projectMonitor->setSuspended(true);

        // a reload tells only of the files it found missing in addition
        const auto missingBeforeReload = audiumEngine->getAudioResourceContainer()->getMissingAudioFiles();

        // An agent that read our snapshot wrote its edits on top of the
        // unsaved ones, so reloading keeps them. A snapshot newer than the
        // incoming file means the writer never saw them - ask before letting
        // the reload discard the user's work.
        if (fileStore->projectChangedOnDisk()
            && ProjectFileStore::reloadWouldLoseEdits(fileStore->getCurrentProjectFile(),
                                                      audiumEngine->getUndoManager()->canUndo())) {
            auto options = MessageBoxOptions::makeOptionsOkCancel(
                MessageBoxIconType::WarningIcon,
                TRANS("Project changed on disk"),
                TRANS("The project file was changed by an agent, but you have unsaved edits "
                      "it did not see.\n\nReloading replaces your edits with the version on "
                      "disk (Undo restores them). Keeping yours leaves the file untouched "
                      "until you save."),
                TRANS("Reload"),
                TRANS("Keep mine"));

            NativeMessageBox::showAsync(options, [this, missingBeforeReload] (int result) {
                if (result == 1) {
                    if (fileStore->reloadFromDisk([](std::string error) {
                            std::cout << "external reload failed: " << error << std::endl;
                        })) {
                        updateUI();
                        warnAboutMissingAudioFiles(missingBeforeReload);
                    }
                }
                else {
                    // stamp the file we are deliberately not following, so the
                    // monitor does not ask again for the same write
                    fileStore->refreshDiskStamps();
                }

                projectMonitor->setSuspended(false);
            });

            return;
        }

        if (fileStore->projectChangedOnDisk()) {
            const auto reloaded = fileStore->reloadFromDisk([](std::string error) {
                std::cout << "external reload failed: " << error << std::endl;
            });

            if (reloaded) {
                updateUI(); // includes the window title (dirty + agent markers)
                warnAboutMissingAudioFiles(missingBeforeReload);
            }
        }
        else {
            // analysis-only write (e.g. `audionaut-cli analyze`): derived
            // data - refresh the cache without dirtying the session or
            // touching the undo history
            fileStore->reloadAnalysisFromDisk();
            updateUI();
        }

        projectMonitor->setSuspended(false);
    };

    projectMonitor->onProjectFileMissing = [this] {
        NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                              TRANS ("Project file missing"),
                                              TRANS ("The project file was moved or deleted on disk:\n")
                                                  + fileStore->getCurrentProjectFile().getFullPathName()
                                                  + TRANS ("\n\nSave the project to recreate it."));
    };

    projectMonitor->onAutosaveDue = [this] {
        // the engine serialises its UI state, so hand it the current view first
        captureUiState();
        fileStore->writeAutosave();
    };
}

void AudiumApplication::startAgentHost()
{
    agentHost = std::make_unique<cli::agent::AgentHost> (audiumEngine,
                                                         cli::agent::AgentHost::MessageThreadExecutor(),
                                                         cli::agent::hostRegistryDirectory());

    agentHost->onProjectMutated = [this] {
        // A plain refresh, not rebuildUI(): the forced rebuild tore down the
        // whole middle panel after every agent edit, so each clip view was
        // recreated and reloaded its waveform thumbnail - the arrangement
        // visibly redrew from scratch per edit. Edits that change the track
        // list still rebuild, because the engine broadcasts rebuildAll for
        // those on its own.
        if (auto comp = getMainComponent())
            comp->updateUI();
        refreshWindowTitle(); // now carries the agent marker
    };

    agentHost->onBindFailed = [] (const juce::File& projectFile) {
        // Silence here is the dangerous case: an agent that cannot find us
        // reads and writes the project file instead, and the file is missing
        // whatever the user has not saved. Say so where they will see it.
        std::cout << "agent access unavailable for "
                  << projectFile.getParentDirectory().getFileName() << std::endl;

        // A document that was never saved has no file an agent could work on
        // behind the user's back: it is out of reach, which is how it was
        // before such documents were hosted, and nothing to warn about.
        if (! projectFile.existsAsFile())
            return;

        NativeMessageBox::showMessageBoxAsync (
            MessageBoxIconType::WarningIcon,
            TRANS ("Agent access unavailable"),
            TRANS ("Audionaut could not open the local connection agents use to reach this project.\n\n"
                   "Commands will act on the project file as it was last saved instead of on what you "
                   "see here, so save before running one."));
    };

    updateAgentHost();
}

void AudiumApplication::updateAgentHost()
{
    if (agentHost == nullptr)
        return;

    // A document that was never saved is hosted in the session's temp
    // package: an agent reaches "Untitled" like any other document.
    auto projectFile = fileStore->getCurrentProjectFile();
    if (projectFile == juce::File() && fileStore->getTemporaryDirectory() != juce::File())
        projectFile = cli::agent::unsavedDocumentFileIn (fileStore->getTemporaryDirectory());

    agentHost->setProject (projectFile);
}

void AudiumApplication::askForUsageStatisticsConsent(std::function<void ()> then)
{
    if (UsageAnalytics::isConsentDecided (getPreferences())) {
        NullCheckedInvocation::invoke (then);
        return;
    }

    auto options = MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::QuestionIcon,
                                                           TRANS ("Share anonymous usage statistics?"),
                                                           TRANS ("Audionaut can report app launches and feature usage "
                                                                  "to help improve the app. No audio, project content "
                                                                  "or personal data is collected.\n\n"
                                                                  "You can change this anytime in Settings > Privacy."),
                                                           TRANS ("Share"),
                                                           TRANS ("No thanks"));

    // owned by the main window, not a window of its own: a sheet on macOS,
    // an owned dialog on Windows; on Linux the box is a JUCE AlertWindow,
    // which only a parent component puts inside the window (the associated
    // component would only centre it on screen, and both together misplace it)
    if (mainWindow != nullptr) {
       #if JUCE_LINUX || JUCE_BSD
        options = options.withParentComponent (mainWindow->getContentComponent());
       #else
        options = options.withAssociatedComponent (mainWindow.get());
       #endif
    }

    NativeMessageBox::showAsync (options, [this, then] (int result) {
        const auto accepted = result == 0;
        setUsageStatisticsEnabled (accepted);

        if (accepted && launchInfo != nullptr)
        {
            logAppLaunch (*usageAnalytics, *launchInfo);

            // reported: the next launch speaks for itself again
            getPreferences().removeKey (PreferenceKeys::unreportedPreviousVersion);
            getPreferences().synchronize();
        }

        NullCheckedInvocation::invoke (then);
    });
}

void AudiumApplication::shutdown()
{
    if (isRunningCommandLine)
    {
        // CLI mode created none of the GUI objects below - only preferences
        preferences.reset();
        return;
    }

    logUsageEvent("app_quit");

    getPreferences().setValue(PreferenceKeys::browserWindowOpen, fileBrowserVisible() ? "true" : "false");

    // Add your application's shutdown code here..
    agentHost.reset();      // withdraw the marker and stop serving
    projectMonitor.reset(); // stop polling before the engine goes away
    processingLoadView.reset(); // its timer reads the engine; stores its position while preferences live
    pluginManagerView.reset();  // ends a scan that still runs: the list is saved below, after its last word
    initialPluginScanDialog.reset(); // likewise
   #if JUCE_DEBUG
    loadSimulatorView.reset();  // resets the simulated loads it set
   #endif
    mainWindow.reset(); // (deletes our window)

    updateSettings();

#if JUCE_MAC
    MenuBarModel::setMacMainMenu (nullptr);
#endif

    menuModel.reset();
    commandManager.reset();

    if (audiumEngine != nullptr)
    {
        if (auto stateXml = audiumEngine->getAudioDeviceManager()->createStateXml())
            getPreferences().setValue(PreferenceKeys::audioDeviceSettings, stateXml->toString().toStdString());

        audiumEngine->uninitialise();
        audiumEngine.reset();
    }

    if (pluginHost != nullptr)
    {
        // what a scan found and what the blacklist holds, if a change is still unwritten; a list this
        // process did not change is left alone (a scan-plugins run beside the app may have written a newer one)
        pluginHost->saveListIfChanged();
        pluginHost.reset();
    }

    // flushes or saves the queued events; must go while the preferences live
    usageAnalytics.reset();
}

void AudiumApplication::askToSaveIfDirtyAndInvoke(std::function<void ()> callback)
{
    jassert(callback != nullptr);
    
    if (!fileStore->hasUnsavedChanges())
    {
        NullCheckedInvocation::invoke(callback);
    }
    else
    {
        juce::String docName = "Untitled";
        if (fileStore->getCurrentProjectFile().existsAsFile())
            docName = fileStore->getCurrentProjectFile().getFileName();
        

        auto options = MessageBoxOptions::makeOptionsYesNoCancel (MessageBoxIconType::QuestionIcon,
                                                                  TRANS ("Save the changes?"),
                                                                  TRANS ("Do you want to save the changes to \"")
                                                                      + docName + "\"?",
                                                                  TRANS ("Save"),
                                                                  TRANS ("Discard changes"),
                                                                  TRANS ("Cancel"));
        
        // -> std::function<void (int)> callback
        juce::NativeMessageBox::showAsync(options, [this, callback] (int result) {
            if (result == 0) {
                if (fileStore->getCurrentProjectFile().existsAsFile()) {
                    if (saveProject())
                        NullCheckedInvocation::invoke(callback);
                }
                else {
                    saveProjectAs(callback);
                }
            }
            else if (result == 1) {
                fileStore->deleteObsoleteAudioFiles();

                // a deliberate discard must not look like a crash on next open
                fileStore->deleteAutosave();

                NullCheckedInvocation::invoke(callback);
            }
        });
    }
}

void AudiumApplication::systemRequestedQuit()
{
    // This is called when the app is being asked to quit: you can ignore this
    // request and let the app carry on running, or call quit() to allow the app to close.
    
    askToSaveIfDirtyAndInvoke([](void) {
        quit();
    });
}

void AudiumApplication::anotherInstanceStarted (const juce::String& commandLine)
{
    if (! commandLine.trim().startsWithChar ('-')) {
        ArgumentList list ({}, commandLine);

        // a forwarded CLI invocation must not have its verb opened as a file
        // (CLI runs normally quit before forwarding; this is insurance)
        if (! list.arguments.isEmpty())
            for (auto& spec : cli::getCliCommands())
                if (list.arguments.getReference (0).text == spec.verb)
                    return;

        for (auto& arg : list.arguments) {
            auto file = arg.resolveAsFile();

            // nothing is opened under the first launch's plugin scan: it
            // waits with the startup's own files
            if (! startupFinished) {
                filesToOpenAtStartup.add (file);
                continue;
            }

            askToSaveIfDirtyAndInvoke([this, file](void) {
                openFile (file);
            
                // will update the open recent menu
                commandManager->commandStatusChanged();
            });
        }
    }
}

void AudiumApplication::initCommandManager()
{
    commandManager = std::make_unique<ApplicationCommandManager>();
    commandManager->registerAllCommandsForTarget (this);
    commandManager->addListener (this);
}

void AudiumApplication::initPreferences()
{
    preferences = std::make_unique<Preferences>();
    getPreferences().init(getApplicationName().toStdString(),
                          getApplicationCompanyName().toStdString());
    
    recentFiles.setMaxNumberOfItems(30);
    if (getPreferences().valueExists(PreferenceKeys::recentFiles)) {
        recentFiles.restoreFromString (getPreferences().getValue (PreferenceKeys::recentFiles));
        recentFiles.removeNonExistentFiles();
    }
}

void AudiumApplication::setUsageStatisticsEnabled(bool enabled)
{
    if (usageAnalytics != nullptr)
        usageAnalytics->setEnabled(enabled);
}

void AudiumApplication::logUsageEvent(const juce::String& name, const juce::StringPairArray& parameters)
{
    if (usageAnalytics != nullptr)
        usageAnalytics->logEvent(name, parameters);
}

void AudiumApplication::applicationCommandInvoked(const ApplicationCommandTarget::InvocationInfo& info)
{
    auto name = commandManager->getNameOfCommand(info.commandID);
    // undo/redo are named after the step they would take back ("Undo Agent:
    // remove pauses"); the step's text is the user's, not a dimension
    if (info.commandID == StandardApplicationCommandIDs::undo)
        name = "undo";
    else if (info.commandID == StandardApplicationCommandIDs::redo)
        name = "redo";
    if (name.isEmpty())
        name = "0x" + String::toHexString((int) info.commandID);

    // "Save as..." -> "save_as", so the values work as a GA4 dimension
    StringPairArray params;
    params.set("command", name.toLowerCase()
                              .retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789 _")
                              .trim()
                              .replaceCharacter(' ', '_'));
    logUsageEvent("menu_command", params);
}

void AudiumApplication::applyAnalysisPreferences()
{
    if (auto worker = audiumEngine->getAudioResourceContainer()->getAnalysisWorker()) {
        worker->setAutoAnalysisEnabled (AnalysisSettingsComponent::readAutoAnalysisEnabled (getPreferences()));
        worker->setDefaultAnalysisTypes (AnalysisSettingsComponent::readAutoAnalysisTypes (getPreferences()));
    }
}

MenuBarModel* AudiumApplication::getMenuModel()
{
    return menuModel.get();
}

StringArray AudiumApplication::getMenuNames()
{
    StringArray currentMenuNames { "File", "Edit", "Create", "Transport", "Options", "View", "Help" };
    return currentMenuNames;
}

PopupMenu AudiumApplication::createMenu (const String& menuName)
{
    if (menuName == "File")
        return createFileMenu();

    if (menuName == "Edit")
        return createEditMenu();
    
    if (menuName == "Create")
        return createCreateMenu();

    if (menuName == "Transport")
        return createTransportMenu();

    if (menuName == "Options")
        return createOptionsMenu();

    if (menuName == "View")
        return createViewMenu();

    if (menuName == "Help")
        return createHelpMenu();

    jassertfalse; // names have changed?
    return {};
}

int recentProjectsBaseID = 100;


PopupMenu AudiumApplication::createFileMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::newProject);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::openProject);

    {
        PopupMenu recentFilesMenu;
        recentFiles.createPopupMenuItems (recentFilesMenu, recentProjectsBaseID, true, true);
        if (recentFilesMenu.getNumItems() > 0) {
            recentFilesMenu.addSeparator();
            recentFilesMenu.addCommandItem (commandManager.get(), CommandIDs::clearRecentFiles);
        }

        menu.addSubMenu ("Open Recent", recentFilesMenu);
    }

    menu.addCommandItem (commandManager.get(), CommandIDs::importAudio);

    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::saveProject);
    menu.addCommandItem (commandManager.get(), CommandIDs::saveProjectAs);
    menu.addCommandItem (commandManager.get(), CommandIDs::revertProject);
    menu.addCommandItem (commandManager.get(), CommandIDs::defaultProject);
    menu.addSeparator();
    
    menu.addCommandItem (commandManager.get(), CommandIDs::bounceProject);
    menu.addSeparator();

   #if ! JUCE_MAC
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::quit);
   #endif

    return menu;
}

PopupMenu AudiumApplication::createEditMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::undo);
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::redo);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::cut);
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::copy);
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::paste);
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::deselectAll);
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::del);
    menu.addCommandItem (commandManager.get(), StandardApplicationCommandIDs::selectAll);
    menu.addSeparator();
    menu.addCommandItem(commandManager.get(), CommandIDs::splitRegion);
    menu.addCommandItem(commandManager.get(), CommandIDs::splitAtZeroCrossing);
    menu.addCommandItem(commandManager.get(), CommandIDs::cleanupRegions);
    menu.addSeparator();
    menu.addCommandItem(commandManager.get(), CommandIDs::loopSelection);
    menu.addSeparator();

    PopupMenu assembleMenu;
    assembleMenu.addCommandItem(commandManager.get(), CommandIDs::assembleSequential);
    assembleMenu.addCommandItem(commandManager.get(), CommandIDs::assembleRandom);

    PopupMenu autoEditMenu;
    autoEditMenu.addCommandItem(commandManager.get(), CommandIDs::autoEdit);
    autoEditMenu.addSubMenu("2. Assemble", assembleMenu);
    menu.addSubMenu("Auto Edit", autoEditMenu);
    menu.addSeparator();
    menu.addCommandItem(commandManager.get(), CommandIDs::separateStems);
    menu.addCommandItem(commandManager.get(), CommandIDs::stretchClip);
    menu.addCommandItem(commandManager.get(), CommandIDs::snapToZeroCrossings);
    return menu;
}

PopupMenu AudiumApplication::createCreateMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::createAudioTrack);
    menu.addCommandItem (commandManager.get(), CommandIDs::createAuxBus);
    menu.addSeparator();
    menu.addCommandItem(commandManager.get(), CommandIDs::createRegion);
    return menu;
}

PopupMenu AudiumApplication::createTransportMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::playStop);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::recordArm);
    menu.addCommandItem (commandManager.get(), CommandIDs::recordEnableSelectedTracks);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::announcePosition);
    return menu;
}

PopupMenu AudiumApplication::createOptionsMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::followTransport);
    menu.addCommandItem (commandManager.get(), CommandIDs::enableSnapToGrid);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::showPluginManager);
   #if ! JUCE_MAC
    menu.addCommandItem (commandManager.get(), CommandIDs::showSettingsWindow);
   #endif
    return menu;
}

PopupMenu AudiumApplication::createViewMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::toggleFullScreen);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::showMixer);
    menu.addCommandItem (commandManager.get(), CommandIDs::showAuxBuses);
    menu.addCommandItem (commandManager.get(), CommandIDs::showRightPanel);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::showFileBrowser);
    menu.addCommandItem (commandManager.get(), CommandIDs::showProcessingLoad);
   #if JUCE_DEBUG
    menu.addCommandItem (commandManager.get(), CommandIDs::showLoadSimulator);
   #endif
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::zoomIn);
    menu.addCommandItem (commandManager.get(), CommandIDs::zoomOut);
    menu.addCommandItem (commandManager.get(), CommandIDs::pageLeft);
    menu.addCommandItem (commandManager.get(), CommandIDs::pageRight);

    return menu;
}

PopupMenu AudiumApplication::createHelpMenu()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::openManual);
    menu.addCommandItem (commandManager.get(), CommandIDs::openSponsorPage);

    // macOS has these in the application menu, see createExtraAppleMenuItems()
   #if ! JUCE_MAC
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::checkForNewVersion);
    menu.addCommandItem (commandManager.get(), CommandIDs::showAboutWindow);
   #endif

    return menu;
}

PopupMenu AudiumApplication::createExtraAppleMenuItems()
{
    PopupMenu menu;
    menu.addCommandItem (commandManager.get(), CommandIDs::showAboutWindow);
    menu.addCommandItem (commandManager.get(), CommandIDs::checkForNewVersion);
    menu.addSeparator();
    menu.addCommandItem (commandManager.get(), CommandIDs::showSettingsWindow);
    return menu;
}


void AudiumApplication::handleMainMenuCommand (int menuItemID)
{
    if (menuItemID >= recentProjectsBaseID && menuItemID < (recentProjectsBaseID + 100)) {
        askToSaveIfDirtyAndInvoke([this, menuItemID](void) {
            openFile (recentFiles.getFile (menuItemID - recentProjectsBaseID));
        
            // will update the open recent menu
            commandManager->commandStatusChanged();
            
        });
    }
}

void AudiumApplication::getAllCommands (Array <CommandID>& commands)
{
    JUCEApplication::getAllCommands (commands);

    const CommandID ids[] = {   CommandIDs::newProject,
                                CommandIDs::openProject,
                                CommandIDs::importAudio,
                                CommandIDs::defaultProject,
                                CommandIDs::saveProject,
                                CommandIDs::saveProjectAs,
                                CommandIDs::revertProject,
                                CommandIDs::showAboutWindow,
                                CommandIDs::showSettingsWindow,
                                CommandIDs::checkForNewVersion,
                                CommandIDs::openManual,
                                CommandIDs::openSponsorPage,
                                CommandIDs::clearRecentFiles,
                                CommandIDs::showFileBrowser,
                                CommandIDs::showProcessingLoad,
                                CommandIDs::showPluginManager,
                               #if JUCE_DEBUG
                                CommandIDs::showLoadSimulator,
                               #endif
    };

    commands.addArray (ids, numElementsInArray (ids));
}

void AudiumApplication::getCommandInfo (CommandID commandID, ApplicationCommandInfo& result)
{
    switch (commandID)
    {
    case CommandIDs::newProject:
        result.setInfo ("New Project...", "Creates a new project", CommandCategories::general, 0);
        result.defaultKeypresses.add (KeyPress ('n', ModifierKeys::commandModifier, 0));
        break;

    case CommandIDs::openProject:
        result.setInfo ("Open...", "Opens a project", CommandCategories::general, 0);
        result.defaultKeypresses.add (KeyPress ('o', ModifierKeys::commandModifier, 0));
        break;

    case CommandIDs::importAudio:
        result.setInfo ("Import...", "Imports audio files at the playhead", CommandCategories::general, 0);
        result.defaultKeypresses.add ({ 'i', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0 });
        // also queried by initCommandManager(), before the engine exists
        result.setActive (fileStore != nullptr && audiumEngine != nullptr);
        break;
            
    case CommandIDs::defaultProject:
        result.setInfo ("Set current project as default", "Set current project as default", CommandCategories::general, 0);
        break;
            
    case CommandIDs::saveProject:
        result.setInfo ("Save", "Saves a project", CommandCategories::general, 0);
        result.defaultKeypresses.add (KeyPress ('s', ModifierKeys::commandModifier, 0));
        break;

    case CommandIDs::saveProjectAs:
        result.setInfo ("Save as...", "Saves the current project to a new location", CommandCategories::general, 0);
        result.defaultKeypresses.add ({ 's', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0 });
        break;

    case CommandIDs::revertProject:
        result.setInfo ("Revert to Saved", "Discards all changes and reopens the last saved version",
                        CommandCategories::general, 0);
        // also queried by initCommandManager(), before the engine exists
        result.setActive (fileStore != nullptr && audiumEngine != nullptr &&
                          fileStore->getCurrentProjectFile().existsAsFile() &&
                          fileStore->hasUnsavedChanges());
        break;
    case CommandIDs::showAboutWindow:
        result.setInfo ("About", "Shows the 'About' page.", CommandCategories::general, 0);
        break;
    case CommandIDs::showSettingsWindow:
        result.setInfo ("Settings...", "Shows the 'Settings' dialog.", CommandCategories::general, 0);
        result.defaultKeypresses.add (KeyPress (',', ModifierKeys::commandModifier, 0));
        break;
            
    case CommandIDs::checkForNewVersion:
        result.setInfo ("Check for Updates...",
                        "Asks the distribution channel whether a newer version exists",
                        CommandCategories::general, 0);
        break;
    case CommandIDs::openManual:
        result.setInfo ("Audionaut Manual", "Opens the user manual in the web browser.", CommandCategories::general, 0);
        break;
    case CommandIDs::openSponsorPage:
        result.setInfo ("Sponsor Audionaut", "Opens the GitHub Sponsors page in the web browser.", CommandCategories::general, 0);
        break;
    case CommandIDs::clearRecentFiles:
        result.setInfo ("Clear Recent Files", "Clears all recent files from the menu", CommandCategories::general, 0);
        result.setActive (recentFiles.getNumFiles() > 0);
        break;
    case CommandIDs::showFileBrowser:
        result.setInfo ("Open File Browser", "Open File Browser window.", CommandCategories::view, 0);
        result.defaultKeypresses.add (KeyPress (KeyPress::numberPad5, ModifierKeys::shiftModifier, 0));
        break;
    case CommandIDs::showProcessingLoad:
        result.setInfo ("Processing Load", "Show the load of every render thread.", CommandCategories::view, 0);
        break;
    case CommandIDs::showPluginManager:
        result.setInfo ("Manage Plugins...", "List and scan the plugins the inserts can use.", CommandCategories::general, 0);
        break;
   #if JUCE_DEBUG
    case CommandIDs::showLoadSimulator:
        result.setInfo ("Load Simulator (debug)", "Burn extra render time per track to try overload scenarios.", CommandCategories::view, 0);
        break;
   #endif

    default:
        JUCEApplication::getCommandInfo (commandID, result);
        break;
    }
}

bool AudiumApplication::perform (const InvocationInfo& info)
{
    switch (info.commandID)
    {
        case CommandIDs::newProject:
            createNewProject();
            break;
        case CommandIDs::openProject:
            askUserToOpenFile();
            break;
        case CommandIDs::importAudio:
            askUserToImportAudio();
            break;
        case CommandIDs::defaultProject:
            if (fileStore->getCurrentProjectFile() != File()) {
                auto projectFile = fileStore->getCurrentProjectFile();
                if (!audium::ProjectFileStore::isValidProjectStructure(projectFile)) {
                    // projectFile.audium/Project.json -> ../
                    projectFile = projectFile.getParentDirectory();
                }
                jassert(audium::ProjectFileStore::isValidProjectStructure(projectFile));
                getPreferences().setValue(PreferenceKeys::defaultFile, projectFile.getFullPathName().toStdString());
            }
            else {
                getPreferences().removeKey(PreferenceKeys::defaultFile);
            }
            break;
        case CommandIDs::saveProject:
            if (fileStore->getCurrentProjectFile() == File()) {
                saveProjectAs();
            }
            else {
                saveProject();
            }
            break;
        case CommandIDs::saveProjectAs:
            saveProjectAs();
            break;
        case CommandIDs::revertProject:
            revertProject();
            break;
        case CommandIDs::showAboutWindow:
            showAboutWindow();
            break;
        case CommandIDs::checkForNewVersion:
            if (updateChecker == nullptr)
                updateChecker = std::make_unique<audium::UpdateChecker> (getPreferences());
            updateChecker->checkNow (true);
            break;
        case CommandIDs::showSettingsWindow:
            showSettingsDialog();
            break;
        case CommandIDs::openManual:
            URL ("https://audionaut.app/manual").launchInDefaultBrowser();
            break;
        case CommandIDs::openSponsorPage:
            URL ("https://github.com/sponsors/kvoltmer").launchInDefaultBrowser();
            break;
        case CommandIDs::clearRecentFiles:
            clearRecentFiles();
            break;
        case CommandIDs::showFileBrowser:
            showFileBrowserWindow();
            break;
        case CommandIDs::showProcessingLoad:
            showProcessingLoadWindow();
            break;
        case CommandIDs::showPluginManager:
            showPluginManagerWindow();
            break;
       #if JUCE_DEBUG
        case CommandIDs::showLoadSimulator:
            showLoadSimulatorWindow();
            break;
       #endif

        default:
            return JUCEApplication::perform (info);
    }

    return true;
}


#if JUCE_MAC
 void AudiumApplication::rebuildAppleMenu()
 {
     auto extraAppleMenuItems = createExtraAppleMenuItems();

     // workaround broken "Open Recent" submenu: not passing the
     // submenu's title here avoids the defect in JuceMainMenuHandler::addMenuItem
     MenuBarModel::setMacMainMenu (menuModel.get(), &extraAppleMenuItems); //, "Open Recent");
 }
#endif


void AudiumApplication::createNewProject()
{
    askToSaveIfDirtyAndInvoke([this](void) {
        // a running take ends in the project it belongs to, before that is taken down
        audiumEngine->getPlayListScheduler()->stopPlaying();

        serializer->cleanup();
        serializer->createNewProject();
        updateUI();

        // cleanup() cleared the ui state, so this resets the view to its defaults
        restoreUiState();

        refreshWindowTitle();
        updateAgentHost();
    });
}

void AudiumApplication::revertProject()
{
    const auto projectFile = fileStore->getCurrentProjectFile();
    if (!projectFile.existsAsFile())
        return;

    auto docName = projectFile.getFileName() == audium::ProjectFileStore::projectFileName
                       ? projectFile.getParentDirectory().getFileName()
                       : projectFile.getFileName();

    auto options = MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::WarningIcon,
                                                           TRANS ("Revert to Saved?"),
                                                           TRANS ("Do you want to discard all changes to \"")
                                                               + docName + "\" "
                                                               + TRANS ("and reopen the last saved version?\n\n"
                                                                        "This cannot be undone."),
                                                           TRANS ("Revert"),
                                                           TRANS ("Cancel"));

    NativeMessageBox::showAsync(options, [this, projectFile] (int result) {
        if (result != 0)
            return;

        // a deliberate revert must not look like a crash on next open
        fileStore->deleteAutosave();

        // reopening loads the saved state and clears the undo history
        openFileInternal(projectFile, {});

        // the audio only this session created (recordings, imports, stems)
        // is in no saved project: it is offered for the trash
        if (fileStore->getCurrentProjectFile() == projectFile)
            fileStore->deleteObsoleteAudioFiles();
    });
}

void AudiumApplication::askUserToOpenFile()
{
    askToSaveIfDirtyAndInvoke([this](void) {
    
        // open chooser...
        
        auto wildcard = "*" + String(audium::ProjectFileStore::projectFileExtension) + ";";
        wildcard += "*.json;";
        wildcard += audiumEngine->getAudioResourceContainer()->getAudioFormatManager()->getWildcardForAllFormats();
        chooser = std::make_unique<FileChooser> ("Open File", initialOpenDirectory, wildcard);
        auto flags = FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectDirectories;

        chooser->launchAsync (flags, [this] (const FileChooser& fc) {
            openFile(fc.getResult());
        });
        
    });
}

void AudiumApplication::openFile(juce::File file)
{
    // crash recovery: an Autosave.json newer than Project.json means the app
    // previously quit without a clean save. The restore is OFFERED only after
    // the project itself opened successfully (openFileInternal) - openFile
    // stays synchronous for its callers, and a corrupt Project.json can never
    // take the snapshot down with it.
    juce::File packageDirectory;
    if (audium::ProjectFileStore::isValidProjectStructure(file))
        packageDirectory = file;
    else if (file.getFileName() == audium::ProjectFileStore::projectFileName)
        packageDirectory = file.getParentDirectory();

    juce::File autosaveToOffer;
    if (packageDirectory != File()) {
        const auto autosave = packageDirectory.getChildFile(audium::ProjectFileStore::autosaveFileName);
        const auto projectJson = packageDirectory.getChildFile(audium::ProjectFileStore::projectFileName);

        if (autosave.existsAsFile() &&
            autosave.getLastModificationTime() > projectJson.getLastModificationTime())
            autosaveToOffer = autosave;
    }

    openFileInternal(file, autosaveToOffer);
}

void AudiumApplication::askUserToImportAudio(std::shared_ptr<audium::AudioTrack> targetTrack,
                                             std::optional<double> positionClocks)
{
    // the track's own import remembers its layout apart from File > Import...
    const auto* placementKey = targetTrack != nullptr ? PreferenceKeys::trackImportPlacement
                                                      : PreferenceKeys::importPlacement;
    auto placement = ImportOptionsComponent::fromString(getPreferences().getValue(placementKey));
    importOptions = std::make_unique<ImportOptionsComponent>(placement, targetTrack == nullptr);

    auto wildcard = audiumEngine->getAudioResourceContainer()->getAudioFormatManager()->getWildcardForAllFormats();
    chooser = std::make_unique<FileChooser> ("Import Audio", initialOpenDirectory, wildcard);
    auto flags = FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems;

    chooser->launchAsync (flags, [this, placementKey, positionClocks, intoTrack = targetTrack != nullptr,
                           weakTrack = std::weak_ptr<audium::AudioTrack> (targetTrack)] (const FileChooser& fc) {
        auto files = fc.getResults();
        auto placement = importOptions->getPlacement();
        getPreferences().setValue(placementKey, ImportOptionsComponent::toString(placement).toStdString());
        if (files.isEmpty())
            return;

        // the chooser does not block the app: an undo or agent edit meanwhile
        // can delete the track or rebuild the container, leaving it orphaned -
        // so ask the current container, not the track
        auto targetTrack = weakTrack.lock();
        const auto& tracks = audiumEngine->getAudioTrackContainer()->getAudioTracks();
        if (intoTrack && std::find (tracks.begin(), tracks.end(), targetTrack) == tracks.end()) {
            NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon, "Import",
                                                  "The track is no longer in the project.");
            return;
        }

        StringArray filenames;
        for (auto& file : files)
            filenames.add (file.getFullPathName());

        auto position = positionClocks.value_or (audiumEngine->getPlayListScheduler()->getAbsolutePosition(audium::clocks));
        auto imported = audiumEngine->getAudioTrackContainer()->importAudioFiles(filenames, position, placement,
                                                                                 [] (std::string failed) {
            NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                                  "Import",
                                                  "These files could not be imported:\n\n" + String(failed));
        }, targetTrack);

        if (imported > 0) {
            initialOpenDirectory = files.getFirst().getParentDirectory();
            updateSettings();

            StringPairArray parameters;
            parameters.set ("count", String (imported));
            parameters.set ("placement", ImportOptionsComponent::toString(placement));
            parameters.set ("target", intoTrack ? "track" : "new_tracks");
            logUsageEvent("file_import", parameters);
        }

        updateUI();
        refreshWindowTitle();
        updateAgentHost();
    }, importOptions.get());
}

void AudiumApplication::askUserToLocateAudioFile(const juce::File& currentFile)
{
    // what the project says, as the clip and its menu show it: a file that is
    // there but cannot be read as audio is missing too
    const auto missingFiles = audiumEngine->getAudioResourceContainer()->getMissingAudioFiles();
    const auto missing = std::find(missingFiles.begin(), missingFiles.end(), currentFile) != missingFiles.end();

    // a missing file is most likely looked for under its own name
    const auto startAt = initialOpenDirectory.getChildFile(currentFile.getFileName());
    auto wildcard = audiumEngine->getAudioResourceContainer()->getAudioFormatManager()->getWildcardForAllFormats();
    chooser = std::make_unique<FileChooser> ((missing ? TRANS ("Locate") : TRANS ("Replace")) + " " + currentFile.getFileName(),
                                             missing ? startAt : initialOpenDirectory, wildcard);
    auto flags = FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles;

    // With several files missing, they can be chosen together: the sandboxed
    // app may read only what was chosen, so it cannot pick up the files lying
    // beside the one located by itself.
    if (missing && missingFiles.size() > 1)
        flags |= FileBrowserComponent::canSelectMultipleItems;

    chooser->launchAsync (flags, [this, currentFile] (const FileChooser& fc) {
        const auto chosen = fc.getResults();
        if (chosen.isEmpty())
            return;

        // of several files the one of the same name stands in for this file, else the first
        auto newFile = chosen.getFirst();
        for (const auto& file : chosen)
            if (file.getFileName() == currentFile.getFileName())
                newFile = file;

        std::vector<File> furtherFiles;
        for (const auto& file : chosen)
            if (file != newFile)
                furtherFiles.push_back(file);

        // the chooser does not block the app: the project may have changed
        // meanwhile, and the container says so if the file is no longer in it
        const auto result = audiumEngine->getAudioTrackContainer()->relocateAudioFile(currentFile, newFile, furtherFiles);
        if (result.failed()) {
            NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                                  TRANS ("Audio File"),
                                                  result.getErrorMessage());
            return;
        }

        initialOpenDirectory = newFile.getParentDirectory();
        updateSettings();
        logUsageEvent("file_relocate");

        updateUI();
        refreshWindowTitle();
        updateAgentHost();
    });
}

void AudiumApplication::warnAboutMissingAudioFiles(const std::vector<juce::File>& alreadyKnown)
{
    std::vector<File> missingFiles;
    for (const auto& file : audiumEngine->getAudioResourceContainer()->getMissingAudioFiles())
        if (std::find(alreadyKnown.begin(), alreadyKnown.end(), file) == alreadyKnown.end())
            missingFiles.push_back(file);

    if (missingFiles.empty())
        return;

    constexpr size_t mostNamesShown = 10;

    String names;
    for (size_t i = 0; i < missingFiles.size() && i < mostNamesShown; i++)
        names += missingFiles[i].getFileName() + "\n";
    if (missingFiles.size() > mostNamesShown)
        names += TRANS ("and") + " " + String (missingFiles.size() - mostNamesShown) + " " + TRANS ("more") + "\n";

    NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                          missingFiles.size() == 1 ? TRANS ("An audio file is missing")
                                                                   : TRANS ("Audio files are missing"),
                                          names + "\n"
                                              + TRANS ("Clips of a missing file stay silent. "
                                                       "Right-click such a clip and choose \"Locate Audio File...\" to find the file again.")
                                              + (missingFiles.size() > 1 ? " " + TRANS ("Several missing files can be chosen at once.")
                                                                         : String()));
}

void AudiumApplication::openFileInternal(juce::File file, juce::File autosaveToOffer)
{
    // audio files are added to the current project - only a project file brings its own view state
    const auto isProjectFile = audium::ProjectFileStore::isValidProjectStructure(file) ||
                               audium::ProjectFileStore::isJsonProjectFile(file);

    auto success = fileStore->open(file, [this, file](std::string error) {
        NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                              "Error",
                                              "Failed to open:\n" + file.getFullPathName() + "\n\n" + String(error));

    });

    if (success) {

        initialOpenDirectory = file.getParentDirectory();
        RecentlyOpenedFilesList::registerRecentFileNatively (file);
        recentFiles.addFile (file);
        if (isProjectFile)
            rememberLastProject (file);
        updateSettings();

        logUsageEvent(isProjectFile ? "project_open" : "file_import");
    }

    updateUI();

    // the view state is only meaningful once the tracks it refers to are laid out.
    // a failed load leaves the engine on a fresh project with an empty ui state,
    // which resets the view to its defaults - that is what we want in that case too.
    if (isProjectFile)
        restoreUiState();

    refreshWindowTitle();
    updateAgentHost();

    // offer the crash-recovery snapshot now that the project is open. Restore
    // applies it as an undoable step: the session starts dirty and Undo
    // returns to the saved state; the snapshot stays until the next clean
    // save. Discard only ever runs after a successful open.
    if (success && autosaveToOffer != File()) {
        auto options = MessageBoxOptions::makeOptionsYesNo (MessageBoxIconType::QuestionIcon,
                                                            TRANS ("Restore unsaved changes?"),
                                                            "\"" + autosaveToOffer.getParentDirectory().getFileName() + "\" "
                                                                + TRANS ("has unsaved changes from a previous session "
                                                                         "(the app may have quit unexpectedly).\n\n"
                                                                         "Do you want to restore them?"),
                                                            TRANS ("Restore"),
                                                            TRANS ("Discard"));

        NativeMessageBox::showAsync(options, [this, autosaveToOffer] (int result) {
            if (result == 0) {
                const auto restored = fileStore->restoreAutosave([this](std::string error) {
                    NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                                          "Error",
                                                          "Failed to restore unsaved changes.\n\n" + String(error));
                });

                if (restored) {
                    updateUI();
                    restoreUiState();
                    refreshWindowTitle();
                }
            }
            else {
                autosaveToOffer.deleteFile();
            }

            // of the project as it is after the answer
            warnAboutMissingAudioFiles();
        });
    }
    else if (success && isProjectFile) {
        // an audio file opened is added to the project that is there: no news about its files
        warnAboutMissingAudioFiles();
    }
}

// foo -> foo.audium/Project.json; the package directory itself is created by
// the save, which also removes it again should the save fail
const File projectFileForPackage(const File &inFile)
{
    auto projectDir =   inFile.getParentDirectory().getFullPathName() +
                        File::getSeparatorString() +
                        inFile.getFileNameWithoutExtension() +
                        audium::ProjectFileStore::projectFileExtension;

    return File(projectDir + File::getSeparatorString() + audium::ProjectFileStore::projectFileName);
}

juce::MessageBoxOptions getAskToOverwriteFileOptions (const File& newFile)
{
    return MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::WarningIcon,
                                                   TRANS ("File already exists"),
                                                   TRANS ("There's already a file called: FLNM")
                                                           .replace ("FLNM", newFile.getFullPathName())
                                                       + "\n\n"
                                                       + TRANS ("Are you sure you want to overwrite it?"),
                                                   TRANS ("Overwrite"),
                                                   TRANS ("Cancel"));
}

bool askToOverwriteFileSync (const File& newFile)
{
    auto result = NativeMessageBox::show (getAskToOverwriteFileOptions (newFile));
    return (result == 0);
}


void AudiumApplication::saveProjectAs(std::function<void ()> onSaved)
{
    chooser = std::make_unique<FileChooser> (("Save As..."),
                                             initialSaveDirectory);
    auto flags =    FileBrowserComponent::saveMode |
                    FileBrowserComponent::canSelectFiles |
                    FileBrowserComponent::canSelectDirectories |
                    FileBrowserComponent::warnAboutOverwriting;

    chooser->launchAsync (flags, [this, onSaved] (const FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == File())
            return;

        // warn overwrite: special case where user selects an existing project (without the .audium extension)
        auto existingProject = File(file.getFullPathName() + audium::ProjectFileStore::projectFileExtension);
        if (existingProject.exists() && !askToOverwriteFileSync(existingProject))
            return;

        auto saved = saveProjectToFile(file.existsAsFile() ? file : projectFileForPackage(file));
        if (saved)
            NullCheckedInvocation::invoke(onSaved);
    });
}

bool AudiumApplication::saveProjectToFile(juce::File file)
{
    // the engine serialises its UI state, so hand it the current view first
    captureUiState();

    auto success = fileStore->save(file, [this, file] (std::string error) {

        NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                              "Error",
                                              "Failed to save " + file.getFullPathName() +"\n\n" + String(error));
    });
    
    if (success) {
        // foo.audium/Project.json -> ../../
        initialSaveDirectory = file.getParentDirectory().getParentDirectory();
        DBG("file saved: " << file.getFullPathName());
        fileStore->deleteObsoleteAudioFiles();
        
        if (file.getFileName() == audium::ProjectFileStore::projectFileName)
            file = file.getParentDirectory();
        
        if (file.getFileName().contains(audium::ProjectFileStore::projectFileExtension)) {
            // only save .audium in recent list
            RecentlyOpenedFilesList::registerRecentFileNatively (file);
            recentFiles.addFile (file);
            rememberLastProject (file);
        }
        updateSettings();

        logUsageEvent("project_save");

        refreshWindowTitle();
        updateAgentHost(); // Save As moves the document, and the host with it
    }
    return success;
}

bool AudiumApplication::saveProject()
{
    return saveProjectToFile(fileStore->getCurrentProjectFile());
}

// a file passed on the command line is opened before the main window exists
MainComponent* AudiumApplication::getMainComponent() const
{
    if (mainWindow == nullptr)
        return nullptr;

    return dynamic_cast<MainComponent*>(mainWindow->getContentComponent());
}

void AudiumApplication::updateUI()
{
    if (auto comp = getMainComponent()) {
        comp->rebuildUI();
        comp->updateUI();
    }
}

void AudiumApplication::refreshWindowTitle()
{
    // MainComponent::updateWindowTitle owns the title format - it derives
    // everything (project name, dirty marker, agent marker) from the engine
    if (auto comp = getMainComponent())
        comp->updateWindowTitle();
}

void AudiumApplication::captureUiState()
{
    if (auto comp = getMainComponent())
        comp->writeUiState(serializer->getUiState());
}

void AudiumApplication::restoreUiState()
{
    if (auto comp = getMainComponent())
        comp->readUiState(serializer->getUiState());
}

void AudiumApplication::showAboutWindow()
{
    if (aboutComponent != nullptr)
    {
        aboutComponent->toFront (true);
        return;
    }

    // The credits list varies with the backends compiled in, so the
    // component decides how tall the window has to be.
    auto* about = new AboutWindowComponent();
    auto w = 600;
    auto h = about->getPreferredHeight();
    new FloatingToolWindow ("About", "AboutWindowPosition",
                            about,
                            aboutComponent, false,
                            w, h, w, h, w, h);
}

void AudiumApplication::showFileBrowserWindow()
{
    auto w = 300;
    auto h = 800;
    if (fileBrowserView != nullptr)
        fileBrowserView->toFront (true);
    else
        new FloatingToolWindow ("File Browser", audium::PreferenceKeys::browserWindowState,
                                new FileBrowserView(),
                                fileBrowserView, true,
                                w, h, 50, 50, 3000, 3000);
}

void AudiumApplication::showProcessingLoadWindow()
{
    if (processingLoadView != nullptr)
        processingLoadView->toFront (true);
    else
        new FloatingToolWindow ("Processing Load", audium::PreferenceKeys::loadWindowState,
                                new ProcessingLoadComponent (audiumEngine),
                                processingLoadView, true,
                                ProcessingLoadComponent::minimumWidth, 280, ProcessingLoadComponent::minimumWidth, 200, 1600, 1000);
}

void AudiumApplication::showPluginManagerWindow()
{
    if (pluginManagerView != nullptr)
        pluginManagerView->toFront (true);
    else if (pluginHost != nullptr)
        new FloatingToolWindow ("Manage Plugins", audium::PreferenceKeys::pluginManagerWindowState,
                                new PluginManagerComponent (pluginHost, [this] (bool enabled)
                                {
                                    getPreferences().setValue (audium::PreferenceKeys::pluginsEnabled, enabled ? "true" : "false");
                                    getPreferences().synchronize();
                                    pluginHost->setEnabled (enabled, enabled);   // and macOS may ask about plugins: somebody is here to answer
                                    if (enabled)
                                        pluginHost->syncWithInstalled();
                                },
                                [this] (const juce::String& formatName, bool enabled)
                                {
                                    getPreferences().setValue (audium::PreferenceKeys::pluginFormatEnabledPrefix + formatName.toStdString(),
                                                               enabled ? "true" : "false");
                                    getPreferences().synchronize();
                                    pluginHost->setFormatEnabled (formatName, enabled);
                                }),
                                pluginManagerView, true,
                                760, 480, 480, 320, 2400, 1600);
}

#if JUCE_DEBUG
void AudiumApplication::showLoadSimulatorWindow()
{
    if (loadSimulatorView != nullptr)
        loadSimulatorView->toFront (true);
    else
        new FloatingToolWindow ("Load Simulator", audium::PreferenceKeys::loadSimulatorWindowState,
                                new LoadSimulatorComponent (audiumEngine),
                                loadSimulatorView, true,
                                480, 300, 320, 160, 1600, 1200);
}
#endif

void AudiumApplication::showSettingsDialog()
{
    if (settingsDialog == nullptr)
        settingsDialog = std::make_shared<SettingsDialog>(audiumEngine);
    settingsDialog->invoke(mainWindow->getContentComponent());
}

void AudiumApplication::clearRecentFiles()
{
    recentFiles.clear();
    recentFiles.clearRecentFilesNatively();
    updateSettings();
    menuModel->menuItemsChanged();
}

void AudiumApplication::rememberLastProject(juce::File projectPackage)
{
    if (projectPackage.getFileName() == audium::ProjectFileStore::projectFileName)
        projectPackage = projectPackage.getParentDirectory();

    getPreferences().setValue(PreferenceKeys::lastProjectFile, projectPackage.getFullPathName().toStdString());
}

void AudiumApplication::updateSettings()
{
    getPreferences().setValue(PreferenceKeys::initialOpenDirectory, initialOpenDirectory.getFullPathName().toStdString());
    getPreferences().setValue(PreferenceKeys::initialSaveDirectory, initialSaveDirectory.getFullPathName().toStdString());
    getPreferences().setValue(PreferenceKeys::recentFiles, recentFiles.toString().toStdString());
    getPreferences().synchronize();
}

bool AudiumApplication::fileBrowserVisible() const
{
    if (fileBrowserView != nullptr &&
        fileBrowserView->isVisible()) {
        return true;
    }
    return false;
}
