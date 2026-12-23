//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

namespace audium {

/// What an installation remembers about its own launches, kept in the
/// preferences. All zero/empty on an installation that has not recorded a
/// launch yet.
struct LaunchHistory
{
    juce::String lastVersion;            ///< the version that launched last
    int launchCount = 0;                 ///< launches recorded so far
    juce::int64 firstLaunchSeconds = 0;  ///< epoch seconds of the first recorded launch
};

/// What one launch says about the installation - the context the
/// app_launch statistics event carries.
struct LaunchInfo
{
    /// The version of the launch before this one: equal to the running
    /// version on an ordinary launch, an older one right after an update,
    /// "none" on the very first launch, "unknown" where the installation
    /// was in use before launches were recorded.
    juce::String previousVersion;
    int launchCount = 0;             ///< this launch included, so 1 on the first
    int daysSinceFirstLaunch = 0;    ///< whole days since the first recorded launch
};

/// Records a launch of `currentVersion` at `nowSeconds` in `history` and
/// returns what it says about the installation. `usedBefore` tells that the
/// installation has run before although `history` is still empty (it comes
/// from a version that did not record launches).
inline LaunchInfo recordLaunch (LaunchHistory& history, const juce::String& currentVersion,
                                juce::int64 nowSeconds, bool usedBefore)
{
    constexpr juce::int64 secondsPerDay = 24 * 60 * 60;

    LaunchInfo info;

    if (history.lastVersion.isNotEmpty())
        info.previousVersion = history.lastVersion;
    else
        info.previousVersion = usedBefore ? "unknown" : "none";

    if (history.firstLaunchSeconds <= 0)
        history.firstLaunchSeconds = nowSeconds;

    history.launchCount = juce::jmax (0, history.launchCount) + 1;
    history.lastVersion = currentVersion;

    info.launchCount = history.launchCount;
    // a clock set back must not report negative days
    info.daysSinceFirstLaunch = static_cast<int> (juce::jmax<juce::int64> (0, nowSeconds - history.firstLaunchSeconds) / secondsPerDay);

    return info;
}

} // namespace audium
