//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once
#include <memory>
#include <JuceHeader.h>

#include "AudiumMainWindow.h"
#include "AudiumMenuModel.h"
#include "Application/AudiumCommandIDs.h"
#include "Interface/Dialogs/AudioFileLocator.h"
#include "Interface/Dialogs/ImportOptionsComponent.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Engine/Effects/Hosting/PluginHost.h"
#include "Util/Preferences.h"

class SettingsDialog;
class AboutSplashScreen;
class MainComponent;

namespace audium {
namespace cli { namespace agent { class AgentHost; } } class UsageAnalytics; struct LaunchInfo; class UpdateChecker; class CrashReporter; class ProjectMonitor; class ProjectFileStore; class ProjectSerializer; }

class AudiumApplication  : public juce::JUCEApplication,
                           public AudioImporter,
                           public AudioFileLocator,
                           private juce::AsyncUpdater,
                           private juce::ApplicationCommandManagerListener
{
public:
    AudiumApplication();
    ~AudiumApplication() override;

    static AudiumApplication& getApp();
    static juce::ApplicationCommandManager& getCommandManager();

    /// After the application's own commands, the main window's: a shortcut pressed in a tool
    /// window (an effect editor, say) still reaches undo, transport and the rest.
    juce::ApplicationCommandTarget* getNextCommandTarget() override;
    static audium::Preferences& getPreferences();

    const juce::String getApplicationName() override       { return ProjectInfo::projectName; }
    const juce::String getApplicationVersion() override    { return ProjectInfo::versionString; }
    const juce::String getApplicationCompanyName()         { return ProjectInfo::companyName; }
    // Single-instance behavior is handled manually in initialise() (after the
    // in-app CLI block) so a CLI invocation can run while the GUI is open -
    // returning false here would make JUCE forward the arguments to the
    // running instance before initialise() is ever called.
    bool moreThanOneInstanceAllowed() override             { return true; }

    void initialise (const juce::String& commandLine) override;

    void shutdown() override;

    void systemRequestedQuit() override;

    void anotherInstanceStarted (const juce::String& commandLine) override;

    MenuBarModel* getMenuModel();

    void getAllCommands (juce::Array<CommandID>&) override;
    void getCommandInfo (CommandID commandID, ApplicationCommandInfo&) override;
    bool perform (const InvocationInfo&) override;
    
    
    StringArray getMenuNames();
    PopupMenu createMenu (const String& menuName);
    PopupMenu createFileMenu();
    PopupMenu createEditMenu();
    PopupMenu createCreateMenu();
    PopupMenu createTransportMenu();
    PopupMenu createOptionsMenu();
    PopupMenu createViewMenu();
    PopupMenu createHelpMenu();
    void handleMainMenuCommand (int menuItemID);
    PopupMenu createExtraAppleMenuItems();
    
    
    void createNewProject();
    void revertProject();
    
    void askUserToOpenFile();
    /// File > Import... into new tracks at the playhead, or a track's Import Audio... into it at the mouse
    void askUserToImportAudio(std::shared_ptr<audium::AudioTrack> targetTrack = nullptr,
                              std::optional<double> positionClocks = std::nullopt) override;
    /// A clip's Locate / Replace Audio File...: asks for the file to play in place of currentFile
    void askUserToLocateAudioFile(const juce::File& currentFile) override;
    /// Tells which audio files of the open project are missing, and how to locate them; silent when none
    /// is. Files in alreadyKnown are left out: a reload tells only of those it found missing in addition.
    void warnAboutMissingAudioFiles(const std::vector<juce::File>& alreadyKnown = {});
    void openFile(juce::File file);
    void openFileInternal(juce::File file, juce::File autosaveToOffer);
    
    // asynchronous: onSaved runs once the chosen file has been saved
    void saveProjectAs(std::function<void ()> onSaved = nullptr);
    bool saveProject();
    bool saveProjectToFile(juce::File file);
    void askToSaveIfDirtyAndInvoke(std::function<void ()> foo);
    
    void updateUI();

    /// updates the window title with the project name and the agent-changed marker
    void refreshWindowTitle();

    /// the window's content component, or nullptr while the window is not up yet
    MainComponent* getMainComponent() const;

    /// captures the view state (zoom / scroll) into the engine so it gets saved with the project
    void captureUiState();

    /// applies the view state (zoom / scroll) that was loaded with the project
    void restoreUiState();

    bool fileBrowserVisible() const;

    /// stores the usage-statistics consent and suspends/resumes the analytics
    void setUsageStatisticsEnabled(bool enabled);

    /// queues an anonymous usage event; dropped unless the user has opted in
    void logUsageEvent(const juce::String& name, const juce::StringPairArray& parameters = {});

    AudiumLookAndFeel lookAndFeel;
    
    File initialSaveDirectory;
    File initialOpenDirectory;

private:

    // True while this process is executing a CLI verb instead of the GUI;
    // initialise() quits early and shutdown() skips GUI teardown.
    bool isRunningCommandLine = false;

    std::unique_ptr<AudiumMainWindow> mainWindow;
    std::shared_ptr<audium::PluginHost> pluginHost;   // the machine's plugins, before the engine so a project's inserts resolve
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<audium::ProjectFileStore> fileStore;
    std::shared_ptr<audium::ProjectSerializer> serializer;
    std::unique_ptr<audium::ProjectMonitor> projectMonitor;
    std::unique_ptr<audium::cli::agent::AgentHost> agentHost;
    std::unique_ptr<juce::ApplicationCommandManager> commandManager;
    std::unique_ptr<audium::Preferences> preferences;
    std::unique_ptr<audium::UsageAnalytics> usageAnalytics;
    std::unique_ptr<audium::LaunchInfo> launchInfo;   // what this launch says about the installation, for the app_launch event
    std::unique_ptr<audium::UpdateChecker> updateChecker;
    std::unique_ptr<audium::CrashReporter> crashReporter;
    std::unique_ptr<AudiumMenuModel> menuModel;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<ImportOptionsComponent> importOptions;  // the Import... chooser's placement option, outlives the async dialog
    std::unique_ptr<juce::Component> aboutComponent;
    std::unique_ptr<AboutSplashScreen> splashScreen;
    std::unique_ptr<juce::Component> fileBrowserView;
    std::unique_ptr<juce::Component> processingLoadView;   // the Processing Load tool window, while open
    std::unique_ptr<juce::Component> pluginManagerView;    // the Manage Plugins tool window, while open
    std::unique_ptr<juce::Component> initialPluginScanDialog;   // the first launch's plugin scan, while it runs
    juce::Array<juce::File> filesToOpenAtStartup;   // from the command line and from other launches, until finishStartup() opens them
    bool startupFinished = false;
   #if JUCE_DEBUG
    std::unique_ptr<juce::Component> loadSimulatorView;    // debug builds: the Load Simulator tool window, while open
   #endif
    std::shared_ptr<SettingsDialog> settingsDialog;
    
    juce::RecentlyOpenedFilesList recentFiles;
    
    void initCommandManager();
    void initPreferences();

    // handleAsyncUpdate startup steps. The prompts among them are async and
    // each takes what comes next as a continuation, so they appear one at a
    // time instead of stacked.
    void offerOrphanedTempProjectRestore(std::function<void ()> then);
    void restoreOrphanedTempProject(juce::File packageDirectory);
    void loadStartupProject();
    void startProjectMonitor();

    /** The startup prompts (restore, consent, crash report), chained; run last,
        once the main window is up and the splash screen has gone. */
    void showStartupPrompts();

    /** What handleAsyncUpdate leaves until the first launch's plugin scan is
        over: the startup's projects, the project monitor, the agent host, the
        update check and the startup prompts. */
    void finishStartup();

    /** Scans the plugin folders in a modal dialog, once per installation and
        only where plugins are found that way (VST3, LV2 - not the Audio Units,
        which macOS lists by itself). `then` runs when the scan is over or was
        cancelled, or at once if there is none to run; not when the app quits
        over the scan. */
    void runInitialPluginScan(std::function<void ()> then);

    /** Serves agent commands against the open document, so they never reach
        the project file behind the user's back. */
    void startAgentHost();

    /** Points the host at whatever project is current now (none, after New). */
    void updateAgentHost();

    /** Asks once; `then` runs after the answer, or at once if it was given before. */
    void askForUsageStatisticsConsent(std::function<void ()> then);

    // logs every invoked command (menus and shortcuts) as a usage event
    void applicationCommandInvoked(const juce::ApplicationCommandTarget::InvocationInfo&) override;
    void applicationCommandListChanged() override {}

    void applyAnalysisPreferences();
    void handleAsyncUpdate() override;

    void showAboutWindow();
    void showFileBrowserWindow();
    void showProcessingLoadWindow();
    void showPluginManagerWindow();
   #if JUCE_DEBUG
    void showLoadSimulatorWindow();
   #endif
    void showSettingsDialog();
    
    void clearRecentFiles();

    /// stores the project package path so loadStartupProject() can recall it next launch
    void rememberLastProject(juce::File projectPackage);

    void updateSettings();

   #if JUCE_MAC
    void rebuildAppleMenu();
   #endif
    
};

