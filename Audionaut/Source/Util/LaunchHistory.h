//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <algorithm>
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

    /// What came before the first launch that could not be reported, because
    /// the question about usage statistics was still open. Kept until a
    /// launch can be reported (the caller empties it when it reports a launch
    /// that was not reportable when recorded), so that this launch still
    /// tells a new installation from an update.
    juce::String unreportedPreviousVersion;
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
/// from a version that did not record launches). `reportable` tells whether
/// this launch can be reported at once, i.e. the question about usage
/// statistics is answered; while it is open, launches keep saying what the
/// first of them found (see LaunchHistory::unreportedPreviousVersion), and
/// so does the first reportable launch after them.
inline LaunchInfo recordLaunch (LaunchHistory& history, const juce::String& currentVersion,
                                juce::int64 nowSeconds, bool usedBefore, bool reportable)
{
    constexpr juce::int64 secondsPerDay = 24 * 60 * 60;

    LaunchInfo info;

    if (history.unreportedPreviousVersion.isNotEmpty())
        info.previousVersion = history.unreportedPreviousVersion;
    else if (history.lastVersion.isNotEmpty())
        info.previousVersion = history.lastVersion;
    else
        info.previousVersion = usedBefore ? "unknown" : "none";

    history.unreportedPreviousVersion = reportable ? juce::String() : info.previousVersion;

    if (history.firstLaunchSeconds <= 0)
        history.firstLaunchSeconds = nowSeconds;

    history.launchCount = juce::jmax (0, history.launchCount) + 1;
    history.lastVersion = currentVersion;

    info.launchCount = history.launchCount;
    // a clock set back must not report negative days
    info.daysSinceFirstLaunch = static_cast<int> (std::max<juce::int64> (0, nowSeconds - history.firstLaunchSeconds) / secondsPerDay);

    return info;
}

} // namespace audium
