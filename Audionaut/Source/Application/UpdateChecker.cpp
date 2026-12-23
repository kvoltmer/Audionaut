//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "UpdateChecker.h"
#include "Util/VersionCompare.h"

namespace audium {

namespace {

// One attempt per day on the automatic path.
constexpr juce::int64 throttleSeconds = 24 * 60 * 60;

// Each channel reports the version it actually ships - the App Store's can
// lag a GitHub tag - and a DMG user must not be sent to the store for an
// update. The running app's channel (the store's receipt tells the two
// macOS builds apart, see DistributionChannel.h) picks the endpoint.
struct Endpoints
{
    const char* lookupUrl;
    const char* fallbackPageUrl;
};

Endpoints endpointsFor (DistributionChannel channel)
{
    if (channel == DistributionChannel::appStore)
        return { "https://itunes.apple.com/lookup?bundleId=com.voltmer-systems.audionaut",
                 "https://apps.apple.com/app/id6743627933" };

    // the fixed marker tells the website's statistics that the visit comes
    // from this dialog; it must never carry anything about the installation
    return { "https://api.github.com/repos/kvoltmer/Audionaut/releases/latest",
             "https://audionaut.app/download/?utm_source=app&utm_medium=updater" };
}

juce::String openButtonText (DistributionChannel channel)
{
    return channel == DistributionChannel::appStore ? TRANS ("View in App Store")
                                                    : TRANS ("Download");
}

} // namespace

UpdateChecker::UpdateChecker (Preferences& preferences_) :
    preferences (preferences_),
    channel (currentDistributionChannel())
{
}

void UpdateChecker::checkOnStartupIfDue()
{
    if (! readEnabled (preferences))
        return;

    const auto now = juce::Time::getCurrentTime().toMilliseconds() / 1000;
    const auto last = juce::String (preferences.getValue (PreferenceKeys::lastUpdateCheckTime, "0"))
                          .getLargeIntValue();

    if (now - last < throttleSeconds)
        return;

    checkNow (false);
}

void UpdateChecker::checkNow (bool userRequested)
{
    if (checkInFlight.exchange (true))
        return;

    preferences.setValue (PreferenceKeys::lastUpdateCheckTime,
                          juce::String (juce::Time::getCurrentTime().toMilliseconds() / 1000)
                              .toStdString());
    preferences.synchronize();

    juce::Thread::launch ([safeThis = juce::WeakReference<UpdateChecker> (this), userRequested, channel = channel] {
        const auto result = fetchLatest (channel);

        juce::MessageManager::callAsync ([safeThis, result, userRequested] {
            if (safeThis == nullptr)
                return;

            safeThis->checkInFlight.store (false);
            safeThis->presentResult (result, userRequested);
        });
    });
}

UpdateChecker::Result UpdateChecker::fetchLatest (DistributionChannel channel)
{
    Result result;

    const bool appStore = channel == DistributionChannel::appStore;
    const auto endpoints = endpointsFor (channel);

    // GitHub rejects requests without a User-Agent; Apple doesn't mind one.
    juce::String headers ("User-Agent: Audionaut/" + juce::String (ProjectInfo::versionString));
    if (! appStore)
        headers << "\r\nAccept: application/vnd.github+json";

    int statusCode = 0;
    const auto options = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                             .withConnectionTimeoutMs (5000)
                             .withNumRedirectsToFollow (5)
                             .withExtraHeaders (headers)
                             .withStatusCode (&statusCode);

    const auto stream = juce::URL (endpoints.lookupUrl).createInputStream (options);

    if (stream == nullptr)
    {
        result.error = TRANS ("The update server could not be reached.");
        return result;
    }

    const auto body = stream->readEntireStreamAsString();

    if (statusCode != 200)
    {
        result.error = TRANS ("The update server answered with status ") + juce::String (statusCode) + ".";
        return result;
    }

    const auto parsed = juce::JSON::parse (body);

    if (appStore)
    {
        const auto entry = parsed.getProperty ("results", {})[0];
        result.latestVersion = entry.getProperty ("version", {}).toString();
        result.pageUrl = entry.getProperty ("trackViewUrl", {}).toString();
    }
    else
    {
        // the version comes from GitHub, the download from our own page:
        // pageUrl stays empty here and takes the fallback below
        result.latestVersion = parsed.getProperty ("tag_name", {}).toString();
    }

    if (result.latestVersion.isEmpty())
    {
        result.error = TRANS ("The update server's answer made no sense.");
        return result;
    }

    if (result.pageUrl.isEmpty())
        result.pageUrl = endpoints.fallbackPageUrl;

    result.fetched = true;
    return result;
}

void UpdateChecker::presentResult (const Result& result, bool userRequested)
{
    const juce::String current (ProjectInfo::versionString);

    if (! result.fetched)
    {
        // the automatic path never bothers anyone about a network hiccup
        if (userRequested)
            juce::NativeMessageBox::showMessageBoxAsync (
                juce::MessageBoxIconType::WarningIcon,
                TRANS ("Check for Updates"), result.error);
        return;
    }

    if (! isNewerVersion (result.latestVersion, current))
    {
        if (userRequested)
            juce::NativeMessageBox::showMessageBoxAsync (
                juce::MessageBoxIconType::InfoIcon,
                TRANS ("Check for Updates"),
                TRANS ("You're up to date - Audionaut ") + current
                    + TRANS (" is the newest version."));
        return;
    }

    const auto displayVersion = result.latestVersion.startsWithIgnoreCase ("v")
                                    ? result.latestVersion.substring (1)
                                    : result.latestVersion;

    // the automatic path announces each new version once; the menu command
    // always answers
    if (! userRequested
        && preferences.getValue (PreferenceKeys::lastNotifiedVersion) == displayVersion.toStdString())
        return;

    preferences.setValue (PreferenceKeys::lastNotifiedVersion, displayVersion.toStdString());
    preferences.synchronize();

    auto options = juce::MessageBoxOptions::makeOptionsOkCancel (
        juce::MessageBoxIconType::InfoIcon,
        TRANS ("Update available"),
        TRANS ("Audionaut ") + displayVersion + TRANS (" is available - you have ") + current + ".",
        openButtonText (channel),
        TRANS ("Later"));

    const auto pageUrl = result.pageUrl;
    juce::NativeMessageBox::showAsync (options, [pageUrl] (int pressed) {
        if (pressed == 0)
            juce::URL (pageUrl).launchInDefaultBrowser();
    });
}

} // namespace audium
