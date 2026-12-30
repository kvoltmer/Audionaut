//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

namespace audium {

/**
    Provides access to the application's persistent key-value settings.

    `Preferences` wraps the platform-specific storage backend behind a small
    interface for initialization, reading and writing string values, checking
    for existing keys, removing entries, and synchronizing pending changes.
*/
class Preferences
{
public:
    Preferences();
    ~Preferences();
    
    void init(const std::string& product, const std::string& manufacture);

    void synchronize();

    std::string getValue(const std::string& key,
                         const std::string& defaultValue = "");

    bool setValue(const std::string& key,
                  const std::string& value);

    bool valueExists(const std::string& key);

    void removeKey(const std::string& key);

    /**
     * @brief The app's own folder in the user's application-data location:
     *        what the app keeps between runs besides these settings (model
     *        files, the last crash report). One place for the convention.
     */
    static juce::File applicationDataDirectory()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Audionaut");
    }

    /** @brief The app's bundle identifier on macOS. */
    static constexpr const char* macBundleIdentifier = "com.voltmer-systems.audionaut";

    /**
     * @brief The user's Library folder as the sandboxed macOS app sees it:
     *        inside its container.
     *
     * For a console binary outside the sandbox, which finds the app's
     * settings and application data there and not in the user's own Library.
     * Inside the sandbox the path leads nowhere.
     */
    static juce::File macSandboxLibraryDirectory()
    {
        return juce::File ("~/Library/Containers").getChildFile (macBundleIdentifier).getChildFile ("Data/Library");
    }

private:
    
    class Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Preferences)
    
};

namespace PreferenceKeys
{
    static const char* const defaultFile            = "DefaultProjectFile";
    static const char* const lastProjectFile        = "LastProjectFile";
    static const char* const openLastProjectOnLaunch = "OpenLastProjectOnLaunch";
    static const char* const initialOpenDirectory   = "InitialOpenDirectory";
    static const char* const initialSaveDirectory   = "InitialSaveDirectory";
    static const char* const importPlacement        = "ImportPlacement";
    static const char* const trackImportPlacement   = "TrackImportPlacement";
    static const char* const recentFiles            = "RecentProjectFiles";
    static const char* const audioDeviceSettings    = "AudioDeviceSettings";
    static const char* const linkAudioEnabled       = "LinkAudioEnabled";    // "true": the main mix is offered to the Link session as a Link Audio channel
    static const char* const processingThreads      = "ProcessingThreads";   // "auto" or a thread count incl. the audio thread
    static const char* const mainWindowState        = "MainWindowState";
    static const char* const browserWindowState     = "BrowserWindowState";
    static const char* const loadWindowState        = "LoadWindowState";
    static const char* const loadSimulatorWindowState = "LoadSimulatorWindowState";
    static const char* const pluginManagerWindowState = "PluginManagerWindowState";
    static const char* const pluginsEnabled = "PluginsEnabled";   // "false": no plugins are hosted (on unless the user turned them off)
    static const char* const pluginFormatEnabledPrefix = "PluginFormatEnabled.";   // + the format's name ("VST3"): "true"/"false", where the formats are switchable (Linux)
    static const char* const initialPluginScanDone = "InitialPluginScanDone";   // "true": the first launch's plugin scan was run, or was not needed
    static const char* const autoEditWindowState    = "AutoEditWindowState";
    static const char* const browserWindowOpen      = "BrowserWindowOpen";
    static const char* const fileTreeState          = "FileTreeState";
    static const char* const browserRoot            = "BrowserRoot";
    static const char* const assembleMinutes        = "AssembleMinutes";
    static const char* const assembleSeconds        = "AssembleSeconds";
    static const char* const autoAnalysisEnabled    = "AutoAnalysisEnabled";
    static const char* const autoAnalysisTypes      = "AutoAnalysisTypes";
    static const char* const autoEditCrossfadesEnabled = "AutoEditCrossfadesEnabled";
    static const char* const autoEditCrossfadeMs    = "AutoEditCrossfadeMs";
    static const char* const autoEditCrossfadeType  = "AutoEditCrossfadeType";
    static const char* const separationThreads      = "SeparationThreads";
    static const char* const separationMuteSource   = "SeparationMuteSource";
    static const char* const usageStatsEnabled      = "UsageStatsEnabled";
    static const char* const updateCheckEnabled     = "UpdateCheckEnabled";
    static const char* const snapToGridEnabled      = "SnapToGridEnabled";
    static const char* const rightPanelVisible      = "RightPanelVisible";
    static const char* const rightPanelWidth        = "RightPanelWidth";
    static const char* const regionListVisible      = "RegionListVisible";
    static const char* const regionListHeight       = "RegionListHeight";
    static const char* const mixerVisible           = "MixerVisible";
    static const char* const mixerSections          = "MixerSections";
    static const char* const mixerAuxBuses          = "MixerAuxBuses";
    static const char* const lastUpdateCheckTime    = "LastUpdateCheckTime";
    static const char* const lastNotifiedVersion    = "LastNotifiedVersion";
    static const char* const analyticsClientId      = "AnalyticsClientId";
    static const char* const analyticsUnsentEvents  = "AnalyticsUnsentEvents";
    static const char* const lastLaunchedVersion    = "LastLaunchedVersion";   // the app version that launched last
    static const char* const launchCount            = "LaunchCount";           // GUI launches recorded so far
    static const char* const firstLaunchTime        = "FirstLaunchTime";       // epoch seconds of the first recorded launch
    static const char* const unreportedPreviousVersion = "UnreportedPreviousVersion";   // what preceded the first launch made while the usage statistics question was open; gone once a launch reported it
}

} // namespace audium
